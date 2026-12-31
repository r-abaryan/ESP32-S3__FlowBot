/*
 * Software renderer - see include/flowbot/render.h.
 *
 * Draws the canonical FlowBot character sheet (docs/CHARACTER.md): flat
 * neon glyphs directly on the plain full-screen background (eyes and
 * mouth only - no head plate). The ESP32-S3 LVGL view and the SDL2
 * simulator both consume the same fb_face_params_t; this RGB888
 * framebuffer renderer is the shared, testable implementation.
 */
#include "flowbot/render.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static uint8_t to_u8(float v) {
    v = clampf(v, 0.0f, 1.0f);
    return (uint8_t)(v * 255.0f + 0.5f);
}
static float weight(float v) { return clampf(v, 0.0f, 1.0f); }

bool fb_framebuffer_init(fb_framebuffer_t *fb, int width, int height) {
    if (!fb || width <= 0 || height <= 0) return false;
    /* Reject absurd sizes before the multiplication can overflow size_t
     * (width*height*3 must fit comfortably; caps are far above any
     * supported panel, e.g. 320x240). */
    if (width > 16384 || height > 16384) return false;
    size_t count = (size_t)width * (size_t)height;
    if (count > SIZE_MAX / 3) return false;
    fb->width = width;
    fb->height = height;
    fb->pixels = (uint8_t *)calloc(count, 3);
    if (!fb->pixels) { fb->width = fb->height = 0; }
    return fb->pixels != NULL;
}

void fb_framebuffer_free(fb_framebuffer_t *fb) {
    if (!fb) return;
    free(fb->pixels);
    fb->pixels = NULL;
    fb->width = fb->height = 0;
}

void fb_fb_set_pixel(fb_framebuffer_t *fb, int x, int y,
                     uint8_t r, uint8_t g, uint8_t b) {
    if (!fb || !fb->pixels) return;
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return;
    size_t o = ((size_t)y * (size_t)fb->width + (size_t)x) * 3;
    fb->pixels[o] = r;
    fb->pixels[o + 1] = g;
    fb->pixels[o + 2] = b;
}

void fb_fb_fill_rect(fb_framebuffer_t *fb, int x, int y, int w, int h,
                     uint8_t r, uint8_t g, uint8_t b) {
    if (!fb || !fb->pixels) return;
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            fb_fb_set_pixel(fb, xx, yy, r, g, b);
}

static void blend_pixel(fb_framebuffer_t *fb, int x, int y,
                        uint8_t r, uint8_t g, uint8_t b, float a) {
    if (!fb || !fb->pixels) return;
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return;
    size_t o = ((size_t)y * (size_t)fb->width + (size_t)x) * 3;
    a = clampf(a, 0.0f, 1.0f);
    fb->pixels[o] = (uint8_t)(fb->pixels[o] * (1 - a) + r * a);
    fb->pixels[o + 1] = (uint8_t)(fb->pixels[o + 1] * (1 - a) + g * a);
    fb->pixels[o + 2] = (uint8_t)(fb->pixels[o + 2] * (1 - a) + b * a);
}

/* Filled ellipse with 1px anti-aliased edge. */
static void draw_ellipse(fb_framebuffer_t *fb, float cx, float cy,
                         float rx, float ry,
                         uint8_t r, uint8_t g, uint8_t b, float alpha) {
    if (rx < 0.5f || ry < 0.5f) return;
    int x0 = (int)floorf(cx - rx - 1), x1 = (int)ceilf(cx + rx + 1);
    int y0 = (int)floorf(cy - ry - 1), y1 = (int)ceilf(cy + ry + 1);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = ((float)x - cx) / rx;
            float dy = ((float)y - cy) / ry;
            float d = dx * dx + dy * dy;
            if (d <= 1.0f) {
                blend_pixel(fb, x, y, r, g, b, alpha);
            } else if (d < 1.25f) {
                blend_pixel(fb, x, y, r, g, b, alpha * (1.25f - d) / 0.25f);
            }
        }
    }
}

static void draw_line(fb_framebuffer_t *fb, float x0, float y0, float x1, float y1,
                      float thick, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    float len = hypotf(x1 - x0, y1 - y0);
    int steps = (int)(len * 2) + 1;
    float rad = thick * 0.5f;
    for (int i = 0; i <= steps; i++) {
        float t = steps ? (float)i / (float)steps : 0;
        float cx = x0 + (x1 - x0) * t, cy = y0 + (y1 - y0) * t;
        int x0b = (int)(cx - rad - 1), x1b = (int)(cx + rad + 1);
        int y0b = (int)(cy - rad - 1), y1b = (int)(cy + rad + 1);
        for (int y = y0b; y <= y1b; y++)
            for (int x = x0b; x <= x1b; x++) {
                float d = hypotf((float)x - cx, (float)y - cy);
                if (d <= rad) blend_pixel(fb, x, y, r, g, b, alpha);
                else if (d < rad + 1) blend_pixel(fb, x, y, r, g, b, alpha * (rad + 1 - d));
            }
    }
}

/* Elliptical arc stroke. Angles in degrees, y-down screen coordinates:
 * 0 = +x, 90 = down, 180 = -x, 270 = up. */
static void draw_arc(fb_framebuffer_t *fb, float cx, float cy, float rx, float ry,
                     float a0_deg, float a1_deg, float thick,
                     uint8_t r, uint8_t g, uint8_t b, float alpha) {
    const float deg2rad = 3.14159265f / 180.0f;
    int steps = 40;
    float px = cx + rx * cosf(a0_deg * deg2rad);
    float py = cy + ry * sinf(a0_deg * deg2rad);
    for (int i = 1; i <= steps; i++) {
        float a = (a0_deg + (a1_deg - a0_deg) * (float)i / (float)steps) * deg2rad;
        float x = cx + rx * cosf(a), y = cy + ry * sinf(a);
        draw_line(fb, px, py, x, y, thick, r, g, b, alpha);
        px = x; py = y;
    }
}

/* Rounded vertical bar; ry controls height (used for blink squashing). */
static void draw_pill(fb_framebuffer_t *fb, float cx, float cy,
                      float rx, float ry,
                      uint8_t r, uint8_t g, uint8_t b, float alpha) {
    if (ry < rx) ry = rx; /* never flatter than a dot */
    draw_ellipse(fb, cx, cy, rx, ry, r, g, b, alpha);
}

void fb_render_face(fb_framebuffer_t *fb, const fb_face_params_t *p,
                    const fb_config_t *config) {
    if (!fb || !fb->pixels || !p || !config) return;
    int W = fb->width, H = fb->height;
    float min_dim = (float)(W < H ? W : H);
    float cx = W * 0.5f; /* (vertical centre is derived per-glyph below) */

    /* Background: dark slate, subtly tinted by the state. */
    for (int y = 0; y < H; y++) {
        float f = (float)y / (float)(H > 1 ? H - 1 : 1);
        float mul = 1.18f - 0.45f * f;
        uint8_t r = to_u8(p->bg_r * mul * 0.55f + 0.035f);
        uint8_t g = to_u8(p->bg_g * mul * 0.55f + 0.045f);
        uint8_t b = to_u8(p->bg_b * mul * 0.55f + 0.070f);
        uint8_t *row = fb->pixels + (size_t)y * (size_t)W * 3;
        for (int x = 0; x < W; x++) {
            float vx = ((float)x / (float)W - 0.5f) * 2.0f;
            float vy = (f - 0.5f) * 2.0f;
            float vig = 1.0f - 0.20f * (vx * vx + vy * vy) * 0.5f;
            row[x * 3] = (uint8_t)(r * vig);
            row[x * 3 + 1] = (uint8_t)(g * vig);
            row[x * 3 + 2] = (uint8_t)(b * vig);
        }
    }

    /* No head plate: glyphs sit directly on the background (owner feedback). */

    /* Flat neon accent colour (falls back to configured iris colour). */
    uint8_t ar = config->eye_r, ag = config->eye_g, ab = config->eye_b;
    if (p->accent_r + p->accent_g + p->accent_b > 0.03f) {
        ar = to_u8(p->accent_r); ag = to_u8(p->accent_g); ab = to_u8(p->accent_b);
    }

    float eye_size = config->eye_size > 0 ? config->eye_size : 1.0f;
    float spacing = config->eye_spacing > 0 ? config->eye_spacing : 1.0f;
    float tilt = clampf(p->head_tilt, -1.0f, 1.0f);
    float open = clampf(p->eye_open_effective, 0.0f, 1.0f);
    float gap = min_dim * 0.205f * spacing;
    float eye_y = H * 0.38f;
    float thick = min_dim * 0.038f * eye_size;
    if (thick < 1.5f) thick = 1.5f;

    float w_pill = weight(p->eye_pill);
    float w_arc = weight(p->eye_arc);
    float w_x = weight(p->eye_x);
    if (w_pill + w_arc + w_x < 0.01f) w_pill = 1.0f; /* legacy/default face */

    for (int side = 0; side < 2; side++) {
        float ex = cx + (side == 0 ? -gap : gap) + clampf(p->gaze_x, -1.0f, 1.0f) * min_dim * FB_GAZE_X;
        float ey = eye_y + (side == 0 ? -tilt : tilt) * min_dim * 0.02f
                   + clampf(p->gaze_y, -1.0f, 1.0f) * min_dim * FB_GAZE_Y;

        if (w_pill > 0.01f) {
            float rx = min_dim * 0.062f * eye_size;
            float ry_full = min_dim * (0.145f + 0.045f * clampf(p->pupil_scale, 0.0f, 1.5f)) * eye_size;
            float ry = ry_full * (0.10f + 0.90f * open);
            draw_ellipse(fb, ex, ey, rx * 2.1f, ry * 1.25f, ar, ag, ab, 0.16f * w_pill);
            draw_pill(fb, ex, ey, rx, ry, ar, ag, ab, w_pill);
        }
        if (w_arc > 0.01f) { /* happy closed arc, flattens when blinking */
            float rx = min_dim * 0.095f * eye_size;
            float ry = min_dim * 0.078f * eye_size * (0.18f + 0.82f * open);
            draw_arc(fb, ex, ey, rx, ry, 180.0f, 360.0f, thick, ar, ag, ab, 0.18f * w_arc);
            draw_arc(fb, ex, ey, rx, ry, 180.0f, 360.0f, thick, ar, ag, ab, w_arc);
        }
        if (w_x > 0.01f) {
            float s = min_dim * 0.080f * eye_size * (0.55f + 0.45f * open);
            draw_line(fb, ex - s, ey - s, ex + s, ey + s, thick, ar, ag, ab, w_x);
            draw_line(fb, ex + s, ey - s, ex - s, ey + s, thick, ar, ag, ab, w_x);
        }
    }

    /* ---- Mouth glyphs ---- */
    float mx = cx + tilt * min_dim * 0.03f;
    float my = H * 0.66f;
    float mrx = min_dim * (0.110f + 0.090f * clampf(p->mouth_width, 0.0f, 1.0f));
    float curve = clampf(p->mouth_curve, -1.0f, 1.0f);

    float w_smile = weight(p->mouth_smile_w);
    float w_dots = weight(p->mouth_dots_w);
    float w_wave = weight(p->mouth_wave_w);
    float w_q = weight(p->mouth_question_w);
    float w_check = weight(p->mouth_check_w);
    if (w_smile + w_dots + w_wave + w_q + w_check < 0.01f) w_smile = 1.0f;

    if (w_smile > 0.01f) {
        float bend = min_dim * (0.018f + 0.045f * (curve < 0 ? -curve : curve));
        if (curve >= 0.0f) { /* smile: bottom arc */
            draw_arc(fb, mx, my - bend * 0.45f, mrx, bend, 15.0f, 165.0f,
                     thick, ar, ag, ab, 0.18f * w_smile);
            draw_arc(fb, mx, my - bend * 0.45f, mrx, bend, 15.0f, 165.0f,
                     thick, ar, ag, ab, w_smile);
        } else { /* frown: top arc */
            draw_arc(fb, mx, my + bend * 0.45f, mrx, bend, 195.0f, 345.0f,
                     thick, ar, ag, ab, w_smile);
        }
    }
    if (w_dots > 0.01f) {
        float rad = min_dim * 0.024f;
        float step = min_dim * 0.095f;
        for (int i = -1; i <= 1; i++) {
            float pulse = 0.75f + 0.25f * clampf(p->mouth_open, 0.0f, 1.0f)
                          * (i == 0 ? 1.0f : 0.4f);
            draw_ellipse(fb, mx + i * step, my, rad * pulse, rad * pulse,
                         ar, ag, ab, w_dots);
        }
    }
    if (w_wave > 0.01f) {
        float level = clampf(p->mouth_open, 0.06f, 1.0f);
        float bw2 = min_dim * 0.032f;
        float step = min_dim * 0.082f;
        static const float shape[5] = {0.45f, 0.85f, 1.0f, 0.8f, 0.5f};
        for (int i = 0; i < 5; i++) {
            float hh = min_dim * 0.085f * shape[i] * (0.30f + 0.85f * level);
            float bx = mx + (i - 2) * step;
            draw_ellipse(fb, bx, my, bw2 * 0.5f + thick * 0.25f, hh * 0.5f,
                         ar, ag, ab, w_wave);
        }
    }
    if (w_q > 0.01f) {
        float qrx = min_dim * 0.055f, qry = min_dim * 0.075f;
        draw_arc(fb, mx, my - min_dim * 0.035f, qrx, qry, 180.0f, 430.0f,
                 thick, ar, ag, ab, w_q);
        float ex = mx + qrx * cosf(430.0f * 3.14159265f / 180.0f);
        float ey = my - min_dim * 0.035f + qry * sinf(430.0f * 3.14159265f / 180.0f);
        draw_line(fb, ex, ey, mx, my + min_dim * 0.045f, thick, ar, ag, ab, w_q);
        draw_ellipse(fb, mx, my + min_dim * 0.115f, thick * 0.55f, thick * 0.55f,
                     ar, ag, ab, w_q);
    }
    if (w_check > 0.01f) {
        float s = min_dim * 0.10f;
        draw_line(fb, mx - s, my, mx - s * 0.35f, my + s * 0.55f,
                  thick, ar, ag, ab, w_check);
        draw_line(fb, mx - s * 0.35f, my + s * 0.55f, mx + s * 1.05f, my - s * 0.75f,
                  thick, ar, ag, ab, w_check);
    }
}
