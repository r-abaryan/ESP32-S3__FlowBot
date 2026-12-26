/*
 * Software renderer - see include/flowbot/render.h.
 * Draws an expressive, glowing-eye face onto an RGB888 framebuffer.
 * On the ESP32-S3 the LVGL view consumes the same fb_face_params_t.
 */
#include "flowbot/render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static uint8_t to_u8(float v) {
    v = clampf(v, 0.0f, 1.0f);
    return (uint8_t)(v * 255.0f + 0.5f);
}

bool fb_framebuffer_init(fb_framebuffer_t *fb, int width, int height) {
    if (!fb || width <= 0 || height <= 0) return false;
    fb->width = width;
    fb->height = height;
    fb->pixels = (uint8_t *)calloc((size_t)width * (size_t)height, 3);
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
            } else if (d < 1.25f) { /* soft edge */
                blend_pixel(fb, x, y, r, g, b, alpha * (1.25f - d) / 0.25f);
            }
        }
    }
}

/* Thick line segment (for brows / mouth stroke). */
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

void fb_render_face(fb_framebuffer_t *fb, const fb_face_params_t *p,
                    const fb_config_t *config) {
    if (!fb || !fb->pixels || !p || !config) return;
    int W = fb->width, H = fb->height;
    float min_dim = (float)(W < H ? W : H);

    /* Background: vertical gradient from state tint. */
    for (int y = 0; y < H; y++) {
        float f = (float)y / (float)(H > 1 ? H - 1 : 1);
        float mul = 1.25f - 0.55f * f;
        uint8_t r = to_u8(p->bg_r * mul), g = to_u8(p->bg_g * mul), b = to_u8(p->bg_b * mul);
        uint8_t *row = fb->pixels + (size_t)y * (size_t)W * 3;
        for (int x = 0; x < W; x++) {
            /* subtle vignette */
            float vx = ((float)x / (float)W - 0.5f) * 2.0f;
            float vy = (f - 0.5f) * 2.0f;
            float vig = 1.0f - 0.25f * (vx * vx + vy * vy) * 0.5f;
            row[x * 3] = (uint8_t)(r * vig);
            row[x * 3 + 1] = (uint8_t)(g * vig);
            row[x * 3 + 2] = (uint8_t)(b * vig);
        }
    }

    /* Soft centre glow behind the face. */
    draw_ellipse(fb, W * 0.5f, H * 0.44f, min_dim * 0.34f, min_dim * 0.30f,
                 to_u8(p->bg_r * 2.2f), to_u8(p->bg_g * 2.0f), to_u8(p->bg_b * 2.4f), 0.35f);

    float eye_size = config->eye_size > 0 ? config->eye_size : 1.0f;
    float spacing = config->eye_spacing > 0 ? config->eye_spacing : 1.0f;
    float tilt = p->head_tilt;
    float eye_y = H * 0.40f - tilt * min_dim * 0.04f;
    float eye_r = min_dim * 0.105f * eye_size;          /* eye rx */
    float eye_rx = eye_r;
    float eye_ry_full = eye_r * 1.25f;
    float open = clampf(p->eye_open_effective, 0.0f, 1.0f);
    float eye_ry = eye_ry_full * (0.06f + 0.94f * open);
    float gap = min_dim * 0.155f * spacing;             /* centre offset */
    float centres[2] = {W * 0.5f - gap, W * 0.5f + gap};

    uint8_t ir = config->eye_r, ig = config->eye_g, ib = config->eye_b;

    for (int side = 0; side < 2; side++) {
        float cx = centres[side];
        float cy = eye_y + (side == 0 ? -tilt : tilt) * min_dim * 0.05f;
        float gx = p->gaze_x * eye_rx * 0.45f;
        float gy = p->gaze_y * eye_ry_full * 0.35f;

        /* Sclera (soft off-white), then iris glow, pupil, highlight. */
        draw_ellipse(fb, cx, cy, eye_rx, eye_ry, 235, 240, 245, 0.92f);
        draw_ellipse(fb, cx + gx, cy + gy, eye_rx * 0.62f * p->pupil_scale,
                     eye_ry * 0.62f * p->pupil_scale, ir, ig, ib, 1.0f);
        draw_ellipse(fb, cx + gx, cy + gy, eye_rx * 0.34f * p->pupil_scale,
                     eye_ry * 0.34f * p->pupil_scale, 12, 16, 24, 1.0f);
        draw_ellipse(fb, cx + gx - eye_rx * 0.14f, cy + gy - eye_ry * 0.18f,
                     eye_rx * 0.13f, eye_ry * 0.13f, 255, 255, 255, 0.95f);
        /* Closed-eye lid line when blinking/shut. */
        if (open < 0.25f) {
            draw_line(fb, cx - eye_rx * 0.8f, cy, cx + eye_rx * 0.8f, cy,
                      min_dim * 0.018f, ir, ig, ib, 0.9f);
        }

        /* Brow: inner end rises with brow_angle>0 (worried), drops if <0. */
        float brow_len = eye_rx * 1.15f;
        float raise = -p->brow_raise * min_dim * 0.045f; /* +raise = higher on screen */
        float inner_dy = -p->brow_angle * min_dim * 0.035f;
        float outer_dy = inner_dy * -0.4f;
        float bx = cx, by = cy - eye_ry_full * 1.25f + raise;
        float in_x = (side == 0) ? bx + brow_len * 0.5f : bx - brow_len * 0.5f;
        float out_x = (side == 0) ? bx - brow_len * 0.5f : bx + brow_len * 0.5f;
        draw_line(fb, out_x, by + outer_dy, (out_x + in_x) * 0.5f, by + (outer_dy + inner_dy) * 0.5f - min_dim * 0.008f,
                  min_dim * 0.022f, ir, ig, ib, 0.55f);
        draw_line(fb, (out_x + in_x) * 0.5f, by + (outer_dy + inner_dy) * 0.5f - min_dim * 0.008f, in_x, by + inner_dy,
                  min_dim * 0.022f, ir, ig, ib, 0.55f);
    }

    /* Mouth at ~68% height. Curve bends the stroke; openness adds a dark oval. */
    float mx = W * 0.5f + tilt * min_dim * 0.06f;
    float my = H * 0.68f;
    float mw = min_dim * (0.10f + 0.14f * clampf(p->mouth_width, 0, 1));
    float curve = clampf(p->mouth_curve, -1, 1) * min_dim * 0.045f;
    float mopen = clampf(p->mouth_open, 0, 1);

    if (mopen > 0.08f) { /* open mouth cavity */
        draw_ellipse(fb, mx, my + curve * 0.3f, mw * 0.55f, min_dim * 0.055f * mopen,
                     20, 24, 34, 0.95f);
    }
    /* Smile/frown stroke as two segments through a centre point. */
    float thick = min_dim * (0.016f + 0.010f * mopen);
    draw_line(fb, mx - mw, my - curve * 0.4f, mx, my + curve, thick, ir, ig, ib, 0.85f);
    draw_line(fb, mx, my + curve, mx + mw, my - curve * 0.4f, thick, ir, ig, ib, 0.85f);
    if (p->mouth_curve > 0.55f) { /* cheek dimples on a big smile */
        draw_ellipse(fb, mx - mw * 1.25f, my - min_dim * 0.01f, min_dim * 0.012f, min_dim * 0.012f, ir, ig, ib, 0.6f);
        draw_ellipse(fb, mx + mw * 1.25f, my - min_dim * 0.01f, min_dim * 0.012f, min_dim * 0.012f, ir, ig, ib, 0.6f);
    }
}
