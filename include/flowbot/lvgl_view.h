/* LVGL face view (guarded): see src/lvgl_view.c. Without FB_HAVE_LVGL this
 * header is inert and the software renderer (src/render.c) is used. */
#ifndef FLOWBOT_LVGL_VIEW_H
#define FLOWBOT_LVGL_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

#ifdef FB_HAVE_LVGL
struct _lv_obj_t;
typedef struct {
    struct _lv_obj_t *img;
    uint16_t *pixels; /* caller-owned RGB565 backing store, width*height */
    int width, height;
} fb_lvgl_view_t;

/* Creates the lv_img child of `parent`, stores it in view->img, and points
 * it at the caller-owned `pixels` backing store (width*height RGB565).
 * Returns false on bad args / allocation failure. Caller owns both the
 * backing store and the LVGL object tree (parent). */
bool fb_lvgl_view_init(fb_lvgl_view_t *view, struct _lv_obj_t *parent, int width,
                       int height, uint16_t *pixels, size_t pixels_cap);
void fb_lvgl_view_update(fb_lvgl_view_t *view, const fb_face_params_t *params,
                         const fb_config_t *config);
#else
typedef struct { void *pixels; int width, height; } fb_lvgl_view_t;
#endif

#endif /* FLOWBOT_LVGL_VIEW_H */
