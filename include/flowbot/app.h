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

#define FB_APP_QUEUE_LEN 48
#define FB_APP_NET_QUEUE_LEN 16   /* bounded app->network-worker requests */
#define FB_APP_MAX_RECORD_MS 30000 /* communicated recording limit (30 s, P1-14) */
#define FB_APP_EXPECT_EOS 1u      /* playback must see explicit end-of-stream */
#define FB_APP_PLAYBACK_SLOTS 8
#define FB_APP_PLAYBACK_SLOT_SAMPLES 3200 /* 200 ms @16 kHz per slot */
#define FB_APP_LISTEN_MAX_MS 60000
#define FB_APP_THINK_MAX_MS 30000
#define FB_APP_HEARTBEAT_MS 30000
#define FB_APP_CAPTURE_SLOTS 16
#define FB_APP_CAPTURE_SLOT_SAMPLES 320 /* 20 ms frames: the steady-state chunk */

/* Network work items: the app controller NEVER executes transport I/O
 * inline (GPT-sol P0-2). It enqueues one of these through
 * fb_app_net_enqueue_fn; the dedicated network worker executes the
 * client call and posts the result back as FB_APP_CMD_NET_RESULT. */
typedef enum {
    FB_NETREQ_NONE = 0,
    FB_NETREQ_CREATE_SESSION,
    FB_NETREQ_VOICE_START,
    FB_NETREQ_VOICE_AUDIO,      /* frame transferred via voice pool slot */
    FB_NETREQ_VOICE_END,
    FB_NETREQ_APPROVAL_HTTP,
    FB_NETREQ_ACK_NOTIFICATION,
    FB_NETREQ_POST_STATUS,
    FB_NETREQ_GET_CONFIG,
} fb_netreq_kind_t;

typedef struct {
    fb_netreq_kind_t kind;
    uint32_t voice_session;     /* originating voice session (staleness) */
    uint32_t seq;               /* upload sequence (audio frames) */
    char sid[FB_CLIENT_ID_MAX]; /* backend session (voice ops) */
    char id[FB_CLIENT_ID_MAX];  /* approval/notification id */
    char text[64];              /* decision / status state */
    int16_t pcm[FB_APP_CAPTURE_SLOT_SAMPLES]; /* audio payload copy (bounded) */
    size_t count;
} fb_netreq_t;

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
    FB_APP_CMD_NET_RESULT,        /* network worker finished a request */
    FB_APP_CMD_PLAYBACK_CLAIM_DONE, /* audio task: chunk actually written */
    FB_APP_CMD_CAPTURE_PCM,       /* capture task: chunk + origin session */
    FB_APP_CMD_NET_CONNECTED,     /* platform link state via controller */
    FB_APP_CMD_CLIENT_EVENT,      /* from device client callback */
    FB_APP_CMD_DIAG_TOGGLE,
    FB_APP_CMD_DEFER_RECONNECT, /* net task: provisioning owns reconnect policy */
    FB_APP_CMD_ONLINE_SET,      /* net task: controller online flag (arg) */
    FB_APP_CMD_WS_CONNECTED,    /* transport: ws_connected snapshot (arg) */
} fb_app_cmd_kind_t;

typedef struct {
    fb_app_cmd_kind_t kind;
    /* capture chunk (borrowed until fb_app_post returns; app copies) */
    const int16_t *pcm;
    size_t count;
    int32_t arg; /* touch x etc */
    uint32_t session; /* origin voice session for capture/playback cmds */
    uint32_t seq;     /* playback chunk sequence */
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
    uint32_t upload_failed_frames, upload_retries;
    uint32_t net_enqueued, net_completed, net_failed, net_dropped;
    uint32_t playback_overflow, playback_underruns;
    uint32_t recording_limit_hits;
    uint32_t eos_received, eos_missing_timeouts;
} fb_app_stats_t;

/* Platform network worker enqueue hook: called by the controller with a
 * fully-copied bounded request. Returns false when the worker queue is
 * full (request dropped + counted; controller applies backpressure).
 * NULL = synchronous-inline worker (host tests/simulator drive
 * fb_app_net_worker_step() from their own task). */
typedef bool (*fb_app_net_enqueue_fn)(void *ctx, const fb_netreq_t *req);

typedef void (*fb_app_lock_fn)(void *ctx);
/* Published diagnostics snapshot view (copied from snap_* fields under
 * the app lock; diag/touch tasks never read live controller state). */
typedef struct {
    char line[256];
    char prov_state[24];
    uint32_t persist_failures;
    bool ws_connected;
    bool recording;
    bool is_approval;
    char approval_summary[512];
    char approval_risk[24];
} fb_app_diag_snapshot_t;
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

    /* Playback pool: preallocated, controller-owned. Each slot carries
     * its origin voice session + backend seq; slots are never reused
     * while in-flight, and stale slots are rejected on completion. */
    int16_t playback_pool[FB_APP_PLAYBACK_SLOTS][FB_APP_PLAYBACK_SLOT_SAMPLES];
    size_t playback_counts[FB_APP_PLAYBACK_SLOTS];
    uint32_t playback_sessions[FB_APP_PLAYBACK_SLOTS];
    uint32_t pb_head, pb_count, pb_tail;
    int pb_inflight_slot; /* slot handed to audio layer, -1 = none (SPSC claim) */
    bool pb_started_sent;
    bool pb_eos_received;  /* explicit end-of-stream seen for this turn */
    uint32_t pb_turn_session; /* voice session owning the playback pool */
    uint32_t pb_next_seq;  /* expected next backend chunk seq (0 = unsequenced) */
    bool pb_seq_started;
    uint32_t pb_chunks_received;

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
     * pool and frees the slot. Bounded; full ring drops+counts. Each
     * slot is tagged with its ORIGIN voice session (P1-13): chunks from
     * a cancelled/previous session are rejected, never re-associated. */
    int16_t capture_stage[FB_APP_CAPTURE_SLOTS][FB_APP_CAPTURE_SLOT_SAMPLES];
    size_t capture_stage_counts[FB_APP_CAPTURE_SLOTS];
    uint32_t capture_stage_sessions[FB_APP_CAPTURE_SLOTS];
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
    /* Network-worker state (controller-owned): at most one request of
     * each phase in flight; results arrive as FB_APP_CMD_NET_RESULT. */
    bool net_busy;
    fb_netreq_kind_t net_inflight;
    uint32_t net_inflight_session;
    size_t audio_upload_pending; /* frames handed to the worker, unacked */
    bool upload_failed;          /* sticky: last upload phase failed */
    bool create_pending;         /* CREATE_SESSION requested, awaiting result */
    bool voice_start_pending;
    uint64_t upload_started_ms;
    float playback_level; /* level of samples actually being written */
    fb_app_stats_t stats;
    /* Optional producer/consumer lock hooks (ESP-IDF: binary semaphore
     * taken by ws/capture producers and by poll when touching shared
     * staging/queue state). NULL on host = single-threaded contract. */
    fb_app_lock_fn lock_cb;
    fb_app_lock_fn unlock_cb;
    void *lock_ctx;
    fb_app_net_enqueue_fn net_enqueue;
    void *net_ctx;
    /* Immutable display/touch snapshot published by poll() each tick:
     * display and touch tasks read ONLY this (GPT-sol P0-3). */
    fb_state_t snap_face;
    bool snap_is_approval;
    char snap_approval_id[FB_CLIENT_ID_MAX];
    char snap_approval_summary[FB_CLIENT_TEXT_MAX];
    char snap_approval_risk[24];
    char snap_notification_id[FB_CLIENT_ID_MAX];
    char snap_notification_title[128];
    bool snap_online;
    bool snap_net_connected;
    bool snap_recording;
    bool snap_playing;
    bool snap_diag;
    uint64_t snap_ms;
    /* Diagnostics snapshot (published by poll; read by diag task). The
     * diag task NEVER reads live controller fields. */
    char snap_diag_line[256];
    char snap_prov_state[24];
    uint32_t snap_persist_failures;
    bool snap_ws_connected;
} fb_app_t;
void fb_app_diag_snapshot(const fb_app_t *app, fb_app_diag_snapshot_t *out);

/* Install the network-worker enqueue hook (firmware: FreeRTOS queue to
 * the net task; host: inline step via fb_app_net_worker_step). */
void fb_app_set_net_worker(fb_app_t *app, fb_app_net_enqueue_fn fn, void *ctx);
/* Execute ONE pending network request synchronously. Called ONLY by the
 * designated worker task (firmware net task / host test loop), never by
 * fb_app_poll. Returns true if a request ran. */
bool fb_app_net_worker_step(fb_app_t *app);
/* Post a network-worker result into the controller (worker-side). */
void fb_app_net_post_result(fb_app_t *app, const fb_netreq_t *req, bool ok);
/* Playback claim completion VIA the controller queue (audio task posts
 * FB_APP_CMD_PLAYBACK_CLAIM_DONE; the controller applies it in poll).
 * Replaces direct state mutation from the audio task (P0-3). */
void fb_app_playback_done_via_queue(fb_app_t *app, bool ok);
/* Platform link-state change routed through the controller. */
void fb_app_set_net_connected_cmd(fb_app_t *app, bool connected);
/* Net-task-owned flags routed through the controller queue. */
void fb_app_set_defer_reconnect_cmd(fb_app_t *app, bool defer);
void fb_app_set_online_cmd(fb_app_t *app, bool online);
void fb_app_set_ws_connected_cmd(fb_app_t *app, bool connected);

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
                           size_t *count_out, uint32_t *session_out);
bool fb_app_capture_feed_tagged(fb_app_t *app, const int16_t *pcm, size_t count,
                                uint32_t origin_session);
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
