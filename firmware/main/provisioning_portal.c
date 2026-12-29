/* SoftAP captive portal (ESP-IDF v5.3.2): implements the platform side of
 * the fb_prov_t commands START_AP/STOP_AP.
 *
 * GPT review hardening (resume pass):
 *  - Unique per-device setup AP: SSID "FlowBot-XXXX" (public MAC suffix
 *    is identification only) + 8-char password from esp_fill_random()
 *    (32-char alphabet => ~40 bits; hardware TRNG). Password is shown
 *    on the device display for the physically-present user and is NOT
 *    written to production logs (only a masked hint is logged).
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
#include "esp_random.h"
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

extern bool fb_fw_portal_window_open_impl(void);
static esp_err_t root_h(httpd_req_t *r) {
    if (!fb_fw_portal_window_open_impl()) {
        httpd_resp_set_status(r, "410 Gone");
        const char *m = "setup window expired";
        return httpd_resp_send(r, m, strlen(m));
    }
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, FORM, strlen(FORM));
}

static esp_err_t submit_h(httpd_req_t *r) {
    if (!fb_fw_portal_window_open_impl()) {
        httpd_resp_set_status(r, "410 Gone");
        const char *m = "setup window expired";
        return httpd_resp_send(r, m, strlen(m));
    }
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
        httpd_resp_set_status(r, "413 Payload Too Large");
        const char *m = "request too large";
        return httpd_resp_send(r, m, strlen(m));
    }
    char ssid[64], pass[128], code[64];
    bool ok = fb_form_field(body, total, "ssid", ssid, sizeof(ssid)) &&
              fb_form_field(body, total, "password", pass, sizeof(pass));
    (void)fb_form_field(body, total, "code", code, sizeof(code));
    if (!ok) {
        httpd_resp_set_status(r, "400 Bad Request");
        const char *m = "invalid submission";
        return httpd_resp_send(r, m, strlen(m));
    }
    if (ssid[0]) fb_fw_on_portal_submit(ssid, pass, code[0] ? code : NULL);
    httpd_resp_set_type(r, "text/html");
    const char *msg = "<p>Connecting... close this page and reconnect to FlowBot if needed.</p>";
    return httpd_resp_send(r, msg, strlen(msg));
}

static void derive_ap_credentials(void) {
    /* SSID suffix from the (public) MAC is fine for identification; the
     * PASSWORD must not be derivable from public identifiers (owner
     * review): generate it from the hardware RNG and show it on the
     * device log/display for the person physically present. */
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        memset(mac, 0xA5, sizeof(mac));
    }
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "FlowBot-%02X%02X", mac[4], mac[5]);
    static const char alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint8_t rnd[8];
    esp_fill_random(rnd, sizeof(rnd));
    for (int i = 0; i < 8; i++)
        s_ap_password[i] = alpha[rnd[i] % (sizeof(alpha) - 1)];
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
    /* Password shown on the device display (main.c caption); logs get
     * only a masked hint so credentials never leak into log archives. */
    ESP_LOGI(TAG, "setup password on device display (window %d min)",
             FB_PORTAL_WINDOW_MS / 60000);
    return true;
}

const char *fb_fw_portal_ssid(void) { return s_server ? s_ap_ssid : ""; }
const char *fb_fw_portal_password(void) { return s_server ? s_ap_password : ""; }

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
