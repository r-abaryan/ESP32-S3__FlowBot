/* LVGL face view (guarded): thin adapter over the shared painter.
 * Without FB_HAVE_LVGL this header is inert and the legacy software
 * renderer (src/render.c) is used. With FB_HAVE_LVGL (pinned LVGL 8.3.11,
 * host suites or ESP-IDF firmware) the view owns a persistent lv_img_dsc_t
 * (LVGL keeps the src pointer for variable sources) plus an fb_painter_t;
 * see src/lvgl_view.c.
 */
#ifndef FLOWBOT_LVGL_VIEW_H
#define FLOWBOT_LVGL_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

#ifdef FB_HAVE_LVGL
#include "lvgl.h"

#include "flowbot/lvgl_paint.h"

typedef struct {
    lv_obj_t *img;
    lv_obj_t *caption; /* approval summary/risk text overlay (LVGL-owned) */
    lv_img_dsc_t dsc; /* view-owned: LVGL keeps this pointer */
    fb_painter_t painter;
    uint16_t *pixels; /* caller-owned RGB565 backing store, width*height */
    int width, height;
} fb_lvgl_view_t;

/* Creates the lv_img child of `parent`, stores it in view->img, and points
 * the view-owned descriptor at the caller-owned `pixels` backing store
 * (width*height RGB565). Returns false on bad args / allocation failure. */
bool fb_lvgl_view_init(fb_lvgl_view_t *view, lv_obj_t *parent, int width,
                       int height, uint16_t *pixels, size_t pixels_cap);
/* Deletes the lv_img child and clears the view (descriptor included).
 * The backing store stays caller-owned. Safe on a zeroed/failed view. */
void fb_lvgl_view_deinit(fb_lvgl_view_t *view);
/* Re-point at a new backing store/size (descriptor stays view-owned;
 * forces a full repaint on the next update). False on bad args. */
bool fb_lvgl_view_resize(fb_lvgl_view_t *view, int width, int height,
                         uint16_t *pixels, size_t pixels_cap);
void fb_lvgl_view_update(fb_lvgl_view_t *view, const fb_face_params_t *params,
                         const fb_config_t *config);
/* Show the exact approval request (summary + risk) as visible text.
 * Empty summary hides the overlay. Text is copied by LVGL label. */
void fb_lvgl_view_show_caption(fb_lvgl_view_t *view, const char *summary,
                               const char *risk);
/* Read-back for tests: current caption text ("" when hidden). */
const char *fb_lvgl_view_caption(const fb_lvgl_view_t *view);
#else
typedef struct { void *pixels; int width, height; } fb_lvgl_view_t;
#endif

#endif /* FLOWBOT_LVGL_VIEW_H */
