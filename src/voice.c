/* Event-driven voice state machine — see include/flowbot/voice.h.
 * No timers, no OS calls: transitions happen only in the event APIs. */
#include "flowbot/voice.h"

#include <math.h>
#include <string.h>

static float clamp01(float v) {
    if (!(v >= 0.0f)) return 0.0f; /* also catches NaN */
    return v > 1.0f ? 1.0f : v;
}

static void emit(fb_voice_t *v, fb_voice_event_t ev) {
    if (v->on_event) v->on_event(v->event_ctx, ev, v->session_id);
}

static bool session_ok(const fb_voice_t *v, uint32_t session_id) {
    return session_id == 0 || session_id == v->session_id;
}

static void clear_turn(fb_voice_t *v) {
    v->session_id = 0;
    v->capturing = false;
    v->submitted = false;
    v->playing = false;
    v->samples_captured = 0;
    v->level = 0.0f;
    v->peak_level = 0.0f;
    v->q_head = 0;
    v->q_count = 0;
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
    voice->on_event = cb;
    voice->event_ctx = ctx;
}

fb_voice_result_t fb_voice_ptt_begin(fb_voice_t *voice, uint32_t session_id) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state == FB_VOICE_ERROR) return FB_VOICE_ERR_WRONG_STATE;
    if (voice->state == FB_VOICE_THINKING) return FB_VOICE_ERR_WRONG_STATE;
    if (voice->state == FB_VOICE_LISTENING) {
        return session_ok(voice, session_id) ? FB_VOICE_OK
                                             : FB_VOICE_ERR_STALE_SESSION;
    }
    if (voice->state == FB_VOICE_SPEAKING) { /* barge-in */
        voice->interruptions++;
        voice->last_was_interrupted = true;
        emit(voice, FB_VOICE_EVENT_PLAYBACK_INTERRUPTED);
        clear_turn(voice);
    }
    voice->state = FB_VOICE_LISTENING;
    voice->session_id = session_id ? session_id : voice->next_session_id++;
    if (voice->next_session_id == 0) voice->next_session_id = 1; /* wrap */
    if (session_id && session_id >= voice->next_session_id)
        voice->next_session_id = session_id + 1;
    voice->last_error = FB_VOICE_ERR_NONE;
    voice->last_was_interrupted = voice->interruptions > 0 &&
        voice->last_was_interrupted;
    emit(voice, FB_VOICE_EVENT_PTT_PRESSED);
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_ptt_end(fb_voice_t *voice, uint32_t session_id) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_LISTENING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, session_id)) return FB_VOICE_ERR_STALE_SESSION;
    if (voice->capturing) {
        voice->capturing = false;
        emit(voice, FB_VOICE_EVENT_CAPTURE_STOPPED);
    }
    emit(voice, FB_VOICE_EVENT_PTT_RELEASED);
    voice->level = 0.0f;
    if (voice->samples_captured > 0) {
        voice->state = FB_VOICE_THINKING;
    } else {
        clear_turn(voice);
        voice->state = FB_VOICE_IDLE;
    }
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_capture_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_LISTENING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    if (!voice->capturing) {
        voice->capturing = true;
        emit(voice, FB_VOICE_EVENT_CAPTURE_STARTED);
    }
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_capture_stopped(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_LISTENING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    if (voice->capturing) {
        voice->capturing = false;
        emit(voice, FB_VOICE_EVENT_CAPTURE_STOPPED);
    }
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_feed_pcm(fb_voice_t *voice, uint32_t session_id,
                                    const int16_t *samples, size_t count) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_LISTENING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, session_id)) return FB_VOICE_ERR_STALE_SESSION;
    if (!voice->capturing) return FB_VOICE_ERR_NOT_CAPTURING;
    if (count == 0) return FB_VOICE_OK;
    if (!samples) return FB_VOICE_ERR_INVALID;
    if (voice->q_count >= FB_VOICE_QUEUE_FRAMES) {
        voice->frames_dropped++;
        return FB_VOICE_ERR_QUEUE_FULL;
    }
    float peak = 0.0f;
    for (size_t i = 0; i < count; i++) {
        float a = fabsf((float)samples[i]) / 32768.0f;
        if (a > peak) peak = a;
    }
    size_t tail = (voice->q_head + voice->q_count) % FB_VOICE_QUEUE_FRAMES;
    voice->queue[tail] = (fb_voice_frame_t){
        .samples = samples, .count = count, .seq = voice->next_frame_seq++};
    voice->q_count++;
    voice->frames_fed++;
    voice->samples_captured += count; /* authoritative duration source */
    voice->level = peak > voice->level * 0.85f ? peak : voice->level * 0.85f;
    if (peak > voice->peak_level) voice->peak_level = peak;
    emit(voice, FB_VOICE_EVENT_FRAME_QUEUED);
    return FB_VOICE_OK;
}

bool fb_voice_pop_frame(fb_voice_t *voice, fb_voice_frame_t *out) {
    if (!voice || !out || voice->q_count == 0) return false;
    *out = voice->queue[voice->q_head];
    voice->q_head = (voice->q_head + 1) % FB_VOICE_QUEUE_FRAMES;
    voice->q_count--;
    voice->frames_popped++;
    return true;
}

fb_voice_result_t fb_voice_request_submitted(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_THINKING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    if (!voice->submitted) {
        voice->submitted = true;
        emit(voice, FB_VOICE_EVENT_REQUEST_SUBMITTED);
    }
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_response_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_THINKING || !voice->submitted)
        return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    voice->state = FB_VOICE_SPEAKING;
    voice->level = 0.0f;
    voice->last_was_interrupted = false;
    emit(voice, FB_VOICE_EVENT_RESPONSE_STARTED);
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_playback_started(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_SPEAKING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    if (!voice->playing) {
        voice->playing = true;
        emit(voice, FB_VOICE_EVENT_PLAYBACK_STARTED);
    }
    return FB_VOICE_OK;
}

fb_voice_result_t fb_voice_playback_completed(fb_voice_t *voice, uint32_t sid) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state != FB_VOICE_SPEAKING) return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    emit(voice, FB_VOICE_EVENT_PLAYBACK_COMPLETED);
    clear_turn(voice);
    voice->state = FB_VOICE_IDLE;
    return FB_VOICE_OK;
}

bool fb_voice_interrupt_playback(fb_voice_t *voice) {
    if (!voice || voice->state != FB_VOICE_SPEAKING) return false;
    voice->interruptions++;
    voice->last_was_interrupted = true;
    voice->playing = false;
    emit(voice, FB_VOICE_EVENT_PLAYBACK_INTERRUPTED);
    clear_turn(voice);
    voice->state = FB_VOICE_IDLE;
    return true;
}

fb_voice_result_t fb_voice_fail(fb_voice_t *voice, uint32_t sid,
                                fb_voice_error_t error) {
    if (!voice) return FB_VOICE_ERR_INVALID;
    if (voice->state == FB_VOICE_IDLE || voice->state == FB_VOICE_ERROR)
        return FB_VOICE_ERR_WRONG_STATE;
    if (!session_ok(voice, sid)) return FB_VOICE_ERR_STALE_SESSION;
    voice->last_error = error;
    voice->state = FB_VOICE_ERROR;
    voice->capturing = false;
    voice->playing = false;
    voice->level = 0.0f;
    emit(voice, FB_VOICE_EVENT_FAILED);
    return FB_VOICE_OK;
}

void fb_voice_cancel(fb_voice_t *voice) {
    if (!voice) return;
    uint32_t sid = voice->session_id;
    bool active = voice->state != FB_VOICE_IDLE;
    clear_turn(voice);
    voice->state = FB_VOICE_IDLE;
    voice->last_error = FB_VOICE_ERR_CANCELLED;
    if (active && voice->on_event) {
        /* clear_turn zeroed session_id; re-emit with the old id */
        voice->on_event(voice->event_ctx, FB_VOICE_EVENT_CANCELLED, sid);
    }
}

void fb_voice_reset(fb_voice_t *voice) {
    if (!voice || voice->state != FB_VOICE_ERROR) return;
    clear_turn(voice);
    voice->state = FB_VOICE_IDLE;
    voice->last_error = FB_VOICE_ERR_NONE;
}

void fb_voice_update(fb_voice_t *voice, uint32_t dt_ms, float audio_level) {
    (void)dt_ms; /* levels only; no transitions, no capture accounting */
    if (!voice) return;
    if (voice->state == FB_VOICE_LISTENING || voice->state == FB_VOICE_SPEAKING)
        voice->level = clamp01(audio_level);
    else
        voice->level = 0.0f;
}

uint32_t fb_voice_captured_ms(const fb_voice_t *voice) {
    if (!voice) return 0;
    return (uint32_t)(voice->samples_captured * 1000ULL / FB_VOICE_SAMPLE_RATE_HZ);
}

size_t fb_voice_queued_frames(const fb_voice_t *voice) {
    return voice ? voice->q_count : 0;
}

float fb_voice_level(const fb_voice_t *voice) {
    return voice ? voice->level : 0.0f;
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
