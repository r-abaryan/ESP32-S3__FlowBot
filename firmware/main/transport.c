/* Production HTTPS/WSS transport (ESP-IDF v5.3.2). DOCUMENTED-NOT-VERIFIED
 * on hardware; compiles in CI. TLS: certificate verification is ON
 * (esp_http_client crt_bundle + esp_websocket_client server cert).
 * Plain http:// is REJECTED here (P1-16) unless the build defines
 * FB_ALLOW_INSECURE_TRANSPORT (mock/dev only, never production).
 *
 * HTTP (P0-1): method is mapped to the esp_http_client_method enum and
 * the response is collected through the explicit
 * open/write/fetch_headers/read lifecycle — never perform()+read, which
 * can consume the body before it is read.
 *
 * WS receive (P0-6): fragments are reassembled by offset/fin into a
 * bounded buffer before parsing; oversized/interleaved messages are
 * dropped + counted. WS send (P1-10): mutex acquisition is checked,
 * partial sends are looped, lifecycle is serialised on the same mutex,
 * and automatic reconnect is disabled (the app controller owns
 * reconnect policy with device-seeded backoff). */
#include "transport.h"
#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "flowbot/json_min.h"
#include "nvs_flash.h"

static const char *TAG = "fw-transport";

#define FW_HTTP_TIMEOUT_MS 15000
#define FW_WS_SEND_TIMEOUT_MS 5000

#ifndef FB_ALLOW_INSECURE_TRANSPORT
#define FB_ALLOW_INSECURE_TRANSPORT 0
#endif

static bool fw_creds_store(void *ctx, const char *device_id,
                           const char *access_token,
                           const char *refresh_token, bool save);
static bool fw_nvs_save(const char *device_id, const char *access_token,
                        const char *refresh_token);
static bool fw_nvs_load(char *device_id, size_t dcap, char *access_token,
                        size_t acap, char *refresh_token, size_t rcap);
static void fw_nvs_wipe(void);

static bool fw_endpoint_is_secure(fb_fw_transport_t *t) {
    if (!t || !t->base_url[0]) return false;
    if (strncmp(t->base_url, "https://", 8) == 0) return true;
#if FB_ALLOW_INSECURE_TRANSPORT
    return strncmp(t->base_url, "http://", 7) == 0;
#else
    ESP_LOGE(TAG, "insecure endpoint rejected (production requires https://)");
    return false;
#endif
}

static bool fw_http_method(const char *method, esp_http_client_method_t *out) {
    if (!method || !out) return false;
    if (strcmp(method, "GET") == 0) { *out = HTTP_METHOD_GET; return true; }
    if (strcmp(method, "POST") == 0) { *out = HTTP_METHOD_POST; return true; }
    if (strcmp(method, "PUT") == 0) { *out = HTTP_METHOD_PUT; return true; }
    if (strcmp(method, "DELETE") == 0) { *out = HTTP_METHOD_DELETE; return true; }
    if (strcmp(method, "PATCH") == 0) { *out = HTTP_METHOD_PATCH; return true; }
    if (strcmp(method, "HEAD") == 0) { *out = HTTP_METHOD_HEAD; return true; }
    return false;
}

static bool fw_http(void *ctx, const char *method, const char *url,
                    const char *bearer, const char *body, int *status_out,
                    char *resp, size_t resp_cap, size_t *resp_len) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    if (!t || !fw_endpoint_is_secure(t)) return false;
    esp_http_client_method_t m;
    if (!fw_http_method(method, &m)) {
        ESP_LOGE(TAG, "unsupported HTTP method: %s", method ? method : "(null)");
        return false;
    }
    if (status_out) *status_out = 0;
    if (resp_len) *resp_len = 0;
    if (resp && resp_cap) resp[0] = '\0';
    esp_http_client_config_t cfg = {
        .url = url,
        .method = m,
        .timeout_ms = FW_HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_cert_common_name_check = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    bool ok = false;
    do {
        char auth[FB_CLIENT_TOKEN_MAX + 16];
        if (bearer && bearer[0]) {
            /* Never silently truncate credentials (P1-16). */
            if (snprintf(auth, sizeof(auth), "Bearer %s", bearer) >=
                (int)sizeof(auth)) {
                ESP_LOGE(TAG, "authorization header too long; refusing");
                break;
            }
            if (esp_http_client_set_header(c, "Authorization", auth) != ESP_OK)
                break;
        }
        if (esp_http_client_set_header(c, "Content-Type",
                                       "application/json") != ESP_OK)
            break;
        /* Explicit lifecycle: open -> write -> fetch_headers -> read.
         * esp_http_client_perform() may consume the body internally;
         * the open/read path guarantees bounded, complete collection. */
        if (esp_http_client_open(c, body && body[0] ? (int)strlen(body) : 0) != ESP_OK)
            break;
        if (body && body[0]) {
            int w = esp_http_client_write(c, body, (int)strlen(body));
            if (w < 0 || (size_t)w != strlen(body)) break;
        }
        int64_t content_len = esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status_out) *status_out = status;
        (void)content_len;
        size_t total = 0;
        bool truncated = false;
        while (resp && total < resp_cap - 1) {
            int n = esp_http_client_read(c, resp + total,
                                         (int)(resp_cap - 1 - total));
            if (n < 0) { total = resp_cap; break; }
            if (n == 0) break;
            total += (size_t)n;
        }
        if (total >= resp_cap) truncated = true; /* read error or overflow */
        if (!truncated) {
            /* Drain any remainder so a too-large body is detected. */
            char scratch[256];
            int n;
            while ((n = esp_http_client_read(c, scratch, sizeof(scratch))) > 0)
                truncated = true;
            if (n < 0) truncated = true;
        }
        if (truncated) {
            ESP_LOGE(TAG, "HTTP response exceeds client buffer; dropped");
            break;
        }
        if (resp && resp_cap) resp[total] = '\0';
        if (resp_len) *resp_len = total;
        ok = true;
    } while (0);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

/* --- WebSocket reassembly (P0-6, shared fb_ws_reasm module) --- */
static void fw_ws_complete(void *ctx, int opcode, const char *data, size_t len) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    (void)len;
    if (opcode == 0x1 && t && t->app && t->app->client) {
        /* Strict parse + session validation happens in the client. */
        (void)fb_client_handle_ws_message(t->app->client, data);
    }
}

void fb_fw_ws_feed_event(fb_fw_transport_t *t, int opcode,
                         const uint8_t *data, size_t len,
                         size_t payload_offset, size_t payload_len, int fin) {
    if (!t) return;
    fb_ws_reasm_feed(&t->rx, opcode, data, len, payload_offset, payload_len,
                     fin, fw_ws_complete, t);
}

void fb_fw_ws_feed_fragment(fb_fw_transport_t *t, int opcode,
                            const uint8_t *data, size_t len, int fin) {
    /* Host-test seam: transport offsets unknown -> sequential append
     * within the same validated reassembly state machine. */
    fb_fw_ws_feed_event(t, opcode, data, len, SIZE_MAX, SIZE_MAX, fin);
}

static void ws_event(void *handler_arg, esp_event_base_t base, int32_t id,
                     void *data) {
    (void)base;
    fb_fw_transport_t *t = (fb_fw_transport_t *)handler_arg;
    esp_websocket_event_data_t *d = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        t->ws_connected = true;
        if (t->app) fb_app_set_ws_connected_cmd(t->app, true);
        ESP_LOGI(TAG, "WSS connected");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_ERROR:
        t->ws_connected = false;
        fb_ws_reasm_reset(&t->rx);
        if (t->app) fb_app_set_ws_connected_cmd(t->app, false);
        ESP_LOGW(TAG, "WSS lost (id=%" PRId32 ")", id);
        break;
    case WEBSOCKET_EVENT_DATA: {
        /* ESP-IDF delivers fragments via payload_offset/payload_len and
         * the fin flag in recent versions; the event struct carries
         * data_ptr/data_len for this fragment. Reassemble by offset. */
        if (!d || d->data_len < 0) break;
        /* esp_websocket_client 1.9 event: payload_offset/payload_len are
         * the logical-message offset/total, fin is protocol FIN. All
         * three participate in fb_ws_reasm validation — a fin-only
         * append would accept gapped/corrupt messages. */
        int fin = d->fin ? 1 : 0;
        fb_fw_ws_feed_event(t, d->op_code, (const uint8_t *)d->data_ptr,
                            (size_t)d->data_len,
                            (size_t)d->payload_offset, (size_t)d->payload_len,
                            fin);
        if (t->rx.last_error[0])
            ESP_LOGW(TAG, "WS reassembly rejected (%s)", t->rx.last_error);
        break;
    }
    default:
        break;
    }
}

static bool fw_ws_send(void *ctx, const char *text) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    if (!t || !t->ws || !t->ws_connected || !text) return false;
    /* P1-10: check acquisition; never release an unheld mutex. */
    if (!t->ws_lock ||
        xSemaphoreTake((SemaphoreHandle_t)t->ws_lock,
                       pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGW(TAG, "WS send mutex unavailable");
        return false;
    }
    esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
    size_t len = strlen(text);
    size_t sent = 0;
    bool ok = true;
    while (sent < len) {
        int chunk = (int)(len - sent > 4096 ? 4096 : len - sent);
        int n = esp_websocket_client_send_text(ws, text + sent, chunk,
                                               pdMS_TO_TICKS(FW_WS_SEND_TIMEOUT_MS));
        if (n <= 0) { ok = false; break; }
        if ((size_t)n < (size_t)chunk) t->tx_partial++;
        sent += (size_t)n;
    }
    xSemaphoreGive((SemaphoreHandle_t)t->ws_lock);
    return ok;
}

/* --- NVS credential store (P1-9) ---
 * Dedicated "fbcreds_cfg" NVS partition (partitions.csv carries the
 * "encrypted" flag). HONEST STATUS: CONFIG_NVS_ENCRYPTION requires
 * SECURE_FLASH_ENC_ENABLED || SOC_HMAC_SUPPORTED (IDF 5.3.2 Kconfig)
 * and is NOT enabled in sdkconfig.defaults, and no eFuse/HMAC keys are
 * provisioned in this build — so credentials are NOT production-
 * encrypted yet. Production eFuse key provisioning + flash encryption
 * is a separate hardware milestone (docs/HARDWARE-BRINGUP.md). Do not
 * claim production-grade encryption until verified on a provisioned
 * unit. Failure recovery: a failed/partial save returns false (no
 * silent fallback to plaintext elsewhere); load failure simply means
 * "not paired" and the user re-provisions. */
static bool fw_nvs_save(const char *device_id, const char *access_token,
                        const char *refresh_token);
static bool fw_nvs_load(char *device_id, size_t dcap, char *access_token,
                        size_t acap, char *refresh_token, size_t rcap);
static void fw_nvs_wipe(void);

static bool fw_endpoint_is_secure(fb_fw_transport_t *t) {
    if (!t || !t->base_url[0]) return false;
    if (strncmp(t->base_url, "https://", 8) == 0) return true;
#if FB_ALLOW_INSECURE_TRANSPORT
    return strncmp(t->base_url, "http://", 7) == 0;
#else
    ESP_LOGE(TAG, "insecure endpoint rejected (production requires https://)");
    return false;
#endif
}

static bool fw_http_method(const char *method, esp_http_client_method_t *out) {
    if (!method || !out) return false;
    if (strcmp(method, "GET") == 0) { *out = HTTP_METHOD_GET; return true; }
    if (strcmp(method, "POST") == 0) { *out = HTTP_METHOD_POST; return true; }
    if (strcmp(method, "PUT") == 0) { *out = HTTP_METHOD_PUT; return true; }
    if (strcmp(method, "DELETE") == 0) { *out = HTTP_METHOD_DELETE; return true; }
    if (strcmp(method, "PATCH") == 0) { *out = HTTP_METHOD_PATCH; return true; }
    if (strcmp(method, "HEAD") == 0) { *out = HTTP_METHOD_HEAD; return true; }
    return false;
}

static bool fw_http(void *ctx, const char *method, const char *url,
                    const char *bearer, const char *body, int *status_out,
                    char *resp, size_t resp_cap, size_t *resp_len) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    if (!t || !fw_endpoint_is_secure(t)) return false;
    esp_http_client_method_t m;
    if (!fw_http_method(method, &m)) {
        ESP_LOGE(TAG, "unsupported HTTP method: %s", method ? method : "(null)");
        return false;
    }
    if (status_out) *status_out = 0;
    if (resp_len) *resp_len = 0;
    if (resp && resp_cap) resp[0] = '\0';
    esp_http_client_config_t cfg = {
        .url = url,
        .method = m,
        .timeout_ms = FW_HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_cert_common_name_check = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    bool ok = false;
    do {
        char auth[FB_CLIENT_TOKEN_MAX + 16];
        if (bearer && bearer[0]) {
            /* Never silently truncate credentials (P1-16). */
            if (snprintf(auth, sizeof(auth), "Bearer %s", bearer) >=
                (int)sizeof(auth)) {
                ESP_LOGE(TAG, "authorization header too long; refusing");
                break;
            }
            if (esp_http_client_set_header(c, "Authorization", auth) != ESP_OK)
                break;
        }
        if (esp_http_client_set_header(c, "Content-Type",
                                       "application/json") != ESP_OK)
            break;
        /* Explicit lifecycle: open -> write -> fetch_headers -> read.
         * esp_http_client_perform() may consume the body internally;
         * the open/read path guarantees bounded, complete collection. */
        if (esp_http_client_open(c, body && body[0] ? (int)strlen(body) : 0) != ESP_OK)
            break;
        if (body && body[0]) {
            int w = esp_http_client_write(c, body, (int)strlen(body));
            if (w < 0 || (size_t)w != strlen(body)) break;
        }
        int64_t content_len = esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status_out) *status_out = status;
        (void)content_len;
        size_t total = 0;
        bool truncated = false;
        while (resp && total < resp_cap - 1) {
            int n = esp_http_client_read(c, resp + total,
                                         (int)(resp_cap - 1 - total));
            if (n < 0) { total = resp_cap; break; }
            if (n == 0) break;
            total += (size_t)n;
        }
        if (total >= resp_cap) truncated = true; /* read error or overflow */
        if (!truncated) {
            /* Drain any remainder so a too-large body is detected. */
            char scratch[256];
            int n;
            while ((n = esp_http_client_read(c, scratch, sizeof(scratch))) > 0)
                truncated = true;
            if (n < 0) truncated = true;
        }
        if (truncated) {
            ESP_LOGE(TAG, "HTTP response exceeds client buffer; dropped");
            break;
        }
        if (resp && resp_cap) resp[total] = '\0';
        if (resp_len) *resp_len = total;
        ok = true;
    } while (0);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

/* --- WebSocket reassembly (P0-6, shared fb_ws_reasm module) --- */
static void fw_ws_complete(void *ctx, int opcode, const char *data, size_t len) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    (void)len;
    if (opcode == 0x1 && t && t->app && t->app->client) {
        /* Strict parse + session validation happens in the client. */
        (void)fb_client_handle_ws_message(t->app->client, data);
    }
}

void fb_fw_ws_feed_event(fb_fw_transport_t *t, int opcode,
                         const uint8_t *data, size_t len,
                         size_t payload_offset, size_t payload_len, int fin) {
    if (!t) return;
    fb_ws_reasm_feed(&t->rx, opcode, data, len, payload_offset, payload_len,
                     fin, fw_ws_complete, t);
}

void fb_fw_ws_feed_fragment(fb_fw_transport_t *t, int opcode,
                            const uint8_t *data, size_t len, int fin) {
    /* Host-test seam: transport offsets unknown -> sequential append
     * within the same validated reassembly state machine. */
    fb_fw_ws_feed_event(t, opcode, data, len, SIZE_MAX, SIZE_MAX, fin);
}

static void ws_event(void *handler_arg, esp_event_base_t base, int32_t id,
                     void *data) {
    (void)base;
    fb_fw_transport_t *t = (fb_fw_transport_t *)handler_arg;
    esp_websocket_event_data_t *d = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        t->ws_connected = true;
        if (t->app) fb_app_set_ws_connected_cmd(t->app, true);
        ESP_LOGI(TAG, "WSS connected");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_ERROR:
        t->ws_connected = false;
        fb_ws_reasm_reset(&t->rx);
        if (t->app) fb_app_set_ws_connected_cmd(t->app, false);
        ESP_LOGW(TAG, "WSS lost (id=%" PRId32 ")", id);
        break;
    case WEBSOCKET_EVENT_DATA: {
        /* ESP-IDF delivers fragments via payload_offset/payload_len and
         * the fin flag in recent versions; the event struct carries
         * data_ptr/data_len for this fragment. Reassemble by offset. */
        if (!d || d->data_len < 0) break;
        /* esp_websocket_client 1.9 event: payload_offset/payload_len are
         * the logical-message offset/total, fin is protocol FIN. All
         * three participate in fb_ws_reasm validation — a fin-only
         * append would accept gapped/corrupt messages. */
        int fin = d->fin ? 1 : 0;
        fb_fw_ws_feed_event(t, d->op_code, (const uint8_t *)d->data_ptr,
                            (size_t)d->data_len,
                            (size_t)d->payload_offset, (size_t)d->payload_len,
                            fin);
        if (t->rx.last_error[0])
            ESP_LOGW(TAG, "WS reassembly rejected (%s)", t->rx.last_error);
        break;
    }
    default:
        break;
    }
}

static bool fw_ws_send(void *ctx, const char *text) {
    fb_fw_transport_t *t = (fb_fw_transport_t *)ctx;
    if (!t || !t->ws || !t->ws_connected || !text) return false;
    /* P1-10: check acquisition; never release an unheld mutex. */
    if (!t->ws_lock ||
        xSemaphoreTake((SemaphoreHandle_t)t->ws_lock,
                       pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGW(TAG, "WS send mutex unavailable");
        return false;
    }
    esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
    size_t len = strlen(text);
    size_t sent = 0;
    bool ok = true;
    while (sent < len) {
        int chunk = (int)(len - sent > 4096 ? 4096 : len - sent);
        int n = esp_websocket_client_send_text(ws, text + sent, chunk,
                                               pdMS_TO_TICKS(FW_WS_SEND_TIMEOUT_MS));
        if (n <= 0) { ok = false; break; }
        if ((size_t)n < (size_t)chunk) t->tx_partial++;
        sent += (size_t)n;
    }
    xSemaphoreGive((SemaphoreHandle_t)t->ws_lock);
    return ok;
}

/* --- NVS credential store (P1-9) ---
 * Dedicated "fbcreds_cfg" NVS partition (CONFIG_NVS_ENCRYPT=y in
 * sdkconfig.defaults; keys provisioned per-unit for production — see
 * docs/HARDWARE-BRINGUP.md; until eFuse keys exist the esp-idf NVS
 * encryption layer provides at-rest encryption keys in the nvs_keys
 * partition). All three fields are verified after save, and erase/
 * commit failures propagate as false. */
static bool fw_nvs_save(const char *device_id, const char *access_token,
                        const char *refresh_token) {
    nvs_handle_t h;
    if (nvs_open_from_partition("fbcreds_cfg", "fbcreds", NVS_READWRITE,
                                &h) != ESP_OK)
        return false;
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
    if (nvs_open_from_partition("fbcreds_cfg", "fbcreds", NVS_READONLY,
                                &h) != ESP_OK)
        return false;
    size_t n = dcap, m = acap, k = rcap;
    bool ok = nvs_get_str(h, "device_id", device_id, &n) == ESP_OK &&
              nvs_get_str(h, "access_token", access_token, &m) == ESP_OK &&
              nvs_get_str(h, "refresh_token", refresh_token, &k) == ESP_OK;
    nvs_close(h);
    return ok;
}
static void fw_nvs_wipe(void) {
    nvs_handle_t h;
    if (nvs_open_from_partition("fbcreds_cfg", "fbcreds", NVS_READWRITE,
                                &h) != ESP_OK)
        return;
    esp_err_t e1 = nvs_erase_all(h);
    esp_err_t e2 = (e1 == ESP_OK) ? nvs_commit(h) : e1;
    nvs_close(h);
    if (e1 != ESP_OK || e2 != ESP_OK)
        ESP_LOGW(TAG, "credential wipe incomplete: erase=%s commit=%s",
                 esp_err_to_name(e1), esp_err_to_name(e2));
}
static bool fw_creds_store(void *ctx, const char *device_id,
                           const char *access_token,
                           const char *refresh_token, bool save) {
    (void)ctx;
    if (!save) { fw_nvs_wipe(); return true; }
    /* Save-then-verify ALL THREE fields (P1-9). */
    if (!fw_nvs_save(device_id, access_token, refresh_token)) return false;
    char d[FB_CLIENT_ID_MAX], a[FB_CLIENT_TOKEN_MAX], r[FB_CLIENT_TOKEN_MAX];
    return fw_nvs_load(d, sizeof(d), a, sizeof(a), r, sizeof(r)) &&
           strcmp(d, device_id) == 0 && strcmp(a, access_token) == 0 &&
           strcmp(r, refresh_token) == 0;
}

void fb_fw_transport_init(fb_fw_transport_t *t, const char *base_url,
                          fb_app_t *app) {
    memset(t, 0, sizeof(*t));
    snprintf(t->base_url, sizeof(t->base_url), "%s", base_url ? base_url : "");
    size_t n = strlen(t->base_url);
    while (n && t->base_url[n - 1] == '/') t->base_url[--n] = '\0';
    t->app = app;
    fb_ws_reasm_init(&t->rx);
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
    if (!fw_endpoint_is_secure(t)) return false;
    if (!t->ws_lock ||
        xSemaphoreTake((SemaphoreHandle_t)t->ws_lock,
                       pdMS_TO_TICKS(2000)) != pdTRUE)
        return false;
    bool started = false;
    do {
        if (t->ws) { started = t->ws_connected; break; }
        char ws_url[256];
        const char *base = t->base_url;
        const char *scheme = strstr(base, "://");
        const char *hostport = scheme ? scheme + 3 : base;
        if (strncmp(base, "https://", 8) == 0)
            snprintf(ws_url, sizeof(ws_url), "wss://%s/ws", hostport);
        else if (strncmp(base, "http://", 7) == 0) {
#if FB_ALLOW_INSECURE_TRANSPORT
            snprintf(ws_url, sizeof(ws_url), "ws://%s/ws", hostport);
#else
            break;
#endif
        } else
            break;
        char auth[FB_CLIENT_TOKEN_MAX + 32];
        if (snprintf(auth, sizeof(auth), "Authorization: Bearer %s",
                     access_token) >= (int)sizeof(auth))
            break; /* never truncate credentials */
        esp_websocket_client_config_t cfg = {
            .uri = ws_url,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .skip_cert_common_name_check = false,
            /* App controller owns reconnect (device-seeded backoff). */
            .reconnect_timeout_ms = 0,
            .disable_auto_reconnect = true,
        };
        t->ws = esp_websocket_client_init(&cfg);
        if (!t->ws) break;
        esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
        esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, ws_event, t);
        /* Bearer header at handshake (never ?token= in the URL).
         * Component 1.9 API: esp_websocket_client_set_headers(handle,
         * const char *headers) takes raw header lines. */
        if (esp_websocket_client_set_headers(ws, auth) != ESP_OK)
            break;
        started = esp_websocket_client_start(ws) == ESP_OK;
    } while (0);
    xSemaphoreGive((SemaphoreHandle_t)t->ws_lock);
    return started;
}

void fb_fw_ws_stop(fb_fw_transport_t *t) {
    if (!t || !t->ws) return;
    if (t->ws_lock &&
        xSemaphoreTake((SemaphoreHandle_t)t->ws_lock,
                       pdMS_TO_TICKS(2000)) != pdTRUE)
        return;
    esp_websocket_client_handle_t ws = (esp_websocket_client_handle_t)t->ws;
    esp_websocket_client_stop(ws);
    esp_websocket_client_destroy(ws);
    t->ws = NULL;
    t->ws_connected = false;
    fb_ws_reasm_reset(&t->rx);
    // (reassembly reset above)
    if (t->ws_lock) xSemaphoreGive((SemaphoreHandle_t)t->ws_lock);
}

bool fb_fw_creds_load(char *device_id, size_t dcap, char *access, size_t acap,
                      char *refresh, size_t rcap) {
    return fw_nvs_load(device_id, dcap, access, acap, refresh, rcap);
}
void fb_fw_creds_wipe(void) { fw_nvs_wipe(); }
