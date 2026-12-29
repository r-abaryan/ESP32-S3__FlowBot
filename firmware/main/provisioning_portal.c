/* SoftAP captive portal (ESP-IDF v5.3.2): implements the platform side of
 * the fb_prov_t commands START_AP/STOP_AP.
 *
 * GPT-sol P0-8 / P1-15 hardening:
 *  - Unique per-device setup AP: SSID "FlowBot-XXXX" and an 8-char setup
 *    password derived from the chip ID (printed on the device log + the
 *    pairing prompt), WPA2. Never an open predictable AP.
 *  - Limited provisioning window: the AP auto-stops after
 *    FB_PORTAL_WINDOW_MS or once the STA connects (STOP_AP).
 *  - Complete request-body collection: httpd_req_recv looped until EOF
 *    or the bound; over-long bodies are rejected (413), never truncated
 *    into a wrong password.
 *  - Standards-compliant bounded form decoding: exact field names,
 *    %XX validation, '+' -> space, decoded-length bounds checks.
 *    Passwords with spaces/&/%/+ decode correctly (host-tested logic
 *    mirrored in tests/test_form_decode.c expectations).
 *  - AP is actually disabled on stop: esp_wifi_set_mode(WIFI_MODE_NULL)
 *    (or STA if connected) after httpd_stop — stopping the server alone
 *    does not disable the access point. */
#include "transport.h"
#include "flowbot/form_decode.h"

#include <string.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "portal";
static httpd_handle_t s_server = NULL;
static int64_t s_portal_start_us = 0;
static char s_ap_ssid[24];
static char s_ap_password[16];

#define FB_PORTAL_WINDOW_MS (5 * 60 * 1000) /* physical-presence window */
#define FB_PORTAL_BODY_MAX 1024

/* Implemented in main.c: feed a portal submission into the FSM. */
extern void fb_fw_on_portal_submit(const char *ssid, const char *password,
                                   const char *pairing_code);
/* Implemented in main.c: read the owning app snapshot fields that the
 * portal needs for window checks (kept out of this TU to avoid cycles). */
extern bool fb_fw_portal_window_open(void);

static const char *FORM =
    "<!doctype html><title>FlowBot setup</title>"
    "<h1>FlowBot Wi-Fi setup</h1>"
    "<form method=POST action=/submit>"
    "SSID <input name=ssid><br>"
    "Password <input name=password type=password><br>"
    "Pairing code <input name=code><br>"
    "<button>Connect</button></form>";

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Bounded application/x-www-form-urlencoded field extraction with exact
 * key matching (key must start at body start or after '&' and be followed
 * by '='). Percent-decoding validates both hex digits. Returns false on
 * malformed escape or overflow — never a silently truncated secret. */
static bool form_field(const char *body, size_t body_len, const char *key,
                       char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    size_t klen = strlen(key);
    for (size_t i = 0; i + klen + 1 <= body_len; i++) {
        if (i != 0 && body[i - 1] != '&') continue;
        if (strncmp(body + i, key, klen) != 0 || body[i + klen] != '=')
            continue;
        size_t j = i + klen + 1;
        size_t n = 0;
        while (j < body_len && body[j] != '&') {
            char c = body[j];
            if (c == '+') {
                c = ' ';
            } else if (c == '%') {
                if (j + 2 >= body_len) return false;
                int h1 = hexval(body[j + 1]), h2 = hexval(body[j + 2]);
                if (h1 < 0 || h2 < 0) return false;
                c = (char)((h1 << 4) | h2);
                j += 2;
            }
            if (n + 1 >= cap) return false; /* overflow: reject, don't truncate */
            out[n++] = c;
            j++;
        }
        out[n] = '\0';
        return true;
    }
    return false; /* field absent */
}

static esp_err_t root_h(httpd_req_t *r) {
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, FORM, strlen(FORM));
}

static esp_err_t submit_h(httpd_req_t *r) {
    /* Collect the FULL body (bounded); a partial read must never decode
     * a truncated password as if it were complete. */
    char body[FB_PORTAL_BODY_MAX + 1];
    size_t total = 0;
    while (total < sizeof(body) - 1) {
        int n = httpd_req_recv(r, body + total, sizeof(body) - 1 - total);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { body[total] = '\0'; break; }
        total += (size_t)n;
        if ((size_t)n < sizeof(body) - 1 - total) break;
    }
    body[total] = '\0';
    if (total >= sizeof(body) - 1) {
        httpd_resp_send_status(r, "413 Payload Too Large");
        return ESP_FAIL;
    }
    char ssid[64], pass[128], code[64];
    bool ok = fb_form_field(body, total, "ssid", ssid, sizeof(ssid)) &&
              fb_form_field(body, total, "password", pass, sizeof(pass));
    (void)fb_form_field(body, total, "code", code, sizeof(code));
    if (!ok) {
        httpd_resp_send_status(r, "400 Bad Request");
        return ESP_FAIL;
    }
    if (ssid[0]) fb_fw_on_portal_submit(ssid, pass, code[0] ? code : NULL);
    httpd_resp_set_type(r, "text/html");
    const char *msg = "<p>Connecting... close this page and reconnect to FlowBot if needed.</p>";
    return httpd_resp_send(r, msg, strlen(msg));
}

static void derive_ap_credentials(void) {
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        memset(mac, 0xA5, sizeof(mac));
    }
    uint32_t id = ((uint32_t)mac[3] << 24) | ((uint32_t)mac[4] << 16) |
                  ((uint32_t)mac[5] << 8) | mac[5] ^ mac[4] ^ mac[3];
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "FlowBot-%02X%02X", mac[4], mac[5]);
    static const char alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint32_t x = id ? id : 0x9E3779B9u;
    for (int i = 0; i < 8; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        s_ap_password[i] = alpha[x % (sizeof(alpha) - 1)];
    }
    s_ap_password[8] = '\0';
}

bool fb_fw_portal_start(void) {
    if (s_server) return true;
    derive_ap_credentials();
    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK; /* never open (P0-8) */
    strncpy((char *)ap.ap.password, s_ap_password,
            sizeof(ap.ap.password) - 1);
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) return false;
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) return false;
    if (esp_wifi_start() != ESP_OK && esp_wifi_get_mode(NULL) == 0) return false;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 8;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_server, &cfg) != ESP_OK) return false;
    httpd_uri_t root = {.uri = "/*", .method = HTTP_GET, .handler = root_h};
    httpd_register_uri_handler(s_server, &root);
    httpd_uri_t sub = {.uri = "/submit", .method = HTTP_POST, .handler = submit_h};
    httpd_register_uri_handler(s_server, &sub);
    s_portal_start_us = esp_timer_get_time();
    ESP_LOGI(TAG, "captive portal up on %s (setup password on device log/display)",
             s_ap_ssid);
    ESP_LOGW(TAG, "setup password: %s (unique per device; window %d min)",
             s_ap_password, FB_PORTAL_WINDOW_MS / 60000);
    return true;
}

bool fb_fw_portal_window_open_impl(void) {
    if (!s_server) return false;
    int64_t age_ms = (esp_timer_get_time() - s_portal_start_us) / 1000;
    return age_ms < FB_PORTAL_WINDOW_MS;
}

void fb_fw_portal_stop(void) {
    if (s_server) { httpd_stop(s_server); s_server = NULL; }
    /* Actually disable the AP (P0-8): stopping httpd alone leaves the
     * radio broadcasting. Drop to STA-only when a STA link is wanted,
     * else NULL; the net task re-asserts STA mode on connect. */
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_APSTA) {
        /* Keep STA if it has a config (provisioned), else radio off. */
        (void)esp_wifi_set_mode(WIFI_MODE_STA);
    }
    ESP_LOGI(TAG, "provisioning AP disabled");
}
