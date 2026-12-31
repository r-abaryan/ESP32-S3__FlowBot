/* HTTPS and the WebSocket - see transport.h. */
#include "transport.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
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
/* FlowSynt has 120 seconds from when a recording begins to arrive, for all of
 * it. A bit longer, so that its own answer comes first. */
#define VOICE_TIMEOUT_MS 125000
#define VOICE_STALLED_MS 30000 /* nothing could be sent for so long */
#define VOICE_PIECE 4096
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

static bool exchange(esp_http_client_handle_t http, const char *key,
                     const char *body, int *status, char *answer, size_t cap) {
    int length = (int)strlen(body);
    char bearer[8 + FB_CLIENT_KEY_MAX];
    snprintf(bearer, sizeof(bearer), "Bearer %s", key ? key : "");
    if (key && esp_http_client_set_header(http, "Authorization", bearer) != ESP_OK)
        return false;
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

bool fb_transport_post(void *ctx, const char *url, const char *key,
                       const char *body, int *status, char *answer, size_t answer_cap) {
    (void)ctx;
    if (!allowed(url, "https://")) return false;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = NETWORK_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true, /* the key is for this address only */
    };
    esp_http_client_handle_t http = esp_http_client_init(&config);
    if (!http) return false;
    bool answered = exchange(http, key, body, status, answer, answer_cap);
    esp_http_client_cleanup(http);
    return answered;
}

/* -- A recording -- */

typedef struct {
    int64_t started_us, connected_us;
} voice_t;

/* The age has to include the wait for the connection, so it is taken when that
 * is open, right before the headers are sent. */
static esp_err_t voice_event(esp_http_client_event_t *event) {
    voice_t *voice = event->user_data;
    if (event->event_id != HTTP_EVENT_ON_CONNECTED) return ESP_OK;
    voice->connected_us = esp_timer_get_time();
    char age[24];
    snprintf(age, sizeof(age), "%lld", (voice->connected_us - voice->started_us) / 1000);
    return esp_http_client_set_header(event->client, "X-Recording-Age-Ms", age);
}

static int voice_time_left(const voice_t *voice, int longest_ms) {
    int left = VOICE_TIMEOUT_MS - (int)((esp_timer_get_time() - voice->connected_us) / 1000);
    if (left > longest_ms) left = longest_ms;
    return left > 1 ? left : 1;
}

/* FlowSynt may answer before it has everything, for example that speaking is
 * off. Then the rest is not sent. */
static void send_voice(esp_http_client_handle_t http, esp_transport_handle_t wire,
                       const voice_t *voice, const char *wav, int length) {
    for (int sent = 0; sent < length;) {
        if (esp_transport_poll_read(wire, 0) != 0) return;
        int piece = length - sent < VOICE_PIECE ? length - sent : VOICE_PIECE;
        esp_http_client_set_timeout_ms(http, voice_time_left(voice, VOICE_STALLED_MS));
        if (esp_http_client_write(http, wav + sent, piece) != piece) {
            ESP_LOGW(TAG, "recording: ended after %d of %d bytes", sent, length);
            /* An answer may still have come. */
            esp_http_client_set_timeout_ms(http, voice_time_left(voice, 1000));
            return;
        }
        sent += piece;
    }
    esp_http_client_set_timeout_ms(http, voice_time_left(voice, VOICE_TIMEOUT_MS));
}

static fb_sent_t exchange_voice(esp_http_client_handle_t http, esp_transport_handle_t wire,
                                const voice_t *voice, const char *key,
                                const void *wav, int length) {
    char bearer[8 + FB_CLIENT_KEY_MAX], answer[256];
    snprintf(bearer, sizeof(bearer), "Bearer %s", key);
    esp_err_t ready = esp_http_client_set_header(http, "Authorization", bearer);
    memset(bearer, 0, sizeof(bearer));
    if (ready != ESP_OK ||
        esp_http_client_set_header(http, "Content-Type", "audio/wav") != ESP_OK)
        return FB_SENT_NOT_CONNECTED;
    if (esp_http_client_open(http, length) != ESP_OK)
        return voice->connected_us ? FB_SENT_NO_ANSWER : FB_SENT_NOT_CONNECTED;
    send_voice(http, wire, voice, wav, length);
    if (esp_http_client_fetch_headers(http) < 0) return FB_SENT_NO_ANSWER;
    int status = esp_http_client_get_status_code(http);
    int read = esp_http_client_read_response(http, answer, sizeof(answer) - 1);
    answer[read > 0 ? read : 0] = '\0';
    ESP_LOGI(TAG, "recording: answer %d", status);
    return fb_sent_from_answer(status, answer);
}

fb_sent_t fb_transport_voice(const char *url, const char *key, const void *wav,
                             size_t length, int64_t started_us) {
    if (!allowed(url, "https://")) return FB_SENT_NOT_CONNECTED;
    bool secure = strncmp(url, "https://", 8) == 0;
    /* Made here, to be able to look for an answer while sending. */
    esp_transport_handle_t wire = secure ? esp_transport_ssl_init() : esp_transport_tcp_init();
    if (!wire) return FB_SENT_NOT_CONNECTED;
    if (secure) esp_transport_ssl_crt_bundle_attach(wire, esp_crt_bundle_attach);
    voice_t voice = {.started_us = started_us};
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = NETWORK_TIMEOUT_MS,
        .transport = wire,
        .disable_auto_redirect = true, /* the key is for this address only */
        .event_handler = voice_event,
        .user_data = &voice,
    };
    esp_http_client_handle_t http = esp_http_client_init(&config);
    fb_sent_t sent = FB_SENT_NOT_CONNECTED;
    if (http) {
        sent = exchange_voice(http, wire, &voice, key, wav, (int)length);
        esp_http_client_cleanup(http);
    }
    esp_transport_destroy(wire); /* the client leaves it to us */
    return sent;
}

/* -- The WebSocket. s_ws belongs to the network task. While a connection
 * exists, the message and the close code belong to the WebSocket's own task,
 * which the network task waits for before it touches them. Both tasks use
 * the two atomic ones. -- */

static esp_websocket_client_handle_t s_ws;
static atomic_uint_least32_t s_connection;
static fb_ws_reasm_t s_message;
static char s_message_bytes[FB_WS_REASM_MAX];
static int s_close_code;
static atomic_bool s_lost_event;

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
    if (!post(&event)) free(event.text);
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
        post(&(fb_net_event_t){.kind = FB_NET_WS_OPENED});
        break;
    case WEBSOCKET_EVENT_DATA:
        received(event);
        break;
    case WEBSOCKET_EVENT_FINISH: /* always the last one, however it ended */
        post(&(fb_net_event_t){
            .kind = FB_NET_WS_CLOSED,
            .http_status = event->error_handle.esp_ws_handshake_status_code,
            .close_code = s_close_code,
        });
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
