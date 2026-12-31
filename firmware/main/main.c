/*
 * FlowBot on the ES3C28P board (ESP32-S3).
 *
 * Three tasks: the display's, here, owns the app, the face and the touch
 * screen; the network's (net.c) owns Wi-Fi and FlowSynt; the microphone's
 * (mic.c) records. They only send each other events, so the face keeps moving
 * whatever the others do.
 *
 * What was checked on a board, and what was not: STATUS.md.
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
#include "flowbot/lvgl_setup.h"
#include "flowbot/lvgl_talk.h"
#include "flowbot/lvgl_view.h"
#include "mic.h"
#include "net.h"

static const char *TAG = "flowbot";

#define SCREEN_W FB_BOARD_DISPLAY_LOGICAL_W
#define SCREEN_H FB_BOARD_DISPLAY_LOGICAL_H
#define FLUSH_ROWS 20 /* twice: one part is drawn while the other is sent */
#define FRAME_MS 33
#define APP_EVENTS_MAX 8
/* Once, after the face was shown this long, the log says how fast it moves. */
#define MEASURE_MS 10000

static fb_board_t s_board;
static fb_app_t s_app;
static fb_lvgl_view_t s_view;
static fb_lvgl_setup_t s_setup;
static fb_lvgl_talk_t s_talk;
static QueueHandle_t s_app_events;

/* -- The display -- */

static lv_disp_drv_t s_driver;

static void part_sent(void) { lv_disp_flush_ready(&s_driver); }

static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
    /* The screen takes the high byte of a pixel first. LVGL draws the next
     * part anew, so this one can be turned in place. */
    for (uint32_t i = 0, count = lv_area_get_size(area); i < count; i++)
        pixels[i].full = __builtin_bswap16(pixels[i].full);
    if (fb_board_flush_area(&s_board, area->x1, area->y1, area->x2, area->y2,
                            (const uint16_t *)pixels, part_sent))
        return;
    if (s_board.display_ok) ESP_LOGW(TAG, "a part of the screen was not drawn");
    lv_disp_flush_ready(driver);
}

static bool start_display(void) {
    static lv_disp_draw_buf_t draw_buffer;
    const size_t screen_pixels = SCREEN_W * SCREEN_H;
    const size_t flush_pixels = SCREEN_W * FLUSH_ROWS;
    uint16_t *screen = heap_caps_calloc(screen_pixels, sizeof(uint16_t),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* The SPI peripheral reads these itself, so they are internal memory. */
    uint16_t *flushed = heap_caps_malloc(2 * flush_pixels * sizeof(uint16_t),
                                         MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!screen || !flushed) return false;

    lv_init();
    lv_disp_draw_buf_init(&draw_buffer, flushed, flushed + flush_pixels, flush_pixels);
    lv_disp_drv_init(&s_driver);
    s_driver.hor_res = SCREEN_W;
    s_driver.ver_res = SCREEN_H;
    s_driver.flush_cb = flush;
    s_driver.draw_buf = &draw_buffer;
    lv_disp_drv_register(&s_driver);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
    if (!fb_lvgl_view_init(&s_view, lv_scr_act(), SCREEN_W, SCREEN_H, screen, screen_pixels))
        return false;
    fb_talk_place(&s_app.talk, SCREEN_W, SCREEN_H);
    fb_lvgl_talk_init(&s_talk, lv_scr_act(), &s_app.talk);
    return true;
}

/* -- Touch -- */

static lv_indev_data_t s_finger = {.state = LV_INDEV_STATE_RELEASED};

static void read_finger(lv_indev_drv_t *driver, lv_indev_data_t *data) {
    (void)driver;
    data->point = s_finger.point;
    data->state = s_finger.state;
}

static void read_touch(uint64_t now_ms) {
    int x = 0, y = 0;
    bool pressed = false;
    fb_hal_result_t result = s_board.hal.touch.read(s_board.hal.touch.ctx, &x, &y, &pressed);
    /* NO_DATA is a lifted finger. After a failed read the finger may still
     * be there: the next frame tells. */
    if (result != FB_HAL_OK && result != FB_HAL_ERR_NO_DATA) return;
    pressed = pressed && result == FB_HAL_OK;
    if (pressed) s_finger.point = (lv_point_t){(lv_coord_t)x, (lv_coord_t)y};
    s_finger.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    switch (fb_app_touch_at(&s_app, pressed, s_finger.point.x, s_finger.point.y, now_ms)) {
    case FB_GESTURE_OPEN_SETUP:
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_OPEN_SETUP});
        break;
    case FB_GESTURE_FACTORY_RESET:
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_FACTORY_RESET});
        break;
    case FB_GESTURE_NONE:
        break;
    }
}

/* -- The setup on the screen -- */

static void carry_out(fb_setup_action_t action) {
    static fb_net_event_t event;
    memset(&event, 0, sizeof(event));
    switch (action) {
    case FB_SETUP_SEND:
        event.kind = FB_NET_PAGE_SENT;
        strlcpy(event.page.ssid, s_app.setup.ssid, sizeof(event.page.ssid));
        strlcpy(event.page.password, s_app.setup.password, sizeof(event.page.password));
        strlcpy(event.page.code, s_app.setup.code, sizeof(event.page.code));
        break;
    case FB_SETUP_OPEN_PAGE:
        event.kind = FB_NET_OPEN_PAGE;
        break;
    case FB_SETUP_SEARCH:
        event.kind = FB_NET_SEARCH;
        break;
    case FB_SETUP_NOTHING:
        return;
    }
    fb_net_post(&event);
    memset(&event, 0, sizeof(event)); /* the password */
}

static void start_setup_on_screen(void) {
    static lv_indev_drv_t input;
    lv_indev_drv_init(&input);
    input.type = LV_INDEV_TYPE_POINTER;
    input.read_cb = read_finger;
    lv_indev_drv_register(&input);
    fb_lvgl_setup_init(&s_setup, &s_app, carry_out);
    fb_app_use_screen_setup(&s_app);
}

/* The setup closes when nobody uses it. */
static void say_in_use(void) {
    static fb_setup_step_t step;
    if (step == s_app.setup.step) return;
    step = s_app.setup.step;
    fb_net_post(&(fb_net_event_t){.kind = FB_NET_IN_USE});
}

/* -- The display's task -- */

static void display_task(void *arg) {
    const bool display = arg != NULL;
    static fb_app_event_t event;
    uint64_t last_ms = 0;
    uint32_t faces = 0, faces_ms = 0;
    for (;;) {
        while (xQueueReceive(s_app_events, &event, 0) == pdTRUE) {
            fb_app_handle(&s_app, &event);
            ESP_LOGI(TAG, "face: %s", fb_state_name(fb_face_state(&s_app.face)));
        }
        uint64_t now_ms = (uint64_t)(esp_timer_get_time() / 1000);
        if (s_board.touch_ok) read_touch(now_ms);
        uint32_t passed_ms = (uint32_t)(now_ms - last_ms);
        last_ms = now_ms;
        s_app.talk.level = fb_mic_level();
        fb_app_animate(&s_app, passed_ms);
        fb_mic_do(fb_talk_next(&s_app.talk), s_app.talk.limit_seconds);
        if (display) {
            lv_tick_inc(passed_ms); /* LVGL's only clock: without it nothing is drawn again */
            if (s_app.screen_setup && fb_lvgl_setup_update(&s_setup, lv_scr_act())) {
                say_in_use();
            } else {
                if (faces++) faces_ms += passed_ms;
                fb_lvgl_view_update(&s_view, &s_app.face.params, &s_app.face.config);
                fb_lvgl_view_show_caption(&s_view, fb_app_caption(&s_app), fb_app_detail(&s_app));
                fb_lvgl_talk_update(&s_talk, &s_app.talk);
            }
            lv_timer_handler();
        }
        if (faces_ms >= MEASURE_MS && faces_ms - passed_ms < MEASURE_MS)
            ESP_LOGI(TAG, "%lu faces in %d s", (unsigned long)faces, MEASURE_MS / 1000);
        /* At least one tick: other tasks of this core need their turn. */
        uint32_t took_ms = (uint32_t)(esp_timer_get_time() / 1000 - (int64_t)now_ms);
        TickType_t rest = took_ms < FRAME_MS ? pdMS_TO_TICKS(FRAME_MS - took_ms) : 0;
        vTaskDelay(rest ? rest : 1);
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

    /* Without a display or touch there is still the phone. */
    bool on_screen = FB_BOARD_SETUP_ON_SCREEN && display && s_board.touch_ok;
    if (on_screen) start_setup_on_screen();
    ESP_ERROR_CHECK(fb_mic_start(&s_board, s_app_events) ? ESP_OK : ESP_ERR_NO_MEM);
    fb_net_start(s_app_events, on_screen);
    xTaskCreatePinnedToCore(display_task, "display", 8192, display ? &s_view : NULL, 5, NULL, 1);
}
