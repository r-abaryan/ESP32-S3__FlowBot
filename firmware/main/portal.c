/* The setup page - see portal.h. */
#include "portal.h"

#include <stdio.h>
#include <string.h>

#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_wifi.h"

#include "flowbot/form_decode.h"
#include "net.h"

static const char *TAG = "portal";

/* Three short fields, of which each byte may take three when encoded. */
#define BODY_MAX 1024
/* The home Wi-Fi's password travels over this Wi-Fi. Someone who records it
 * can try passwords for as long as they like: 60 random bits are too many. */
#define PASSWORD_LENGTH 12

static httpd_handle_t s_server;
static char s_ssid[FB_WIFI_SSID_MAX];
static char s_password[PASSWORD_LENGTH + 1];
static bool s_needs_key;
/* The only address the setup page may be served at. In AP+STA mode the
 * same httpd server is reachable at the home address too, so a request
 * that did not arrive through the board's own Wi-Fi is refused here
 * before anything is shown or taken. The AP address is the ESP-IDF
 * default for the AP netif; it is checked, not just expected. */
#define PORTAL_AP_ADDRESS "192.168.4.1"

static bool from_own_wifi(httpd_req_t *request) {
    /* The socket's own local address decides, and only that: a Host
     * header can be written by anyone who can reach the server, so it
     * is never trusted here. Fail closed on anything unexpected. */
    int socket = httpd_req_to_sockfd(request);
    struct sockaddr_storage local;
    socklen_t size = sizeof(local);
    if (socket < 0 || getsockname(socket, (struct sockaddr *)&local, &size) != 0)
        return false;
    if (local.ss_family == AF_INET6) {
#if CONFIG_LWIP_IPV6
        const struct in6_addr *addr6 = &((struct sockaddr_in6 *)&local)->sin6_addr;
        /* An IPv4 socket on a dual-stack stack arrives mapped. */
        static const uint8_t mapped_prefix[12] = {0,0,0,0,0,0,0,0,0,0,0xff,0xff};
        if (memcmp(addr6->s6_addr, mapped_prefix, sizeof(mapped_prefix)) == 0) {
            char text[INET_ADDRSTRLEN];
            return inet_ntop(AF_INET, addr6->s6_addr + 12, text, sizeof(text)) != NULL &&
                   strcmp(text, PORTAL_AP_ADDRESS) == 0;
        }
#endif
        return false;
    }
    if (local.ss_family == AF_INET) {
        const struct in_addr *addr = &((struct sockaddr_in *)&local)->sin_addr;
        char text[INET_ADDRSTRLEN];
        return inet_ntop(AF_INET, addr, text, sizeof(text)) != NULL &&
               strcmp(text, PORTAL_AP_ADDRESS) == 0;
    }
    return false;
}

static const char PAGE_START[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>FlowBot setup</title>"
    "<style>body{font:18px system-ui;max-width:24em;margin:2em auto;padding:0 1em}"
    "label{display:block;margin:1em 0}input,button{font:inherit;width:100%;"
    "box-sizing:border-box;padding:.5em}[type=checkbox]{width:auto}"
    "small{display:block;color:#666}</style>"
    "<h1>FlowBot setup</h1><form method=post action=/submit>"
    "<label>Wi-Fi name<input name=ssid maxlength=32 autocapitalize=none autocorrect=off>"
    "<small>Leave it empty to keep the Wi-Fi it has.</small></label>"
    "<label>Wi-Fi password<input name=password type=password maxlength=64></label>"
    "<label>Code from FlowSynt<input name=code maxlength=40 autocapitalize=characters "
    "autocomplete=off placeholder=XXXX-XXXX>"
    "<small>Press Add device in your FlowBot's Connections. "
    "Leave it empty if this device is already added.</small></label>";

static const char PAGE_KEY[] =
    "<label><input type=checkbox name=make_key value=yes required> "
    "Let this board make its own key, in the chip, for good"
    "<small>It encrypts what the board saves and never leaves the chip. "
    "Sending this form does <b>not</b> make it: the board then asks you to hold "
    "its screen for 3 seconds within 30 seconds, and only that hold makes it. "
    "Making it erases whatever an earlier program left in the save space. "
    "You never need to know the key itself.</small></label>";

static const char PAGE_END[] = "<button>Connect</button></form></html>";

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
    if (!from_own_wifi(request))
        return refuse(request, "404 Not Found", "Not found.");
    httpd_resp_set_type(request, "text/html");
    esp_err_t sent = httpd_resp_sendstr_chunk(request, PAGE_START);
    if (sent == ESP_OK && s_needs_key) sent = httpd_resp_sendstr_chunk(request, PAGE_KEY);
    if (sent == ESP_OK) sent = httpd_resp_sendstr_chunk(request, PAGE_END);
    return sent == ESP_OK ? httpd_resp_sendstr_chunk(request, NULL) : sent;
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

static bool agreed_to_key(const char *body, size_t length) {
    char answer[4];
    return fb_form_field(body, length, "make_key", answer, sizeof(answer)) &&
           strcmp(answer, "yes") == 0;
}

static esp_err_t submitted(httpd_req_t *request) {
    if (!from_own_wifi(request))
        return refuse(request, "404 Not Found", "Not found.");
#endif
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
    if (s_needs_key && !agreed_to_key(body, length))
        return refuse(request, "400 Bad Request", "Tick the box first: without it nothing is saved, and no key is made. Go back and tick it.");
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
    /* AP only while the page is open: the radio itself is the isolation,
     * and the Host/socket check above is the second lock. Joining the
     * home Wi-Fi happens after the page closes. */
    return esp_wifi_set_mode(WIFI_MODE_AP) == ESP_OK &&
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

bool fb_portal_start(bool needs_key) {
    s_needs_key = needs_key;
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
