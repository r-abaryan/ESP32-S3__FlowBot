/*
 * FlowBot hardware abstraction layer (HAL) — hardware-independent seams.
 *
 * The shared core (face/voice/protocol) never touches hardware. Platform
 * adapters (ESP32-S3 drivers, desktop simulator, tests) implement these
 * interfaces. Until the physical board is verified, the only complete
 * implementation is the in-memory mock in src/hal_mock.c, which exists so
 * the simulator and host tests can exercise display/touch/audio/power paths
 * without hardware. Real ES3C28P drivers land behind the same structs once
 * pins/controllers are verified on the physical unit (docs/BOARD.md).
 *
 * Conventions: functions return FB_HAL_OK (0) on success; NULL this-ctx or
 * NULL out-params return FB_HAL_ERR_INVALID. Coordinates are in the logical
 * display space reported by fb_display_t.info().
 */
#ifndef FLOWBOT_HAL_H
#define FLOWBOT_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_HAL_OK = 0,
    FB_HAL_ERR_INVALID,
    FB_HAL_ERR_NOT_SUPPORTED,
    FB_HAL_ERR_IO,
    FB_HAL_ERR_NO_DATA,
} fb_hal_result_t;

typedef struct {
    int width;        /* logical pixels, current orientation */
    int height;
    int color_depth_bpp; /* 16 (RGB565) expected on device */
    bool touch;
    bool partial_flush;  /* true if flush may be called with sub-rects */
} fb_display_info_t;

typedef struct {
    void *ctx;
    fb_hal_result_t (*init)(void *ctx);
    /* Push an RGB565 rectangle (row-major, w*h pixels). */
    fb_hal_result_t (*flush_rgb565)(void *ctx, int x, int y, int w, int h,
                                    const uint16_t *pixels);
    fb_hal_result_t (*set_backlight)(void *ctx, uint8_t percent);
    fb_hal_result_t (*info)(void *ctx, fb_display_info_t *out);
} fb_display_t;

typedef struct {
    void *ctx;
    fb_hal_result_t (*init)(void *ctx);
    /* Returns FB_HAL_ERR_NO_DATA when no touch is currently down. */
    fb_hal_result_t (*read)(void *ctx, int *x, int *y, bool *pressed);
} fb_touch_t;

typedef struct {
    void *ctx;
    fb_hal_result_t (*init)(void *ctx);
    uint32_t sample_rate_hz; /* configured capture/playback rate */
    uint8_t channels;        /* 1 = mono (provisional) */
    /* Capture up to `frames` mono frames; *frames_out = frames read. */
    fb_hal_result_t (*read_pcm)(void *ctx, int16_t *buf, size_t frames,
                                size_t *frames_out);
    fb_hal_result_t (*write_pcm)(void *ctx, const int16_t *buf, size_t frames);
    /* Current smoothed input/playback level, 0..1. */
    fb_hal_result_t (*level)(void *ctx, float *out_0_1);
    /* Stop playback immediately (barge-in). True if something was playing. */
    bool (*interrupt_playback)(void *ctx);
} fb_audio_t;

typedef struct {
    void *ctx;
    fb_hal_result_t (*init)(void *ctx);
    fb_hal_result_t (*battery_percent)(void *ctx, int *out_0_100);
    fb_hal_result_t (*usb_connected)(void *ctx, bool *out_connected);
    fb_hal_result_t (*charging)(void *ctx, bool *out_charging);
} fb_power_t;

typedef struct {
    fb_display_t display;
    fb_touch_t touch;
    fb_audio_t audio;
    fb_power_t power;
} fb_hal_t;

/* In-memory state behind fb_hal_mock_create(). Exposed so tests/simulator
 * can inject touch/audio and inspect what the core pushed to the "panel". */
typedef struct {
    fb_display_info_t display_info;
    uint32_t flush_calls;
    uint32_t flushed_pixels;
    uint8_t backlight_percent;
    int touch_x, touch_y;
    bool touch_pressed;
    bool touch_configured;
    int16_t *audio_capture;      /* test-owned buffer, read_pcm drains it */
    size_t audio_capture_frames; /* frames currently queued */
    size_t audio_capture_cap;
    size_t audio_capture_pos;
    uint32_t audio_written_frames;
    uint32_t audio_interruptions;
    float level_now;             /* last level computed from captured PCM */
    int battery_percent;         /* -1 = unknown */
    bool usb_connected;
    bool charging;
} fb_hal_mock_state_t;

/* Logical display size for the mock; defaults to the 320x240 landscape
 * ES3C28P profile when width/height are 0. */
fb_hal_result_t fb_hal_mock_create(fb_hal_t *hal, fb_hal_mock_state_t *state,
                                   int width, int height);
/* Queue captured PCM frames for the mock mic (test/simulator seam). */
fb_hal_result_t fb_hal_mock_queue_capture(fb_hal_mock_state_t *state,
                                          const int16_t *samples,
                                          size_t frames);
void fb_hal_mock_set_touch(fb_hal_mock_state_t *state, int x, int y,
                           bool pressed);
void fb_hal_mock_reset(fb_hal_mock_state_t *state);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_HAL_H */
