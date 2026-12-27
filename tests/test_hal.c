/* Host tests for the HAL mock + voice-through-HAL path. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "flowbot/hal.h"
#include "flowbot/voice.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } } while (0)

int main(void) {
    fb_hal_t hal; fb_hal_mock_state_t st;
    CHECK(fb_hal_mock_create(&hal, &st, 0, 0) == FB_HAL_OK, "mock create ok");
    CHECK(fb_hal_mock_create(NULL, &st, 0, 0) == FB_HAL_ERR_INVALID, "NULL hal rejected");
    fb_display_info_t info;
    CHECK(hal.display.info(hal.display.ctx, &info) == FB_HAL_OK, "display info");
    CHECK(info.width == 320 && info.height == 240, "default 320x240 landscape");
    CHECK(info.color_depth_bpp == 16 && info.touch && info.partial_flush, "RGB565+touch+partial");
    uint16_t px[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 0, 0, 2, 2, px) == FB_HAL_OK, "flush ok");
    CHECK(st.flush_calls == 1 && st.flushed_pixels == 4, "flush counted");
    CHECK(hal.display.flush_rgb565(hal.display.ctx, 0, 0, 0, 2, px) == FB_HAL_ERR_INVALID, "empty flush rejected");
    CHECK(hal.display.set_backlight(hal.display.ctx, 50) == FB_HAL_OK && st.backlight_percent == 50, "backlight");

    int x = -1, y = -1; bool pressed = true;
    CHECK(hal.touch.read(hal.touch.ctx, &x, &y, &pressed) == FB_HAL_ERR_NO_DATA, "no touch = NO_DATA");
    fb_hal_mock_set_touch(&st, 12, 34, true);
    CHECK(hal.touch.read(hal.touch.ctx, &x, &y, &pressed) == FB_HAL_OK && x == 12 && y == 34 && pressed, "touch read");

    static int16_t pcm[320];
    for (int i = 0; i < 320; i++) pcm[i] = (int16_t)((i % 2) ? 16000 : -16000);
    CHECK(fb_hal_mock_queue_capture(&st, pcm, 320) == FB_HAL_OK, "queue capture");
    int16_t buf[320]; size_t n = 0;
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 320, &n) == FB_HAL_OK && n == 320, "read_pcm drains queue");
    CHECK(buf[1] == 16000, "pcm passthrough");
    float lvl = -1;
    CHECK(hal.audio.level(hal.audio.ctx, &lvl) == FB_HAL_OK && lvl > 0.4f && lvl <= 1.0f, "level from PCM");
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 320, &n) == FB_HAL_OK && n == 0, "empty read = 0 frames");
    CHECK(hal.audio.write_pcm(hal.audio.ctx, buf, 160) == FB_HAL_OK && st.audio_written_frames == 160, "write counted");
    CHECK(hal.audio.interrupt_playback(hal.audio.ctx) == true && st.audio_interruptions == 1, "barge-in counted");
    CHECK(hal.audio.sample_rate_hz == 16000 && hal.audio.channels == 1, "16kHz mono provisional");

    int batt = 0; bool b = false;
    CHECK(hal.power.battery_percent(hal.power.ctx, &batt) == FB_HAL_ERR_NO_DATA, "battery unknown = NO_DATA");
    st.battery_percent = 87; st.charging = true;
    CHECK(hal.power.battery_percent(hal.power.ctx, &batt) == FB_HAL_OK && batt == 87, "battery percent");
    CHECK(hal.power.usb_connected(hal.power.ctx, &b) == FB_HAL_OK && b, "usb connected");
    CHECK(hal.power.charging(hal.power.ctx, &b) == FB_HAL_OK && b, "charging");

    /* Voice state machine driven purely through HAL audio (events). */
    CHECK(fb_hal_mock_queue_capture(&st, pcm, 320) == FB_HAL_OK, "requeue for voice");
    fb_voice_t v; fb_voice_init(&v);
    CHECK(fb_voice_ptt_begin(&v, 42) == FB_VOICE_OK, "ptt begin via HAL path");
    CHECK(fb_voice_capture_started(&v, 42) == FB_VOICE_OK, "capture started");
    size_t got = 0;
    CHECK(hal.audio.read_pcm(hal.audio.ctx, buf, 320, &got) == FB_HAL_OK && got == 320, "voice read from HAL");
    CHECK(fb_voice_feed_pcm(&v, 42, buf, got) == FB_VOICE_OK, "feed HAL pcm to voice");
    CHECK(fb_voice_captured_ms(&v) == 20, "20ms captured (from samples)");
    CHECK(fb_voice_level(&v) > 0.4f, "voice level from HAL pcm");
    CHECK(fb_voice_ptt_end(&v, 42) == FB_VOICE_OK && v.state == FB_VOICE_THINKING, "ptt end -> thinking");

    fb_hal_mock_reset(&st);
    CHECK(st.flush_calls == 0 && st.battery_percent == 87, "reset clears counters, keeps battery");
    CHECK(hal.display.info(hal.display.ctx, &info) == FB_HAL_OK && info.width == 320, "reset keeps geometry");

    printf("hal: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
