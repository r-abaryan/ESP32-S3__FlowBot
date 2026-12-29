/*
 * FlowBot device client — hardware-independent HTTPS/WSS contract core.
 *
 * Implements protocol v1 (docs/API.md) against a pluggable transport:
 * the host/simulator transport uses POSIX sockets (plain HTTP to the
 * mock), the ESP32-S3 transport uses esp_http_client +
 * esp_websocket_client (HTTPS/WSS with platform TLS). This file owns
 * pairing, token lifecycle, capability/config/agent/status calls,
 * voice-session signalling over WebSocket, approval decisions,
 * notification acks, reconnect backoff, and inbound WS message
 * dispatch into typed events. It owns no sockets and no JSON library:
 * requests are built with strict escaping, responses parsed with a
 * small field extractor tolerant of key order (field sets are fixed
 * by schemas/protocol-v1.schema.json).
 *
 * Credential lifecycle: tokens live only in this struct in RAM and
 * are persisted through the platform secure-store callbacks (ESP-IDF:
 * encrypted NVS; simulator: a 0600 file). fb_client_clear_credentials
 * wipes them; revocation clears the store too. Access tokens are
 * refreshed proactively on 401 (one refresh + one retry), never
 * retried blindly.
 */
#ifndef FLOWBOT_DEVICE_CLIENT_H
#define FLOWBOT_DEVICE_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FB_CLIENT_TOKEN_MAX 160
#define FB_CLIENT_ID_MAX 96
#define FB_CLIENT_TEXT_MAX 512
#define FB_CLIENT_APPROVAL_HISTORY 8 /* decided approval ids (idempotency) */
#define FB_VOICE_RESPONSE_MAX_SAMPLES 16000 /* 1 s @16 kHz response staging bound */
#define FB_CLIENT_AUDIO_B64_MAX 44000 /* base64 cap for one response_audio frame */

typedef enum {
    FB_CLIENT_OK = 0,
    FB_CLIENT_ERR_INVALID,     /* bad arg / not paired where required */
    FB_CLIENT_ERR_TRANSPORT,   /* transport callback failed */
    FB_CLIENT_ERR_HTTP,        /* non-2xx (details in last_http_status) */
    FB_CLIENT_ERR_UNAUTHORIZED,/* 401 and refresh also failed */
    FB_CLIENT_ERR_PARSE,       /* response missing required fields */
    FB_CLIENT_ERR_NOMEM,
} fb_client_result_t;

/* HTTP transport: perform one request. `bearer` may be NULL (pairing).
 * On success returns true and fills *status_out + response body. */
typedef bool (*fb_http_fn)(void *ctx, const char *method, const char *url,
                           const char *bearer, const char *body,
                           int *status_out, char *resp, size_t resp_cap,
                           size_t *resp_len);
/* WebSocket transport: send one text frame. */
typedef bool (*fb_ws_send_fn)(void *ctx, const char *text);
/* Secure credential store (platform-persisted). save=false clears. */
typedef bool (*fb_creds_store_fn)(void *ctx, const char *device_id,
                                  const char *access_token,
                                  const char *refresh_token, bool save);

typedef struct {
    fb_http_fn http;
    fb_ws_send_fn ws_send;
    fb_creds_store_fn creds_store;
    void *ctx;
} fb_client_transport_t;

typedef enum {
    FB_CLIENT_EV_AGENT_STATE = 1,
    FB_CLIENT_EV_TRANSCRIPT,
    FB_CLIENT_EV_NOTIFICATION,
    FB_CLIENT_EV_APPROVAL_REQUEST,
    FB_CLIENT_EV_APPROVAL_DECIDED,
    FB_CLIENT_EV_ERROR,
    FB_CLIENT_EV_VOICE_READY,
    FB_CLIENT_EV_VOICE_RESPONSE_AUDIO, /* decoded PCM ready to buffer/play */
    FB_CLIENT_EV_VOICE_RESPONSE_COMPLETE, /* explicit end-of-stream for session */
} fb_client_event_kind_t;

/* Decoded response-audio payload carried by EV_VOICE_RESPONSE_AUDIO.
 * The callback receives a borrowed view valid only during the callback;
 * the application must copy it into its playback pool if it needs it
 * beyond the callback (app controller does). */
typedef struct {
    int16_t *pcm;        /* borrowed decoded samples */
    size_t count;        /* samples */
    uint32_t sample_rate_hz;
    uint8_t channels;
    uint32_t seq;              /* backend chunk sequence (0 = unsequenced) */
} fb_client_audio_view_t;

typedef struct {
    fb_client_event_kind_t kind;
    fb_state_t state;                     /* agent.state */
    char session_id[FB_CLIENT_ID_MAX];    /* voice session scope (validated) */
    fb_client_audio_view_t audio;         /* voice.response_audio only */
    char text[FB_CLIENT_TEXT_MAX];        /* transcript / agent text */
    char id[FB_CLIENT_ID_MAX];            /* notification/approval id */
    char title[128];                      /* notification title */
    char summary[FB_CLIENT_TEXT_MAX];     /* approval summary */
    char risk[24];                        /* approval risk */
    char code[64];                        /* error code */
} fb_client_event_t;

typedef void (*fb_client_event_cb)(void *ctx, const fb_client_event_t *ev);

typedef struct {
    char base_url[160];           /* e.g. https://host:port (no slash) */
    char device_id[FB_CLIENT_ID_MAX];
    char access_token[FB_CLIENT_TOKEN_MAX];
    char refresh_token[FB_CLIENT_TOKEN_MAX];
    char agent_id[FB_CLIENT_ID_MAX];
    char config_name[48];
    char config_voice[48];
    char config_eye_color[24];
    char backend_session[FB_CLIENT_ID_MAX]; /* voc-... from voice session */
    bool paired;
    int last_http_status;
    fb_client_transport_t transport;
    fb_client_event_cb on_event;
    void *event_ctx;
    /* reconnect backoff state */
    uint32_t backoff_attempt;
    uint32_t backoff_seed; /* device-specific jitter seed (set at init) */
    /* Approval idempotency: ids already decided from THIS client are
     * never sent twice. Ring of the last FB_CLIENT_APPROVAL_HISTORY. */
    char decided_ids[FB_CLIENT_APPROVAL_HISTORY][FB_CLIENT_ID_MAX];
    size_t decided_head;
    uint32_t stale_events_dropped; /* inbound msgs rejected: session/version */
    /* Optional strict-session hook state: when enforce_sessions is true,
     * voice-scoped messages must carry the bound backend_session. When
     * false (legacy/offline tests), sessionless messages pass. The app
     * controller enables this at bind time. */
    bool enforce_sessions;
    uint32_t persist_failures;     /* creds_store reported failures */
    uint32_t upload_seq_next;      /* voice.audio seq counter (per session) */
} fb_client_t;

void fb_client_init(fb_client_t *c, const char *base_url,
                    const fb_client_transport_t *transport,
                    fb_client_event_cb on_event, void *event_ctx);
/* Wipe tokens/device and clear the platform store (if paired). */
void fb_client_clear_credentials(fb_client_t *c);
/* Restore credentials previously saved via creds_store (boot path). */
bool fb_client_restore_credentials(fb_client_t *c, const char *device_id,
                                   const char *access_token,
                                   const char *refresh_token);

/* Pairing: exchange one-time code -> tokens (persisted via store). */
fb_client_result_t fb_client_pair(fb_client_t *c, const char *pairing_code,
                                  const char *device_name);
/* Refresh rotation: single-use refresh token -> new pair. */
fb_client_result_t fb_client_refresh(fb_client_t *c);
/* Revoke: server kills all tokens + closes WS; local creds wiped. */
fb_client_result_t fb_client_revoke(fb_client_t *c);

/* Authenticated calls (401 -> one refresh + one retry). */
fb_client_result_t fb_client_post_status(fb_client_t *c, const char *state,
                                         int battery_percent /*-1 unknown*/,
                                         const char *firmware_version);
fb_client_result_t fb_client_get_agent(fb_client_t *c);
fb_client_result_t fb_client_post_capabilities(
    fb_client_t *c, int width, int height, int color_depth_bpp, bool touch,
    int sample_rate_hz, int channels, const char *audio_format);
fb_client_result_t fb_client_get_config(fb_client_t *c);
fb_client_result_t fb_client_ack_notification(fb_client_t *c,
                                              const char *notification_id);
fb_client_result_t fb_client_decide_approval_http(fb_client_t *c,
                                                  const char *approval_id,
                                                  const char *decision);
fb_client_result_t fb_client_create_voice_session(fb_client_t *c,
                                                  const char *language);

/* WebSocket sending (protocol v1). voice.audio carries base64 PCM. */
fb_client_result_t fb_client_ws_ping(fb_client_t *c);
fb_client_result_t fb_client_voice_start(fb_client_t *c,
                                         const char *backend_session_id);
/* Binds the backend session id, then sends voice.start after b64 audio
 * or voice.end. feed_audio sends one voice.audio frame. */
fb_client_result_t fb_client_voice_feed_audio(fb_client_t *c,
                                              const int16_t *pcm,
                                              size_t count);
fb_client_result_t fb_client_voice_end(fb_client_t *c);
fb_client_result_t fb_client_approval_decision_ws(fb_client_t *c,
                                                  const char *approval_id,
                                                  const char *decision);

/* Dispatch one inbound WS text message into a typed event (and, for
 * agent.state, the mapped face state). Unknown/malformed -> EV_ERROR. */
fb_client_result_t fb_client_handle_ws_message(fb_client_t *c,
                                               const char *json);

/* Reconnect backoff: pure, attempt-driven. Delay doubles from 500 ms
 * to a 30 s cap with device-specific jitter (seed from fb_client_init's
 * device id hash unless fb_client_set_backoff_seed is called). */
uint32_t fb_client_backoff_delay_ms(const fb_client_t *c);
void fb_client_set_backoff_seed(fb_client_t *c, uint32_t seed);
/* True if this approval id was already decided from this client. */
bool fb_client_approval_already_decided(const fb_client_t *c,
                                        const char *approval_id);
void fb_client_backoff_reset(fb_client_t *c);
void fb_client_backoff_advance(fb_client_t *c);

/* Base64 (standard alphabet, padded) — exposed for tests/tools. */
bool fb_b64_encode(const uint8_t *in, size_t len, char *out,
                   size_t out_cap);
/* Strict base64 decode (bounded): false on bad alphabet/padding/size. */
bool fb_b64_decode(const char *in, uint8_t *out, size_t out_cap,
                   size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_DEVICE_CLIENT_H */
