/* The screens of flowbot/setup.h, drawn with LVGL over the face. */
#ifndef FLOWBOT_LVGL_SETUP_H
#define FLOWBOT_LVGL_SETUP_H

#include "lvgl.h"

#include "flowbot/app.h"

typedef struct {
    fb_app_t *app;
    void (*act)(fb_setup_action_t action);
    lv_obj_t *root; /* NULL while there is nothing to set up */
    lv_obj_t *title;
    fb_setup_step_t step; /* the one drawn */
    uint32_t drawn_networks; /* app->networks_version that is drawn */
} fb_lvgl_setup_t;

/* `act` carries out what a step asks for. */
void fb_lvgl_setup_init(fb_lvgl_setup_t *ui, fb_app_t *app, void (*act)(fb_setup_action_t action));
/* Draws what the app says now. True while the setup covers the screen. */
bool fb_lvgl_setup_update(fb_lvgl_setup_t *ui, lv_obj_t *parent);

#endif /* FLOWBOT_LVGL_SETUP_H */
