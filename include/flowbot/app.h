/* FlowBot application controller — hardware-independent, single-owner.
 *
 * One fb_app_t owns the voice machine, the face, the device client
 * binding, the playback pool and the pending approval/notification.
 * Platform tasks (ESP-IDF FreeRTOS or host) NEVER touch these directly:
 * they post bounded commands/events into the app queue, and the single
 * controller task calls fb_app_poll(). Networking therefore never blocks
 * animation/touch. The same poll drives the desktop simulator lifecycle
 * (--lifecycle) against the mock backend and the firmware app_main.
 *
 * Playback honesty: response audio is BUFFERED into the playback pool
 * on receipt; the voice machine only enters `playing` after the audio
 * layer confirms it actually wrote samples to the HAL (first chunk), and
 * only completes when the pool is drained after real writes. The face
 * shows SPEAKING exactly while `playing` is true.
 */
#ifndef FLOWBOT_APP_H
#define FLOWBOT_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/device_client.h"
#include "flowbot/face.h"
#include "flowbot/hal.h"
#include "flowbot/provisioning.h"
#include "flowbot/voice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FB_APP_QUEUE_LEN 32
#define FB_APP_PLAYBACK_SLOTS 8
#define FB_APP_PLAYBACK_SLOT_SAMPLES 3200 /* 200 ms @16 kHz per slot */
#define FB_APP_LISTEN_MAX_MS 60000
#define FB_APP_THINK_MAX_MS 30000
#define FB_APP_HEARTBEAT_MS 30000
#define FB_APP_CAPTURE_SLOTS 16
#define FB_APP_CAPTURE_SLOT_SAMPLES 320 /* 20 ms frames: the steady-state chunk */

typedef enum {
    FB_APP_CMD_NONE = 0,
    FB_APP_CMD_PTT_DOWN,
    FB_APP_CMD_PTT_UP,
    FB_APP_CMD_APPROVE,
    FB_APP_CMD_DENY,
    FB_APP_CMD_ACK_NOTIFICATION,
    FB_APP_CMD_FACTORY_RESET,
    FB_APP_CMD_CAPTURE_CHUNK,     /* from audio task: slot idx in arg (already copied) */
    FB_APP_CMD_PLAYBACK_STARTED,  /* audio task: first real write happened */
    FB_APP_CMD_PLAYBACK_CHUNK_DONE,
    FB_APP_CMD_PLAYBACK_DRAINED,  /* audio task: queue empty after writes */
    FB_APP_CMD_CLIENT_EVENT,      /* from device client callback */
    FB_APP_CMD_DIAG_TOGGLE,
} fb_app_cmd_kind_t;

typedef struct {
    fb_app_cmd_kind_t kind;
    /* capture chunk (borrowed until fb_app_post returns; app copies) */
    const int16_t *pcm;
    size_t count;
    int32_t arg; /* touch x etc */
    fb_client_event_t event; /* client event payload (audio view copied) */
} fb_app_cmd_t;

typedef struct {
    uint32_t capture_chunks, captured_samples, uploaded_frames;
    uint32_t diag_ticks;
    uint32_t playback_chunks_written, playback_samples_written;
    uint32_t played_turns, interrupted_turns, failed_turns;
    uint32_t stale_events_dropped, queue_dropped;
    uint32_t heartbeats, reconnects;
    uint32_t approvals_decided, notifications_shown, notifications_acked;
    uint32_t persist_failures;
} fb_app_stats_t;

typedef void (*fb_app_lock_fn)(void *ctx);
typedef struct {
    fb_voice_t voice;
    fb_face_t face;
    fb_client_t *client;
    fb_hal_t *hal; /* may be NULL (headless/host tests) */
    bool external_playback; /* firmware audio task drives chunks */
    bool external_capture;  /* firmware audio task feeds chunks */
    fb_prov_t prov;

    /* Bounded command/event queue (single-producer-per-kind safe on
     * ESP-IDF via the platform queue mirror; host uses this ring). */
    fb_app_cmd_t queue[FB_APP_QUEUE_LEN];
    size_t q_head, q_count;

    /* Playback pool: preallocated, controller-owned. */
    int16_t playback_pool[FB_APP_PLAYBACK_SLOTS][FB_APP_PLAYBACK_SLOT_SAMPLES];
    size_t playback_counts[FB_APP_PLAYBACK_SLOTS];
    size_t pb_head, pb_count, pb_tail;
    int pb_inflight_slot; /* slot handed to audio layer, -1 = none (SPSC claim) */
    bool pb_started_sent;

    /* Pending approval / notification (single, latest wins + counts). */
    char pending_approval[FB_CLIENT_ID_MAX];
    char pending_summary[FB_CLIENT_TEXT_MAX];
    char pending_risk[24];
    char last_notification_id[FB_CLIENT_ID_MAX];
    char last_notification_title[128];
    char last_transcript[FB_CLIENT_TEXT_MAX];
    bool diag_mode;

    /* Single pending response-audio staging slot: the client callback
     * copies decoded PCM here (borrow dies at callback return), posts a
     * CLIENT_EVENT, and poll() consumes+clears it. A second response
     * while busy is dropped and counted (never overwrites unread audio). */
    int16_t pending_audio[FB_VOICE_RESPONSE_MAX_SAMPLES];
    size_t pending_audio_count;
    char pending_audio_session[FB_CLIENT_ID_MAX];

    /* Capture staging ring: the audio producer copies each chunk into a
     * free slot BEFORE posting (publish slot index in cmd.arg), then may
     * reuse its scratch buffer immediately. poll() copies slot -> voice
     * pool and frees the slot. Bounded; full ring drops+counts. */
    int16_t capture_stage[FB_APP_CAPTURE_SLOTS][FB_APP_CAPTURE_SLOT_SAMPLES];
    size_t capture_stage_counts[FB_APP_CAPTURE_SLOTS];
    size_t capture_stage_head; /* poll-side consume index */
    size_t capture_stage_prod; /* producer-side publish index */
    size_t capture_stage_count; /* ready slots */
    uint64_t now_ms;
    uint64_t state_since_ms;
    uint64_t last_heartbeat_ms;
    uint64_t next_reconnect_ms;
    uint64_t success_until_ms;
    bool online;
    bool deferred_upload; /* capture queued offline; upload on reconnect */
    bool net_connected; /* platform Wi-Fi/transport reported link up */
    bool defer_reconnect; /* true while provisioning owns reconnect policy */
    bool backend_turn_open;
    float playback_level; /* level of samples actually being written */
    fb_app_stats_t stats;
    /* Optional producer/consumer lock hooks (ESP-IDF: binary semaphore
     * taken by ws/capture producers and by poll when touching shared
     * staging/queue state). NULL on host = single-threaded contract. */
    fb_app_lock_fn lock_cb;
    fb_app_lock_fn unlock_cb;
    void *lock_ctx;
} fb_app_t;

void fb_app_init(fb_app_t *app, fb_client_t *client, fb_hal_t *hal,
                 const fb_config_t *config);
/* Bind app as the client's event sink (call after fb_client_init). */
void fb_app_bind_client(fb_app_t *app);
/* Client callback entry (also usable directly by tests): copies the
 * event (incl. response audio) into the bounded queue. */
void fb_app_on_client_event(void *ctx, const fb_client_event_t *ev);
/* Post a command (bounded; overflow dropped + counted, returns false). */
bool fb_app_post(fb_app_t *app, const fb_app_cmd_t *cmd);
bool fb_app_ptt_down(fb_app_t *app);
bool fb_app_ptt_up(fb_app_t *app);
bool fb_app_approve(fb_app_t *app);
bool fb_app_deny(fb_app_t *app);
/* Feed captured PCM from the audio layer (copied into the voice pool). */
bool fb_app_capture_feed(fb_app_t *app, const int16_t *pcm, size_t count);
/* Playback chunking for external audio tasks: next buffered chunk +
 * completion acknowledgement. Host poll uses these internally too. */
/* External-audio playback (SPSC): claim_* marks the head slot in-flight
 * so producers cannot overwrite it; done releases it. claim returns the
 * slot's samples (borrowed until done). next/done remain for internal
 * (host) playback and tests. */
bool fb_app_playback_claim(fb_app_t *app, const int16_t **pcm_out,
                           size_t *count_out);
void fb_app_playback_done_claimed(fb_app_t *app, bool ok);
void fb_app_playback_chunk_done(fb_app_t *app, bool ok);
/* One controller tick: drain queue, capture/upload/playback, heartbeat,
 * reconnect backoff, timeouts, face update. dt_ms for face smoothing. */
void fb_app_poll(fb_app_t *app, uint64_t now_ms, uint32_t dt_ms);
fb_state_t fb_app_face_state(const fb_app_t *app);
const fb_app_stats_t *fb_app_stats(const fb_app_t *app);
void fb_app_factory_reset(fb_app_t *app);
/* Install queue/staging lock hooks before sharing across tasks. */
void fb_app_set_lock_callbacks(fb_app_t *app, fb_app_lock_fn lock_fn,
                               fb_app_lock_fn unlock_fn, void *ctx);
/* Platform reports Wi-Fi link state (provisioning FSM stays the owner of
 * retry policy; this only gates heartbeat/reconnect inside poll). */
void fb_app_set_net_connected(fb_app_t *app, bool connected);
/* Diagnostics line for the on-device diag screen / logs. */
void fb_app_diag_line(const fb_app_t *app, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
