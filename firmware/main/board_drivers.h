/*
 * ES3C28P provisional board drivers (ESP32-S3 / ESP-IDF v5.3.2).
 *
 * DOCUMENTED-NOT-VERIFIED: pinout/controllers come from the vendor page
 * + schematic (include/flowbot/board_es3c28p.h). These drivers compile
 * in CI but have NEVER run on physical hardware. Every init logs its
 * result; failures degrade to FB_HAL_ERR_NOT_SUPPORTED so the firmware
 * still boots and logs diagnostics instead of pretending to work.
 * Verify against docs/HARDWARE-BRINGUP.md on the physical unit before
 * trusting any of this.
 */
#ifndef FLOWBOT_BOARD_DRIVERS_H
#define FLOWBOT_BOARD_DRIVERS_H

#include "flowbot/hal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    fb_hal_t hal;
    bool display_ok;
    bool touch_ok;
    bool audio_ok;
    bool codec_seen;   /* ES8311 I2C probe answered */
    void *spi_dev;
    void *i2c_bus;
    void *codec;       /* its I2C device handle */
    bool mic_on;
    void *i2s_chan;   /* RX handle */
    void *i2s_tx;     /* TX handle */
} fb_board_t;

/* Initialise buses + devices; fills board->hal. Always returns OK;
 * per-device success is in the *_ok flags (log them). */
void fb_board_init_es3c28p(fb_board_t *board);

/* Switches the microphone on or off. In between, hal.audio.read_pcm gives its
 * sound. False: it is on already, or does not answer and is off. */
bool fb_board_mic_start(fb_board_t *board);
void fb_board_mic_stop(fb_board_t *board);

/* Sends one RGB565 area. With `sent` it returns while the area is on its way
 * and calls that, from the SPI interrupt, when `pixels` can be used again;
 * without, it waits. After false `sent` is not called. */
bool fb_board_flush_area(fb_board_t *board, int x0, int y0, int x1, int y1,
                         const uint16_t *pixels,
                         void (*sent)(void));

#ifdef __cplusplus
}
#endif

#endif
