/* Draws the microphone button (talk.h) with what belongs to it, and a red dot at
 * the top while it records: the finger covers the button. */
#ifndef FLOWBOT_LVGL_TALK_H
#define FLOWBOT_LVGL_TALK_H

#include "flowbot/talk.h"

#ifdef FB_HAVE_LVGL
#include "lvgl.h"

#include "flowbot/icons.h"

#define FB_LVGL_ICON_SIZE 30

typedef struct {
    lv_obj_t *button, *button_icon;
    lv_obj_t *cancel; /* once it is locked */
    lv_obj_t *lock;   /* above the button: where to slide */
    lv_obj_t *dot;
    fb_talk_look_t look;
    int ring;
    lv_img_dsc_t icons[FB_ICON_COUNT]; /* LVGL keeps pointers to both */
    uint8_t covers[FB_ICON_COUNT][FB_LVGL_ICON_SIZE * FB_LVGL_ICON_SIZE];
} fb_lvgl_talk_t;

/* fb_talk_place() has put the button in its place. `ui` has to stay. */
void fb_lvgl_talk_init(fb_lvgl_talk_t *ui, lv_obj_t *parent, const fb_talk_t *talk);
/* For each frame. It only draws what is different. */
void fb_lvgl_talk_update(fb_lvgl_talk_t *ui, const fb_talk_t *talk);
#endif

#endif /* FLOWBOT_LVGL_TALK_H */
