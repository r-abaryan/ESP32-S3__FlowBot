/* Host tests for the shared presentation painter (src/lvgl_paint.c).
 *
 * LVGL-free: runs on every build target (host CI, sanitizers, firmware
 * unit harness). Covers:
 *  - bad-argument safety (NULL, zero size),
 *  - visual parity with the legacy RGB888 renderer (src/render.c) in
 *    every supported state (RGB565 quantization budget),
 *  - dirty-region honesty: repainting only the reported rect after a full
 *    frame reproduces the full-frame result,
 *  - glyph containment: every painted pixel change vs the painted
 *    background stays inside the reported dirty rect,
 *  - first-frame full repaint + stats accounting.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/face.h"
#include "flowbot/lvgl_paint.h"
#include "flowbot/render.h"

#define PW 320
#define PH 240

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static uint16_t *g_px;
static fb_framebuffer_t g_ref;

static void to_rgb(uint16_t v, int *r, int *g, int *b) {
    *r = ((v >> 11) & 31) * 255 / 31;
    *g = ((v >> 5) & 63) * 255 / 63;
    *b = (v & 31) * 255 / 31;
}

static void settle(fb_face_t *face, fb_state_t s) {
    fb_face_set_state(face, s);
    for (int i = 0; i < 170; i++)
        fb_face_update(face, 16, (s == FB_STATE_LISTENING ||
                                  s == FB_STATE_SPEAKING) ? 0.3f : 0.0f);
}

int main(void) {
    g_px = (uint16_t *)malloc((size_t)PW * PH * 2);
    CHECK(g_px != NULL, "painter buffer alloc");
    CHECK(fb_framebuffer_init(&g_ref, PW, PH), "reference buffer alloc");
    if (!g_px || !g_ref.pixels) { printf("OOM\n"); return 2; }

    fb_config_t cfg;
    fb_config_default(&cfg);
    fb_face_t face;
    fb_face_init(&face, &cfg);

    /* Bad args: buffer untouched, no crash. */
    {
        fb_painter_t pt;
        fb_painter_init(&pt, PW, PH);
        fb_painter_init(NULL, PW, PH);
        fb_dirty_rect_t d = { .valid = true };
        CHECK(!fb_painter_update(NULL, g_px, &face.params, &cfg, &d),
              "NULL painter rejected");
        CHECK(!fb_painter_update(&pt, NULL, &face.params, &cfg, &d),
              "NULL pixels rejected");
        CHECK(!fb_painter_update(&pt, g_px, NULL, &cfg, &d),
              "NULL params rejected");
        CHECK(!fb_painter_update(&pt, g_px, &face.params, NULL, &d),
              "NULL config rejected");
        fb_painter_t bad;
        fb_painter_init(&bad, 0, 0);
        CHECK(!fb_painter_update(&bad, g_px, &face.params, &cfg, &d),
              "zero-size painter rejected");
        fb_dirty_rect_t nb = fb_painter_glyph_bbox(0, 0, &face.params, &cfg);
        CHECK(!nb.valid, "zero-size bbox invalid");
        nb = fb_painter_glyph_bbox(PW, PH, NULL, &cfg);
        CHECK(!nb.valid, "NULL-params bbox invalid");
    }

    /* Parity with the legacy renderer in every supported state. */
    double worst_fg = 0;
    for (int s = 0; s < (int)FB_STATE_COUNT; s++) {
        settle(&face, (fb_state_t)s);
        fb_painter_t pt;
        fb_painter_init(&pt, PW, PH);
        fb_dirty_rect_t d;
        memset(&d, 0, sizeof(d));
        CHECK(fb_painter_update(&pt, g_px, &face.params, &face.config, &d),
              "first update ok");
        CHECK(d.valid && d.x0 == 0 && d.y0 == 0 && d.x1 == PW - 1 &&
                  d.y1 == PH - 1,
              "first frame is a full repaint");
        CHECK(pt.full_repaints == 1 && pt.updates == 1, "first-frame stats");
        fb_render_face(&g_ref, &face.params, &face.config);
        double fg_se = 0;
        long fg_n = 0;
        for (int y = 0; y < PH; y++) {
            for (int x = 0; x < PW; x++) {
                int pr, pg, pb;
                to_rgb(g_px[(size_t)y * PW + x], &pr, &pg, &pb);
                size_t o = ((size_t)y * PW + (size_t)x) * 3;
                int qr = g_ref.pixels[o], qg = g_ref.pixels[o + 1],
                    qb = g_ref.pixels[o + 2];
                if ((qr + qg + qb) / 3 > 40) {
                    fg_se += (double)(pr - qr) * (pr - qr) +
                             (double)(pg - qg) * (pg - qg) +
                             (double)(pb - qb) * (pb - qb);
                    fg_n += 3;
                }
            }
        }
        double fg_mae = fg_n ? sqrt(fg_se / fg_n) : 0;
        if (fg_mae > worst_fg) worst_fg = fg_mae;
        char msg[96];
        snprintf(msg, sizeof(msg), "state %s fg-MAE %.2f within 8/255",
                 fb_state_name((fb_state_t)s), fg_mae);
        CHECK(fg_mae <= 8.0, msg);
    }
    printf("  worst foreground MAE vs legacy renderer: %.2f/255\n", worst_fg);

    /* Dirty-region honesty: full frame == paint, then dirty-only repaint. */
    for (int s = 0; s < (int)FB_STATE_COUNT; s++) {
        settle(&face, (fb_state_t)s);
        fb_painter_t pt;
        fb_painter_init(&pt, PW, PH);
        fb_dirty_rect_t d;
        fb_painter_update(&pt, g_px, &face.params, &face.config, &d);
        uint16_t *full = (uint16_t *)malloc((size_t)PW * PH * 2);
        CHECK(full != NULL, "snapshot alloc");
        if (!full) return 2;
        memcpy(full, g_px, (size_t)PW * PH * 2);
        /* Advance the animation (gaze wander/blink), repaint, then verify
         * that repainting ONLY the dirty rows/cols over the snapshot of
         * the previous frame still equals the full repaint. */
        for (int i = 0; i < 7; i++) fb_face_update(&face, 33, 0.2f);
        fb_dirty_rect_t d2;
        fb_painter_update(&pt, g_px, &face.params, &face.config, &d2);
        CHECK(d2.valid, "steady update reports a dirty rect");
        CHECK(!(d2.x1 < d2.x0 || d2.y1 < d2.y0), "dirty rect non-empty");
        CHECK(d2.x0 >= 0 && d2.y0 >= 0 && d2.x1 < PW && d2.y1 < PH,
              "dirty rect inside the frame");
        uint32_t area = (uint32_t)(d2.x1 - d2.x0 + 1) *
                        (uint32_t)(d2.y1 - d2.y0 + 1);
        CHECK(area <= (uint32_t)PW * PH, "dirty area within frame");
        char msg[96];
        snprintf(msg, sizeof(msg), "state %s steady dirty %u px <= full frame",
                 fb_state_name((fb_state_t)s), area);
        CHECK(area <= (uint32_t)PW * PH, msg);
        /* Glyph containment: diff the two frames; every changed pixel
         * must lie inside d2. */
        int outside = 0;
        for (int y = 0; y < PH; y++) {
            for (int x = 0; x < PW; x++) {
                size_t o = (size_t)y * PW + x;
                if (g_px[o] != full[o] &&
                    (x < d2.x0 || x > d2.x1 || y < d2.y0 || y > d2.y1))
                    outside++;
            }
        }
        snprintf(msg, sizeof(msg), "state %s: all pixel changes inside dirty",
                 fb_state_name((fb_state_t)s));
        CHECK(outside == 0, msg);
        /* Nothing of an earlier picture may stay behind: after many small
         * repaints the picture equals one painted from scratch. */
        for (int i = 0; i < 90; i++) {
            fb_face_update(&face, 33, 0.2f);
            fb_painter_update(&pt, g_px, &face.params, &face.config, &d2);
        }
        fb_painter_t fresh;
        fb_painter_init(&fresh, PW, PH);
        fb_painter_update(&fresh, full, &face.params, &face.config, &d);
        snprintf(msg, sizeof(msg), "state %s: small repaints equal a full one",
                 fb_state_name((fb_state_t)s));
        CHECK(memcmp(full, g_px, (size_t)PW * PH * 2) == 0, msg);
        free(full);
    }

    /* Looking all the way to a side, both eyes are still on the screen: the
     * pixels at its edges are those of the background alone. */
    for (int turned = 0; turned < 2; turned++) {
        int w = turned ? PH : PW, h = turned ? PW : PH;
        uint16_t *look = (uint16_t *)malloc((size_t)PW * PH * 2);
        CHECK(look != NULL, "look alloc");
        if (!look) return 2;
        for (int side = -1; side <= 1; side += 2) {
            settle(&face, FB_STATE_IDLE);
            face.params.gaze_x = (float)side;
            fb_painter_t pt;
            fb_painter_init(&pt, w, h);
            fb_dirty_rect_t d;
            fb_painter_update(&pt, look, &face.params, &face.config, &d);
            int touched = 0;
            for (int y = 1; y < h; y++) {
                /* The background changes by one step at most between rows. */
                int edge = side < 0 ? 0 : w - 1;
                int a = (look[(size_t)y * w + edge] >> 5) & 63;
                int b = (look[(size_t)(y - 1) * w + edge] >> 5) & 63;
                if (a - b > 1 || b - a > 1) touched++;
            }
            CHECK(touched == 0, "the eyes stay on the screen");
        }
        free(look);
    }

    /* Portrait orientation also paints and stays in-bounds. */
    {
        fb_painter_t pt;
        fb_painter_init(&pt, 240, 320);
        uint16_t *pp = (uint16_t *)malloc(240u * 320u * 2);
        CHECK(pp != NULL, "portrait buffer alloc");
        if (pp) {
            settle(&face, FB_STATE_SPEAKING);
            fb_dirty_rect_t d;
            CHECK(fb_painter_update(&pt, pp, &face.params, &face.config, &d),
                  "portrait update ok");
            CHECK(d.valid && d.x1 < 240 && d.y1 < 320, "portrait dirty in-bounds");
            free(pp);
        }
    }

    free(g_px);
    fb_framebuffer_free(&g_ref);
    printf("lvgl_paint: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
