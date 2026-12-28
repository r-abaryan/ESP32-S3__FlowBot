/* Production HTTPS/WSS transport (ESP-IDF v5.3.2). DOCUMENTED-NOT-VERIFIED
 * on hardware; compiles in CI. TLS: certificate verification is ON
 * (esp_http_client crt_bundle + esp_websocket_client server cert). A
 * self-signed/mock endpoint requires provisioning a CA into the bundle —
 * never disable verification in production. */
#include "transport.h"
#include <stdio.h>

#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "flowbot/json_min.h"

static const char *TAG = "fw-transport";

#define FW_WS_MAX_PAYLOAD (64 * 1024)
/* Bounded inbound staging: one WS text frame at a time (single-owner
 * dispatch into the app queue; response_audio decodes within this). */
static char s_rx[FW_WS_MAX_PAYLOAD];

static bool fw_creds_store(void *ctx, const char *device_id,
                           const char *access_token,
                           const char *refresh_token, bool save);
static bool fw_nvs_save(const char *device_id, const char *access_token,
                        const char *refresh_token);
static bool fw_nvs_load(char *device_id, size_t dcap, char *access_token,
                        size_t acap, char *refresh_token, size_t rcap);
static void fw_nvs_wipe(void);

static bool fw_http(void *ctx, const char *method, const char *url,
                    const char *bearer, const char *body, int *status_out,
                    char *resp, size_t resp_cap, size_t *resp_len) {
    (void)ctx;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_cert_common_name_check = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    bool ok = false;
    do {
        char auth[192];
        if (bearer && bearer[0]) {
            snprintf(auth, sizeof(auth), "Bearer %s", bearer);
            if (esp_http_client_set_header(c, "Authorization", auth) != ESP_OK)
                break;
        }
        if (esp_http_client_set_header(c, "Content-Type", "application/json") != ESP_OK)
            break;
        if (body && body[0]) {
            if (esp_http_client_set_post_field(c, body, strlen(body)) != ESP_OK)
                break;
        }
        esp_err_t e = esp_http_client_perform(c);
        *status_out = esp_http_client_get_status_code(c);
        if (e != ESP_OK) break;
        int n = esp_http_client_read_response(c, resp, (int)resp_cap - 1);
        if (n < 0) break;
        resp[n] = '\0';
        if (resp_len) *resp_len = (size_t)n;
        ok = true;
    } while (0);
    esp_http_client_cleanup(c);
    return ok;
}

static void ws_event(void *handler_arg, esp_event_base_t base, int32_t id,
                     void *data) {
    (void)base;
    fb_fw_transport_t *t = (fb_fw_transport_t *)handler_arg;
    esp_websocket_event_data_t *d = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        t->ws_connected = true;
        ESP_LOGI(TAG, "WSS connected");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_ERROR:
        t->ws_connected = false;
        ESP_LOGW(TAG, "WSS lost (id=%ld)", (long)id);
        break;
    case WEBSOCKET_EVENT_DATA: {
        if (!t->app || !t->app->client) break;
        if (d->op_code != 0x1 || d->data_len <= 0) break; /* text only */
        if ((size_t)d->data_len >= sizeof(s_rx)) {
            t->rx_overflow++;
            ESP_LOGW(TAG, "WS frame too large (%d), dropped", d->data_len);
            break;
        }
        memcpy(s_rx, d->data_ptr, (size_t)d->data_len);
        s_rx[d->data_len] = '\0';
        /* Strict parse + session validation happens in the client. */
        (void)fb_client_handle_ws_message(t->app->client, s_rx);
        break;
    }
    default:
        break;
    }
}

static bool fw_ws_send(void *ctx, const char *text) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    if (!t || !t->ws || !t->ws_connected || !text) return false;
    if (t->ws_lock) xSemaphoreTake((SemaphoreHandle_t)t->ws_lock, pdMS_TO_TICKS(2000));
    int n = esp_websocket_client_send_text((esp_websocket_client_handle_t)t->ws,
                                           text, (int)strlen(text),
                                           pdMS_TO_TICKS(5000));
    if (t->ws_lock) xSemaphoreGive((SemaphoreHandle_t)t->ws_lock);
    return n >= 0;
}

/* --- NVS credential store ---
 * Uses the dedicated "fbcreds" NVS partition which sdkconfig.defaults
 * marks CONFIG_NVS_ENCRYPT (keys in eFuses on production units; on dev
 * units without eFuse keys the partition behaves as plain NVS — the
 * encrypted flag is in partitions.csv comment + sdkconfig). Store is
 * save-then-verify so a false persist is reported, not hidden. */
#include "nvs_flash.h"
static bool fw_nvs_save(const char *device_id, const char *access_token,
                        const char *refresh_token) {
    nvs_handle_t h;
    if (nvs_open("fbcreds", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "device_id", device_id) == ESP_OK &&
              nvs_set_str(h, "access_token", access_token) == ESP_OK &&
              nvs_set_str(h, "refresh_token", refresh_token) == ESP_OK &&
              nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
static bool fw_nvs_load(char *device_id, size_t dcap, char *access_token,
                        size_t acap, char *refresh_token, size_t rcap) {
    nvs_handle_t h;
    if (nvs_open("fbcreds", NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = dcap, m = acap, k = rcap;
    bool ok = nvs_get_str(h, "device_id", device_id, &n) == ESP_OK &&
              nvs_get_str(h, "access_token", access_token, &m) == ESP_OK &&
              nvs_get_str(h, "refresh_token", refresh_token, &k) == ESP_OK;
    nvs_close(h);
    return ok;
}
static void fw_nvs_wipe(void) {
    nvs_handle_t h;
    if (nvs_open("fbcreds", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}
static bool fw_creds_store(void *ctx, const char *device_id,
                           const char *access_token,
                           const char *refresh_token, bool save) {
    (void)ctx;
    if (!save) { fw_nvs_wipe(); return true; }
    /* Save-then-verify: a store that lies about persistence fails here. */
    if (!fw_nvs_save(device_id, access_token, refresh_token)) return false;
    char d[96], a[160], r[160];
    return fw_nvs_load(d, sizeof(d), a, sizeof(a), r, sizeof(r)) &&
           strcmp(d, device_id) == 0 && strcmp(a, access_token) == 0;
}

void fb_fw_transport_init(fb_fw_transport_t *t, const char *base_url,
                          fb_app_t *app) {
    memset(t, 0, sizeof(*t));
    snprintf(t->base_url, sizeof(t->base_url), "%s", base_url ? base_url : "");
    size_t n = strlen(t->base_url);
    while (n && t->base_url[n - 1] == '/') t->base_url[--n] = '\0';
    t->app = app;
    t->ws_lock = xSemaphoreCreateMutex();
}

void fb_fw_transport_fill(fb_fw_transport_t *t, fb_client_transport_t *out) {
    memset(out, 0, sizeof(*out));
    out->http = fw_http;
    out->ws_send = fw_ws_send;
    out->creds_store = fw_creds_store;
    out->ctx = t;
}

bool fb_fw_ws_start(fb_fw_transport_t *t, const char *access_token) {
    if (!t || !access_token || !access_token[0]) return false;
    if (t->ws) return t->ws_connected;
    char ws_url[256];
    const char *base = t->base_url;
    const char *scheme = strstr(base, "://");
    const char *hostport = scheme ? scheme + 3 : base;
    if (strncmp(base, "https://", 8) == 0)
        snprintf(ws_url, sizeof(ws_url), "wss://%s/ws", hostport);
    else if (strncmp(base, "http://", 7) == 0)
        snprintf(ws_url, sizeof(ws_url), "ws://%s/ws", hostport);
    else
        snprintf(ws_url, sizeof(ws_url), "%s/ws", base);
    char auth[192];
    snprintf(auth, sizeof(auth), "Bearer %s", access_token);
    esp_websocket_client_config_t cfg = {
        .uri = ws_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_cert_common_name_check = false,
        .reconnect_timeout_ms = 0, /* app controller owns reconnect/backoff */
    };
    t->ws = esp_websocket_client_init(&cfg);
    if (!t->ws) return false;
    esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
    esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, ws_event, t);
    /* Bearer header at handshake (never ?token= in the URL). */
    esp_websocket_client_set_header(ws, "Authorization", auth);
    return esp_websocket_client_start(ws) == ESP_OK;
}

void fb_fw_ws_stop(fb_fw_transport_t *t) {
    if (!t || !t->ws) return;
    esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
    esp_websocket_client_stop(ws);
    esp_websocket_client_destroy(ws);
    t->ws = NULL;
    t->ws_connected = false;
}

bool fb_fw_creds_load(char *device_id, size_t dcap, char *access, size_t acap,
                      char *refresh, size_t rcap) {
    return fw_nvs_load(device_id, dcap, access, acap, refresh, rcap);
}
void fb_fw_creds_wipe(void) { fw_nvs_wipe(); }
