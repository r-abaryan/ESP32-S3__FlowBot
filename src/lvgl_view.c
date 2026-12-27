/*
 * LVGL face view — thin adapter over the shared painter (src/lvgl_paint.c).
 *
 * Compiled ONLY when the platform defines FB_HAVE_LVGL and provides
 * <lvgl.h>. The host build links pinned LVGL 8.3.11 for the screenshot /
 * interaction suites; the ESP32-S3 firmware uses the ESP component
 * registry copy of the same version. The pixels are drawn by the shared,
 * hardware-independent painter (the same glyphs the legacy RGB888
 * renderer in src/render.c draws, in RGB565 here): this file owns no
 * drawing logic, only LVGL object lifetime and dirty-region forwarding.
 *
 * Lifetime: the lv_img_dsc_t descriptor lives in the view struct
 * (view-owned persistent memory initialised by fb_lvgl_view_init and
 * cleared by fb_lvgl_view_deinit). LVGL 8.3.11 stores the `src` pointer
 * (case LV_IMG_SRC_VARIABLE: `img->src = src`) without copying it, so a
 * stack temporary would dangle after init returns.
 *
 * Rendering: each update repaints via the shared painter (dirty-region
 * aware) and invalidates ONLY the reported dirty rect with
 * lv_obj_invalidate_area(), so LVGL's flush_cb transfers partial areas.
 * First frame / resize / background-tint change fall back to full-frame.
 * The backing store is caller-owned (PSRAM + DMA-capable on device).
 */
#ifdef FB_HAVE_LVGL
#include "flowbot/lvgl_view.h"

#include <string.h>

#include "lvgl.h"

#include "flowbot/lvgl_paint.h"

bool fb_lvgl_view_init(fb_lvgl_view_t *view, lv_obj_t *parent, int width,
                       int height, uint16_t *pixels, size_t pixels_cap) {
    if (!view || !parent || !pixels || width <= 0 || height <= 0 ||
        pixels_cap < (size_t)width * (size_t)height) return false;
    memset(view, 0, sizeof(*view));
    view->width = width;
    view->height = height;
    view->pixels = pixels;
    view->dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    view->dsc.header.w = (lv_coord_t)width;
    view->dsc.header.h = (lv_coord_t)height;
    view->dsc.data_size = (uint32_t)((size_t)width * (size_t)height * 2u);
    view->dsc.data = (const uint8_t *)pixels;
    fb_painter_init(&view->painter, width, height);
    view->img = lv_img_create(parent);
    if (!view->img) {
        memset(view, 0, sizeof(*view));
        return false;
    }
    lv_img_set_src(view->img, &view->dsc);
    lv_obj_set_pos(view->img, 0, 0);
    return true;
}

void fb_lvgl_view_deinit(fb_lvgl_view_t *view) {
    if (!view) return;
    if (view->img) {
        lv_obj_del(view->img);
        view->img = NULL;
    }
    view->pixels = NULL;
    view->width = view->height = 0;
    memset(&view->dsc, 0, sizeof(view->dsc));
    memset(&view->painter, 0, sizeof(view->painter));
}

bool fb_lvgl_view_resize(fb_lvgl_view_t *view, int width, int height,
                         uint16_t *pixels, size_t pixels_cap) {
    if (!view || !pixels || width <= 0 || height <= 0 ||
        pixels_cap < (size_t)width * (size_t)height) return false;
    view->width = width;
    view->height = height;
    view->pixels = pixels;
    /* Re-point the persistent descriptor at the new store; LVGL keeps the
     * pointer (variable source), so the struct itself must stay put. */
    view->dsc.header.w = (lv_coord_t)width;
    view->dsc.header.h = (lv_coord_t)height;
    view->dsc.data_size = (uint32_t)((size_t)width * (size_t)height * 2u);
    view->dsc.data = (const uint8_t *)pixels;
    fb_painter_init(&view->painter, width, height);
    if (view->img) {
        lv_img_set_src(view->img, &view->dsc);
        lv_obj_set_pos(view->img, 0, 0);
        lv_obj_invalidate(view->img);
    }
    return true;
}

void fb_lvgl_view_update(fb_lvgl_view_t *view, const fb_face_params_t *p,
                         const fb_config_t *config) {
    if (!view || !view->pixels || !view->img || !p || !config) return;
    fb_dirty_rect_t dirty;
    if (!fb_painter_update(&view->painter, view->pixels, p, config, &dirty))
        return;
    if (!dirty.valid) return;
    if (dirty.x0 <= 0 && dirty.y0 <= 0 && dirty.x1 >= view->width - 1 &&
        dirty.y1 >= view->height - 1) {
        lv_obj_invalidate(view->img);
        return;
    }
    lv_area_t a;
    a.x1 = (lv_coord_t)(dirty.x0 < 0 ? 0 : dirty.x0);
    a.y1 = (lv_coord_t)(dirty.y0 < 0 ? 0 : dirty.y0);
    a.x2 = (lv_coord_t)(dirty.x1 >= view->width ? view->width - 1 : dirty.x1);
    a.y2 = (lv_coord_t)(dirty.y1 >= view->height ? view->height - 1 : dirty.y1);
    lv_obj_invalidate_area(view->img, &a);
}
#endif /* FB_HAVE_LVGL */
/* Non-LVGL builds: keep this TU a valid (empty) translation unit. */
typedef int fb_lvgl_view_tu_marker_t;
