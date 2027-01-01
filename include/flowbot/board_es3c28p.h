/*
 * LCDWIKI ES3C28P provisional board profile — DOCUMENTED, NOT VERIFIED.
 *
 * Source: vendor page https://www.lcdwiki.com/2.8inch_ESP32-S3_Display
 * (read 2026-12-27). Every value below is copied from that page's product
 * parameters / pin table. NONE of it has been verified against physical
 * hardware: no unit has been run with this firmware yet. GPIO numbers are
 * recorded so driver work can start, but must be confirmed on the physical
 * board (BOARD.md checklist) before they are trusted.
 *
 * Keeping them in one header means a correction on arrival is a one-line
 * change, and no other file guesses pins.
 */
#ifndef FLOWBOT_BOARD_ES3C28P_H
#define FLOWBOT_BOARD_ES3C28P_H

/* What the device tells FlowSynt that it is: the board, with its chip. 1 to
 * 40 printable ASCII characters, without " and \. */
#define FB_BOARD_NAME "ES3C28P (ESP32-S3)"

/* SoC / memory (vendor: ESP32-S3 N16R8) */
#define FB_BOARD_SOC "ESP32-S3"
#define FB_BOARD_FLASH_MB 16
#define FB_BOARD_PSRAM_MB 8
#define FB_BOARD_CPU_MAX_MHZ 240
/* The screen is big enough to type on. A board where it is not, such as one
 * of a watch's size, has 0 here and is set up with a phone only. */
#define FB_BOARD_SETUP_ON_SCREEN 1

/* Display: 2.8" IPS TFT, ILI9341V, 4-line SPI, native 240x320 portrait.
 * Landscape 320x240 is used by rotating the panel (MADCTL) in the driver;
 * the glass itself is portrait-native. */
#define FB_BOARD_DISPLAY_NATIVE_W 240
#define FB_BOARD_DISPLAY_NATIVE_H 320
#define FB_BOARD_DISPLAY_LOGICAL_W 320 /* landscape default in firmware */
#define FB_BOARD_DISPLAY_LOGICAL_H 240
#define FB_BOARD_DISPLAY_DRIVER_IC "ILI9341V"
#define FB_BOARD_DISPLAY_MAX_COLORS_RGB565 65536

/* Touch: capacitive, FT6336G over I2C (vendor spelling "FT6336G"). */
#define FB_BOARD_TOUCH_DRIVER_IC "FT6336G"
#define FB_BOARD_TOUCH_NATIVE_W 240
#define FB_BOARD_TOUCH_NATIVE_H 320

/* GPIO (vendor "ESP32 Pin Parameters" table) */
#define FB_PIN_LCD_CS     10
#define FB_PIN_LCD_DC     46
#define FB_PIN_LCD_SCLK   12
#define FB_PIN_LCD_MOSI   11
#define FB_PIN_LCD_MISO   13
#define FB_PIN_LCD_BL     45 /* high = backlight on */
#define FB_PIN_TOUCH_SDA  16
#define FB_PIN_TOUCH_SCL  15
#define FB_PIN_TOUCH_RST  18
#define FB_PIN_TOUCH_INT  17
#define FB_PIN_AUDIO_AMP_ENABLE 1 /* IO1: low level enable (vendor) */
/* ES8311 gains: analog 0-10 in steps of 3 dB, digital 0-7 in steps of 6 dB. */
#define FB_BOARD_MIC_GAIN_ANALOG 10
#define FB_BOARD_MIC_GAIN_DIGITAL 7
#define FB_PIN_I2S_MCLK   4
#define FB_PIN_I2S_BCLK   5
#define FB_PIN_I2S_DOUT   8
#define FB_PIN_I2S_WS     7
#define FB_PIN_I2S_DIN    6
#define FB_PIN_BATTERY_ADC 9
#define FB_PIN_RGB_LED    42 /* single-line RGB LED data */
/* MicroSD (vendor): CLK38 CMD40 D0 39 D1 41 D2 48 D3 47 — not used yet. */

/* Audio codec: the vendor parameters table does not name it, but the
 * official ES3C28P schematic PDF (lcdwiki.com/res/ES3C28P/,
 * 2.8inch_ESP32-S3_Display_Schematic.pdf, read 2026-12-27) labels U5
 * "ES8311" (I2C codec, AU_SCL/AU_SDA shared bus) and U6 the SC8002B
 * speaker amplifier (AUDIO_EN = GPIO1, low-enabled). Still
 * DOCUMENTED-NOT-VERIFIED: treat ES8311/SC8002B as the strong working
 * hypothesis, confirm the silkscreen/codec I2C probe on the unit. */
#define FB_BOARD_AUDIO_CODEC "ES8311"
#define FB_BOARD_AUDIO_AMP "SC8002B"
#define FB_BOARD_AUDIO_CODEC_VERIFIED 0 /* 1 only after physical probe */

#endif /* FLOWBOT_BOARD_ES3C28P_H */
