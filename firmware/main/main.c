/*
 * FlowBot on the ES3C28P board (ESP32-S3).
 *
 * Two tasks: the display's, here, owns the app, the face and the touch
 * screen; the network's (net.c) owns Wi-Fi and FlowSynt. They only send
 * each other events, so the face keeps moving whatever the network does.
 *
 * It compiles in CI and has never run on a board: docs/HARDWARE-BRINGUP.md.
 */
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "board_drivers.h"
#include "flowbot/app.h"
#include "flowbot/board_es3c28p.h"
#include "flowbot/lvgl_view.h"
#include "net.h"

static const char *TAG = "flowbot";

#define SCREEN_W FB_BOARD_DISPLAY_LOGICAL_W
#define SCREEN_H FB_BOARD_DISPLAY_LOGICAL_H
#define FLUSH_ROWS 40
#define FRAME_MS 16
#define APP_EVENTS_MAX 8

static fb_board_t s_board;
static fb_app_t s_app;
static fb_lvgl_view_t s_view;
static QueueHandle_t s_app_events;

/* Told by the network task that a touch is needed before the chip's key
 * may be made. Putting FB_APP_EV_CONFIRM_KEY on this task's queue shows
 * the asking at once; the held screen then answers the network task as
 * FB_NET_CONFIRM_KEY (read_touch), and nothing is burned before that. */
static void ask_confirm(void *ctx) {
    (void)ctx;
    fb_app_event_t event = {.kind = FB_APP_EV_CONFIRM_KEY};
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

/* -- The display -- */

static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
    /* The screen takes the high byte of a pixel first. LVGL draws the next
     * part anew, so this one can be turned in place. */
    for (uint32_t i = 0, count = lv_area_get_size(area); i < count; i++)
        pixels[i].full = __builtin_bswap16(pixels[i].full);
    /* Blocks until the transfer is over. */
    if (s_board.display_ok &&
        !fb_board_flush_area(&s_board, area->x1, area->y1, area->x2, area->y2,
                             (const uint16_t *)pixels))
        ESP_LOGW(TAG, "a part of the screen was not drawn");
    lv_disp_flush_ready(driver);
}

static bool start_display(void) {
    static lv_disp_draw_buf_t draw_buffer;
    static lv_disp_drv_t driver;
    const size_t screen_pixels = SCREEN_W * SCREEN_H;
    const size_t flush_pixels = SCREEN_W * FLUSH_ROWS;
    uint16_t *screen = heap_caps_calloc(screen_pixels, sizeof(uint16_t),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* The SPI peripheral reads this one itself, so it is internal memory. */
    uint16_t *flushed = heap_caps_malloc(flush_pixels * sizeof(uint16_t),
                                         MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!screen || !flushed) return false;

    lv_init();
    lv_disp_draw_buf_init(&draw_buffer, flushed, NULL, flush_pixels);
    lv_disp_drv_init(&driver);
    driver.hor_res = SCREEN_W;
    driver.ver_res = SCREEN_H;
    driver.flush_cb = flush;
    driver.draw_buf = &draw_buffer;
    lv_disp_drv_register(&driver);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
    return fb_lvgl_view_init(&s_view, lv_scr_act(), SCREEN_W, SCREEN_H, screen,
                             screen_pixels);
}

/* -- Touch -- */

static void read_touch(uint64_t now_ms) {
    int x = 0, y = 0;
    bool pressed = false;
    fb_hal_result_t result = s_board.hal.touch.read(s_board.hal.touch.ctx, &x, &y, &pressed);
    /* NO_DATA is a lifted finger. After a failed read the finger may still
     * be there: the next frame tells. */
    if (result != FB_HAL_OK && result != FB_HAL_ERR_NO_DATA) return;
    pressed = pressed && result == FB_HAL_OK;
    (void)x; /* every touch means the same here; the app decides what */
    switch (fb_app_touch(&s_app, pressed, now_ms)) {
    case FB_GESTURE_OPEN_SETUP:
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_OPEN_SETUP});
        break;
    case FB_GESTURE_CONFIRM_KEY:
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_CONFIRM_KEY});
        break;
    case FB_GESTURE_FACTORY_RESET:
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_FACTORY_RESET});
        break;
    case FB_GESTURE_NONE:
        break;
    }
}

/* -- The display's task -- */

static void display_task(void *arg) {
    const bool display = arg != NULL;
    static fb_app_event_t event;
    uint64_t last_ms = 0;
    for (;;) {
        while (xQueueReceive(s_app_events, &event, 0) == pdTRUE) {
            fb_app_handle(&s_app, &event);
            ESP_LOGI(TAG, "face: %s", fb_state_name(fb_face_state(&s_app.face)));
        }
        uint64_t now_ms = (uint64_t)(esp_timer_get_time() / 1000);
        if (s_board.touch_ok) read_touch(now_ms);
        fb_app_animate(&s_app, (uint32_t)(now_ms - last_ms));
        last_ms = now_ms;
        if (display) {
            fb_lvgl_view_update(&s_view, &s_app.face.params, &s_app.face.config);
            fb_lvgl_view_show_caption(&s_view, fb_app_caption(&s_app), fb_app_detail(&s_app));
            lv_timer_handler();
        }
        vTaskDelay(pdMS_TO_TICKS(FRAME_MS));
    }
}

void app_main(void) {
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_app_events = xQueueCreate(APP_EVENTS_MAX, sizeof(fb_app_event_t));
    ESP_ERROR_CHECK(s_app_events ? ESP_OK : ESP_ERR_NO_MEM);

    fb_board_init_es3c28p(&s_board);
    fb_app_init(&s_app, NULL);
    bool display = start_display();
    if (!display) ESP_LOGE(TAG, "no memory for the display: running without it");

    fb_net_start(s_app_events, ask_confirm, NULL);
    xTaskCreatePinnedToCore(display_task, "display", 8192, display ? &s_view : NULL, 5, NULL, 1);
}
