/*
 * FlowBot shared presentation painter — see include/flowbot/lvgl_paint.h.
 *
 * Mirrors src/render.c geometry exactly (same formulas in RGB565), so host
 * screenshots and the device panel draw the same glyphs from the same
 * params. Dirty regions: every glyph write lands inside the current
 * glyph bbox; the background is repainted only inside the union of the
 * previous and current glyph bboxes.
 */
#include "flowbot/lvgl_paint.h"

#include <math.h>
#include <string.h>

#ifndef FB_PAINTER_PI
#define FB_PAINTER_PI 3.14159265f
#endif

static float clampf(float v, float lo, float hi) {
    if (!(v >= lo)) return lo; /* catches NaN as below-lo */
    return v > hi ? hi : v;
}
static float weight(float v) { return clampf(v, 0.0f, 1.0f); }
static uint8_t to_u8(float v) {
    v = clampf(v, 0.0f, 1.0f);
    return (uint8_t)(v * 255.0f + 0.5f);
}

static uint16_t rgb565(float r, float g, float b) {
    int ri = (int)(clampf(r, 0.0f, 1.0f) * 31.0f + 0.5f);
    int gi = (int)(clampf(g, 0.0f, 1.0f) * 63.0f + 0.5f);
    int bi = (int)(clampf(b, 0.0f, 1.0f) * 31.0f + 0.5f);
    if (ri < 0) ri = 0;
    if (ri > 31) ri = 31;
    if (gi < 0) gi = 0;
    if (gi > 63) gi = 63;
    if (bi < 0) bi = 0;
    if (bi > 31) bi = 31;
    return (uint16_t)((ri << 11) | (gi << 5) | bi);
}

/* ---- layout model shared with render.c ---- */
typedef struct {
    float cx, eye_y, gap, thick, min_dim;
    float eye_size, spacing, tilt, open;
    float mx, my, mrx, curve;
    uint8_t ar, ag, ab;
    float w_pill, w_arc, w_x;
    float w_smile, w_dots, w_wave, w_q, w_check;
    float bg_r, bg_g, bg_b;
    float look_x, look_y; /* where the eyes look, in pixels */
    int W, H;
} layout_t;

static void resolve(const fb_face_params_t *p, const fb_config_t *config,
                    int W, int H, layout_t *L) {
    L->W = W; L->H = H;
    L->min_dim = (float)(W < H ? W : H);
    L->cx = W * 0.5f;
    L->eye_size = config->eye_size > 0 ? config->eye_size : 1.0f;
    L->spacing = config->eye_spacing > 0 ? config->eye_spacing : 1.0f;
    L->tilt = clampf(p->head_tilt, -1.0f, 1.0f);
    L->open = clampf(p->eye_open_effective, 0.0f, 1.0f);
    L->gap = L->min_dim * 0.205f * L->spacing;
    L->eye_y = H * 0.38f;
    L->thick = L->min_dim * 0.038f * L->eye_size;
    if (L->thick < 1.5f) L->thick = 1.5f;
    L->ar = config->eye_r; L->ag = config->eye_g; L->ab = config->eye_b;
    if (p->accent_r + p->accent_g + p->accent_b > 0.03f) {
        L->ar = to_u8(p->accent_r); L->ag = to_u8(p->accent_g);
        L->ab = to_u8(p->accent_b);
    }
    L->w_pill = weight(p->eye_pill);
    L->w_arc = weight(p->eye_arc);
    L->w_x = weight(p->eye_x);
    if (L->w_pill + L->w_arc + L->w_x < 0.01f) L->w_pill = 1.0f;
    L->mx = L->cx + L->tilt * L->min_dim * 0.03f;
    L->my = H * 0.66f;
    L->mrx = L->min_dim * (0.110f + 0.090f * clampf(p->mouth_width, 0.0f, 1.0f));
    L->curve = clampf(p->mouth_curve, -1.0f, 1.0f);
    L->w_smile = weight(p->mouth_smile_w);
    L->w_dots = weight(p->mouth_dots_w);
    L->w_wave = weight(p->mouth_wave_w);
    L->w_q = weight(p->mouth_question_w);
    L->w_check = weight(p->mouth_check_w);
    if (L->w_smile + L->w_dots + L->w_wave + L->w_q + L->w_check < 0.01f)
        L->w_smile = 1.0f;
    L->look_x = clampf(p->gaze_x, -1.0f, 1.0f) * L->min_dim * FB_GAZE_X;
    L->look_y = clampf(p->gaze_y, -1.0f, 1.0f) * L->min_dim * FB_GAZE_Y;
    L->bg_r = p->bg_r; L->bg_g = p->bg_g; L->bg_b = p->bg_b;
}

/* Conservative glyph extents: every glyph write below must stay inside. */
static void bbox_grow(fb_dirty_rect_t *b, float x0, float y0, float x1, float y1,
                      int W, int H) {
    int ix0 = (int)floorf(x0) - 8, iy0 = (int)floorf(y0) - 8;
    int ix1 = (int)ceilf(x1) + 8, iy1 = (int)ceilf(y1) + 8;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 >= W) ix1 = W - 1;
    if (iy1 >= H) iy1 = H - 1;
    if (!b->valid) {
        b->x0 = ix0; b->y0 = iy0; b->x1 = ix1; b->y1 = iy1; b->valid = true;
    } else {
        if (ix0 < b->x0) b->x0 = ix0;
        if (iy0 < b->y0) b->y0 = iy0;
        if (ix1 > b->x1) b->x1 = ix1;
        if (iy1 > b->y1) b->y1 = iy1;
    }
}

fb_dirty_rect_t fb_painter_glyph_bbox(int width, int height,
                                      const fb_face_params_t *p,
                                      const fb_config_t *config) {
    fb_dirty_rect_t b;
    memset(&b, 0, sizeof(b));
    if (width <= 0 || height <= 0 || !p || !config) return b;
    layout_t L;
    resolve(p, config, width, height, &L);
    float pupil = clampf(p->pupil_scale, 0.0f, 1.5f);
    for (int side = 0; side < 2; side++) {
        float ex = L.cx + (side == 0 ? -L.gap : L.gap) + L.look_x;
        float ey = L.eye_y + (side == 0 ? -L.tilt : L.tilt) * L.min_dim * 0.02f + L.look_y;
        if (L.w_pill > 0.01f) {
            float rx = L.min_dim * 0.062f * L.eye_size;
            float ry_full = L.min_dim * (0.145f + 0.045f * pupil) * L.eye_size;
            float ry = ry_full * (0.10f + 0.90f * L.open);
            if (ry < rx) ry = rx;
            /* halo uses 2.1x/1.25x radii; blink squashes toward a dot */
            bbox_grow(&b, ex - rx * 2.1f - L.thick, ey - ry * 1.25f - L.thick,
                      ex + rx * 2.1f + L.thick, ey + ry * 1.25f + L.thick,
                      width, height);
        }
        if (L.w_arc > 0.01f) {
            float rx = L.min_dim * 0.095f * L.eye_size;
            float ry = L.min_dim * 0.078f * L.eye_size * (0.18f + 0.82f * L.open);
            bbox_grow(&b, ex - rx - L.thick, ey - ry - L.thick,
                      ex + rx + L.thick, ey + ry + L.thick, width, height);
        }
        if (L.w_x > 0.01f) {
            float s = L.min_dim * 0.080f * L.eye_size * (0.55f + 0.45f * L.open);
            bbox_grow(&b, ex - s - L.thick, ey - s - L.thick,
                      ex + s + L.thick, ey + s + L.thick, width, height);
        }
    }
    {
        float mtop = L.my, mbot = L.my;
        if (L.w_smile > 0.01f) {
            float bend = L.min_dim * (0.018f + 0.045f *
                           (L.curve < 0 ? -L.curve : L.curve));
            if (L.curve >= 0) { mtop = L.my - bend; mbot = L.my + bend + L.thick; }
            else { mtop = L.my - L.thick; mbot = L.my + bend + L.thick; }
        }
        if (L.w_dots > 0.01f) {
            float ext = L.min_dim * 0.095f + L.min_dim * 0.024f;
            if (L.my - ext < mtop) mtop = L.my - ext;
            if (L.my + ext > mbot) mbot = L.my + ext;
        }
        if (L.w_wave > 0.01f) {
            float hh = L.min_dim * 0.085f * (0.30f + 0.85f * 1.0f);
            if (L.my - hh < mtop) mtop = L.my - hh;
            if (L.my + hh > mbot) mbot = L.my + hh;
        }
        if (L.w_q > 0.01f) {
            float qtop = L.my - L.min_dim * 0.035f - L.min_dim * 0.075f;
            float qbot = L.my + L.min_dim * 0.115f + L.thick;
            if (qtop < mtop) mtop = qtop;
            if (qbot > mbot) mbot = qbot;
        }
        if (L.w_check > 0.01f) {
            float s = L.min_dim * 0.10f;
            if (L.my - s * 0.75f - L.thick < mtop)
                mtop = L.my - s * 0.75f - L.thick;
            if (L.my + s * 0.55f + L.thick > mbot)
                mbot = L.my + s * 0.55f + L.thick;
        }
        float step = L.min_dim * 0.095f;
        bbox_grow(&b, L.mx - 2 * step - L.thick - L.mrx * 0.2f, mtop - L.thick,
                  L.mx + 2 * step + L.thick + L.mrx +
                      L.min_dim * 0.10f * 1.05f + L.thick,
                  mbot + L.thick, width, height);
    }
    return b;
}

static void rect_union(fb_dirty_rect_t *dst, const fb_dirty_rect_t *o) {
    if (!o->valid) return;
    if (!dst->valid) { *dst = *o; return; }
    if (o->x0 < dst->x0) dst->x0 = o->x0;
    if (o->y0 < dst->y0) dst->y0 = o->y0;
    if (o->x1 > dst->x1) dst->x1 = o->x1;
    if (o->y1 > dst->y1) dst->y1 = o->y1;
}

void fb_painter_init(fb_painter_t *painter, int width, int height) {
    if (!painter) return;
    memset(painter, 0, sizeof(*painter));
    painter->width = width;
    painter->height = height;
    painter->has_last = false;
}

/* ---- pixel writers (clipped to the backing store) ---- */
typedef struct { uint16_t *px; int W, H; } buf_t;

static uint16_t blend565(uint16_t dst, uint16_t fg, float a) {
    if (a <= 0.0f) return dst;
    if (a >= 1.0f) return fg;
    int dr = (dst >> 11) & 31, dg = (dst >> 5) & 63, db = dst & 31;
    int fr = (fg >> 11) & 31, fg2 = (fg >> 5) & 63, fb2 = fg & 31;
    int r = (int)(dr + (fr - dr) * a + 0.5f);
    int g = (int)(dg + (fg2 - dg) * a + 0.5f);
    int bl = (int)(db + (fb2 - db) * a + 0.5f);
    if (r < 0) r = 0;
    if (r > 31) r = 31;
    if (g < 0) g = 0;
    if (g > 63) g = 63;
    if (bl < 0) bl = 0;
    if (bl > 31) bl = 31;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

/* blend565() with one colour and strength, worked out once for every level. */
typedef struct { uint16_t r[32], g[64], b[32]; } mix_t;

static mix_t mix_of(uint16_t fg, float a) {
    mix_t m;
    for (int i = 0; i < 64; i++) {
        uint16_t mixed = blend565((uint16_t)((i & 31) << 11 | i << 5 | (i & 31)), fg, a);
        m.g[i] = mixed & 0x07E0;
        if (i < 32) { m.r[i] = mixed & 0xF800; m.b[i] = mixed & 0x001F; }
    }
    return m;
}

static uint16_t mix(const mix_t *m, uint16_t dst) {
    return (uint16_t)(m->r[dst >> 11] | m->g[(dst >> 5) & 63] | m->b[dst & 31]);
}

static void blend_px(buf_t b, int x, int y, uint16_t fg, float a) {
    if (x < 0 || y < 0 || x >= b.W || y >= b.H || a <= 0.0f) return;
    size_t o = (size_t)y * (size_t)b.W + (size_t)x;
    b.px[o] = blend565(b.px[o], fg, a);
}

typedef struct { int W; float vy, mul, r, g, b; } bg_t; /* of one row */

static uint16_t bg_px(const bg_t *bg, int x) {
    float vx = ((float)x / (float)bg->W - 0.5f) * 2.0f;
    float vig = 1.0f - 0.20f * (vx * vx + bg->vy * bg->vy) * 0.5f;
    return rgb565((bg->r * bg->mul * 0.55f + 0.035f) * vig,
                  (bg->g * bg->mul * 0.55f + 0.045f) * vig,
                  (bg->b * bg->mul * 0.55f + 0.070f) * vig);
}

/* Between two known pixels on one side of the middle. The colour changes in
 * one direction there, so when both are equal, everything between them is:
 * a few pixels are worked out instead of all. */
static void bg_between(const bg_t *bg, uint16_t *row, int x0, int x1) {
    if (row[x0] == row[x1]) {
        for (int x = x0 + 1; x < x1; x++) row[x] = row[x0];
    } else if (x1 - x0 > 1) {
        int half = (x0 + x1) / 2;
        row[half] = bg_px(bg, half);
        bg_between(bg, row, x0, half);
        bg_between(bg, row, half, x1);
    }
}

static void bg_side(const bg_t *bg, uint16_t *row, int x0, int x1) {
    row[x0] = bg_px(bg, x0);
    row[x1] = bg_px(bg, x1);
    bg_between(bg, row, x0, x1);
}

/* Background row, x0..x1: vertical gradient + vignette, exactly like render.c. */
static void bg_row(buf_t b, int y, int x0, int x1,
                   float bg_r, float bg_g, float bg_b) {
    if (y < 0 || y >= b.H) return;
    float f = (float)y / (float)(b.H > 1 ? b.H - 1 : 1);
    float mul = 1.18f - 0.45f * f;
    float vy = (f - 0.5f) * 2.0f;
    uint16_t *row = b.px + (size_t)y * (size_t)b.W;
    bg_t bg = {b.W, vy, mul, bg_r, bg_g, bg_b};
    /* The colour only gets darker from the middle to each side. */
    int middle = b.W / 2;
    if (x0 < middle) bg_side(&bg, row, x0, x1 < middle ? x1 : middle - 1);
    if (x1 >= middle) bg_side(&bg, row, x0 > middle ? x0 : middle, x1);
}

static void paint_bg(buf_t b, float bg_r, float bg_g, float bg_b,
                     const fb_dirty_rect_t *in) {
    for (int y = in->y0; y <= in->y1; y++)
        bg_row(b, y, in->x0, in->x1, bg_r, bg_g, bg_b);
}

static void fill_ellipse(buf_t b, float cx, float cy, float rx, float ry,
                         uint16_t fg, float alpha) {
    if (rx < 0.5f || ry < 0.5f || alpha <= 0.0f) return;
    int x0 = (int)floorf(cx - rx - 1), x1 = (int)ceilf(cx + rx + 1);
    int y0 = (int)floorf(cy - ry - 1), y1 = (int)ceilf(cy + ry + 1);
    /* Most pixels are clearly inside or outside: only the ones near the edge
     * need the exact distance, whose divisions are slow on the device. */
    const float per_rx = 1.0f / rx, per_ry = 1.0f / ry;
    const mix_t full = mix_of(fg, alpha);
    for (int y = y0; y <= y1; y++) {
        const float qy = ((float)y - cy) * per_ry;
        for (int x = x0; x <= x1; x++) {
            float qx = ((float)x - cx) * per_rx;
            float q = qx * qx + qy * qy;
            if (q > 1.26f) continue;
            if (q < 0.99f) {
                if (x < 0 || y < 0 || x >= b.W || y >= b.H) continue;
                uint16_t *px = &b.px[(size_t)y * (size_t)b.W + (size_t)x];
                *px = mix(&full, *px);
                continue;
            }
            float dx = ((float)x - cx) / rx, dy = ((float)y - cy) / ry;
            float d = dx * dx + dy * dy;
            if (d <= 1.0f) blend_px(b, x, y, fg, alpha);
            else if (d < 1.25f) blend_px(b, x, y, fg, alpha * (1.25f - d) / 0.25f);
        }
    }
}

static void stroke_with(buf_t b, float x0, float y0, float x1, float y1,
                        float thick, uint16_t fg, float alpha, const mix_t *full,
                        bool soft_edge) {
    float len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
    int steps = (int)(len * 2) + 1;
    float rad = thick * 0.5f;
    /* As in fill_ellipse: the slow root only for pixels near the edge. */
    const float inside = rad * rad * 0.99f, reach = soft_edge ? rad + 1 : rad,
                outside = reach * reach * 1.01f;
    for (int i = 0; i <= steps; i++) {
        float t = steps ? (float)i / (float)steps : 0;
        float cx = x0 + (x1 - x0) * t, cy = y0 + (y1 - y0) * t;
        int x0b = (int)(cx - rad - 1), x1b = (int)(cx + rad + 1);
        int y0b = (int)(cy - rad - 1), y1b = (int)(cy + rad + 1);
        if (x0b < 0) x0b = 0;
        if (y0b < 0) y0b = 0;
        if (x1b >= b.W) x1b = b.W - 1;
        if (y1b >= b.H) y1b = b.H - 1;
        for (int y = y0b; y <= y1b; y++) {
            uint16_t *row = b.px + (size_t)y * (size_t)b.W;
            const float dy2 = ((float)y - cy) * ((float)y - cy);
            for (int x = x0b; x <= x1b; x++) {
                if (row[x] == fg) continue; /* it cannot change any more */
                float square = ((float)x - cx) * ((float)x - cx) + dy2;
                if (square > outside) continue;
                if (square < inside) { row[x] = mix(full, row[x]); continue; }
                float d = sqrtf(square);
                if (d <= rad) blend_px(b, x, y, fg, alpha);
                else if (d < reach) blend_px(b, x, y, fg, alpha * (rad + 1 - d));
            }
        }
    }
}

static void stroke_line(buf_t b, float x0, float y0, float x1, float y1,
                        float thick, uint16_t fg, float alpha) {
    if (alpha <= 0.0f) return;
    const mix_t full = mix_of(fg, alpha);
    stroke_with(b, x0, y0, x1, y1, thick, fg, alpha, &full, true);
}

static void arc_with(buf_t b, float cx, float cy, float rx, float ry,
                     float a0_deg, float a1_deg, float thick,
                     uint16_t fg, float alpha, bool soft_edge) {
    if (alpha <= 0.0f) return;
    const mix_t full = mix_of(fg, alpha);
    const float d2r = FB_PAINTER_PI / 180.0f;
    int steps = 40;
    float px = cx + rx * cosf(a0_deg * d2r), py = cy + ry * sinf(a0_deg * d2r);
    for (int i = 1; i <= steps; i++) {
        float a = (a0_deg + (a1_deg - a0_deg) * (float)i / (float)steps) * d2r;
        float x = cx + rx * cosf(a), y = cy + ry * sinf(a);
        stroke_with(b, px, py, x, y, thick, fg, alpha, &full, soft_edge);
        px = x; py = y;
    }
}

static void stroke_arc(buf_t b, float cx, float cy, float rx, float ry,
                       float a0_deg, float a1_deg, float thick,
                       uint16_t fg, float alpha) {
    arc_with(b, cx, cy, rx, ry, a0_deg, a1_deg, thick, fg, alpha, true);
}

/* An arc over its own faint glow. An opaque arc hides the glow except at the
 * edge, so its inside goes first and the glow leaves those pixels alone. */
static void glowing_arc(buf_t b, float cx, float cy, float rx, float ry,
                        float a0_deg, float a1_deg, float thick,
                        uint16_t fg, float alpha) {
    if (alpha >= 1.0f)
        arc_with(b, cx, cy, rx, ry, a0_deg, a1_deg, thick, fg, alpha, false);
    stroke_arc(b, cx, cy, rx, ry, a0_deg, a1_deg, thick, fg, 0.18f * alpha);
    stroke_arc(b, cx, cy, rx, ry, a0_deg, a1_deg, thick, fg, alpha);
}

/* Background quanta: the framebuffer can only represent RGB565 levels,
 * so the painter snaps the background tint to those levels BEFORE painting
 * and change-detecting. Micro-drift from the face engine's exponential
 * smoothing (which converges asymptotically and never bit-settles) then
 * cannot flip isolated pixels outside the dirty rect; a drift that crosses
 * a quantum boundary is a genuine visible change and triggers the full
 * repaint path via bg_changed. Matches rgb565()'s own rounding. */
static float quant5(float v) {
    return floorf(clampf(v, 0.0f, 1.0f) * 31.0f + 0.5f) / 31.0f;
}
static float quant6(float v) {
    return floorf(clampf(v, 0.0f, 1.0f) * 63.0f + 0.5f) / 63.0f;
}

static uint32_t rect_px(const fb_dirty_rect_t *r) {
    if (!r->valid || r->x1 < r->x0 || r->y1 < r->y0) return 0;
    return (uint32_t)(r->x1 - r->x0 + 1) * (uint32_t)(r->y1 - r->y0 + 1);
}

bool fb_painter_update(fb_painter_t *painter, uint16_t *pixels,
                       const fb_face_params_t *params,
                       const fb_config_t *config,
                       fb_dirty_rect_t *dirty_out) {
    if (!painter || !pixels || !params || !config ||
        painter->width <= 0 || painter->height <= 0) return false;
    int W = painter->width, H = painter->height;
    buf_t b = { pixels, W, H };
    layout_t L;
    resolve(params, config, W, H, &L);
    uint16_t fg = rgb565((float)L.ar / 255.0f, (float)L.ag / 255.0f,
                         (float)L.ab / 255.0f);

    fb_dirty_rect_t cur = fb_painter_glyph_bbox(W, H, params, config);

    float qbg_r = quant5(L.bg_r), qbg_g = quant6(L.bg_g), qbg_b = quant5(L.bg_b);
    bool bg_changed = painter->has_last &&
        (painter->last_bg_r != qbg_r || painter->last_bg_g != qbg_g ||
         painter->last_bg_b != qbg_b);

    fb_dirty_rect_t dirty;
    memset(&dirty, 0, sizeof(dirty));
    bool full = !painter->has_last || !painter->last_glyph.valid ||
                !cur.valid || bg_changed;
    if (full) {
        dirty.valid = true;
        dirty.x0 = 0; dirty.y0 = 0; dirty.x1 = W - 1; dirty.y1 = H - 1;
    } else {
        dirty = painter->last_glyph;
        rect_union(&dirty, &cur);
    }

    /* Repaint background inside the dirty rect only (quantized tint:
     * pixels outside the dirty rect keep bit-identical values). */
    paint_bg(b, qbg_r, qbg_g, qbg_b, &dirty);

    /* Eyes. */
    float pupil = clampf(params->pupil_scale, 0.0f, 1.5f);
    for (int side = 0; side < 2; side++) {
        float ex = L.cx + (side == 0 ? -L.gap : L.gap) + L.look_x;
        float ey = L.eye_y + (side == 0 ? -L.tilt : L.tilt) * L.min_dim * 0.02f + L.look_y;
        if (L.w_pill > 0.01f) {
            float rx = L.min_dim * 0.062f * L.eye_size;
            float ry_full = L.min_dim * (0.145f + 0.045f * pupil) * L.eye_size;
            float ry = ry_full * (0.10f + 0.90f * L.open);
            if (ry < rx) ry = rx;
            fill_ellipse(b, ex, ey, rx * 2.1f, ry * 1.25f, fg, 0.16f * L.w_pill);
            /* Core is ONE ellipse (matches render.c draw_pill: never
               flatter than a dot, min radius enforced by fill_ellipse). */
            fill_ellipse(b, ex, ey, rx, ry, fg, L.w_pill);
        }
        if (L.w_arc > 0.01f) {
            float rx = L.min_dim * 0.095f * L.eye_size;
            float ry = L.min_dim * 0.078f * L.eye_size * (0.18f + 0.82f * L.open);
            glowing_arc(b, ex, ey, rx, ry, 180.0f, 360.0f, L.thick, fg,
                        L.w_arc);
        }
        if (L.w_x > 0.01f) {
            float sx = L.min_dim * 0.080f * L.eye_size * (0.55f + 0.45f * L.open);
            stroke_line(b, ex - sx, ey - sx, ex + sx, ey + sx, L.thick, fg, L.w_x);
            stroke_line(b, ex + sx, ey - sx, ex - sx, ey + sx, L.thick, fg, L.w_x);
        }
    }

    /* Mouth. */
    if (L.w_smile > 0.01f) {
        float bend = L.min_dim * (0.018f + 0.045f *
                       (L.curve < 0 ? -L.curve : L.curve));
        if (L.curve >= 0) {
            glowing_arc(b, L.mx, L.my - bend * 0.45f, L.mrx, bend,
                        15.0f, 165.0f, L.thick, fg, L.w_smile);
        } else {
            stroke_arc(b, L.mx, L.my + bend * 0.45f, L.mrx, bend,
                       195.0f, 345.0f, L.thick, fg, L.w_smile);
        }
    }
    if (L.w_dots > 0.01f) {
        float rad = L.min_dim * 0.024f;
        float step = L.min_dim * 0.095f;
        for (int i = -1; i <= 1; i++) {
            float pulse = 0.75f + 0.25f * clampf(params->mouth_open, 0.0f, 1.0f) *
                          (i == 0 ? 1.0f : 0.4f);
            fill_ellipse(b, L.mx + i * step, L.my, rad * pulse, rad * pulse,
                         fg, L.w_dots);
        }
    }
    if (L.w_wave > 0.01f) {
        float level = clampf(params->mouth_open, 0.06f, 1.0f);
        float bw2 = L.min_dim * 0.032f;
        float step = L.min_dim * 0.082f;
        static const float shape[5] = {0.45f, 0.85f, 1.0f, 0.8f, 0.5f};
        for (int i = 0; i < 5; i++) {
            float hh = L.min_dim * 0.085f * shape[i] * (0.30f + 0.85f * level);
            float bx = L.mx + (i - 2) * step;
            fill_ellipse(b, bx, L.my, bw2 * 0.5f + L.thick * 0.25f, hh * 0.5f,
                         fg, L.w_wave);
        }
    }
    if (L.w_q > 0.01f) {
        float qrx = L.min_dim * 0.055f, qry = L.min_dim * 0.075f;
        float qy = L.my - L.min_dim * 0.035f;
        stroke_arc(b, L.mx, qy, qrx, qry, 180.0f, 430.0f, L.thick, fg, L.w_q);
        float ex = L.mx + qrx * cosf(430.0f * FB_PAINTER_PI / 180.0f);
        float ey = qy + qry * sinf(430.0f * FB_PAINTER_PI / 180.0f);
        stroke_line(b, ex, ey, L.mx, L.my + L.min_dim * 0.045f, L.thick, fg,
                    L.w_q);
        fill_ellipse(b, L.mx, L.my + L.min_dim * 0.115f, L.thick * 0.55f,
                     L.thick * 0.55f, fg, L.w_q);
    }
    if (L.w_check > 0.01f) {
        float s = L.min_dim * 0.10f;
        stroke_line(b, L.mx - s, L.my, L.mx - s * 0.35f, L.my + s * 0.55f,
                    L.thick, fg, L.w_check);
        stroke_line(b, L.mx - s * 0.35f, L.my + s * 0.55f,
                    L.mx + s * 1.05f, L.my - s * 0.75f, L.thick, fg, L.w_check);
    }

    painter->last_glyph = cur;
    painter->last_bg_r = qbg_r;
    painter->last_bg_g = qbg_g;
    painter->last_bg_b = qbg_b;
    painter->has_last = true;
    painter->updates++;
    painter->last_dirty_px = rect_px(&dirty);
    if (full) painter->full_repaints++;
    if (dirty_out) *dirty_out = dirty;
    return true;
}
