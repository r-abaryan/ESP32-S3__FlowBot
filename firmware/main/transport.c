/* HTTPS and the WebSocket - see transport.h. */
#include "transport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_websocket_client.h"

#include "flowbot/ws_reasm.h"
#include "net.h"

/* From this version on, esp_websocket_client follows a redirect and sends the
 * same headers there, so also the key. */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 1)
#error "The WebSocket would follow redirects with the FlowSynt key: refuse them here before this upgrade"
#endif

static const char *TAG = "transport";

#define NETWORK_TIMEOUT_MS 10000
/* FlowSynt answers a ping at once, also while the FlowBot sleeps. Three that
 * stay without an answer mean that the connection is dead. */
#define PING_SECONDS 10
#define NO_PONG_SECONDS 30
/* The TLS handshake runs on this stack. */
#define WS_STACK_BYTES 8192
#define OP_TEXT 0x1
#define OP_CLOSE 0x8

#ifndef FB_ALLOW_INSECURE_TRANSPORT
#define FB_ALLOW_INSECURE_TRANSPORT 0
#endif

static bool allowed(const char *url, const char *secure_scheme) {
    if (FB_ALLOW_INSECURE_TRANSPORT ||
        strncmp(url, secure_scheme, strlen(secure_scheme)) == 0)
        return true;
    ESP_LOGE(TAG, "refused: the address is not encrypted");
    return false;
}

/* -- HTTPS -- */

static bool exchange(esp_http_client_handle_t http, const char *body,
                     int *status, char *answer, size_t cap) {
    int length = (int)strlen(body);
    if (esp_http_client_set_header(http, "Content-Type", "application/json") != ESP_OK ||
        esp_http_client_open(http, length) != ESP_OK ||
        esp_http_client_write(http, body, length) != length ||
        esp_http_client_fetch_headers(http) < 0)
        return false;
    int read = esp_http_client_read_response(http, answer, (int)cap - 1);
    if (read < 0) return false;
    answer[read] = '\0';
    *status = esp_http_client_get_status_code(http);
    return true;
}

bool fb_transport_post(void *ctx, const char *url, const char *body,
                       int *status, char *answer, size_t answer_cap) {
    (void)ctx;
    if (!allowed(url, "https://")) return false;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = NETWORK_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t http = esp_http_client_init(&config);
    if (!http) return false;
    bool answered = exchange(http, body, status, answer, answer_cap);
    esp_http_client_cleanup(http);
    return answered;
}

/* -- The WebSocket. s_ws belongs to the network task (opened and closed
 * there; its task is waited for before either). The rest belongs to the
 * WebSocket's own task while a connection exists: s_connection is also
 * read there, to mark its events, and s_lost_event is written there and
 * cleared by the network task when it starts a connection, after that
 * task has ended. -- */

static esp_websocket_client_handle_t s_ws;
static uint32_t s_connection;
static fb_ws_reasm_t s_message;
static char s_message_bytes[FB_WS_REASM_MAX];
static int s_close_code;
static bool s_lost_event;

static bool post(fb_net_event_t *event) {
    event->connection = s_connection;
    if (fb_net_post(event)) return true;
    ESP_LOGE(TAG, "event %d lost", event->kind);
    s_lost_event = true;
    return false;
}

static void whole_message(void *ctx, int opcode, const char *data, size_t length) {
    (void)ctx;
    if (opcode != OP_TEXT) return;
    fb_net_event_t event = {.kind = FB_NET_WS_TEXT, .text = strndup(data, length)};
    if (!event.text) {
        s_lost_event = true;
        return;
    }
    if (!post(&event)) {
        free(event.text);
        s_lost_event = true;
    }
}

static void received(const esp_websocket_event_data_t *data) {
    const uint8_t *bytes = (const uint8_t *)data->data_ptr;
    if (data->op_code == OP_CLOSE) {
        /* Taken here: the event at the end says 1006 when FlowSynt hangs up
         * before the closing handshake is over. */
        if (data->data_len >= 2) s_close_code = bytes[0] << 8 | bytes[1];
        return;
    }
    fb_ws_reasm_feed(&s_message, data->op_code, bytes, (size_t)data->data_len,
                     (size_t)data->payload_offset, (size_t)data->payload_len,
                     data->fin, whole_message, NULL);
}

static void ws_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)base;
    const esp_websocket_event_data_t *event = data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        if (!post(&(fb_net_event_t){.kind = FB_NET_WS_OPENED})) s_lost_event = true;
        break;
    case WEBSOCKET_EVENT_DATA:
        received(event);
        /* A message that did not arrive would leave an old face: a new
         * connection starts with the state as it is. Keep trying to say
         * so: the queue may have room by the next frame. */
        if (s_lost_event)
            post(&(fb_net_event_t){.kind = FB_NET_WS_CLOSED});
        break;
    case WEBSOCKET_EVENT_FINISH: /* always the last one, however it ended */
        if (!post(&(fb_net_event_t){
                .kind = FB_NET_WS_CLOSED,
                .http_status = event->error_handle.esp_ws_handshake_status_code,
                .close_code = s_close_code,
            }))
            /* Lost, and no frame will follow to say it again: the network
             * task, which also reads fb_transport_lost(), closes this
             * connection itself when it finds the flag set. */
            s_lost_event = true;
        else
            s_lost_event = false;
        break;
    default:
        break;
    }
}

bool fb_transport_open(void *ctx, const char *url, const char *key) {
    fb_transport_close(ctx);
    if (!allowed(url, "wss://")) return false;
    char headers[FB_CLIENT_KEY_MAX + 32];
    snprintf(headers, sizeof(headers), "Authorization: Bearer %s\r\n", key);
    esp_websocket_client_config_t config = {
        .uri = url,
        .headers = headers, /* copied */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .network_timeout_ms = NETWORK_TIMEOUT_MS,
        .ping_interval_sec = PING_SECONDS,
        .pingpong_timeout_sec = NO_PONG_SECONDS,
        .task_stack = WS_STACK_BYTES,
        .disable_auto_reconnect = true, /* device_client.c decides when */
    };
    s_ws = esp_websocket_client_init(&config);
    if (!s_ws) return false;
    s_connection++;
    s_close_code = 0;
    s_lost_event = false;
    fb_ws_reasm_init(&s_message, s_message_bytes, sizeof(s_message_bytes));
    if (esp_websocket_register_events(s_ws, WEBSOCKET_EVENT_ANY, ws_event, NULL) == ESP_OK &&
        esp_websocket_client_start(s_ws) == ESP_OK)
        return true;
    fb_transport_close(ctx);
    return false;
}

void fb_transport_close(void *ctx) {
    (void)ctx;
    if (!s_ws) return;
    esp_websocket_client_destroy(s_ws); /* waits for its task to end */
    s_ws = NULL;
}

bool fb_transport_send(void *ctx, const char *text) {
    (void)ctx;
    int length = (int)strlen(text);
    return s_ws && esp_websocket_client_send_text(
        s_ws, text, length, pdMS_TO_TICKS(NETWORK_TIMEOUT_MS)) == length;
}

uint32_t fb_transport_connection(void) { return s_connection; }

bool fb_transport_lost(void) { return s_lost_event; }
