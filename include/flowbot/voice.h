/*
 * FlowBot voice interaction state machine (hardware-independent).
 *
 * EVENT-DRIVEN (Review 02): the production machine never advances on
 * wall-clock timers. Every transition is caused by an explicit event:
 * push-to-talk press/release, capture start/stop, audio frames, request
 * submitted, backend response/playback start, playback completion,
 * interruption, failure/timeout/cancel. (The deprecated thinking_ms /
 * speaking_ms timers now live exclusively in simulator/demo adapters.)
 *
 * Recording duration is AUTHORITATIVE from actual fed PCM sample counts
 * (fb_voice_feed_pcm), never from fb_voice_update() dt accumulation.
Provisional
 * format until the board/audio path is verified: 16 kHz mono signed-16
 * PCM (docs/API.md). Nothing here touches hardware; mic/speaker I/O
 * stays behind the HAL (include/flowbot/hal.h). Captured frames are
 * queued by reference (caller-owned sample buffers) in a bounded queue
 * with backpressure; a session id scopes every event so late/stale
 * backend responses for a previous turn are rejected.
 */
#ifndef FLOWBOT_VOICE_H
#define FLOWBOT_VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FB_VOICE_SAMPLE_RATE_HZ 16000
#define FB_VOICE_FRAME_MS 20
#define FB_VOICE_FRAME_SAMPLES 320 /* 20 ms at 16 kHz */
#define FB_VOICE_QUEUE_FRAMES 64   /* bounded capture queue (backpressure) */
#define FB_VOICE_MAX_FRAME_SAMPLES 16000 /* 1 s @16 kHz hard per-frame bound */
#define FB_VOICE_QUEUE_MAX_SAMPLES 48000 /* 3 s @16 kHz queued-audio bound */
#define FB_VOICE_PENDING_EVENTS 16       /* events queued while locked */
#define FB_VOICE_POOL_FRAME_SAMPLES 640  /* preallocated pool slot (40 ms @16 kHz); larger feeds chunk into slots */
#define FB_VOICE_RETIRED_IDS 64          /* ring of recently retired session ids (reuse guard) */

typedef enum {
    FB_VOICE_IDLE = 0,
    FB_VOICE_LISTENING,
    FB_VOICE_THINKING,   /* request submitted, awaiting backend response */
    FB_VOICE_SPEAKING,   /* response/playback in progress */
    FB_VOICE_ERROR,      /* failure/timeout; call fb_voice_reset() */
} fb_voice_state_t;

typedef enum {
    FB_VOICE_OK = 0,
    FB_VOICE_ERR_INVALID,
    FB_VOICE_ERR_WRONG_STATE,
    FB_VOICE_ERR_NOT_CAPTURING,
    FB_VOICE_ERR_QUEUE_FULL,
    FB_VOICE_ERR_STALE_SESSION,
    FB_VOICE_ERR_EMPTY,
    FB_VOICE_ERR_TOO_LARGE,          /* one frame exceeds the sample bound */
    FB_VOICE_ERR_SESSION_EXHAUSTED,  /* auto session-id space exhausted */
    FB_VOICE_ERR_NOMEM,              /* frame copy allocation failed */
} fb_voice_result_t;

typedef enum {
    FB_VOICE_ERR_NONE = 0,
    FB_VOICE_ERR_TIMEOUT,
    FB_VOICE_ERR_TRANSPORT,
    FB_VOICE_ERR_BACKEND,
    FB_VOICE_ERR_CANCELLED,
} fb_voice_error_t;

typedef enum {
    FB_VOICE_EVENT_PTT_PRESSED = 1,
    FB_VOICE_EVENT_PTT_RELEASED,
    FB_VOICE_EVENT_CAPTURE_STARTED,
    FB_VOICE_EVENT_CAPTURE_STOPPED,
    FB_VOICE_EVENT_FRAME_QUEUED,
    FB_VOICE_EVENT_REQUEST_SUBMITTED,
    FB_VOICE_EVENT_RESPONSE_STARTED,
    FB_VOICE_EVENT_PLAYBACK_STARTED,
    FB_VOICE_EVENT_PLAYBACK_COMPLETED,
    FB_VOICE_EVENT_PLAYBACK_INTERRUPTED,
    FB_VOICE_EVENT_FAILED,
    FB_VOICE_EVENT_CANCELLED,
} fb_voice_event_t;

typedef void (*fb_voice_event_cb)(void *ctx, fb_voice_event_t event,
                                  uint32_t session_id);

/* One queued capture frame. Ownership: fb_voice_feed_pcm() COPIES the
 * caller's samples into the preallocated voice pool (chunked into
 * FB_VOICE_POOL_FRAME_SAMPLES slots), so the caller may reuse or free
 * its scratch buffer as soon as feed returns. fb_voice_pop_frame()
 * TRANSFERS ownership of the pool slot to the caller, who must release
 * it with fb_voice_frame_dispose() before the slot can be reused
 * (never free() pooled samples). Frames still queued when a turn is
 * cleared/cancelled/failed return their slots to the pool internally. */
typedef struct {
    const int16_t *samples; /* when pooled: points into the voice pool, valid until dispose */
    size_t count;
    uint32_t seq;
    size_t pool_slot;       /* internal: pool slot index (when pooled) */
    void *pool_owner;       /* internal: owning fb_voice_t (when pooled) */
    bool pooled;            /* internal: samples live in the preallocated pool */
} fb_voice_frame_t;

typedef struct {
    fb_voice_event_t event;
    uint32_t session_id;
} fb_voice_pending_event_t;

/* Optional locking hooks (single-owner serialisation). When set, every
 * public entry point runs under lock_cb/unlock_cb and event callbacks
 * are delivered AFTER the lock is released, so a callback may safely
 * re-enter the API. Host builds pass pthread mutex adapters; ESP-IDF
 * firmware passes a binary-semaphore adapter. Default (NULL): no-op,
 * i.e. the documented single-owner/direct-call contract. The hooks must
 * be installed before the voice object is shared between threads. */
typedef void (*fb_voice_lock_fn)(void *ctx);
typedef void (*fb_voice_unlock_fn)(void *ctx);

typedef struct {
    fb_voice_state_t state;
    uint32_t session_id;     /* current turn id, 0 = none */
    bool capturing;          /* mic capture running (LISTENING) */
    bool submitted;          /* request submitted (THINKING) */
    bool playing;            /* playback running (SPEAKING) */
    uint64_t samples_captured; /* AUTHORITATIVE recorded-sample count */
    uint32_t frames_fed, frames_dropped, frames_popped;
    uint32_t next_frame_seq;
    uint32_t next_session_id;  /* auto-id source; 0 = exhausted (no wrap) */
    uint32_t last_session_id;  /* most recently retired id (reuse guard) */
    uint32_t highest_session_id; /* watermark: no session id <= this may be reissued */
    uint32_t retired_ids[FB_VOICE_RETIRED_IDS]; /* ring of all recently retired ids */
    size_t retired_head;     /* next ring write position */
    size_t retired_count;    /* valid ring entries (<= FB_VOICE_RETIRED_IDS) */
    /* Preallocated PCM pool: allocated once with the object (declare
     * fb_voice_t statically on ESP32-S3). feed copies into free slots;
     * pop transfers a slot; dispose returns it. No per-frame malloc. */
    int16_t pool[FB_VOICE_QUEUE_FRAMES][FB_VOICE_POOL_FRAME_SAMPLES];
    bool pool_inuse[FB_VOICE_QUEUE_FRAMES];
    size_t queued_samples;     /* samples currently held in the queue */
    uint32_t queue_peak_samples; /* high-water mark of queued_samples */
    fb_voice_pending_event_t pending[FB_VOICE_PENDING_EVENTS];
    size_t pending_count;
    fb_voice_lock_fn lock_cb;
    fb_voice_unlock_fn unlock_cb;
    void *lock_ctx;
    float level;      /* latest level, 0..1 */
    float peak_level; /* peak since capture began, 0..1 */
    uint32_t interruptions; /* playback interruptions (barge-in) count */
    bool last_was_interrupted;
    fb_voice_error_t last_error;
    fb_voice_frame_t queue[FB_VOICE_QUEUE_FRAMES];
    size_t q_head, q_count;
    fb_voice_event_cb on_event;
    void *event_ctx;
} fb_voice_t;

void fb_voice_init(fb_voice_t *voice);
void fb_voice_set_event_callback(fb_voice_t *voice, fb_voice_event_cb cb,
                                 void *ctx);
/* Install lock hooks (see fb_voice_lock_fn). Call before sharing the
 * object across threads; NULL hooks restore single-owner direct mode. */
void fb_voice_set_lock_callbacks(fb_voice_t *voice, fb_voice_lock_fn lock_cb,
                                 fb_voice_unlock_fn unlock_cb, void *ctx);
/* Release a popped frame's owned samples and zero the frame. */
void fb_voice_frame_dispose(fb_voice_frame_t *frame);

/* Push-to-talk press. From SPEAKING this is a barge-in: playback is
 * interrupted (event + counter) and a new LISTENING turn starts.
 * session_id 0 auto-assigns the next id. While already LISTENING this
 * is idempotent for the same session (no capture is discarded). */
fb_voice_result_t fb_voice_ptt_begin(fb_voice_t *voice, uint32_t session_id);

/* Push-to-talk release: LISTENING -> THINKING if any samples were
 * captured, else -> IDLE. Stops capture if still running. */
fb_voice_result_t fb_voice_ptt_end(fb_voice_t *voice, uint32_t session_id);

/* Explicit mic capture control (audio task). Feed only counts while
 * capturing. Stale session ids are rejected. */
fb_voice_result_t fb_voice_capture_started(fb_voice_t *voice, uint32_t session_id);
fb_voice_result_t fb_voice_capture_stopped(fb_voice_t *voice, uint32_t session_id);

/* Audio frame available. Only while LISTENING+capturing and only for
 * the current session. Updates authoritative sample count + levels and
 * enqueues the frame; when the bounded queue is full the frame is
 * dropped (counted) and FB_VOICE_ERR_QUEUE_FULL is returned. */
fb_voice_result_t fb_voice_feed_pcm(fb_voice_t *voice, uint32_t session_id,
                                    const int16_t *samples, size_t count);
/* Pop the oldest queued frame for upload, transferring ownership of
 * its samples to the caller (release with fb_voice_frame_dispose()).
 * False when empty. */
bool fb_voice_pop_frame(fb_voice_t *voice, fb_voice_frame_t *out);

/* Turn lifecycle events from the client/backend/audio tasks. */
fb_voice_result_t fb_voice_request_submitted(fb_voice_t *voice, uint32_t session_id);
fb_voice_result_t fb_voice_response_started(fb_voice_t *voice, uint32_t session_id);
fb_voice_result_t fb_voice_playback_started(fb_voice_t *voice, uint32_t session_id);
fb_voice_result_t fb_voice_playback_completed(fb_voice_t *voice, uint32_t session_id);

/* Interrupt current playback (SPEAKING -> IDLE). True if it interrupted.
 * Local-UI convenience operating on the current session; asynchronous
 * tasks that own a session id must use the _for variant instead. */
bool fb_voice_interrupt_playback(fb_voice_t *voice);
bool fb_voice_interrupt_playback_for(fb_voice_t *voice, uint32_t session_id);
/* Failure/timeout/connection loss for a session: -> ERROR (reset to reuse). */
fb_voice_result_t fb_voice_fail(fb_voice_t *voice, uint32_t session_id,
                                fb_voice_error_t error);
/* Abort everything back to IDLE and clear capture state for the turn.
 * Session-scoped variant for async tasks: rejects stale ids. */
void fb_voice_cancel(fb_voice_t *voice);
fb_voice_result_t fb_voice_cancel_for(fb_voice_t *voice, uint32_t session_id);
/* ERROR -> IDLE clearing the failed turn. No-op in other states. */
void fb_voice_reset(fb_voice_t *voice);

/* Level reporting only: smooths `level` for display while listening/
 * speaking. NEVER advances state and NEVER counts captured samples or
 * duration (that is feed_pcm's job); dt_ms exists for decay shaping. */
void fb_voice_update(fb_voice_t *voice, uint32_t dt_ms, float audio_level);

uint32_t fb_voice_session_id(const fb_voice_t *voice); /* 0 = no turn */
uint32_t fb_voice_captured_ms(const fb_voice_t *voice); /* from samples */
size_t fb_voice_queued_frames(const fb_voice_t *voice);
float fb_voice_level(const fb_voice_t *voice);
const char *fb_voice_state_name(fb_voice_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_VOICE_H */
