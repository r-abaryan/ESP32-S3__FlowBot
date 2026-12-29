/*
 * FlowBot shared presentation painter — RGB565, dirty-region aware.
 *
 * This is the ONE shared presentation implementation used by both the
 * desktop (SDL2 texture upload) and the ESP32-S3 (LVGL lv_img + flush_cb)
 * display adapters. It draws the canonical FlowBot character sheet
 * (docs/CHARACTER.md: eyes+moutnly neon glyphs, no head plate, dark
 * background) from fb_face_params_t, mirroring src/render.c's geometry
 * exactly (same formulas, same layout) so the two stay visually
 * equivalent. The legacy RGB888 software renderer (src/render.c) is kept
 * ONLY as a parity reference; see tests/test_lvgl_paint.c.
 *
 * Hardware-independent: pure C11 + math.h, no LVGL/SDL/ESP-IDF/OS calls.
 * The backing pixel buffer is caller-owned (PSRAM + DMA-capable on
 * device); the painter never allocates. Time measurement is the caller's
 * job (dirty-pixel counts are reported for bandwidth estimates).
 *
 * Dirty-region contract: fb_painter_update() repaints the background only
 * inside the union of the previous and current glyph bounding boxes, then
 * redraws the glyphs (all glyph writes provably land inside the current
 * box, which is a subset of the dirty rect). First frame, size changes
 * and background-tint changes fall back to a full repaint.
 */
#ifndef FLOWBOT_LVGL_PAINT_H
#define FLOWBOT_LVGL_PAINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Integer pixel rect, inclusive bounds. valid=false means "nothing". */
typedef struct {
    int x0, y0, x1, y1;
    bool valid;
} fb_dirty_rect_t;

typedef struct {
    int width, height;
    fb_dirty_rect_t last_glyph; /* glyph extents drawn by the previous update */
    float last_bg_r, last_bg_g, last_bg_b;
    bool has_last;
    /* Statistics (caller reads for perf/bandwidth estimates). */
    uint32_t updates;        /* total update calls */
    uint32_t full_repaints;  /* updates that repainted the whole frame */
    uint32_t last_dirty_px;  /* pixel count of the last dirty rect */
} fb_painter_t;

void fb_painter_init(fb_painter_t *painter, int width, int height);

/*
 * Paint one frame into `pixels` (width*height RGB565, row-major).
 * `dirty_out` receives the invalidated rect (full frame on fallback).
 * Returns false on bad args (buffer untouched).
 */
bool fb_painter_update(fb_painter_t *painter, uint16_t *pixels,
                       const fb_face_params_t *params,
                       const fb_config_t *config,
                       fb_dirty_rect_t *dirty_out);

/* Current-frame glyph bounding box without painting (for tests/tools). */
fb_dirty_rect_t fb_painter_glyph_bbox(int width, int height,
                                      const fb_face_params_t *params,
                                      const fb_config_t *config);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_LVGL_PAINT_H */
