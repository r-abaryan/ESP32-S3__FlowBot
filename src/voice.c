/* Event-driven voice state machine — see include/flowbot/voice.h.
 * No timers, no OS calls: transitions happen only in the event APIs.
 *
 * Concurrency: when lock hooks are installed every public entry point
 * serialises on them and queues its events, delivering them after the
 * lock is released (callbacks may re-enter). Without hooks the caller
 * owns serialisation (single-owner contract).
 *
 * PCM ownership: feed copies samples into voice-owned storage; pop
 * transfers ownership to the caller (fb_voice_frame_dispose). Queued
 * frames are freed internally when a turn is cleared/failed. */
#include "flowbot/voice.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static float clamp01(float v) {
    if (!(v >= 0.0f)) return 0.0f; /* also catches NaN */
    return v > 1.0f ? 1.0f : v;
}

static void lock_voice(fb_voice_t *v) {
    if (v && v->lock_cb) v->lock_cb(v->lock_ctx);
}
static void unlock_voice(fb_voice_t *v) {
    if (v && v->unlock_cb) v->unlock_cb(v->lock_ctx);
}

#define VOICE_LOCK(v) lock_voice(v)
#define VOICE_UNLOCK_FLUSH(v) do { unlock_voice(v); flush_events(v); } while (0) /* flush re-locks only to snapshot */

/* Queue an event for delivery after unlock. Bounded buffer; overflow
 * drops the NEWEST event (state is already committed, so a dropped
 * notification never corrupts the machine). */
static void emitq(fb_voice_t *v, fb_voice_event_t ev, uint32_t sid) {
    if (!v->on_event) return;
    if (v->pending_count < FB_VOICE_PENDING_EVENTS) {
        v->pending[v->pending_count].event = ev;
        v->pending[v->pending_count].session_id = sid;
        v->pending_count++;
    }
}

static void flush_events(fb_voice_t *v) {
    /* Single-owner dispatch: snapshot pending events under the lock,
     * then deliver them WITHOUT holding the lock and without touching
     * shared state afterwards. A callback may re-enter the API; those
     * calls append fresh events and flush them in their own call. No
     * memmove on shared storage runs outside the lock. */
    fb_voice_pending_event_t snap[FB_VOICE_PENDING_EVENTS];
    size_t n = 0;
    fb_voice_event_cb cb = NULL;
    void *ctx = NULL;
    VOICE_LOCK(v);
    cb = v->on_event;
    ctx = v->event_ctx;
    n = v->pending_count;
    if (n > FB_VOICE_PENDING_EVENTS) n = FB_VOICE_PENDING_EVENTS;
    memcpy(snap, v->pending, n * sizeof(snap[0]));
    v->pending_count = 0;
    unlock_voice(v);
    if (cb) {
        for (size_t i = 0; i < n; i++) cb(ctx, snap[i].event, snap[i].session_id);
    }
}


/* Strict session check: session_id 0 is accepted ONLY by the PTT entry
 * point that auto-assigns (dialogue with the local user). Every
 * asynchronous task (capture, feed, network, playback) must present
 * the exact nonzero id of the live turn. */
static bool session_ok(const fb_voice_t *v, uint32_t sid) {
    return sid != 0 && sid == v->session_id;
}


static void retire_session_id(fb_voice_t *v, uint32_t sid) {
    if (sid == 0) return;
    v->last_session_id = sid;
    if (sid > v->highest_session_id) v->highest_session_id = sid;
    v->retired_ids[v->retired_head] = sid;
    v->retired_head = (v->retired_head + 1) % FB_VOICE_RETIRED_IDS;
    if (v->retired_count < FB_VOICE_RETIRED_IDS) v->retired_count++;
}

static bool session_id_retired(const fb_voice_t *v, uint32_t sid) {
    if (sid == 0) return true;
    /* Watermark: ids are issued monotonically by the auto source, and
     * caller-chosen ids advance the watermark, so anything at or below
     * the highest issued id can never be safely reissued. Caller-chosen
     * ids ABOVE the watermark are the only fresh ones. */
    if (sid <= v->highest_session_id && v->highest_session_id != 0) {
        /* The live session is <= watermark too but handled by caller. */
        return true;
    }
    for (size_t i = 0; i < v->retired_count; i++)
        if (v->retired_ids[i] == sid) return true;
    return sid == v->last_session_id;
}

static int pool_take_slot(fb_voice_t *v) {
    for (size_t i = 0; i < FB_VOICE_QUEUE_FRAMES; i++)
        if (!v->pool_inuse[i]) { v->pool_inuse[i] = true; return (int)i; }
    return -1;
}
static void pool_release_slot(fb_voice_t *v, size_t slot) {
    if (slot < FB_VOICE_QUEUE_FRAMES) v->pool_inuse[slot] = false;
}

static void free_queued(fb_voice_t *v) {
    for (size_t i = 0; i < v->q_count; i++) {
        size_t idx = (v->q_head + i) % FB_VOICE_QUEUE_FRAMES;
        if (v->queue[idx].pooled) pool_release_slot(v, v->queue[idx].pool_slot);
        else free((void *)v->queue[idx].samples); /* legacy heap frames */
        memset(&v->queue[idx], 0, sizeof(v->queue[idx]));
    }
    v->q_head = 0;
    v->q_count = 0;
    v->queued_samples = 0;
}

static void clear_turn(fb_voice_t *v) {
    retire_session_id(v, v->session_id);
    v->session_id = 0;
    v->capturing = false;
    v->submitted = false;
    v->playing = false;
    v->samples_captured = 0;
    v->level = 0.0f;
    v->peak_level = 0.0f;
    free_queued(v);
    v->next_frame_seq = 0;
}

void fb_voice_init(fb_voice_t *voice) {
    if (!voice) return;
    memset(voice, 0, sizeof(*voice));
    voice->state = FB_VOICE_IDLE;
    voice->next_session_id = 1;
    voice->last_error = FB_VOICE_ERR_NONE;
}

void fb_voice_set_event_callback(fb_voice_t *voice, fb_voice_event_cb cb,
                                 void *ctx) {
    if (!voice) return;
    VOICE_LOCK(voice);
    voice->on_event = cb;
    voice->event_ctx = ctx;
    if (!cb) voice->pending_count = 0;
    VOICE_UNLOCK_FLUSH(voice);
}

void fb_voice_set_lock_callbacks(fb_voice_t *voice, fb_voice_lock_fn lock_cb,
                                 fb_voice_unlock_fn unlock_cb, void *ctx) {
    if (!voice) return;
    /* Must be installed before the object is shared between threads
     * (documented contract), so a plain assignment is safe here. */
    voice->lock_cb = lock_cb;
    voice->unlock_cb = unlock_cb;
    voice->lock_ctx = ctx;
}

void fb_voice_frame_dispose(fb_voice_frame_t *frame) {
    if (!frame) return;
    if (frame->pooled && frame->pool_owner) {
        fb_voice_t *v = (fb_voice_t *)frame->pool_owner;
        VOICE_LOCK(v);
        pool_release_slot(v, frame->pool_slot);
        VOICE_UNLOCK_FLUSH(v);
    } else if (!frame->pooled) {
        free((void *)frame->samples); /* legacy heap-owned frame */
    }
    memset(frame, 0, sizeof(*frame));
}

/* Issue the next auto session id. Never wraps to 0 and never reuses an
 * id: at UINT32_MAX the space is exhausted and PTT is refused. */
static fb_voice_result_t assign_auto_session(fb_voice_t *v, uint32_t *out) {
    uint32_t cand = v->next_session_id;
    if (cand == 0) return FB_VOICE_ERR_SESSION_EXHAUSTED;
    if (cand <= v->highest_session_id) cand = v->highest_session_id + 1u;
    if (cand == 0 || session_id_retired(v, cand))
        return FB_VOICE_ERR_SESSION_EXHAUSTED;
    *out = cand;
    v->next_session_id = (cand == UINT32_MAX) ? 0u : cand + 1u;
    if (cand > v->highest_session_id) v->highest_session_id = cand;
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_ptt_begin(fb_voice_t *voice, uint32_t session_id) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc = FB_VOICE_OK;
    if (voice->state == FB_VOICE_ERROR ||
        voice->state == FB_VOICE_THINKING) {
        rc = FB_VOICE_ERR_WRONG_STATE;
    } else if (voice->state == FB_VOICE_LISTENING) {
        /* Idempotent re-press of the live turn only. session_id 0 from
         * the local UI means "the live session"; any other id that is
         * not the live one (incl. the retired id) is stale. */
        if (session_id != 0 && session_id != voice->session_id)
            rc = FB_VOICE_ERR_STALE_SESSION;
    } else {
        uint32_t sid = session_id;
        if (sid == 0) {
            rc = assign_auto_session(voice, &sid);
        } else {
            if (session_id_retired(voice, sid) || sid == voice->session_id) {
                rc = FB_VOICE_ERR_STALE_SESSION; /* reuse of ANY retired id forbidden */
            } else {
                /* Fresh caller id above the watermark: advance auto space. */
                if (sid > voice->highest_session_id)
                    voice->highest_session_id = sid;
                if (voice->next_session_id != 0 &&
                    sid >= voice->next_session_id)
                    voice->next_session_id =
                        (sid == UINT32_MAX) ? 0u : sid + 1u;
            }
        }
        if (rc == FB_VOICE_OK) {
            if (voice->state == FB_VOICE_SPEAKING) { /* barge-in */
                voice->interruptions++;
                voice->last_was_interrupted = true;
                emitq(voice, FB_VOICE_EVENT_PLAYBACK_INTERRUPTED,
                      voice->session_id);
                clear_turn(voice);
            }
            voice->state = FB_VOICE_LISTENING;
            voice->session_id = sid;
            voice->last_error = FB_VOICE_ERR_NONE;
            if (voice->interruptions == 0)
                voice->last_was_interrupted = false;
            emitq(voice, FB_VOICE_EVENT_PTT_PRESSED, sid);
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_ptt_end(fb_voice_t *voice, uint32_t session_id) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_LISTENING) {
        rc = FB_VOICE_ERR_WRONG_STATE;
    } else if (!session_ok(voice, session_id)) {
        rc = FB_VOICE_ERR_STALE_SESSION;
    } else {
        rc = FB_VOICE_OK;
        if (voice->capturing) {
            voice->capturing = false;
            emitq(voice, FB_VOICE_EVENT_CAPTURE_STOPPED,
                  voice->session_id);
        }
        emitq(voice, FB_VOICE_EVENT_PTT_RELEASED, voice->session_id);
        voice->level = 0.0f;
        if (voice->samples_captured > 0)
            voice->state = FB_VOICE_THINKING;
        else {
            clear_turn(voice);
            voice->state = FB_VOICE_IDLE;
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_capture_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_LISTENING) rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        if (!voice->capturing) {
            voice->capturing = true;
            emitq(voice, FB_VOICE_EVENT_CAPTURE_STARTED, sid);
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_capture_stopped(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_LISTENING) rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        if (voice->capturing) {
            voice->capturing = false;
            emitq(voice, FB_VOICE_EVENT_CAPTURE_STOPPED, sid);
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_feed_pcm(fb_voice_t *voice, uint32_t session_id,
                                    const int16_t *samples, size_t count) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_LISTENING) {
        rc = FB_VOICE_ERR_WRONG_STATE;
    } else if (!session_ok(voice, session_id)) {
        rc = FB_VOICE_ERR_STALE_SESSION;
    } else if (!voice->capturing) {
        rc = FB_VOICE_ERR_NOT_CAPTURING;
    } else if (count == 0) {
        rc = FB_VOICE_OK; /* zero-length feed: harmless no-op */
    } else if (!samples) {
        rc = FB_VOICE_ERR_INVALID;
    } else if (count > FB_VOICE_MAX_FRAME_SAMPLES) {
        voice->frames_dropped++;
        rc = FB_VOICE_ERR_TOO_LARGE;
    } else if (voice->q_count >= FB_VOICE_QUEUE_FRAMES ||
               count > FB_VOICE_QUEUE_MAX_SAMPLES - voice->queued_samples) {
        voice->frames_dropped++;
        rc = FB_VOICE_ERR_QUEUE_FULL; /* backpressure: drop + count */
    } else {
        /* Copy into preallocated pool slots (chunked); the caller's
         * scratch buffer may be reused immediately. No heap traffic. */
        {
            float peak = 0.0f;
            for (size_t i = 0; i < count; i++) {
                float a = fabsf((float)samples[i]) / 32768.0f;
                if (a > peak) peak = a;
            }
            size_t need_slots =
                (count + FB_VOICE_POOL_FRAME_SAMPLES - 1) /
                FB_VOICE_POOL_FRAME_SAMPLES;
            /* Preflight: enough free slots AND queue room, else drop. */
            size_t free_slots = 0;
            for (size_t i = 0; i < FB_VOICE_QUEUE_FRAMES; i++)
                if (!voice->pool_inuse[i]) free_slots++;
            if (free_slots < need_slots ||
                voice->q_count + need_slots > FB_VOICE_QUEUE_FRAMES) {
                voice->frames_dropped++;
                rc = FB_VOICE_ERR_QUEUE_FULL;
            } else {
                size_t done = 0;
                bool oom = false;
                while (done < count) {
                    size_t chunk = count - done;
                    if (chunk > FB_VOICE_POOL_FRAME_SAMPLES)
                        chunk = FB_VOICE_POOL_FRAME_SAMPLES;
                    int slot = pool_take_slot(voice);
                    if (slot < 0) { oom = true; break; }
                    memcpy(voice->pool[slot], samples + done,
                           chunk * sizeof(int16_t));
                    size_t tail = (voice->q_head + voice->q_count) %
                                  FB_VOICE_QUEUE_FRAMES;
                    fb_voice_frame_t fr;
                    memset(&fr, 0, sizeof(fr));
                    fr.samples = voice->pool[slot];
                    fr.count = chunk;
                    fr.seq = voice->next_frame_seq++;
                    fr.pool_slot = (size_t)slot;
                    fr.pool_owner = voice;
                    fr.pooled = true;
                    voice->queue[tail] = fr;
                    voice->q_count++;
                    voice->queued_samples += chunk;
                    done += chunk;
                }
                if (oom) {
                    rc = FB_VOICE_ERR_NOMEM; /* unreachable after preflight */
                } else {
                    if (voice->queued_samples >
                        (size_t)voice->queue_peak_samples)
                        voice->queue_peak_samples =
                            (uint32_t)voice->queued_samples;
                    voice->frames_fed++;
                    voice->samples_captured += count;
                    voice->level = peak > voice->level * 0.85f
                                       ? peak
                                       : voice->level * 0.85f;
                    if (peak > voice->peak_level) voice->peak_level = peak;
                    emitq(voice, FB_VOICE_EVENT_FRAME_QUEUED, session_id);
                    rc = FB_VOICE_OK;
                }
            }
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

bool fb_voice_pop_frame(fb_voice_t *voice, fb_voice_frame_t *out) {
    if (!voice || !out) return false;
    VOICE_LOCK(voice);
    bool ok = false;
    if (voice->q_count > 0) {
        *out = voice->queue[voice->q_head];
        memset(&voice->queue[voice->q_head], 0, sizeof(voice->queue[0]));
        voice->q_head = (voice->q_head + 1) % FB_VOICE_QUEUE_FRAMES;
        voice->q_count--;
        voice->queued_samples -= out->count;
        voice->frames_popped++;
        ok = true;
    }
    VOICE_UNLOCK_FLUSH(voice);
    return ok;
}

fb_voice_result_t fb_voice_request_submitted(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_THINKING) rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        if (!voice->submitted) {
            voice->submitted = true;
            emitq(voice, FB_VOICE_EVENT_REQUEST_SUBMITTED, sid);
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_response_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_THINKING || !voice->submitted)
        rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        voice->state = FB_VOICE_SPEAKING;
        voice->level = 0.0f;
        voice->last_was_interrupted = false;
        emitq(voice, FB_VOICE_EVENT_RESPONSE_STARTED, sid);
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_playback_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_SPEAKING) rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        if (!voice->playing) {
            voice->playing = true;
            emitq(voice, FB_VOICE_EVENT_PLAYBACK_STARTED, sid);
        }
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_playback_completed(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state != FB_VOICE_SPEAKING || !voice->playing) {
        /* Response audio merely buffered != playback. Completion is an
         * acknowledgement from the audio task AFTER real playback. */
        rc = FB_VOICE_ERR_WRONG_STATE;
    } else if (!session_ok(voice, sid)) {
        rc = FB_VOICE_ERR_STALE_SESSION;
    } else {
        rc = FB_VOICE_OK;
        emitq(voice, FB_VOICE_EVENT_PLAYBACK_COMPLETED, sid);
        clear_turn(voice);
        voice->state = FB_VOICE_IDLE;
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

static bool interrupt_locked(fb_voice_t *voice) {
    voice->interruptions++;
    voice->last_was_interrupted = true;
    voice->playing = false;
    emitq(voice, FB_VOICE_EVENT_PLAYBACK_INTERRUPTED, voice->session_id);
    clear_turn(voice);
    voice->state = FB_VOICE_IDLE;
    return true;
}

bool fb_voice_interrupt_playback(fb_voice_t *voice) {
    if (!voice) return false;
    VOICE_LOCK(voice);
    bool ok = voice->state == FB_VOICE_SPEAKING &&
              interrupt_locked(voice);
    VOICE_UNLOCK_FLUSH(voice);
    return ok;
}

bool fb_voice_interrupt_playback_for(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return false;
    VOICE_LOCK(voice);
    bool ok = voice->state == FB_VOICE_SPEAKING &&
              session_ok(voice, sid) && interrupt_locked(voice);
    VOICE_UNLOCK_FLUSH(voice);
    return ok;
}

fb_voice_result_t fb_voice_fail(fb_voice_t *voice, uint32_t sid,
                                fb_voice_error_t error) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state == FB_VOICE_IDLE || voice->state == FB_VOICE_ERROR)
        rc = FB_VOICE_ERR_WRONG_STATE;
    else if (!session_ok(voice, sid)) rc = FB_VOICE_ERR_STALE_SESSION;
    else {
        rc = FB_VOICE_OK;
        voice->last_error = error;
        voice->state = FB_VOICE_ERROR;
        voice->capturing = false;
        voice->playing = false;
        voice->level = 0.0f;
        free_queued(voice); /* ownership never leaks on failure */
        emitq(voice, FB_VOICE_EVENT_FAILED, sid);
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

fb_voice_result_t fb_voice_cancel_for(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    VOICE_LOCK(voice);
    fb_voice_result_t rc;
    if (voice->state == FB_VOICE_IDLE) {
        rc = FB_VOICE_OK; /* already idle: idempotent */
    } else if (!session_ok(voice, sid)) {
        rc = FB_VOICE_ERR_STALE_SESSION;
    } else {
        rc = FB_VOICE_OK;
        uint32_t old = voice->session_id;
        clear_turn(voice);
        voice->state = FB_VOICE_IDLE;
        voice->last_error = FB_VOICE_ERR_CANCELLED;
        emitq(voice, FB_VOICE_EVENT_CANCELLED, old);
    }
    VOICE_UNLOCK_FLUSH(voice);
    return rc;
}

void fb_voice_cancel(fb_voice_t *voice) {
    if (!voice) return;
    VOICE_LOCK(voice);
    if (voice->state != FB_VOICE_IDLE) {
        uint32_t old = voice->session_id;
        clear_turn(voice);
        voice->state = FB_VOICE_IDLE;
        voice->last_error = FB_VOICE_ERR_CANCELLED;
        emitq(voice, FB_VOICE_EVENT_CANCELLED, old);
    }
    VOICE_UNLOCK_FLUSH(voice);
}

void fb_voice_reset(fb_voice_t *voice) {
    if (!voice) return;
    VOICE_LOCK(voice);
    if (voice->state == FB_VOICE_ERROR) {
        clear_turn(voice);
        voice->state = FB_VOICE_IDLE;
        voice->last_error = FB_VOICE_ERR_NONE;
    }
    VOICE_UNLOCK_FLUSH(voice);
}

void fb_voice_update(fb_voice_t *voice, uint32_t dt_ms, float audio_level) {
    (void)dt_ms; /* levels only; no transitions, no capture accounting */
    if (!voice) return;
    VOICE_LOCK(voice);
    if (voice->state == FB_VOICE_LISTENING ||
        voice->state == FB_VOICE_SPEAKING)
        voice->level = clamp01(audio_level);
    else
        voice->level = 0.0f;
    VOICE_UNLOCK_FLUSH(voice);
}

uint32_t fb_voice_session_id(const fb_voice_t *voice) {
    if (!voice) return 0;
    fb_voice_t *v = (fb_voice_t *)voice; /* lock hooks need non-const */
    VOICE_LOCK(v);
    uint32_t sid = v->session_id;
    VOICE_UNLOCK_FLUSH(v);
    return sid;
}

uint32_t fb_voice_captured_ms(const fb_voice_t *voice) {
    if (!voice) return 0;
    fb_voice_t *v = (fb_voice_t *)voice;
    VOICE_LOCK(v);
    uint32_t ms =
        (uint32_t)(v->samples_captured * 1000ULL / FB_VOICE_SAMPLE_RATE_HZ);
    VOICE_UNLOCK_FLUSH(v);
    return ms;
}

size_t fb_voice_queued_frames(const fb_voice_t *voice) {
    if (!voice) return 0;
    fb_voice_t *v = (fb_voice_t *)voice;
    VOICE_LOCK(v);
    size_t n = v->q_count;
    VOICE_UNLOCK_FLUSH(v);
    return n;
}

float fb_voice_level(const fb_voice_t *voice) {
    if (!voice) return 0.0f;
    fb_voice_t *v = (fb_voice_t *)voice;
    VOICE_LOCK(v);
    float lvl = v->level;
    VOICE_UNLOCK_FLUSH(v);
    return lvl;
}

const char *fb_voice_state_name(fb_voice_state_t state) {
    switch (state) {
        case FB_VOICE_IDLE: return "idle";
        case FB_VOICE_LISTENING: return "listening";
        case FB_VOICE_THINKING: return "thinking";
        case FB_VOICE_SPEAKING: return "speaking";
        case FB_VOICE_ERROR: return "error";
        default: return "unknown";
    }
}
