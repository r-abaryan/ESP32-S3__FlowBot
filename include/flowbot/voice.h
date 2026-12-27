/*
 * FlowBot voice interaction state machine (hardware-independent).
 *
 * Provisional format until the board/audio path is verified:
 * 16 kHz mono signed-16 PCM (see docs/API.md). This module owns push-to-talk
 * sequencing, capture buffering counters (frames/samples/duration), level
 * reporting and playback interruption. Real microphone/speaker I/O stays
 * behind the HAL (include/flowbot/hal.h); nothing here touches hardware.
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

typedef enum {
    FB_VOICE_IDLE = 0,
    FB_VOICE_LISTENING,
    FB_VOICE_THINKING,
    FB_VOICE_SPEAKING,
} fb_voice_state_t;

typedef struct {
    fb_voice_state_t state;
    uint32_t thinking_ms; /* THINKING -> SPEAKING after this long */
    uint32_t speaking_ms; /* SPEAKING -> IDLE after this long */
    uint32_t elapsed_ms;  /* time in current THINKING/SPEAKING state */
    uint32_t captured_ms;
    uint32_t frames; /* captured_ms / FB_VOICE_FRAME_MS */
    uint64_t samples_captured;
    float level;      /* latest smoothed level, 0..1 */
    float peak_level; /* peak since capture began, 0..1 */
    uint32_t interruptions; /* playback interruptions (barge-in) count */
    bool last_was_interrupted;
} fb_voice_t;

void fb_voice_init(fb_voice_t *voice);

/* Push-to-talk start. From SPEAKING this is a barge-in: playback is counted
 * as interrupted and capture starts immediately. Returns false on NULL. */
bool fb_voice_ptt_begin(fb_voice_t *voice);

/* Push-to-talk release. LISTENING -> THINKING if anything was captured,
 * otherwise back to IDLE. Returns false if not listening. */
bool fb_voice_ptt_end(fb_voice_t *voice);

/* Feed captured PCM16 mono samples (only meaningful while LISTENING).
 * Updates duration/frame counters and level/peak. */
bool fb_voice_feed_pcm(fb_voice_t *voice, const int16_t *samples, size_t count);

/* Advance timers by dt_ms. audio_level (0..1) drives level reporting while
 * listening/speaking when no explicit PCM is fed. */
void fb_voice_update(fb_voice_t *voice, uint32_t dt_ms, float audio_level);

/* Interrupt current playback (SPEAKING -> IDLE). True if it interrupted. */
bool fb_voice_interrupt_playback(fb_voice_t *voice);

/* Abort everything back to IDLE and clear capture stats. */
void fb_voice_cancel(fb_voice_t *voice);

uint32_t fb_voice_captured_ms(const fb_voice_t *voice);
float fb_voice_level(const fb_voice_t *voice);
const char *fb_voice_state_name(fb_voice_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_VOICE_H */
