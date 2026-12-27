/*
 * Host edge-case tests for the shared core (face/render/voice/hal_mock):
 * fault injection and boundary behaviour the happy-path suites do not
 * cover. Each group documents the contract it pins:
 *  - face: dt=0 is a no-op in time, huge dt settles (clamped smoothing),
 *    blink ends, invalid configs fall back, unterminated names rejected.
 *  - render: NULL/empty/tiny/oversized framebuffers never crash;
 *    out-of-range params are clamped to the panel.
 *  - voice: double PTT-begin while listening keeps capture (no silent
 *    data loss), cancelled/empty captures, huge-dt single transition,
 *    level clamping (negative/NaN/Inf audio), PCM -32768 full-scale.
 *  - hal: flush rectangles must be inside the panel, battery clamps,
 *    partial reads drain exactly, re-queued capture replaces pending.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/face.h"
#include "flowbot/hal.h"
#include "flowbot/render.h"
#include "flowbot/voice.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static void run(fb_face_t *f, uint32_t total_ms, uint32_t step, float audio) {
    for (uint32_t t = 0; t < total_ms; t += step) fb_face_update(f, step, audio);
}

static void test_face_edges(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    fb_face_set_state(&f, FB_STATE_THINKING);
    uint64_t t_before = f.time_ms;
    /* dt=0 must not advance engine time, but a blink dip already in
     * progress stays finite and params stay in range. */
    fb_face_update(&f, 0, 1.0f);
    CHECK(f.time_ms == t_before, "face dt=0 does not advance time");
    CHECK(isfinite(f.params.eye_openness), "face dt=0 params finite");

    /* audio extremes: NaN/Inf/negative/huge all clamped, never poison. */
    static const float levels[] = {NAN, INFINITY, -INFINITY, -100.0f, 1e30f, 0.0f, 1.0f};
    for (unsigned i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
        fb_face_update(&f, 16, levels[i]);
        CHECK(isfinite(f.audio_smoothed) && f.audio_smoothed >= 0.0f &&
                  f.audio_smoothed <= 1.0f,
              "extreme audio level clamped finite 0..1");
        CHECK(isfinite(f.params.mouth_open), "mouth finite at extreme audio");
    }

    /* Huge single dt: smoothing saturates (alpha->1), state settles to
     * target instead of overshooting/oscillating. */
    fb_face_t g;
    fb_face_init(&g, NULL);
    fb_face_set_state(&g, FB_STATE_SUCCESS);
    fb_face_update(&g, 1000000u, 0.0f);
    CHECK(g.params.mouth_curve > 0.8f, "huge dt settles to success smile");
    CHECK(g.params.mouth_curve <= 1.0f, "huge dt does not overshoot curve");
    CHECK(g.params.eye_open_effective >= 0.0f &&
              g.params.eye_open_effective <= 1.0f,
          "huge dt openness in range");
    CHECK(g.time_ms == 1000000ull, "huge dt advances time exactly once");

    /* dt sequence that crosses a blink boundary in one step: blink
     * factor returns to 1 and the next blink is rescheduled. */
    fb_config_t c;
    fb_config_default(&c);
    fb_face_t h;
    fb_face_init(&h, &c);
    for (int i = 0; i < 40; i++) fb_face_update(&h, 100, 0.0f); /* 4 s */
    CHECK(h.blink_next_ms > h.time_ms || h.blink_active,
          "blink reschedules into the future");
    (void)c;

    /* Config validation boundaries (enforced range 0.5..2.0, finite). */
    fb_config_t v;
    fb_config_default(&v);
    v.eye_size = 0.5f; v.eye_spacing = 2.0f;
    CHECK(fb_config_validate(&v), "boundary 0.5/2.0 config valid");
    v.eye_size = 0.49f;
    CHECK(!fb_config_validate(&v), "eye_size below range rejected");
    fb_config_default(&v); v.eye_spacing = INFINITY;
    CHECK(!fb_config_validate(&v), "infinite spacing rejected");
    fb_config_default(&v); v.eye_size = -INFINITY;
    CHECK(!fb_config_validate(&v), "-inf size rejected");
    /* Unterminated name (all 32 bytes used) must be rejected: %s users
     * would otherwise read past the field. */
    fb_config_default(&v);
    memset(v.name, 'A', sizeof(v.name));
    CHECK(!fb_config_validate(&v), "unterminated name rejected");
    v.name[sizeof(v.name) - 1] = '\0';
    CHECK(fb_config_validate(&v), "31-char terminated name accepted");
    fb_face_init(&h, &v);
    CHECK(h.config.name[31] == '\0', "face copy keeps terminated name");

    /* Invalid-state spam: set_state to garbage repeatedly is safe. */
    fb_face_init(&h, NULL);
    for (int i = -3; i < 12; i++) fb_face_set_state(&h, (fb_state_t)i);
    CHECK(fb_face_state(&h) == FB_STATE_IDLE,
          "invalid state sequence ends at idle fallback");
    run(&h, 500, 16, 0.0f);
    CHECK(isfinite(h.params.eye_openness), "finite after invalid spam");
}

static void test_render_edges(void) {
    fb_framebuffer_t fb;
    CHECK(!fb_framebuffer_init(NULL, 10, 10), "NULL fb rejected");
    CHECK(!fb_framebuffer_init(&fb, 0, 10), "zero width rejected");
    CHECK(!fb_framebuffer_init(&fb, 10, -5), "negative height rejected");
    CHECK(!fb_framebuffer_init(&fb, 100000, 100000),
          "absurd size rejected before overflow");
    memset(&fb, 0, sizeof(fb));
    fb_framebuffer_free(&fb); /* free of never-inited: safe */
    fb_framebuffer_free(NULL);

    fb_face_t f;
    fb_face_init(&f, NULL);
    fb_render_face(NULL, &f.params, &f.config);
    fb_framebuffer_t tiny;
    CHECK(fb_framebuffer_init(&tiny, 1, 1), "1x1 framebuffer allocs");
    fb_render_face(&tiny, &f.params, &f.config); /* must not draw OOB */
    CHECK(tiny.pixels != NULL, "1x1 render survives");
    fb_fb_fill_rect(&tiny, -10, -10, 50, 50, 1, 2, 3);
    fb_fb_set_pixel(&tiny, 9999, 9999, 1, 2, 3);
    fb_render_face(&tiny, NULL, NULL);
    fb_render_face(&tiny, &f.params, NULL);
    fb_framebuffer_free(&tiny);

    /* Zeroed (all-zero) params: legacy fallback draws a smile face. */
    fb_framebuffer_t fb2;
    CHECK(fb_framebuffer_init(&fb2, 120, 90), "small fb allocs");
    fb_face_params_t zero;
    memset(&zero, 0, sizeof(zero));
    fb_render_face(&fb2, &zero, &f.config);
    long non_bg = 0;
    const uint8_t *bg = fb2.pixels;
    for (int i = 0; i < fb2.width * fb2.height; i++) {
        const uint8_t *px = fb2.pixels + (size_t)i * 3;
        if (abs(px[0] - bg[0]) + abs(px[1] - bg[1]) + abs(px[2] - bg[2]) > 30)
            non_bg++;
    }
    CHECK(non_bg > 50, "all-zero params still draw fallback face");
    /* Wild params (NaN/Inf/huge) must not crash or hang: weights clamp. */
    fb_face_params_t wild = zero;
    wild.eye_pill = NAN; wild.eye_arc = INFINITY; wild.mouth_wave_w = 1e30f;
    wild.gaze_x = 1e30f; wild.head_tilt = -42.0f; wild.mouth_open = NAN;
    fb_render_face(&fb2, &wild, &f.config);
    CHECK(1, "wild params render completed (no crash)");
    fb_framebuffer_free(&fb2);
}

static void test_voice_edges(void) {
    /* Event-driven machine (Review 02): update() = levels only. */
    fb_voice_t v;
    fb_voice_init(&v);
    static int16_t buf100[1600];
    for (int i = 0; i < 1600; i++) buf100[i] = 8000;
    CHECK(fb_voice_ptt_begin(&v, 5) == FB_VOICE_OK, "begin listening");
    fb_voice_capture_started(&v, 5);
    CHECK(fb_voice_feed_pcm(&v, 5, buf100, 1600) == FB_VOICE_OK, "feed 100 ms");
    fb_voice_update(&v, 1000, 0.5f);
    CHECK(fb_voice_captured_ms(&v) == 100,
          "duration from samples, update() adds nothing");
    /* Double PTT-begin while LISTENING (same session) keeps capture. */
    CHECK(fb_voice_ptt_begin(&v, 5) == FB_VOICE_OK && v.state == FB_VOICE_LISTENING,
          "same-session double begin stays listening");
    CHECK(v.samples_captured == 1600, "double begin keeps captured audio");
    CHECK(fb_voice_ptt_begin(&v, 6) == FB_VOICE_ERR_STALE_SESSION,
          "other-session begin rejected while listening");
    /* PTT-end twice: second is a clean rejection, state unchanged. */
    CHECK(fb_voice_ptt_end(&v, 5) == FB_VOICE_OK && v.state == FB_VOICE_THINKING,
          "release -> thinking");
    CHECK(fb_voice_ptt_end(&v, 5) == FB_VOICE_ERR_WRONG_STATE &&
              v.state == FB_VOICE_THINKING,
          "second release rejected, still thinking");
    /* Huge dt in THINKING transitions NOWHERE (no timers). */
    fb_voice_update(&v, 0xFFFFFFF0u, 0.0f);
    CHECK(v.state == FB_VOICE_THINKING, "huge dt in thinking: no transition");

    /* Level extremes via update are clamped (needs LISTENING/SPEAKING). */
    fb_voice_init(&v);
    fb_voice_ptt_begin(&v, 1);
    fb_voice_update(&v, 20, NAN);
    CHECK(fb_voice_level(&v) == 0.0f, "NaN level -> 0");
    fb_voice_update(&v, 20, INFINITY);
    CHECK(fb_voice_level(&v) == 1.0f, "Inf level clamped to 1");
    fb_voice_update(&v, 20, -5.0f);
    CHECK(fb_voice_level(&v) == 0.0f, "negative level clamped to 0");
    fb_voice_cancel(&v);

    /* Full-scale PCM both polarities, incl. INT16_MIN (-32768 -> 1.0). */
    fb_voice_ptt_begin(&v, 2);
    fb_voice_capture_started(&v, 2);
    int16_t one[1] = {(int16_t)-32768};
    CHECK(fb_voice_feed_pcm(&v, 2, one, 1) == FB_VOICE_OK, "feed INT16_MIN");
    CHECK(v.peak_level > 0.99f && v.peak_level <= 1.0f,
          "INT16_MIN reads as full scale");
    one[0] = 32767;
    CHECK(fb_voice_feed_pcm(&v, 2, one, 1) == FB_VOICE_OK, "feed INT16_MAX");
    CHECK(v.samples_captured == 2, "single-sample feeds counted");
    CHECK(fb_voice_feed_pcm(&v, 2, NULL, 0) == FB_VOICE_OK,
          "zero-length NULL feed ok");
    fb_voice_cancel(&v);
    /* Sub-frame capture: 100 samples = 6 ms authoritative. */
    fb_voice_ptt_begin(&v, 3);
    fb_voice_capture_started(&v, 3);
    static int16_t small[100];
    for (int i = 0; i < 100; i++) small[i] = 1000;
    fb_voice_feed_pcm(&v, 3, small, 100);
    CHECK(fb_voice_captured_ms(&v) == 6, "sub-frame capture: ms=6 from samples");
    CHECK(fb_voice_ptt_end(&v, 3) == FB_VOICE_OK && v.state == FB_VOICE_THINKING,
          "sub-frame capture releases to thinking");
    /* Cancel during SPEAKING clears levels but keeps interruption count. */
    fb_voice_request_submitted(&v, 3);
    fb_voice_response_started(&v, 3);
    CHECK(v.state == FB_VOICE_SPEAKING, "reached speaking for cancel test");
    fb_voice_cancel(&v);
    CHECK(v.state == FB_VOICE_IDLE && v.level == 0.0f && v.peak_level == 0.0f,
          "cancel clears playback levels");
}

static void test_hal_edges(void) {
    fb_hal_t hal;
    fb_hal_mock_state_t st;
    CHECK(fb_hal_mock_create(&hal, &st, 320, 240) == FB_HAL_OK, "hal create");
    uint16_t px[16];
    for (int i = 0; i < 16; i++) px[i] = (uint16_t)i;
    /* Flushes outside the panel are rejected and not counted. */
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 0, 0, 321, 1, px) ==
              FB_HAL_ERR_INVALID,
          "over-wide flush rejected");
    CHECK(hal.display.flush_rgb565(hal.display.ctx, -1, 0, 4, 4, px) ==
              FB_HAL_ERR_INVALID,
          "negative-origin flush rejected");
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 0, 239, 4, 2, px) ==
              FB_HAL_ERR_INVALID,
          "over-tall flush rejected");
    CHECK(st.flush_calls == 0, "rejected flushes not counted");
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 316, 236, 4, 4, px) ==
              FB_HAL_OK && st.flush_calls == 1,
          "edge-fitting flush accepted");
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 0, 0, 4, 4, NULL) ==
              FB_HAL_ERR_INVALID,
          "NULL pixels rejected");
    /* NULL device fn pointers must be the caller's guard, but ctx NULL
     * through the table is rejected cleanly. */
    CHECK(hal.display.flush_rgb565(NULL, 0, 0, 4, 4, px) == FB_HAL_ERR_INVALID,
          "NULL ctx flush rejected");
    CHECK(hal.touch.read(hal.touch.ctx, NULL, NULL, NULL) == FB_HAL_ERR_INVALID,
          "NULL touch outs rejected");

    /* Battery: stored out-of-range is clamped at the source. */
    st.battery_percent = 250;
    int batt = -1;
    CHECK(hal.power.battery_percent(hal.power.ctx, &batt) == FB_HAL_OK && batt == 100,
          "battery >100 clamped to 100");

    /* Partial reads drain exactly; re-queue replaces pending capture. */
    static int16_t a[10], b[4];
    for (int i = 0; i < 10; i++) a[i] = (int16_t)(i + 1);
    for (int i = 0; i < 4; i++) b[i] = (int16_t)(900 + i);
    int16_t buf[10];
    size_t n = 0;
    fb_hal_mock_queue_capture(&st, a, 10);
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 4, &n) == FB_HAL_OK && n == 4 &&
              buf[3] == 4,
          "partial read drains head");
    fb_hal_mock_queue_capture(&st, b, 4); /* replaces unread a[4..9] */
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 10, &n) == FB_HAL_OK && n == 4 &&
              buf[0] == 900,
          "re-queue replaces pending capture");
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 10, &n) == FB_HAL_OK && n == 0,
          "drained queue reads 0 frames, level 0");
    float lvl = -1.0f;
    hal.audio.level(hal.audio.ctx, &lvl);
    CHECK(lvl == 0.0f, "empty read level is 0");
    CHECK(hal.audio.read_pcm(hal.audio.ctx, NULL, 4, &n) == FB_HAL_ERR_INVALID,
          "NULL read buffer rejected");
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 4, NULL) == FB_HAL_ERR_INVALID,
          "NULL frames_out rejected");
    CHECK(hal.audio.write_pcm(hal.audio.ctx, NULL, 0) == FB_HAL_OK,
          "zero-frame write with NULL ok");
    CHECK(hal.audio.write_pcm(hal.audio.ctx, NULL, 5) == FB_HAL_ERR_INVALID,
          "NULL write with frames rejected");
    CHECK(fb_hal_mock_queue_capture(&st, NULL, 3) == FB_HAL_ERR_INVALID,
          "queue NULL with frames rejected");
    CHECK(fb_hal_mock_queue_capture(&st, NULL, 0) == FB_HAL_OK,
          "queue NULL zero frames ok");
    CHECK(fb_hal_mock_queue_capture(NULL, a, 3) == FB_HAL_ERR_INVALID,
          "queue into NULL state rejected");
    fb_hal_mock_reset(NULL);          /* safe no-ops */
    fb_hal_mock_set_touch(NULL, 1, 2, true);
    CHECK(1, "NULL mock helpers survive");

    /* Touch coordinates are passed through verbatim (panel mapping is
     * the real driver's job, not the mock's). */
    fb_hal_mock_set_touch(&st, -5, 9999, false);
    int x = 0, y = 0;
    bool pr = true;
    CHECK(hal.touch.read(hal.touch.ctx, &x, &y, &pr) == FB_HAL_OK && x == -5 &&
              y == 9999 && !pr,
          "touch passthrough verbatim");

    /* Different logical geometry is honoured by info(). */
    fb_hal_t small;
    fb_hal_mock_state_t sst;
    fb_hal_mock_create(&small, &sst, 240, 320);
    fb_display_info_t info;
    small.display.info(small.display.ctx, &info);
    CHECK(info.width == 240 && info.height == 320, "portrait geometry honoured");
    CHECK(small.display.flush_rgb565(small.display.ctx, 0, 0, 320, 240, px) ==
              FB_HAL_ERR_INVALID,
          "landscape rect rejected on portrait panel");
}

int main(void) {
    test_face_edges();
    test_render_edges();
    test_voice_edges();
    test_hal_edges();
    printf("edge: %d checks, %d failures\n", checks, failures);
    if (failures == 0) printf("ALL EDGE TESTS PASSED\n");
    return failures ? 1 : 0;
}
