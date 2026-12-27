#include "flowbot/voice.h"

#include <math.h>

#include <stdlib.h>

static float clamp01(float v) {
    if (!(v >= 0.0f)) return 0.0f; /* also catches NaN */
    return v > 1.0f ? 1.0f : v;
}

void fb_voice_init(fb_voice_t *voice) {
    if (!voice) return;
    voice->state = FB_VOICE_IDLE;
    voice->thinking_ms = 1200;
    voice->speaking_ms = 2500;
    voice->elapsed_ms = 0;
    voice->captured_ms = 0;
    voice->frames = 0;
    voice->samples_captured = 0;
    voice->level = 0.0f;
    voice->peak_level = 0.0f;
    voice->interruptions = 0;
    voice->last_was_interrupted = false;
}

bool fb_voice_ptt_begin(fb_voice_t *voice) {
    if (!voice) return false;
    if (voice->state == FB_VOICE_SPEAKING) {
        voice->interruptions++;
        voice->last_was_interrupted = true;
    }
    if (voice->state == FB_VOICE_LISTENING) return true;
    voice->state = FB_VOICE_LISTENING;
    voice->elapsed_ms = 0;
    voice->captured_ms = 0;
    voice->frames = 0;
    voice->samples_captured = 0;
    voice->level = 0.0f;
    voice->peak_level = 0.0f;
    return true;
}

bool fb_voice_ptt_end(fb_voice_t *voice) {
    if (!voice || voice->state != FB_VOICE_LISTENING) return false;
    voice->elapsed_ms = 0;
    voice->level = 0.0f;
    voice->state = (voice->captured_ms > 0 || voice->samples_captured > 0)
                       ? FB_VOICE_THINKING
                       : FB_VOICE_IDLE;
    return true;
}

bool fb_voice_feed_pcm(fb_voice_t *voice, const int16_t *samples, size_t count) {
    if (!voice || voice->state != FB_VOICE_LISTENING) return false;
    if (count == 0) return true;
    if (!samples) return false;
    float peak = 0.0f;
    for (size_t i = 0; i < count; i++) {
        float a = fabsf((float)samples[i]) / 32768.0f;
        if (a > peak) peak = a;
    }
    voice->samples_captured += count;
    voice->captured_ms =
        (uint32_t)(voice->samples_captured * 1000ULL / FB_VOICE_SAMPLE_RATE_HZ);
    voice->frames = voice->captured_ms / FB_VOICE_FRAME_MS;
    voice->level = peak > voice->level * 0.85f ? peak : voice->level * 0.85f;
    if (peak > voice->peak_level) voice->peak_level = peak;
    return true;
}

void fb_voice_update(fb_voice_t *voice, uint32_t dt_ms, float audio_level) {
    if (!voice || dt_ms == 0) return;
    float level = clamp01(audio_level);
    switch (voice->state) {
        case FB_VOICE_LISTENING:
            voice->captured_ms += dt_ms;
            voice->frames = voice->captured_ms / FB_VOICE_FRAME_MS;
            voice->samples_captured =
                (uint64_t)voice->captured_ms * FB_VOICE_SAMPLE_RATE_HZ / 1000ULL;
            voice->level = level;
            if (level > voice->peak_level) voice->peak_level = level;
            break;
        case FB_VOICE_THINKING:
            voice->elapsed_ms += dt_ms;
            if (voice->elapsed_ms >= voice->thinking_ms) {
                voice->state = FB_VOICE_SPEAKING;
                voice->elapsed_ms = 0;
                voice->level = 0.0f;
                voice->last_was_interrupted = false;
            }
            break;
        case FB_VOICE_SPEAKING:
            voice->elapsed_ms += dt_ms;
            voice->level = level;
            if (voice->elapsed_ms >= voice->speaking_ms) {
                voice->state = FB_VOICE_IDLE;
                voice->elapsed_ms = 0;
                voice->level = 0.0f;
            }
            break;
        case FB_VOICE_IDLE:
        default:
            break;
    }
}

bool fb_voice_interrupt_playback(fb_voice_t *voice) {
    if (!voice || voice->state != FB_VOICE_SPEAKING) return false;
    voice->interruptions++;
    voice->last_was_interrupted = true;
    voice->state = FB_VOICE_IDLE;
    voice->elapsed_ms = 0;
    voice->level = 0.0f;
    return true;
}

void fb_voice_cancel(fb_voice_t *voice) {
    if (!voice) return;
    voice->state = FB_VOICE_IDLE;
    voice->elapsed_ms = 0;
    voice->captured_ms = 0;
    voice->frames = 0;
    voice->samples_captured = 0;
    voice->level = 0.0f;
    voice->peak_level = 0.0f;
}

uint32_t fb_voice_captured_ms(const fb_voice_t *voice) {
    return voice ? voice->captured_ms : 0;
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
        default: return "unknown";
    }
}
