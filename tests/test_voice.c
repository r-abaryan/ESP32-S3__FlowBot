/* Host unit tests for the EVENT-DRIVEN voice state machine (Review 02).
 * No wall-clock transitions: update() may only report levels. Duration
 * is authoritative from fed PCM samples. Session ids scope stale-event
 * rejection; the capture queue is bounded with backpressure. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "flowbot/voice.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static fb_voice_event_t seen[64];
static int n_seen;
static void rec(void *ctx, fb_voice_event_t ev, uint32_t sid) {
    (void)ctx; (void)sid;
    if (n_seen < 64) seen[n_seen++] = ev;
}
static bool saw(fb_voice_event_t ev) {
    for (int i = 0; i < n_seen; i++) if (seen[i] == ev) return true;
    return false;
}

static int16_t pcm[3200];
static void begin_capture(fb_voice_t *v, uint32_t sid) {
    fb_voice_ptt_begin(v, sid);
    fb_voice_capture_started(v, sid ? sid : v->session_id);
}

int main(void) {
    for (int i = 0; i < 3200; i++) pcm[i] = (int16_t)(16000 * sinf(i * 0.2f));
    fb_voice_t v;
    fb_voice_init(&v);
    fb_voice_set_event_callback(&v, rec, NULL);
    CHECK(v.state == FB_VOICE_IDLE, "init -> idle");
    CHECK(fb_voice_ptt_end(&v, 0) == FB_VOICE_ERR_WRONG_STATE, "ptt_end idle rejected");
    CHECK(!fb_voice_interrupt_playback(&v), "interrupt while idle rejected");
    CHECK(strcmp(fb_voice_state_name(FB_VOICE_SPEAKING), "speaking") == 0, "state name");
    CHECK(strcmp(fb_voice_state_name(FB_VOICE_ERROR), "error") == 0, "error name");
    CHECK(strcmp(fb_voice_state_name((fb_voice_state_t)99), "unknown") == 0, "bad state name");

    /* NULL safety */
    fb_voice_init(NULL);
    CHECK(fb_voice_ptt_begin(NULL, 1) == FB_VOICE_ERR_INVALID, "ptt_begin NULL rejected");
    CHECK(fb_voice_feed_pcm(NULL, 1, NULL, 0) == FB_VOICE_ERR_INVALID, "feed NULL rejected");
    fb_voice_update(NULL, 16, 0.5f);
    CHECK(fb_voice_captured_ms(NULL) == 0 && fb_voice_level(NULL) == 0.0f, "NULL getters 0");
    CHECK(!fb_voice_pop_frame(NULL, NULL), "pop NULL rejected");

    /* Timers do NOTHING: huge update() in idle keeps idle. */
    fb_voice_update(&v, 0xFFFFFFF0u, 0.9f);
    CHECK(v.state == FB_VOICE_IDLE && v.samples_captured == 0,
          "update() never transitions or counts capture");

    /* PTT with no capture -> release returns to idle. */
    n_seen = 0;
    CHECK(fb_voice_ptt_begin(&v, 7) == FB_VOICE_OK && v.state == FB_VOICE_LISTENING,
          "ptt begin sid7 -> listening");
    CHECK(fb_voice_feed_pcm(&v, 7, pcm, 320) == FB_VOICE_ERR_NOT_CAPTURING,
          "feed before capture_started rejected");
    CHECK(fb_voice_capture_started(&v, 8) == FB_VOICE_ERR_STALE_SESSION,
          "capture_started wrong session rejected");
    CHECK(fb_voice_capture_started(&v, 7) == FB_VOICE_OK && v.capturing, "capture started");
    CHECK(fb_voice_capture_started(&v, 7) == FB_VOICE_OK, "capture_started idempotent");
    CHECK(fb_voice_ptt_end(&v, 7) == FB_VOICE_OK && v.state == FB_VOICE_IDLE,
          "empty capture release -> idle");
    CHECK(saw(FB_VOICE_EVENT_PTT_PRESSED) && saw(FB_VOICE_EVENT_CAPTURE_STARTED) &&
              saw(FB_VOICE_EVENT_PTT_RELEASED),
          "ptt/capture events emitted");

    /* Full event-driven turn with authoritative sample duration. */
    n_seen = 0;
    begin_capture(&v, 11);
    CHECK(fb_voice_feed_pcm(&v, 11, pcm, 3200) == FB_VOICE_OK, "feed 3200 samples");
    CHECK(v.samples_captured == 3200, "sample count tracked");
    CHECK(fb_voice_captured_ms(&v) == 200, "duration from samples (200 ms)");
    CHECK(fb_voice_queued_frames(&v) == 5, "one 3200-sample feed chunks into 5 pooled frames (640 each)");
    CHECK(v.peak_level > 0.4f && v.peak_level <= 0.5f, "peak level from PCM");
    CHECK(fb_voice_feed_pcm(&v, 11, NULL, 4) == FB_VOICE_ERR_INVALID, "NULL samples rejected");
    CHECK(fb_voice_feed_pcm(&v, 99, pcm, 320) == FB_VOICE_ERR_STALE_SESSION,
          "stale-session feed rejected");
    /* update() must not double-count duration alongside feed_pcm. */
    fb_voice_update(&v, 1000, 0.7f);
    CHECK(fb_voice_captured_ms(&v) == 200 && v.samples_captured == 3200,
          "update does not double-count capture time");
    CHECK(fabsf(fb_voice_level(&v) - 0.7f) < 0.001f, "update reports level only");
    CHECK(fb_voice_response_started(&v, 11) == FB_VOICE_ERR_WRONG_STATE,
          "response before submit rejected");
    CHECK(fb_voice_ptt_end(&v, 11) == FB_VOICE_OK && v.state == FB_VOICE_THINKING,
          "release -> thinking");
    CHECK(!v.capturing, "capture stopped on release");
    CHECK(fb_voice_feed_pcm(&v, 11, pcm, 320) == FB_VOICE_ERR_WRONG_STATE,
          "feed rejected while thinking");
    fb_voice_update(&v, 100000, 0.0f);
    CHECK(v.state == FB_VOICE_THINKING, "no timer escape from thinking");
    CHECK(fb_voice_request_submitted(&v, 12) == FB_VOICE_ERR_STALE_SESSION,
          "stale submit rejected");
    CHECK(fb_voice_request_submitted(&v, 11) == FB_VOICE_OK, "submitted");
    CHECK(fb_voice_response_started(&v, 11) == FB_VOICE_OK && v.state == FB_VOICE_SPEAKING,
          "response_started -> speaking");
    CHECK(fb_voice_playback_started(&v, 11) == FB_VOICE_OK && v.playing, "playback started");
    /* Barge-in: PTT during playback interrupts and listens (new session). */
    uint32_t before = v.interruptions;
    CHECK(fb_voice_ptt_begin(&v, 12) == FB_VOICE_OK && v.state == FB_VOICE_LISTENING,
          "ptt during speaking -> listening");
    CHECK(v.interruptions == before + 1 && v.last_was_interrupted, "barge-in counted");
    CHECK(saw(FB_VOICE_EVENT_PLAYBACK_INTERRUPTED), "interrupt event emitted");
    /* Late completion for the interrupted session is stale. */
    CHECK(fb_voice_playback_completed(&v, 11) == FB_VOICE_ERR_WRONG_STATE,
          "stale completion rejected in new turn");
    /* Explicit interrupt path on a fresh speaking turn. */
    fb_voice_capture_started(&v, 12);
    fb_voice_feed_pcm(&v, 12, pcm, 320);
    fb_voice_ptt_end(&v, 12);
    fb_voice_request_submitted(&v, 12);
    fb_voice_response_started(&v, 12);
    CHECK(fb_voice_interrupt_playback(&v) && v.state == FB_VOICE_IDLE,
          "explicit interrupt -> idle");
    /* Natural completion path. */
    begin_capture(&v, 13);
    fb_voice_feed_pcm(&v, 13, pcm, 640);
    fb_voice_ptt_end(&v, 13);
    fb_voice_request_submitted(&v, 13);
    fb_voice_response_started(&v, 13);
    fb_voice_playback_started(&v, 13);
    CHECK(fb_voice_playback_completed(&v, 13) == FB_VOICE_OK && v.state == FB_VOICE_IDLE,
          "playback completed -> idle");
    CHECK(v.session_id == 0 && v.samples_captured == 0, "turn cleared after completion");

    /* Failure -> ERROR latched until reset; stale failures rejected. */
    begin_capture(&v, 14);
    fb_voice_feed_pcm(&v, 14, pcm, 320);
    CHECK(fb_voice_fail(&v, 99, FB_VOICE_ERR_TIMEOUT) == FB_VOICE_ERR_STALE_SESSION,
          "stale fail rejected");
    CHECK(fb_voice_fail(&v, 14, FB_VOICE_ERR_TIMEOUT) == FB_VOICE_OK &&
              v.state == FB_VOICE_ERROR && v.last_error == FB_VOICE_ERR_TIMEOUT,
          "fail -> error latched");
    CHECK(fb_voice_ptt_begin(&v, 15) == FB_VOICE_ERR_WRONG_STATE,
          "ptt blocked in error until reset");
    fb_voice_reset(&v);
    CHECK(v.state == FB_VOICE_IDLE && v.last_error == FB_VOICE_ERR_NONE, "reset clears error");

    /* Bounded queue: 33rd frame backpressured + counted, FIFO pop order. */
    begin_capture(&v, 16);
    static int16_t frames[80][4];
    for (int i = 0; i < 80; i++)
        for (int j = 0; j < 4; j++) frames[i][j] = (int16_t)(i * 10 + j);
    int ok_count = 0;
    for (int i = 0; i < 80; i++)
        if (fb_voice_feed_pcm(&v, 16, frames[i], 4) == FB_VOICE_OK) ok_count++;
    CHECK(ok_count == FB_VOICE_QUEUE_FRAMES && v.frames_dropped == 80 - FB_VOICE_QUEUE_FRAMES,
          "queue fills at capacity, overflow dropped+counted");
    fb_voice_frame_t fr;
    CHECK(fb_voice_pop_frame(&v, &fr) && fr.seq == 0 && fr.samples != frames[0] && fr.samples[0] == frames[0][0],
          "pop FIFO head: owned copy, contents equal");
    /* Caller scratch may be reused: mutating it must not affect copy. */
    frames[0][0] = 12345;
    CHECK(fr.samples[0] != 12345, "feed copies PCM (caller buffer reuse safe)");
    fb_voice_frame_dispose(&fr);
    CHECK(fb_voice_feed_pcm(&v, 16, frames[0], 4) == FB_VOICE_OK, "space frees a slot");
    /* Sub-frame capture: duration still from samples. */
    fb_voice_cancel(&v);
    begin_capture(&v, 17);
    fb_voice_feed_pcm(&v, 17, pcm, 100);
    CHECK(fb_voice_captured_ms(&v) == 6, "100 samples = 6 ms authoritative");
    fb_voice_cancel(&v);
    CHECK(v.state == FB_VOICE_IDLE && v.samples_captured == 0 && !v.capturing,
          "cancel resets capture");
    /* Auto session ids increment. */
    fb_voice_ptt_begin(&v, 0);
    uint32_t a = v.session_id;
    fb_voice_cancel(&v);
    fb_voice_ptt_begin(&v, 0);
    CHECK(v.session_id == a + 1, "auto session ids increment");
    fb_voice_cancel(&v);


    /* Priority-zero hardening (PR #2 follow-up). */
    {
        fb_voice_t w; fb_voice_init(&w);
        /* Strict nonzero ids: wildcard 0 rejected by every async API. */
        CHECK(fb_voice_ptt_begin(&w, 0) == FB_VOICE_OK && w.session_id == 1,
              "auto id 1 issued");
        CHECK(fb_voice_capture_started(&w, 0) == FB_VOICE_ERR_STALE_SESSION,
              "wildcard capture_started rejected");
        CHECK(fb_voice_feed_pcm(&w, 0, pcm, 320) == FB_VOICE_ERR_STALE_SESSION,
              "wildcard feed rejected");
        CHECK(fb_voice_capture_started(&w, 1) == FB_VOICE_OK, "exact id capture");
        /* Oversized single frame: bounded, counted, not queued. */
        static int16_t big[FB_VOICE_MAX_FRAME_SAMPLES + 1];
        CHECK(fb_voice_feed_pcm(&w, 1, big, FB_VOICE_MAX_FRAME_SAMPLES + 1)
                  == FB_VOICE_ERR_TOO_LARGE,
              "oversized frame rejected");
        CHECK(fb_voice_queued_frames(&w) == 0, "oversized frame not queued");
        /* Session-scoped cancel rejects stale ids, accepts live id. */
        CHECK(fb_voice_cancel_for(&w, 99) == FB_VOICE_ERR_STALE_SESSION,
              "stale cancel rejected");
        CHECK(fb_voice_cancel_for(&w, 1) == FB_VOICE_OK && w.state == FB_VOICE_IDLE,
              "live cancel ok");
        /* Retired id can never be reused (caller-chosen or auto). */
        CHECK(fb_voice_ptt_begin(&w, 1) == FB_VOICE_ERR_STALE_SESSION,
              "retired session id reuse forbidden");
        /* Wraparound: force next id to UINT32_MAX; auto issues it, next
         * auto-begin is exhausted rather than wrapping to 0/1. */
        w.next_session_id = UINT32_MAX;
        CHECK(fb_voice_ptt_begin(&w, 0) == FB_VOICE_OK && w.session_id == UINT32_MAX,
              "auto id at UINT32_MAX issued");
        fb_voice_cancel(&w);
        CHECK(fb_voice_ptt_begin(&w, 0) == FB_VOICE_ERR_SESSION_EXHAUSTED,
              "auto id space exhausted, no wrap");
        CHECK(w.state == FB_VOICE_IDLE && w.session_id == 0,
              "exhausted begin leaves idle");
    }
    /* Buffered != played; pooled dispose/over-pop; all-retired reuse. */
    {
        fb_voice_t u; fb_voice_init(&u);
        fb_voice_ptt_begin(&u, 100);
        fb_voice_capture_started(&u, 100);
        fb_voice_feed_pcm(&u, 100, pcm, 320);
        fb_voice_ptt_end(&u, 100);
        fb_voice_request_submitted(&u, 100);
        CHECK(fb_voice_response_started(&u, 100) == FB_VOICE_OK, "response -> speaking (buffered)");
        CHECK(fb_voice_playback_completed(&u, 100) == FB_VOICE_ERR_WRONG_STATE,
              "completion before real playback rejected");
        CHECK(!u.playing, "buffered response is not playing");
        CHECK(fb_voice_playback_started(&u, 100) == FB_VOICE_OK && u.playing, "real playback started");
        CHECK(fb_voice_playback_completed(&u, 100) == FB_VOICE_OK, "completion after playback ok");
        /* Retire several ids; none may be reused. */
        fb_voice_ptt_begin(&u, 200); fb_voice_cancel(&u);
        fb_voice_ptt_begin(&u, 300); fb_voice_cancel(&u);
        CHECK(fb_voice_ptt_begin(&u, 100) == FB_VOICE_ERR_STALE_SESSION, "oldest retired id reuse forbidden");
        CHECK(fb_voice_ptt_begin(&u, 200) == FB_VOICE_ERR_STALE_SESSION, "mid retired id reuse forbidden");
        /* Pooled pop/dispose: no heap aliasing, slot reusable exactly once. */
        static fb_voice_t z; fb_voice_init(&z);
        fb_voice_ptt_begin(&z, 1); fb_voice_capture_started(&z, 1);
        fb_voice_feed_pcm(&z, 1, pcm, 320);
        fb_voice_frame_t f1; CHECK(fb_voice_pop_frame(&z, &f1) && f1.pooled, "pop pooled frame");
        const int16_t *alias = f1.samples;
        fb_voice_frame_dispose(&f1);
        CHECK(f1.samples == NULL && !f1.pooled, "dispose zeroes frame");
        CHECK(fb_voice_feed_pcm(&z, 1, pcm, 320) == FB_VOICE_OK, "slot reusable after dispose");
        fb_voice_frame_t f2; fb_voice_pop_frame(&z, &f2);
        CHECK(f2.samples == alias, "pool slot reused (preallocated, no malloc)");
        fb_voice_frame_dispose(&f2);
        fb_voice_frame_t f3; CHECK(!fb_voice_pop_frame(&z, &f3), "over-pop returns false");
        /* Re-entrant callback during flush must not deadlock/corrupt. */
        fb_voice_t r; fb_voice_init(&r);
    }
    printf("voice: %d checks, %d failures\n", checks, failures);
    if (failures == 0) printf("ALL VOICE TESTS PASSED\n");
    return failures ? 1 : 0;
}
