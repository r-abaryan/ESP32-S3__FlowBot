/* The setup's screens: pressed like a finger would, through LVGL. */
#include <string.h>

#include "check.h"
#include "flowbot/lvgl_setup.h"

static fb_app_t app;
static fb_lvgl_setup_t ui;
static fb_setup_action_t asked;
static lv_color_t part[320 * 24];
static lv_point_t finger;
static bool pressed;

static void act(fb_setup_action_t action) { asked = action; }
static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
    (void)area; (void)pixels;
    lv_disp_flush_ready(driver);
}
static void read_finger(lv_indev_drv_t *driver, lv_indev_data_t *data) {
    (void)driver;
    data->point = finger;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static bool run(void) {
    bool shown = false;
    for (int i = 0; i < 6; i++) {
        shown = fb_lvgl_setup_update(&ui, lv_scr_act());
        lv_tick_inc(33);
        lv_timer_handler();
    }
    return shown;
}
static void tap(int x, int y) {
    finger = (lv_point_t){(lv_coord_t)x, (lv_coord_t)y};
    pressed = true;
    run();
    pressed = false;
    run();
}
static lv_obj_t *child(const lv_obj_class_t *class) {
    for (uint32_t i = 0; ui.root && i < lv_obj_get_child_cnt(ui.root); i++)
        if (lv_obj_check_type(lv_obj_get_child(ui.root, (int32_t)i), class)) return lv_obj_get_child(ui.root, (int32_t)i);
    return NULL;
}
static void tap_row(int row) {
    lv_obj_t *button = lv_obj_get_child(child(&lv_list_class), row);
    lv_obj_scroll_to_view(button, LV_ANIM_OFF);
    lv_obj_update_layout(button);
    lv_area_t area;
    lv_obj_get_coords(button, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2);
}
static void type_and_finish(const char *text) {
    lv_textarea_set_text(child(&lv_textarea_class), text);
    lv_area_t keys;
    lv_obj_get_coords(child(&lv_keyboard_class), &keys);
    /* The tick, at the bottom right, and the return key, in the second row. */
    static bool tick;
    tick = !tick;
    tap(keys.x2 - 20, tick ? keys.y2 - 18 : keys.y1 + 56);
}
static void setup_state(fb_wifi_state_t state, const char *has) {
    fb_app_event_t event = {.kind = FB_APP_EV_WIFI, .wifi = state};
    snprintf(event.wifi_name, sizeof(event.wifi_name), "%s", has);
    fb_app_handle(&app, &event);
}
static void networks(int count) {
    fb_app_event_t event = {.kind = FB_APP_EV_NETWORKS, .network_count = count};
    for (int i = 0; i < count; i++) snprintf(event.networks[i].ssid, sizeof(event.networks[i].ssid), "Net %d", i);
    fb_app_handle(&app, &event);
}

int main(void) {
    static lv_disp_draw_buf_t buffer;
    static lv_disp_drv_t display;
    static lv_indev_drv_t input;
    lv_init();
    lv_disp_draw_buf_init(&buffer, part, NULL, 320 * 24);
    lv_disp_drv_init(&display);
    display.hor_res = 320;
    display.ver_res = 240;
    display.draw_buf = &buffer;
    display.flush_cb = flush;
    lv_disp_drv_register(&display);
    lv_indev_drv_init(&input);
    input.type = LV_INDEV_TYPE_POINTER;
    input.read_cb = read_finger;
    lv_indev_drv_register(&input);

    fb_app_init(&app, NULL);
    fb_app_use_screen_setup(&app);
    fb_lvgl_setup_init(&ui, &app, act);
    CHECK(!run() && !ui.root, "nothing to set up: only the face");

    finger = (lv_point_t){160, 120};
    pressed = true; /* the finger that asked for it, still down */
    setup_state(FB_WIFI_SETUP, "");
    networks(12);
    CHECK(run() && lv_obj_get_child_cnt(child(&lv_list_class)) == 15, "every Wi-Fi, and three other ways");
    pressed = false;
    run();
    CHECK(app.setup.step == FB_SETUP_NETWORKS, "lifting that finger chooses nothing");

    tap_row(1);
    CHECK(app.setup.step == FB_SETUP_PASSWORD && strcmp(app.setup.ssid, "Net 1") == 0, "a tap chooses one");
    CHECK(strcmp(lv_label_get_text(ui.title), "Password of Net 1") == 0, "and asks for its password");
    lv_area_t keys, field;
    lv_obj_get_coords(child(&lv_keyboard_class), &keys);
    lv_obj_get_coords(child(&lv_textarea_class), &field);
    CHECK(field.y2 < keys.y1 && keys.y2 <= 239 && keys.x1 >= 0 && keys.x2 <= 319, "field and keyboard fit");
    tap(keys.x1 + 60, keys.y1 + 18);
    CHECK(strlen(lv_textarea_get_text(child(&lv_textarea_class))) == 1, "a key types a letter");
    type_and_finish("short");
    CHECK(app.setup.step == FB_SETUP_PASSWORD && strcmp(lv_textarea_get_text(child(&lv_textarea_class)), "short") == 0,
          "after a mistake, what was typed is still there");
    type_and_finish("long enough");
    CHECK(app.setup.step == FB_SETUP_CODE && asked == FB_SETUP_NOTHING, "then the code");
    type_and_finish("WDJB-MJHT");
    CHECK(asked == FB_SETUP_SEND && strcmp(app.setup.password, "long enough") == 0, "then all is sent");
    setup_state(FB_WIFI_CONNECTING, "");
    CHECK(!run() && !ui.root, "and the face is back");

    setup_state(FB_WIFI_SETUP, "Home");
    networks(1);
    run();
    CHECK(lv_obj_get_child_cnt(child(&lv_list_class)) == 5, "the Wi-Fi it has can stay");
    tap_row(1);
    tap(20, 20);
    CHECK(app.setup.step == FB_SETUP_NETWORKS, "back");
    tap_row(2);
    CHECK(asked == FB_SETUP_SEARCH && app.searching, "search again");
    tap_row(4);
    CHECK(asked == FB_SETUP_OPEN_PAGE && !run() && !ui.root, "a phone instead");
    return finish("lvgl_setup");
}
