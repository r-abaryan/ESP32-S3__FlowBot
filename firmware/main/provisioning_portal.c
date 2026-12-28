/* SoftAP captive portal (ESP-IDF v5.3.2): implements the platform side of
 * the fb_prov_t commands START_AP/STOP_AP. Serves a tiny form on the AP
 * netif (GET / -> form, POST /submit {ssid,password,pairing_code} ->
 * fb_prov_handle(PORTAL_SUBMIT) executed by the net task via callback).
 * Captive-portal probes (/generate_204 etc.) redirect to /. */
#include "transport.h"

#include <string.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "portal";
static httpd_handle_t s_server = NULL;

/* Implemented in main.c: feed a portal submission into the FSM. */
extern void fb_fw_on_portal_submit(const char *ssid, const char *password,
                                   const char *pairing_code);

static const char *FORM =
    "<!doctype html><title>FlowBot setup</title>"
    "<h1>FlowBot Wi-Fi setup</h1>"
    "<form method=POST action=/submit>"
    "SSID <input name=ssid><br>"
    "Password <input name=password type=password><br>"
    "Pairing code <input name=code><br>"
    "<button>Connect</button></form>";

static void field(const char *body, const char *key, char *out, size_t cap) {
    char pat[32];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = strstr(body, pat);
    if (!p) { out[0] = '\0'; return; }
    p += strlen(pat);
    size_t n = 0;
    while (p[n] && p[n] != '&' && n + 1 < cap) {
        if (p[n] == '+' ) out[n] = ' ';
        else if (p[n] == '%' && p[n+1] && p[n+2]) {
            char hex[3] = {p[n+1], p[n+2], 0};
            out[n] = (char)strtol(hex, NULL, 16);
            n++; p++;
        } else out[n] = p[n];
        n++;
    }
    out[n] = '\0';
}

static esp_err_t root_h(httpd_req_t *r) {
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, FORM, strlen(FORM));
}
static esp_err_t submit_h(httpd_req_t *r) {
    char body[512];
    int n = httpd_req_recv(r, body, sizeof(body) - 1);
    if (n < 0) return ESP_FAIL;
    body[n] = '\0';
    char ssid[64], pass[128], code[64];
    field(body, "ssid", ssid, sizeof(ssid));
    field(body, "password", pass, sizeof(pass));
    field(body, "code", code, sizeof(code));
    if (ssid[0]) fb_fw_on_portal_submit(ssid, pass, code[0] ? code : NULL);
    httpd_resp_set_type(r, "text/html");
    const char *msg = "<p>Connecting... close this page and reconnect to FlowBot if needed.</p>";
    return httpd_resp_send(r, msg, strlen(msg));
}

bool fb_fw_portal_start(void) {
    if (s_server) return true;
    wifi_config_t ap = {0};
    /* SSID derived stable; password empty = open AP for first setup only
     * on the provisioning netif (documented bring-up caveat). */
    strncpy((char *)ap.ap.ssid, "FlowBot-Setup", sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = strlen("FlowBot-Setup");
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_OPEN;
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
    ESP_LOGI(TAG, "captive portal up on FlowBot-Setup");
    return true;
}

void fb_fw_portal_stop(void) {
    if (s_server) { httpd_stop(s_server); s_server = NULL; }
}
