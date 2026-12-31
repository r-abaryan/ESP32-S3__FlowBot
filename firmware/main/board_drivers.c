/*
 * ES3C28P provisional drivers — DOCUMENTED-NOT-VERIFIED (see header).
 * ESP-IDF v5.3.2 APIs: SPI master (spi_bus/device), I2C master (new
 * driver, i2c_master_*), I2S std mode (i2s_std), ADC oneshot.
 */
#include "board_drivers.h"

#include <string.h>

#include "esp_adc/adc_oneshot.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "flowbot/board_es3c28p.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board";

#define LCD_HOST SPI2_HOST
#define I2C_PORT 0
#define FT6336_ADDR 0x38
#define ES8311_ADDR 0x18 /* 7-bit, vendor schematic hypothesis */

static fb_board_t *g_board;

static void lcd_cmd(uint8_t cmd) {
    gpio_set_level(FB_PIN_LCD_DC, 0);
    spi_transaction_t t = {.length = 8, .tx_buffer = &cmd};
    spi_device_transmit(g_board->spi_dev, &t);
}
static void lcd_data(const uint8_t *d, size_t n) {
    gpio_set_level(FB_PIN_LCD_DC, 1);
    spi_transaction_t t = {.length = n * 8, .tx_buffer = d};
    spi_device_transmit(g_board->spi_dev, &t);
}
static void lcd_spi_write(uint8_t cmd, const uint8_t *data, size_t n) {
    lcd_cmd(cmd);
    if (n) lcd_data(data, n);
}

static void ili9341_init(void) {
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(FB_PIN_LCD_BL, 0);
    lcd_spi_write(0x01, NULL, 0); /* SWRESET */
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_spi_write(0x11, NULL, 0); /* SLPOUT */
    vTaskDelay(pdMS_TO_TICKS(120));
    /* Landscape (MY|MX|MV|BGR), the way round that touch_read() expects.
     * Upside down on the glass: 0x28, and turn touch_read() with it. */
    static const uint8_t madctl = 0xE8;
    lcd_spi_write(0x36, &madctl, 1);
    static const uint8_t pixfmt = 0x55; /* 16-bit RGB565 */
    lcd_spi_write(0x3A, &pixfmt, 1);
    static const uint8_t frame[3] = {0x00, 0x1B, 0x1B};
    lcd_spi_write(0xB1, frame, 3);
    /* Both gamma tables are from Adafruit_ILI9341: THIRD_PARTY_NOTICES.md. */
    static const uint8_t gamma[] = {
        0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03,
        0x0E, 0x09, 0x00};
    lcd_spi_write(0xE0, gamma, 15);
    static const uint8_t gamma2[] = {
        0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C,
        0x31, 0x36, 0x0F};
    lcd_spi_write(0xE1, gamma2, 15);
    lcd_spi_write(0x21, NULL, 0); /* INVON: this IPS panel shows a negative without it */
    lcd_spi_write(0x29, NULL, 0); /* DISPON */
    gpio_set_level(FB_PIN_LCD_BL, 1);
}

static spi_transaction_t s_area; /* the area on its way */
static bool s_area_sending;

static void area_sent(spi_transaction_t *done) {
    if (done->user) ((void (*)(void))done->user)();
}

static bool wait_for_area(spi_device_handle_t device) {
    spi_transaction_t *done;
    if (s_area_sending && spi_device_get_trans_result(device, &done, portMAX_DELAY) != ESP_OK)
        return false;
    s_area_sending = false;
    return true;
}

bool fb_board_flush_area(fb_board_t *board, int x0, int y0, int x1, int y1,
                         const uint16_t *pixels, void (*sent)(void)) {
    if (!board || !board->display_ok || !pixels) return false;
    g_board = board;
    if (!wait_for_area(board->spi_dev)) return false;
    uint8_t caset[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8),
                        (uint8_t)x1};
    uint8_t raset[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8),
                        (uint8_t)y1};
    lcd_spi_write(0x2A, caset, 4);
    lcd_spi_write(0x2B, raset, 4);
    lcd_spi_write(0x2C, NULL, 0);
    gpio_set_level(FB_PIN_LCD_DC, 1);
    size_t n = (size_t)(x1 - x0 + 1) * (size_t)(y1 - y0 + 1) * 2;
    s_area = (spi_transaction_t){.length = n * 8, .tx_buffer = pixels, .user = (void *)sent};
    if (spi_device_queue_trans(board->spi_dev, &s_area, portMAX_DELAY) != ESP_OK) return false;
    s_area_sending = true;
    return sent != NULL || wait_for_area(board->spi_dev);
}

/* --- HAL display --- */
static fb_hal_result_t disp_init(void *ctx) {
    (void)ctx;
    return g_board && g_board->display_ok ? FB_HAL_OK
                                          : FB_HAL_ERR_NOT_SUPPORTED;
}
static fb_hal_result_t disp_flush(void *ctx, int x, int y, int w, int h,
                                  const uint16_t *px) {
    (void)ctx;
    return fb_board_flush_area(g_board, x, y, x + w - 1, y + h - 1, px, NULL)
               ? FB_HAL_OK
               : FB_HAL_ERR_NOT_SUPPORTED;
}
static fb_hal_result_t disp_bl(void *ctx, uint8_t pct) {
    (void)ctx;
    gpio_set_level(FB_PIN_LCD_BL, pct > 0 ? 1 : 0);
    return FB_HAL_OK;
}
static fb_hal_result_t disp_info(void *ctx, fb_display_info_t *out) {
    (void)ctx;
    if (!out) return FB_HAL_ERR_INVALID;
    out->width = FB_BOARD_DISPLAY_LOGICAL_W;
    out->height = FB_BOARD_DISPLAY_LOGICAL_H;
    out->color_depth_bpp = 16;
    out->touch = true;
    out->partial_flush = true;
    return FB_HAL_OK;
}

/* --- HAL touch (FT6336G over I2C) --- */
static fb_hal_result_t touch_read(void *ctx, int *x, int *y, bool *pressed) {
    (void)ctx;
    if (!x || !y || !pressed) return FB_HAL_ERR_INVALID;
    if (!g_board || !g_board->touch_ok) return FB_HAL_ERR_NOT_SUPPORTED;
    uint8_t buf[5] = {0};
    /* Register 0x02: TD_STATUS; 0x03..: touch1 x/y (event flags in x hi). */
    i2c_master_dev_handle_t dev = (i2c_master_dev_handle_t)g_board->i2c_bus;
    uint8_t reg = 0x02;
    if (i2c_master_transmit_receive(dev, &reg, 1, buf, sizeof(buf), 100) !=
        ESP_OK)
        return FB_HAL_ERR_IO;
    int points = buf[0] & 0x0F;
    *pressed = points > 0;
    if (!*pressed) return FB_HAL_ERR_NO_DATA;
    *x = ((buf[1] & 0x0F) << 8) | buf[2];
    *y = ((buf[3] & 0x0F) << 8) | buf[4];
    /* Native portrait 240x320 -> logical landscape: provisional map,
     * MUST be confirmed on glass (docs/HARDWARE-BRINGUP.md). */
    int lx = FB_BOARD_DISPLAY_LOGICAL_W - 1 - *y;
    int ly = *x;
    *x = lx; *y = ly;
    return FB_HAL_OK;
}
static fb_hal_result_t touch_init(void *ctx) {
    (void)ctx;
    return g_board && g_board->touch_ok ? FB_HAL_OK
                                        : FB_HAL_ERR_NOT_SUPPORTED;
}

/* --- HAL audio (I2S std to ES8311, provisional) --- */
static fb_hal_result_t audio_init(void *ctx) {
    (void)ctx;
    return g_board && g_board->audio_ok ? FB_HAL_OK : FB_HAL_ERR_NOT_SUPPORTED;
}
static fb_hal_result_t audio_read(void *ctx, int16_t *buf, size_t frames,
                                  size_t *out) {
    (void)ctx;
    if (!buf || !out) return FB_HAL_ERR_INVALID;
    if (!g_board || !g_board->audio_ok) return FB_HAL_ERR_NOT_SUPPORTED;
    size_t got = 0;
    esp_err_t e = i2s_channel_read((i2s_chan_handle_t)g_board->i2s_chan, buf,
                                   frames * 2, &got, 100);
    *out = got / 2;
    return e == ESP_OK ? FB_HAL_OK : FB_HAL_ERR_IO;
}
static fb_hal_result_t audio_write(void *ctx, const int16_t *buf,
                                   size_t frames) {
    (void)ctx;
    if (!buf) return FB_HAL_ERR_INVALID;
    if (!g_board || !g_board->audio_ok) return FB_HAL_ERR_NOT_SUPPORTED;
    size_t written = 0;
    esp_err_t e = i2s_channel_write((i2s_chan_handle_t)g_board->i2s_tx, buf,
                                    frames * 2, &written, 100);
    return e == ESP_OK ? FB_HAL_OK : FB_HAL_ERR_IO;
}
static fb_hal_result_t audio_level(void *ctx, float *out) {
    (void)ctx;
    if (!out) return FB_HAL_ERR_INVALID;
    *out = 0.0f; /* provisional: level comes from capture task, not poll */
    return FB_HAL_OK;
}
static bool audio_interrupt(void *ctx) {
    (void)ctx;
    return false; /* playback queue owned by audio task (TODO on bring-up) */
}

/* --- Microphone: ES8311 --- */
static bool codec_write(uint8_t reg, uint8_t value) {
    const uint8_t b[2] = {reg, value};
    return i2c_master_transmit(g_board->codec, b, sizeof(b), 100) == ESP_OK;
}

static bool codec_off(void) {
    return codec_write(0x0E, 0xFF) && /* converter and microphone amplifier */
           codec_write(0x14, 0x00) && /* no microphone chosen */
           codec_write(0x0D, 0xFC) && /* the rest of the analog part */
           codec_write(0x01, 0x00) && /* clocks */
           codec_write(0x00, 0x1F);   /* held in reset */
}

bool fb_board_mic_start(fb_board_t *board) {
    /* From Espressif's es8311 driver, which uses the older I2C driver:
     * THIRD_PARTY_NOTICES.md. Only the microphone's half is switched on. */
    static const uint8_t setup[][2] = {
        {0x00, 0x00}, {0x00, 0x80},               /* out of reset, on, follows our clock */
        {0x01, 0x3F},                             /* clocks on, from the MCLK pin */
        {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x10}, /* for MCLK = 256 x 16 kHz */
        {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF},
        {0x0A, 0x0C},                             /* I2S format, 16 bit */
        {0x0D, 0x01}, {0x0E, 0x02},               /* analog part and converter on */
        {0x14, 0x10 | FB_BOARD_MIC_GAIN_ANALOG},
        {0x16, FB_BOARD_MIC_GAIN_DIGITAL},
        {0x17, 0xBF},                             /* volume 0 dB */
        {0x1C, 0x6A},                             /* takes out the constant part */
    };
    if (!board->audio_ok || board->mic_on) return false;
    board->mic_on = true;
    /* The sending half makes the clocks for both. The receiving half starts
     * last, or the recording would begin with the noise of the start. */
    bool ok = i2s_channel_enable(board->i2s_tx) == ESP_OK && codec_write(0x00, 0x1F);
    if (ok) vTaskDelay(pdMS_TO_TICKS(20));
    for (size_t i = 0; ok && i < sizeof(setup) / sizeof(setup[0]); i++)
        ok = codec_write(setup[i][0], setup[i][1]);
    ok = ok && i2s_channel_enable(board->i2s_chan) == ESP_OK;
    if (!ok) {
        ESP_LOGW(TAG, "microphone did not start");
        fb_board_mic_stop(board);
    }
    return ok;
}

void fb_board_mic_stop(fb_board_t *board) {
    if (!board->mic_on) return;
    if (!codec_off()) ESP_LOGW(TAG, "microphone did not answer when switched off");
    /* One that did not start yet only answers that it is off. */
    i2s_channel_disable(board->i2s_chan);
    i2s_channel_disable(board->i2s_tx);
    board->mic_on = false;
}

/* --- HAL power (battery ADC, provisional divider unknown) --- */
static adc_oneshot_unit_handle_t g_adc = NULL;
static fb_hal_result_t batt_pct(void *ctx, int *out) {
    (void)ctx;
    if (!out || !g_adc) return FB_HAL_ERR_NOT_SUPPORTED;
    int raw = 0;
    if (adc_oneshot_read(g_adc, ADC_CHANNEL_8 /* GPIO9 provisional */, &raw) !=
        ESP_OK)
        return FB_HAL_ERR_IO;
    /* Provisional 1S curve by raw ADC counts only — divider ratio and
     * curve MUST be calibrated on hardware. Reported as UNKNOWN-safe:
     * clamp to 0..100. */
    int pct = (raw * 100) / 3100;
    if (pct > 100) pct = 100;
    if (pct < 0) pct = 0;
    *out = pct;
    return FB_HAL_OK;
}
static fb_hal_result_t power_bool(void *ctx, bool *out) {
    (void)ctx;
    if (!out) return FB_HAL_ERR_INVALID;
    *out = false; /* provisional: charger GPIOs unconfirmed */
    return FB_HAL_OK;
}

void fb_board_init_es3c28p(fb_board_t *board) {
    memset(board, 0, sizeof(*board));
    g_board = board;

    /* An output starts low. That would hold the touch chip in reset, so its
     * reset pin is left alone: the board starts it. */
    gpio_config_t io = {.pin_bit_mask = (1ULL << FB_PIN_LCD_DC) |
                                        (1ULL << FB_PIN_LCD_BL) |
                                        (1ULL << FB_PIN_AUDIO_AMP_ENABLE),
                        .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(FB_PIN_AUDIO_AMP_ENABLE, 1); /* low = on; nothing plays yet */

    /* SPI bus for the panel. */
    spi_bus_config_t bus = {.mosi_io_num = FB_PIN_LCD_MOSI,
                            .miso_io_num = FB_PIN_LCD_MISO,
                            .sclk_io_num = FB_PIN_LCD_SCLK,
                            .quadwp_io_num = -1,
                            .quadhd_io_num = -1,
                            .max_transfer_sz = 320 * 240 * 2};
    esp_err_t e = spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e == ESP_OK) {
        spi_device_interface_config_t devcfg = {
            .clock_speed_hz = 40 * 1000 * 1000,
            .mode = 0,
            .spics_io_num = FB_PIN_LCD_CS,
            .queue_size = 1,
            .post_cb = area_sent,
        };
        e = spi_bus_add_device(LCD_HOST, &devcfg,
                               (spi_device_handle_t *)&board->spi_dev);
    }
    board->display_ok = (e == ESP_OK);
    if (board->display_ok) {
        ili9341_init();
        ESP_LOGI(TAG, "ILI9341V SPI init issued (UNVERIFIED on hardware)");
    } else {
        ESP_LOGW(TAG, "display SPI init failed: %s", esp_err_to_name(e));
    }

    /* I2C bus: touch (SDA16/SCL15) + codec (shared bus, schematic). */
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = FB_PIN_TOUCH_SDA,
        .scl_io_num = FB_PIN_TOUCH_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t i2c_bus = NULL;
    e = i2c_new_master_bus(&i2c_cfg, &i2c_bus);
    board->i2c_bus = i2c_bus;
    if (e == ESP_OK) {
        i2c_device_config_t tcfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                    .device_address = FT6336_ADDR,
                                    /* At 400 kHz others read random touches (docs/BOARD.md). */
                                    .scl_speed_hz = 100000};
        i2c_master_dev_handle_t tdev = NULL;
        if (i2c_master_bus_add_device(i2c_bus, &tcfg, &tdev) == ESP_OK) {
            uint8_t id = 0;
            uint8_t reg = 0xA1;
            if (i2c_master_transmit_receive(tdev, &reg, 1, &id, 1, 100) ==
                ESP_OK) {
                board->touch_ok = true;
                board->i2c_bus = (void *)tdev; /* touch device handle (reads check touch_ok) */
                ESP_LOGI(TAG, "FT6336G chip id 0x%02x (UNVERIFIED)", id);
            }
        }
        /* Codec probe at 0x18 (best-effort presence check). */
        i2c_device_config_t ccfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                    .device_address = ES8311_ADDR,
                                    .scl_speed_hz = 100000};
        i2c_master_dev_handle_t cdev = NULL;
        if (i2c_master_bus_add_device(i2c_bus, &ccfg, &cdev) == ESP_OK) {
            uint8_t reg = 0x00;
            uint8_t v = 0;
            if (i2c_master_transmit_receive(cdev, &reg, 1, &v, 1, 100) ==
                ESP_OK) {
                board->codec_seen = true;
                board->codec = cdev;
                ESP_LOGI(TAG, "codec answered at 0x18");
            } else {
                i2c_master_bus_rm_device(cdev);
            }
        }
    }

    /* 16 kHz mono in the I2S format. Runs only while the microphone is on. */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(
        I2S_NUM_0, I2S_ROLE_MASTER);
    i2s_chan_handle_t chan = NULL, tx_chan = NULL;
    e = i2s_new_channel(&chan_cfg, &tx_chan, &chan);
    if (e == ESP_OK) {
        i2s_std_config_t std_cfg = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                            I2S_SLOT_MODE_MONO),
            .gpio_cfg = {.mclk = FB_PIN_I2S_MCLK,
                         .bclk = FB_PIN_I2S_BCLK,
                         .ws = FB_PIN_I2S_WS,
                         .dout = FB_PIN_I2S_DOUT,
                         .din = FB_PIN_I2S_DIN,
                         .invert_flags = {.mclk_inv = false,
                                          .bclk_inv = false,
                                          .ws_inv = false}}};
        e = i2s_channel_init_std_mode(tx_chan, &std_cfg);
        /* The chip sends the same sound left and right. */
        std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
        if (e == ESP_OK) e = i2s_channel_init_std_mode(chan, &std_cfg);
    }
    board->audio_ok = (e == ESP_OK) && board->codec_seen;
    board->i2s_chan = chan;
    board->i2s_tx = tx_chan;
    ESP_LOGI(TAG, "microphone %s", board->audio_ok ? "ok" : "FAILED");

    /* Battery ADC unit (divider uncalibrated). */
    adc_oneshot_unit_init_cfg_t adc_cfg = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&adc_cfg, &g_adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t ch = {.atten = ADC_ATTEN_DB_12,
                                     .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(g_adc, ADC_CHANNEL_8, &ch);
    }

    /* Fill HAL. */
    board->hal.display = (fb_display_t){.ctx = board, .init = disp_init,
                                        .flush_rgb565 = disp_flush,
                                        .set_backlight = disp_bl,
                                        .info = disp_info};
    board->hal.touch = (fb_touch_t){.ctx = board, .init = touch_init,
                                    .read = touch_read};
    board->hal.audio = (fb_audio_t){
        .ctx = board, .init = audio_init, .sample_rate_hz = 16000, .channels = 1,
        .read_pcm = audio_read, .write_pcm = audio_write, .level = audio_level,
        .interrupt_playback = audio_interrupt};
    board->hal.power = (fb_power_t){.ctx = board, .init = NULL,
                                    .battery_percent = batt_pct,
                                    .usb_connected = power_bool,
                                    .charging = power_bool};
    ESP_LOGW(TAG,
             "ES3C28P drivers are PROVISIONAL (display=%d touch=%d audio=%d "
             "codec=%d) — not hardware-verified",
             board->display_ok, board->touch_ok, board->audio_ok,
             board->codec_seen);
}
