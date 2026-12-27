/*
 * LVGL face view — shared presentation adapter (guarded).
 *
 * Compiled ONLY when the platform defines FB_HAVE_LVGL (ESP-IDF build with
 * LVGL linked) and provides <lvgl.h>. The host/simulator build does not
 * define it and uses src/render.c's software framebuffer instead, driven by
 * the exact same fb_face_params_t. Both renderers must stay glyph-equivalent:
 * eyes+moutnly neon glyphs, no head plate (docs/CHARACTER.md).
 *
 * LVGL usage is deliberately minimal objects (arc/line/label-free canvas
 * drawing via lv_obj draw events is avoided): we keep one full-screen
 * lv_img backed by an RGB565 framebuffer the platform flushes partially
 * (PSRAM + DMA on device), and redraw glyphs into it each frame from
 * fb_face_params_t. Partial/dirty flushing is the LVGL driver's job; the
 * 320x240 RGB565 frame is 153,600 bytes.
 */
#ifdef FB_HAVE_LVGL
#include "flowbot/lvgl_view.h"

#include <string.h>

#include "lvgl.h"

#define FB_LVGL_LINE_W 6

static void draw_line_px(fb_lvgl_view_t *v, int x0, int y0, int x1, int y1,
                         uint16_t color) {
    /* Bresenham into the RGB565 backing store. */
    int dx = x1 >= x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 >= y0 ? -(y1 - y0) : (y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        for (int oy = -FB_LVGL_LINE_W / 2; oy <= FB_LVGL_LINE_W / 2; oy++)
            for (int ox = -FB_LVGL_LINE_W / 2; ox <= FB_LVGL_LINE_W / 2; ox++) {
                int x = x0 + ox, y = y0 + oy;
                if (x >= 0 && y >= 0 && x < v->width && y < v->height)
                    v->pixels[(size_t)y * (size_t)v->width + (size_t)x] = color;
            }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static uint16_t rgb565(float r, float g, float b) {
    int ri = (int)(r * 31.0f + 0.5f), gi = (int)(g * 63.0f + 0.5f);
    int bi = (int)(b * 31.0f + 0.5f);
    if (ri < 0) ri = 0; if (ri > 31) ri = 31;
    if (gi < 0) gi = 0; if (gi > 63) gi = 63;
    if (bi < 0) bi = 0; if (bi > 31) bi = 31;
    return (uint16_t)((ri << 11) | (gi << 5) | bi);
}

bool fb_lvgl_view_init(fb_lvgl_view_t *view, lv_obj_t *parent, int width,
                       int height, uint16_t *pixels, size_t pixels_cap) {
    if (!view || !parent || !pixels || width <= 0 || height <= 0 ||
        pixels_cap < (size_t)width * (size_t)height) return false;
    memset(view, 0, sizeof(*view));
    view->width = width; view->height = height; view->pixels = pixels;
    view->img = lv_img_create(parent);
    if (!view->img) return false;
    lv_img_set_src(view->img, &(lv_img_dsc_t){
        .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = (uint16_t)width,
        .header.h = (uint16_t)height, .data_size = (uint32_t)(width * height * 2),
        .data = (const uint8_t *)pixels});
    lv_obj_set_pos(view->img, 0, 0);
    return true;
}

void fb_lvgl_view_update(fb_lvgl_view_t *view, const fb_face_params_t *p,
                         const fb_config_t *config) {
    if (!view || !view->pixels || !view->img || !p || !config) return;
    const int W = view->width, H = view->height;
    uint16_t bg = rgb565(p->bg_r * 0.55f + 0.035f, p->bg_g * 0.55f + 0.045f,
                         p->bg_b * 0.55f + 0.070f);
    for (size_t i = 0; i < (size_t)W * (size_t)H; i++) view->pixels[i] = bg;

    float ar = p->accent_r, ag = p->accent_g, ab = p->accent_b;
    if (ar + ag + ab <= 0.03f) {
        ar = config->eye_r / 255.0f; ag = config->eye_g / 255.0f; ab = config->eye_b / 255.0f;
    }
    uint16_t fg = rgb565(ar, ag, ab);
    int cx = W / 2, eye_y = (int)(H * 0.38f);
    int gap = (int)(W * 0.205f * (config->eye_spacing > 0 ? config->eye_spacing : 1.0f));
    float open = p->eye_open_effective < 0 ? 0 : (p->eye_open_effective > 1 ? 1 : p->eye_open_effective);

    if (p->eye_pill > 0.02f) { /* upright capsules: vertical thick lines */
        int half = (int)(H * 0.16f * open * p->eye_pill);
        if (half < 2) half = 2;
        draw_line_px(view, cx - gap, eye_y - half, cx - gap, eye_y + half, fg);
        draw_line_px(view, cx + gap, eye_y - half, cx + gap, eye_y + half, fg);
    }
    if (p->eye_arc > 0.02f) { /* happy arcs: short ^ strokes */
        int r = (int)(W * 0.07f);
        draw_line_px(view, cx - gap - r, eye_y, cx - gap, eye_y - r, fg);
        draw_line_px(view, cx - gap, eye_y - r, cx - gap + r, eye_y, fg);
        draw_line_px(view, cx + gap - r, eye_y, cx + gap, eye_y - r, fg);
        draw_line_px(view, cx + gap, eye_y - r, cx + gap + r, eye_y, fg);
    }
    if (p->eye_x > 0.02f) {
        int r = (int)(W * 0.06f);
        draw_line_px(view, cx - gap - r, eye_y - r, cx - gap + r, eye_y + r, fg);
        draw_line_px(view, cx - gap - r, eye_y + r, cx - gap + r, eye_y - r, fg);
        draw_line_px(view, cx + gap - r, eye_y - r, cx + gap + r, eye_y + r, fg);
        draw_line_px(view, cx + gap - r, eye_y + r, cx + gap + r, eye_y - r, fg);
    }
    int my = (int)(H * 0.66f);
    if (p->mouth_smile_w > 0.02f) { /* smile (+) / frown (-) arc approximated by 3 segments */
        int dir = p->mouth_curve >= 0 ? 1 : -1;
        int w2 = (int)(W * 0.13f), dip = (int)(H * 0.05f) * dir;
        draw_line_px(view, cx - w2, my, cx - w2 / 2, my + dip, fg);
        draw_line_px(view, cx - w2 / 2, my + dip, cx + w2 / 2, my + dip, fg);
        draw_line_px(view, cx + w2 / 2, my + dip, cx + w2, my, fg);
    }
    if (p->mouth_dots_w > 0.02f) {
        for (int i = -1; i <= 1; i++)
            draw_line_px(view, cx + i * (int)(W * 0.09f), my, cx + i * (int)(W * 0.09f), my, fg);
    }
    if (p->mouth_wave_w > 0.02f) { /* level would modulate bar heights in params->mouth_open */
        int lvl = (int)(p->mouth_open * H * 0.10f);
        if (lvl < 2) lvl = 2;
        for (int i = 0; i < 5; i++) {
            int bx = cx + (i - 2) * (int)(W * 0.09f);
            draw_line_px(view, bx, my - lvl, bx, my + lvl, fg);
        }
    }
    if (p->mouth_question_w > 0.02f) { /* "?" hook + dot */
        draw_line_px(view, cx, my - (int)(H * 0.08f), cx, my - (int)(H * 0.03f), fg);
        draw_line_px(view, cx, my, cx, my, fg);
    }
    if (p->mouth_check_w > 0.02f) {
        draw_line_px(view, cx - (int)(W * 0.10f), my, cx - (int)(W * 0.03f), my + (int)(H * 0.07f), fg);
        draw_line_px(view, cx - (int)(W * 0.03f), my + (int)(H * 0.07f), cx + (int)(W * 0.12f), my - (int)(H * 0.08f), fg);
    }
    lv_obj_invalidate(view->img);
}
#endif /* FB_HAVE_LVGL */
/* Non-LVGL builds: keep this TU a valid (empty) translation unit. */
typedef int fb_lvgl_view_tu_marker_t;
