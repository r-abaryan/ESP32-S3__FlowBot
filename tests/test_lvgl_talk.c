/* The microphone button as it is drawn. */
#include "check.h"
#include "flowbot/lvgl_talk.h"

static lv_color_t part[320 * 24], screen[240][320];
static fb_lvgl_talk_t ui;
static fb_talk_t talk;
static int drawn;

static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
    for (int y = area->y1; y <= area->y2; y++)
        for (int x = area->x1; x <= area->x2; x++) screen[y][x] = *pixels++;
    drawn++;
    lv_disp_flush_ready(driver);
}
static void run(void) {
    drawn = 0;
    fb_lvgl_talk_update(&ui, &talk);
    lv_tick_inc(40);
    lv_timer_handler();
}
static bool is(int x, int y, lv_color_t color) { return screen[y][x].full == color.full; }

int main(void) {
    static lv_disp_draw_buf_t buffer;
    static lv_disp_drv_t display;
    lv_init();
    lv_disp_draw_buf_init(&buffer, part, NULL, 320 * 24);
    lv_disp_drv_init(&display);
    display.hor_res = 320;
    display.ver_res = 240;
    display.draw_buf = &buffer;
    display.flush_cb = flush;
    lv_disp_drv_register(&display);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);

    lv_color_t red = lv_color_hex(0xF43F5E), green = lv_color_hex(0x4ADE80), black = lv_color_black();
    int edge_x, lock_y, dot_x = 320 - 10 - 7, dot_y = 19;
    fb_talk_place(&talk, 320, 240);
    edge_x = talk.x - FB_TALK_SIZE / 2 + 6;
    lock_y = talk.y - FB_TALK_SIZE / 2 - 41;
    fb_lvgl_talk_init(&ui, lv_scr_act(), &talk);
    run();
    CHECK(is(talk.x, talk.y, black) && is(edge_x, talk.y, black) && is(dot_x, dot_y, black), "hidden, nothing of it is seen");

    talk.allowed = true;
    run();
    CHECK(is(talk.x, talk.y - 5, lv_color_hex(0x22D3EE)), "shown with a microphone");
    CHECK(!is(edge_x, talk.y, black) && !is(edge_x, talk.y, red), "that is not red");
    CHECK(is(dot_x, dot_y, black), "and no dot");
    run();
    CHECK(drawn == 0, "the same is not drawn again");

    talk.recording = true;
    run();
    CHECK(is(edge_x, talk.y, red) && is(dot_x, dot_y, red), "recording is red, also where no finger is");
    talk.level = 1.0f;
    run();
    CHECK(drawn > 0 && !is(talk.x - FB_TALK_SIZE / 2 - 7, talk.y, black), "its ring grows with the voice");

    talk.leaving = true;
    run();
    CHECK(!is(edge_x, talk.y, red) && is(talk.x, talk.y, lv_color_white()) && !is(talk.x, talk.y - 8, lv_color_white()), "about to be cancelled: no red, no microphone");
    CHECK(is(dot_x, dot_y, red), "but it still records");

    talk.leaving = false;
    run();
    CHECK(!is(talk.x + 15, lock_y, black), "while it is held, a lock shows where to slide");
    talk.locked = true;
    run();
    CHECK(is(edge_x, talk.y, green) && !is(talk.x, talk.y, green), "locked, the button sends");
    CHECK(is(talk.cancel_x, talk.y, lv_color_white()), "the other one cancels");
    CHECK(is(talk.x + 15, lock_y, black), "the lock has gone");
    CHECK(is(dot_x, dot_y, red), "it still records");
    talk.asking = true;
    run();
    CHECK(is(edge_x, talk.y, green) && is(talk.cancel_x, talk.y, lv_color_white()), "time up: both stay");
    CHECK(is(dot_x, dot_y, black), "but the microphone is off");

    talk.recording = talk.locked = talk.asking = false;
    talk.sending = true;
    run();
    CHECK(is(talk.x, talk.y, green) && !is(edge_x, talk.y, green), "sending: the plane without its bright button");
    CHECK(is(talk.cancel_x, talk.y, black), "nothing to cancel");

    talk.sending = talk.allowed = false;
    run();
    CHECK(is(talk.x, talk.y, black) && is(talk.cancel_x, talk.y, black) && is(dot_x, dot_y, black), "hidden again");
    return finish("lvgl_talk");
}
