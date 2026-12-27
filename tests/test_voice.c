/* Host unit tests for the hardware-independent voice state machine. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "flowbot/voice.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL: %s\n", msg); } \
} while (0)

int main(void) {
    fb_voice_t v;
    fb_voice_init(&v);
    CHECK(v.state == FB_VOICE_IDLE, "init -> idle");
    CHECK(!fb_voice_ptt_end(&v), "ptt_end while idle rejected");
    CHECK(!fb_voice_interrupt_playback(&v), "interrupt while idle rejected");
    CHECK(strcmp(fb_voice_state_name(FB_VOICE_SPEAKING), "speaking") == 0, "state name");
    CHECK(strcmp(fb_voice_state_name((fb_voice_state_t)99), "unknown") == 0, "bad state name");

    /* NULL safety */
    fb_voice_init(NULL);
    CHECK(!fb_voice_ptt_begin(NULL), "ptt_begin NULL rejected");
    CHECK(!fb_voice_feed_pcm(NULL, NULL, 0), "feed NULL rejected");
    fb_voice_update(NULL, 16, 0.5f);
    CHECK(fb_voice_captured_ms(NULL) == 0 && fb_voice_level(NULL) == 0.0f, "NULL getters 0");

    /* Push-to-talk with no audio -> back to idle (nothing to send) */
    CHECK(fb_voice_ptt_begin(&v) && v.state == FB_VOICE_LISTENING, "ptt begin -> listening");
    CHECK(fb_voice_ptt_end(&v) && v.state == FB_VOICE_IDLE, "empty capture -> idle on release");

    /* Capture PCM: 3200 samples == 200 ms == 10 frames of 20 ms */
    static int16_t pcm[3200];
    for (int i = 0; i < 3200; i++) pcm[i] = (int16_t)(16000 * sinf(i * 0.2f));
    fb_voice_ptt_begin(&v);
    CHECK(fb_voice_feed_pcm(&v, pcm, 3200), "feed PCM while listening");
    CHECK(v.samples_captured == 3200, "sample count tracked");
    CHECK(v.captured_ms == 200, "duration derived from samples (200 ms)");
    CHECK(v.frames == 10, "20 ms frame count");
    CHECK(v.peak_level > 0.4f && v.peak_level <= 0.5f, "peak level from PCM");
    CHECK(!fb_voice_feed_pcm(&v, NULL, 4), "feed NULL samples rejected");

    v.thinking_ms = 100;
    v.speaking_ms = 200;
    CHECK(fb_voice_ptt_end(&v) && v.state == FB_VOICE_THINKING, "release -> thinking");
    CHECK(!fb_voice_feed_pcm(&v, pcm, 320), "feed rejected while thinking");
    fb_voice_update(&v, 99, 0.0f);
    CHECK(v.state == FB_VOICE_THINKING, "still thinking before thinking_ms");
    fb_voice_update(&v, 1, 0.0f);
    CHECK(v.state == FB_VOICE_SPEAKING, "thinking -> speaking at thinking_ms");

    /* Barge-in: PTT during playback interrupts and listens again */
    CHECK(fb_voice_ptt_begin(&v) && v.state == FB_VOICE_LISTENING, "ptt during speaking -> listening");
    CHECK(v.interruptions == 1 && v.last_was_interrupted, "barge-in counted");

    /* Level via update() while listening (simulator path, no PCM) */
    fb_voice_update(&v, 40, 0.7f);
    CHECK(v.captured_ms == 40 && v.frames == 2, "update() counts capture time/frames");
    CHECK(fabsf(fb_voice_level(&v) - 0.7f) < 0.001f, "level reported from update()");

    fb_voice_ptt_end(&v);
    fb_voice_update(&v, 100, 0.0f);
    CHECK(v.state == FB_VOICE_SPEAKING, "second turn -> speaking");
    CHECK(fb_voice_interrupt_playback(&v) && v.state == FB_VOICE_IDLE, "explicit interrupt -> idle");
    CHECK(v.interruptions == 2, "second interruption counted");

    /* Natural completion: speaking runs out -> idle */
    fb_voice_ptt_begin(&v);
    fb_voice_update(&v, 20, 0.5f);
    fb_voice_ptt_end(&v);
    fb_voice_update(&v, 100, 0.0f);
    fb_voice_update(&v, 200, 0.3f);
    CHECK(v.state == FB_VOICE_IDLE, "speaking completion -> idle");

    /* Cancel clears capture */
    fb_voice_ptt_begin(&v);
    fb_voice_update(&v, 500, 0.9f);
    fb_voice_cancel(&v);
    CHECK(v.state == FB_VOICE_IDLE && v.captured_ms == 0 && v.frames == 0, "cancel resets capture");

    printf("voice: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
