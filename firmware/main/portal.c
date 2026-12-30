/* The setup page - see portal.h. */
#include "portal.h"

#include <stdio.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_wifi.h"

#include "flowbot/form_decode.h"
#include "net.h"

static const char *TAG = "portal";

/* Three short fields, of which each byte may take three when encoded. */
#define BODY_MAX 1024
#define PASSWORD_LENGTH 8 /* the least that WPA2 takes */

static httpd_handle_t s_server;
static char s_ssid[FB_WIFI_SSID_MAX];
static char s_password[PASSWORD_LENGTH + 1];

static const char PAGE[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>FlowBot setup</title>"
    "<style>body{font:18px system-ui;max-width:24em;margin:2em auto;padding:0 1em}"
    "label{display:block;margin:1em 0}input,button{font:inherit;width:100%;"
    "box-sizing:border-box;padding:.5em}small{color:#666}</style>"
    "<h1>FlowBot setup</h1><form method=post action=/submit>"
    "<label>Wi-Fi name<input name=ssid maxlength=32 autocapitalize=none autocorrect=off>"
    "<small>Leave it empty to keep the Wi-Fi it has.</small></label>"
    "<label>Wi-Fi password<input name=password type=password maxlength=64></label>"
    "<label>Code from FlowSynt<input name=code maxlength=40 autocapitalize=characters "
    "autocomplete=off placeholder=XXXX-XXXX>"
    "<small>Press Add device in your FlowBot's Connections. "
    "Leave it empty if this device is already added.</small></label>"
    "<button>Connect</button></form></html>";

static const char DONE[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>FlowBot setup</title><p>Connecting. The device's screen shows how it goes. "
    "You can close this page.</p></html>";

static esp_err_t refuse(httpd_req_t *request, const char *status, const char *why) {
    httpd_resp_set_status(request, status);
    return httpd_resp_sendstr(request, why);
}

static esp_err_t show_page(httpd_req_t *request) {
    httpd_resp_set_type(request, "text/html");
    return httpd_resp_send(request, PAGE, sizeof(PAGE) - 1);
}

/* The whole body: a part of it would hold a part of a password. A phone that
 * falls silent is let go, because closing the page waits for this to end. */
static bool read_body(httpd_req_t *request, char *body) {
    size_t read = 0;
    while (read < request->content_len) {
        int got = httpd_req_recv(request, body + read, request->content_len - read);
        if (got <= 0) return false;
        read += (size_t)got;
    }
    return true;
}

static esp_err_t submitted(httpd_req_t *request) {
    static char body[BODY_MAX];
    size_t length = request->content_len;
    if (length > sizeof(body))
        return refuse(request, "413 Payload Too Large", "That is too long.");
    if (!read_body(request, body)) return ESP_FAIL;

    fb_net_event_t event = {.kind = FB_NET_PAGE_SENT};
    if (!fb_form_field(body, length, "ssid", event.page.ssid, sizeof(event.page.ssid)) ||
        !fb_form_field(body, length, "password", event.page.password, sizeof(event.page.password)) ||
        !fb_form_field(body, length, "code", event.page.code, sizeof(event.page.code)))
        return refuse(request, "400 Bad Request", "Something in the form is too long. Go back and check it.");
    if (!fb_net_post(&event))
        return refuse(request, "503 Service Unavailable", "The device is busy. Go back and try again.");
    httpd_resp_set_type(request, "text/html");
    return httpd_resp_send(request, DONE, sizeof(DONE) - 1);
}

/* The name comes from the device's public address. The password must not:
 * it is random. 32 letters, so each byte gives one evenly. */
static void new_credentials(void) {
    static const char letters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint8_t mac[6] = {0}, random[PASSWORD_LENGTH];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_ssid, sizeof(s_ssid), "FlowBot-%02X%02X", mac[4], mac[5]);
    esp_fill_random(random, sizeof(random));
    for (int i = 0; i < PASSWORD_LENGTH; i++)
        s_password[i] = letters[random[i] % (sizeof(letters) - 1)];
}

static bool start_access_point(void) {
    wifi_config_t config = {
        .ap = {
            .ssid_len = (uint8_t)strlen(s_ssid),
            .channel = 1,
            .max_connection = 1,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    memcpy(config.ap.ssid, s_ssid, strlen(s_ssid));
    memcpy(config.ap.password, s_password, sizeof(s_password));
    return esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK &&
           esp_wifi_set_config(WIFI_IF_AP, &config) == ESP_OK;
}

static bool start_server(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_server, &config) != ESP_OK) return false;
    const httpd_uri_t page = {.uri = "/*", .method = HTTP_GET, .handler = show_page};
    const httpd_uri_t submit = {.uri = "/submit", .method = HTTP_POST, .handler = submitted};
    return httpd_register_uri_handler(s_server, &page) == ESP_OK &&
           httpd_register_uri_handler(s_server, &submit) == ESP_OK;
}

bool fb_portal_start(void) {
    new_credentials();
    if (!start_access_point() || !start_server()) return false;
    ESP_LOGI(TAG, "setup page open on %s", s_ssid);
    return true;
}

void fb_portal_stop(void) {
    if (s_server) httpd_stop(s_server);
    s_server = NULL;
    esp_wifi_set_mode(WIFI_MODE_STA);
    memset(s_password, 0, sizeof(s_password));
}

const char *fb_portal_ssid(void) { return s_ssid; }
const char *fb_portal_password(void) { return s_password; }
