/* The screens of the setup - see include/flowbot/lvgl_setup.h. */
#include "flowbot/lvgl_setup.h"

#include <stdio.h>
#include <string.h>

/* A finger needs about 7 mm. */
#define ROW_HEIGHT 38

/* Rows that are no network. */
enum { ROW_KEEP = -1, ROW_OTHER = -2, ROW_SEARCH = -3, ROW_PHONE = -4 };

static void set_text(lv_obj_t *label, const char *text) {
    if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

/* The events only change the app: fb_lvgl_setup_update() draws it, when the
 * widget that was pressed can safely go away. */

static void row_pressed(lv_event_t *event) {
    fb_lvgl_setup_t *ui = lv_event_get_user_data(event);
    int row = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    fb_setup_t *setup = &ui->app->setup;
    fb_setup_action_t action = FB_SETUP_NOTHING;
    switch (row) {
    case ROW_KEEP: action = fb_setup_keep(setup); break;
    case ROW_OTHER: action = fb_setup_other(setup); break;
    case ROW_SEARCH: action = fb_app_search(ui->app); break;
    case ROW_PHONE: action = fb_setup_phone(setup); break;
    default:
        if (row < ui->app->network_count)
            action = fb_setup_choose(setup, &ui->app->networks[row]);
    }
    if (action != FB_SETUP_NOTHING) ui->act(action);
}

static void back_pressed(lv_event_t *event) {
    fb_lvgl_setup_t *ui = lv_event_get_user_data(event);
    fb_setup_back(&ui->app->setup);
}

static void typed(lv_event_t *event) {
    fb_lvgl_setup_t *ui = lv_event_get_user_data(event);
    const char *text = lv_textarea_get_text(lv_event_get_target(event));
    fb_setup_action_t action = fb_setup_typed(&ui->app->setup, text);
    if (action != FB_SETUP_NOTHING) ui->act(action);
}

static void add_row(fb_lvgl_setup_t *ui, lv_obj_t *list, const char *icon, const char *text, int row) {
    lv_obj_t *button = lv_list_add_btn(list, icon, text);
    lv_obj_set_height(button, ROW_HEIGHT);
    lv_obj_set_user_data(button, (void *)(intptr_t)row);
    /* It would run through a long name for ever. */
    lv_label_set_long_mode(lv_obj_get_child(button, -1), LV_LABEL_LONG_DOT);
    lv_obj_add_event_cb(button, row_pressed, LV_EVENT_CLICKED, ui);
}

static void draw_networks(fb_lvgl_setup_t *ui) {
    const fb_app_t *app = ui->app;
    lv_obj_set_width(ui->title, lv_pct(96));
    lv_obj_align(ui->title, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_t *list = lv_list_create(ui->root);
    lv_obj_set_size(list, lv_pct(100), lv_obj_get_height(ui->root) - 40);
    lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
    if (app->wifi_name[0]) {
        char text[FB_WIFI_SSID_MAX + 8];
        snprintf(text, sizeof(text), "Keep %s", app->wifi_name);
        add_row(ui, list, LV_SYMBOL_OK, text, ROW_KEEP);
    }
    for (int i = 0; i < app->network_count; i++)
        add_row(ui, list, LV_SYMBOL_WIFI, app->networks[i].ssid, i);
    add_row(ui, list, LV_SYMBOL_REFRESH, "Search again", ROW_SEARCH);
    add_row(ui, list, LV_SYMBOL_KEYBOARD, "Another Wi-Fi", ROW_OTHER);
    add_row(ui, list, LV_SYMBOL_CALL, "Use a phone instead", ROW_PHONE);
}

static void draw_typing(fb_lvgl_setup_t *ui) {
    lv_obj_t *back = lv_btn_create(ui->root);
    lv_obj_set_size(back, 48, 36);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 2, 2);
    lv_obj_add_event_cb(back, back_pressed, LV_EVENT_CLICKED, ui);
    lv_obj_t *arrow = lv_label_create(back);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_center(arrow);
    lv_obj_set_width(ui->title, lv_obj_get_width(ui->root) - 60);
    lv_obj_align(ui->title, LV_ALIGN_TOP_LEFT, 56, 4);

    lv_obj_t *field = lv_textarea_create(ui->root);
    lv_textarea_set_one_line(field, true);
    /* What is typed stays readable: the keys are small. */
    lv_textarea_set_max_length(field, ui->step == FB_SETUP_NAME ? FB_WIFI_SSID_MAX - 1
                                      : ui->step == FB_SETUP_PASSWORD ? FB_WIFI_PASSWORD_MAX - 1
                                                                      : FB_CLIENT_CODE_MAX - 1);
    lv_obj_set_width(field, lv_pct(98));
    lv_obj_align(field, LV_ALIGN_TOP_MID, 0, 42);

    lv_obj_t *keyboard = lv_keyboard_create(ui->root);
    lv_obj_set_size(keyboard, lv_pct(100), lv_obj_get_height(ui->root) - 86);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(keyboard, field);
    if (ui->step == FB_SETUP_CODE) lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_UPPER);
    /* Both the tick and the return key end the typing. */
    lv_obj_add_event_cb(field, typed, LV_EVENT_READY, ui);
    lv_obj_add_event_cb(keyboard, back_pressed, LV_EVENT_CANCEL, ui);
}

static void draw(fb_lvgl_setup_t *ui, lv_obj_t *parent) {
    if (ui->root) lv_obj_del(ui->root);
    ui->root = lv_obj_create(parent);
    lv_obj_remove_style_all(ui->root);
    lv_obj_set_size(ui->root, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(ui->root, lv_color_hex(0x0B1118), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui->root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(ui->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_update_layout(ui->root);
    ui->title = lv_label_create(ui->root);
    lv_obj_set_style_text_color(ui->title, lv_color_white(), LV_PART_MAIN);
    lv_label_set_long_mode(ui->title, LV_LABEL_LONG_WRAP);
    if (ui->step == FB_SETUP_NETWORKS) draw_networks(ui);
    else draw_typing(ui);
    /* The finger that opened this screen presses nothing on it. */
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input))
        lv_indev_wait_release(input);
}

void fb_lvgl_setup_init(fb_lvgl_setup_t *ui, fb_app_t *app, void (*act)(fb_setup_action_t action)) {
    memset(ui, 0, sizeof(*ui));
    ui->app = app;
    ui->act = act;
}

bool fb_lvgl_setup_update(fb_lvgl_setup_t *ui, lv_obj_t *parent) {
    const fb_app_t *app = ui->app;
    if (!fb_app_setup_shown(app)) {
        if (ui->root) lv_obj_del(ui->root);
        ui->root = NULL;
        return false;
    }
    if (!ui->root || ui->step != app->setup.step ||
        (ui->step == FB_SETUP_NETWORKS && ui->drawn_networks != app->networks_version)) {
        ui->step = app->setup.step;
        ui->drawn_networks = app->networks_version;
        draw(ui, parent);
    }
    char text[96];
    fb_app_setup_text(app, text, sizeof(text));
    set_text(ui->title, text);
    return true;
}
