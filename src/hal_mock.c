/* In-memory HAL mock: no hardware, no OS calls beyond libc.
 * Lets simulator/tests drive display flush, touch, mic capture and power
 * through the same seams the ES3C28P drivers will implement. */
#include "flowbot/hal.h"

#include <math.h>
#include <string.h>

static fb_hal_mock_state_t *as_state(void *ctx) { return (fb_hal_mock_state_t *)ctx; }

static fb_hal_result_t disp_init(void *ctx) {
    return ctx ? FB_HAL_OK : FB_HAL_ERR_INVALID;
}
static fb_hal_result_t disp_flush(void *ctx, int x, int y, int w, int h,
                                  const uint16_t *pixels) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !pixels || w <= 0 || h <= 0) return FB_HAL_ERR_INVALID;
    /* Partial flushes must land inside the logical panel; out-of-bounds
     * rectangles are caller bugs, not silent pixel counts. */
    if (x < 0 || y < 0 || x + w > s->display_info.width ||
        y + h > s->display_info.height)
        return FB_HAL_ERR_INVALID;
    s->flush_calls++;
    s->flushed_pixels += (uint32_t)w * (uint32_t)h;
    return FB_HAL_OK;
}
static fb_hal_result_t disp_backlight(void *ctx, uint8_t percent) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s) return FB_HAL_ERR_INVALID;
    s->backlight_percent = percent;
    return FB_HAL_OK;
}
static fb_hal_result_t disp_info(void *ctx, fb_display_info_t *out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !out) return FB_HAL_ERR_INVALID;
    *out = s->display_info;
    return FB_HAL_OK;
}

static fb_hal_result_t touch_init(void *ctx) {
    return ctx ? FB_HAL_OK : FB_HAL_ERR_INVALID;
}
static fb_hal_result_t touch_read(void *ctx, int *x, int *y, bool *pressed) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !x || !y || !pressed) return FB_HAL_ERR_INVALID;
    if (!s->touch_configured) return FB_HAL_ERR_NO_DATA;
    *x = s->touch_x; *y = s->touch_y; *pressed = s->touch_pressed;
    return FB_HAL_OK;
}

static fb_hal_result_t audio_init(void *ctx) {
    return ctx ? FB_HAL_OK : FB_HAL_ERR_INVALID;
}
static fb_hal_result_t audio_read(void *ctx, int16_t *buf, size_t frames,
                                  size_t *frames_out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !buf || !frames_out) return FB_HAL_ERR_INVALID;
    size_t avail = 0;
    if (s->audio_capture && s->audio_capture_pos < s->audio_capture_cap) {
        avail = s->audio_capture_cap - s->audio_capture_pos;
    }
    size_t n = frames < avail ? frames : avail;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        int16_t v = s->audio_capture[s->audio_capture_pos + i];
        buf[i] = v;
        double d = (double)v / 32768.0;
        acc += d * d;
    }
    s->audio_capture_pos += n;
    *frames_out = n;
    s->level_now = n ? (float)sqrt(acc / (double)n) : 0.0f;
    if (s->level_now > 1.0f) s->level_now = 1.0f;
    return FB_HAL_OK;
}
static fb_hal_result_t audio_write(void *ctx, const int16_t *buf, size_t frames) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || (!buf && frames > 0)) return FB_HAL_ERR_INVALID;
    s->audio_written_frames += (uint32_t)frames;
    return FB_HAL_OK;
}
static fb_hal_result_t audio_level(void *ctx, float *out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !out) return FB_HAL_ERR_INVALID;
    *out = s->level_now;
    return FB_HAL_OK;
}
static bool audio_interrupt(void *ctx) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s) return false;
    s->audio_interruptions++;
    return true;
}

static fb_hal_result_t power_init(void *ctx) {
    return ctx ? FB_HAL_OK : FB_HAL_ERR_INVALID;
}
static fb_hal_result_t power_batt(void *ctx, int *out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !out) return FB_HAL_ERR_INVALID;
    if (s->battery_percent < 0) return FB_HAL_ERR_NO_DATA;
    *out = s->battery_percent > 100 ? 100 : s->battery_percent;
    return FB_HAL_OK;
}
static fb_hal_result_t power_usb(void *ctx, bool *out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !out) return FB_HAL_ERR_INVALID;
    *out = s->usb_connected;
    return FB_HAL_OK;
}
static fb_hal_result_t power_chg(void *ctx, bool *out) {
    fb_hal_mock_state_t *s = as_state(ctx);
    if (!s || !out) return FB_HAL_ERR_INVALID;
    *out = s->charging;
    return FB_HAL_OK;
}

fb_hal_result_t fb_hal_mock_create(fb_hal_t *hal, fb_hal_mock_state_t *state,
                                   int width, int height) {
    if (!hal || !state) return FB_HAL_ERR_INVALID;
    memset(hal, 0, sizeof(*hal));
    memset(state, 0, sizeof(*state));
    state->display_info.width = width > 0 ? width : 320;
    state->display_info.height = height > 0 ? height : 240;
    state->display_info.color_depth_bpp = 16;
    state->display_info.touch = true;
    state->display_info.partial_flush = true;
    state->backlight_percent = 100;
    state->battery_percent = -1;
    state->charging = false;
    state->usb_connected = true;

    hal->display.ctx = state;
    hal->display.init = disp_init;
    hal->display.flush_rgb565 = disp_flush;
    hal->display.set_backlight = disp_backlight;
    hal->display.info = disp_info;

    hal->touch.ctx = state;
    hal->touch.init = touch_init;
    hal->touch.read = touch_read;

    hal->audio.ctx = state;
    hal->audio.init = audio_init;
    hal->audio.sample_rate_hz = 16000;
    hal->audio.channels = 1;
    hal->audio.read_pcm = audio_read;
    hal->audio.write_pcm = audio_write;
    hal->audio.level = audio_level;
    hal->audio.interrupt_playback = audio_interrupt;

    hal->power.ctx = state;
    hal->power.init = power_init;
    hal->power.battery_percent = power_batt;
    hal->power.usb_connected = power_usb;
    hal->power.charging = power_chg;
    return FB_HAL_OK;
}

fb_hal_result_t fb_hal_mock_queue_capture(fb_hal_mock_state_t *state,
                                          const int16_t *samples,
                                          size_t frames) {
    /* Caller owns `samples`; queue stores the pointer (no copy) so tests can
     * use stack/static buffers. Re-queueing replaces pending capture. */
    if (!state || (!samples && frames > 0)) return FB_HAL_ERR_INVALID;
    state->audio_capture = (int16_t *)samples;
    state->audio_capture_frames = frames;
    state->audio_capture_cap = frames;
    state->audio_capture_pos = 0;
    return FB_HAL_OK;
}

void fb_hal_mock_set_touch(fb_hal_mock_state_t *state, int x, int y, bool pressed) {
    if (!state) return;
    state->touch_x = x; state->touch_y = y; state->touch_pressed = pressed;
    state->touch_configured = true;
}

void fb_hal_mock_reset(fb_hal_mock_state_t *state) {
    if (!state) return;
    fb_hal_mock_state_t saved = *state;
    memset(state, 0, sizeof(*state));
    state->display_info = saved.display_info;
    state->battery_percent = saved.battery_percent;
    state->usb_connected = saved.usb_connected;
    state->charging = saved.charging;
    state->audio_capture = saved.audio_capture;
    state->audio_capture_frames = saved.audio_capture_frames;
    state->audio_capture_cap = saved.audio_capture_cap;
    state->backlight_percent = 100;
}
