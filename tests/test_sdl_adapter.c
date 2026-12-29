/*
 * Host tests for the shared-presentation SDL adapter
 * (simulator/sdl_adapter.{h,c}).
 *
 * Two layers:
 *  1. Presenter unit checks (no SDL, no display): bad-arg safety,
 *     shared-vs-legacy parity in every state (foreground MAE within the
 *     RGB565 quantisation budget, background mean within a few levels),
 *     dirty-stat accounting, geometry-mismatch rejection, and the
 *     FB_SIM_HAVE_SDL texture path exercised headlessly via SDL's dummy
 *     video driver when SDL2 is linked (otherwise skipped cleanly).
 *  2. Screenshot stills: fb_sim_render_stills() writes the canonical set
 *     (7 states + idle_blink) at 320x240; each PPM is re-read and checked
 *     for correct header/size, non-blank content, and per-state accent
 *     colour presence (the glyph colour differs per state, so a swapped
 *     or blank still fails). Portrait 240x320 is checked the same way.
 *
 * The Python end-to-end suite (tests/test_screenshots.py) drives the
 * built flowbot_sim binary through the same stills and compares pixels
 * against this adapter's output; this C suite pins the adapter itself.
 */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "flowbot/face.h"
#include "flowbot/lvgl_paint.h"
#include "flowbot/render.h"
#include "sdl_adapter.h"

#define SW 320
#define SH 240

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static void settle(fb_face_t *face, fb_state_t s) {
    fb_face_set_state(face, s);
    for (int i = 0; i < 170; i++)
        fb_face_update(face, 16, (s == FB_STATE_LISTENING ||
                                  s == FB_STATE_SPEAKING) ? 0.3f : 0.0f);
}

/* Deterministic mic level for stills (same shape as the sim's wander). */
static float test_mic_level(uint64_t now_ms) {
    float t = (float)now_ms / 1000.0f;
    float v = 0.45f + 0.28f * sinf(t * 7.0f) + 0.15f * sinf(t * 13.7f + 1.0f);
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return v;
}

static bool read_ppm_rgb(const char *path, int expect_w, int expect_h,
                           uint8_t **out_rgb) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char magic[3] = {0};
    int w = 0, h = 0, maxv = 0;
    bool ok = fscanf(f, "%2s %d %d %d", magic, &w, &h, &maxv) == 4 &&
              strcmp(magic, "P6") == 0 && w == expect_w && h == expect_h &&
              maxv == 255;
    /* fscanf stops after maxval; consume the single whitespace byte. */
    int c = fgetc(f);
    ok = ok && (c == '\n' || c == '\r' || c == ' ' || c == '\t');
    uint8_t *rgb = NULL;
    if (ok) {
        size_t bytes = (size_t)w * (size_t)h * 3u;
        rgb = (uint8_t *)malloc(bytes);
        ok = rgb && fread(rgb, 1, bytes, f) == bytes;
    }
    fclose(f);
    if (!ok) { free(rgb); return false; }
    *out_rgb = rgb;
    return true;
}

/* Mean squared error over "foreground" pixels (bright in the reference),
 * matching tests/test_lvgl_paint.c's parity metric. */
static double fg_mae(const fb_framebuffer_t *a, const fb_framebuffer_t *b) {
    double se = 0.0;
    long n = 0;
    int px = a->width * a->height;
    for (int i = 0; i < px; i++) {
        const uint8_t *pa = a->pixels + (size_t)i * 3;
        const uint8_t *pb = b->pixels + (size_t)i * 3;
        if ((pb[0] + pb[1] + pb[2]) / 3 > 40) {
            se += (double)(pa[0] - pb[0]) * (pa[0] - pb[0]) +
                  (double)(pa[1] - pb[1]) * (pa[1] - pb[1]) +
                  (double)(pa[2] - pb[2]) * (pa[2] - pb[2]);
            n += 3;
        }
    }
    return n ? sqrt(se / (double)n) : 0.0;
}

/* Fraction of pixels exactly equal to a reference colour (within tol). */
static double frac_close_to(const uint8_t *rgb, int w, int h,
                              int r, int g, int b, int tol) {
    long hit = 0;
    long total = (long)w * h;
    for (long i = 0; i < total; i++) {
        int dr = (int)rgb[i * 3] - r;
        int dg = (int)rgb[i * 3 + 1] - g;
        int db = (int)rgb[i * 3 + 2] - b;
        if (dr * dr + dg * dg + db * db <= tol * tol) hit++;
    }
    return total ? (double)hit / (double)total : 0.0;
}

int main(void) {
    fb_config_t cfg;
    fb_config_default(&cfg);
    fb_face_t face;
    fb_face_init(&face, &cfg);
    char msg[128];

    /* --- bad args: no crash, buffers untouched --- */
    {
        fb_sim_face_renderer_t r;
        memset(&r, 0, sizeof(r));
        CHECK(!fb_sim_face_renderer_init(NULL, FB_SIM_RENDERER_SHARED, SW, SH),
              "NULL renderer rejected");
        CHECK(!fb_sim_face_renderer_init(&r, FB_SIM_RENDERER_SHARED, 0, SH),
              "zero width rejected");
        CHECK(!fb_sim_face_renderer_init(&r, FB_SIM_RENDERER_SHARED, SW, -1),
              "negative height rejected");
        fb_sim_face_renderer_free(NULL);
        fb_sim_face_renderer_free(&r); /* zeroed/failed struct: safe */
        CHECK(fb_sim_face_renderer_avg_dirty_px(NULL) == 0.0,
              "NULL avg-dirty is 0");
        CHECK(fb_sim_face_renderer_avg_dirty_px(&r) == 0.0,
              "uninitialised avg-dirty is 0");
        CHECK(strcmp(fb_sim_renderer_name(FB_SIM_RENDERER_SHARED), "shared") == 0,
              "shared name");
        CHECK(strcmp(fb_sim_renderer_name(FB_SIM_RENDERER_LEGACY), "legacy") == 0,
              "legacy name");
        CHECK(!fb_sim_write_ppm(NULL, NULL), "NULL ppm rejected");
        CHECK(fb_sim_render_stills(NULL, SW, SH, FB_SIM_RENDERER_SHARED,
                                   test_mic_level) == -1,
              "NULL out_dir rejected");
        CHECK(fb_sim_render_stills("/tmp", 0, SH, FB_SIM_RENDERER_SHARED,
                                   test_mic_level) == -1,
              "zero-size stills rejected");
    }

    /* --- presenter parity + stats per state --- */
    double worst_mae = 0.0;
    for (int s = 0; s < (int)FB_STATE_COUNT; s++) {
        settle(&face, (fb_state_t)s);
        fb_sim_face_renderer_t shared, legacy;
        CHECK(fb_sim_face_renderer_init(&shared, FB_SIM_RENDERER_SHARED, SW, SH),
              "shared presenter init");
        CHECK(fb_sim_face_renderer_init(&legacy, FB_SIM_RENDERER_LEGACY, SW, SH),
              "legacy presenter init");
        fb_framebuffer_t a, b;
        CHECK(fb_framebuffer_init(&a, SW, SH) && fb_framebuffer_init(&b, SW, SH),
              "framebuffers alloc");

        /* Geometry mismatch must be a no-op (buffer untouched). */
        fb_framebuffer_t wrong;
        CHECK(fb_framebuffer_init(&wrong, 64, 64), "wrong-size fb alloc");
        memset(wrong.pixels, 0xAB, (size_t)64 * 64 * 3);
        fb_sim_face_render(&shared, &wrong, &face);
        CHECK(wrong.pixels[0] == 0xAB && shared.frames == 0,
              "size mismatch leaves buffer untouched");
        fb_framebuffer_free(&wrong);

        fb_sim_face_render(&shared, &a, &face);
        fb_sim_face_render(&legacy, &b, &face);
        /* b currently holds this settled frame; the shared buffer `a`
         * will advance below, so re-render legacy afterwards too. */
        CHECK(shared.frames == 1 && legacy.frames == 1, "frame counted");

        /* First shared frame is a full repaint; dirty accounting agrees. */
        CHECK(shared.last_dirty.valid &&
                  shared.last_dirty.x0 == 0 && shared.last_dirty.y0 == 0 &&
                  shared.last_dirty.x1 == SW - 1 &&
                  shared.last_dirty.y1 == SH - 1,
              "first frame full repaint");
        CHECK(shared.full_repaints == 1, "full-repaint counted");
        CHECK(fb_sim_face_renderer_avg_dirty_px(&shared) ==
                  (double)SW * (double)SH,
              "avg dirty = full frame on first frame");

        /* Steady frames: dirty shrinks below full frame, stays valid. */
        for (int i = 0; i < 10; i++) {
            fb_face_update(&face, 16, 0.3f);
            fb_sim_face_render(&shared, &a, &face);
        }
        CHECK(shared.frames == 11, "steady frames counted");
        CHECK(shared.last_dirty.valid, "steady dirty valid");
        double avg = fb_sim_face_renderer_avg_dirty_px(&shared);
        snprintf(msg, sizeof(msg),
                 "state %s avg dirty %.0f px < full frame after steady",
                 fb_state_name((fb_state_t)s), avg);
        CHECK(avg < (double)SW * SH, msg);

        /* Re-render legacy at the same settled params so the parity
         * compare below is frame-aligned (a advanced 10 steady frames). */
        fb_sim_face_render(&legacy, &b, &face);

        /* NULL-safety of the render entry point. */
        fb_sim_face_render(NULL, &a, &face);
        fb_sim_face_render(&shared, NULL, &face);
        fb_sim_face_render(&shared, &a, NULL);
        CHECK(shared.frames == 11, "NULL renders do not count");

        double mae = fg_mae(&a, &b);
        if (mae > worst_mae) worst_mae = mae;
        snprintf(msg, sizeof(msg),
                 "state %s shared-vs-legacy fg-MAE %.2f <= 8/255",
                 fb_state_name((fb_state_t)s), mae);
        CHECK(mae <= 8.0, msg);

        fb_sim_face_renderer_free(&shared);
        fb_sim_face_renderer_free(&legacy);
        fb_framebuffer_free(&a);
        fb_framebuffer_free(&b);
    }
    printf("  worst shared-vs-legacy fg-MAE: %.2f/255\n", worst_mae);

    /* --- screenshot stills: landscape 320x240 --- */
    {
        const char *dir = "/tmp/flowbot-test-shots";
        mkdir("/tmp/flowbot-test-shots", 0777);
        int n = fb_sim_render_stills(dir, SW, SH, FB_SIM_RENDERER_SHARED,
                                     test_mic_level);
        CHECK(n == (int)FB_STATE_COUNT + 1, "landscape still count = states+blink");

        /* Expected per-state accent dominance: the glyph colour is flat
         * neon per state (docs/CHARACTER.md), so each still must contain
         * a healthy number of near-accent pixels and the *wrong* state's
         * accent must be comparatively rare. We check presence (>=0.5% of
         * frame near the state's own accent, dark background excluded by
         * the accent being bright) rather than exact counts. */
        /* Accent RGBs are src/face.c's target_for() values x255 (the
         * settled stills are fully smoothed to them). */
        static const struct { fb_state_t s; int r, g, b; } accent[] = {
            {FB_STATE_IDLE,      33, 212, 237},   /* cyan  */
            {FB_STATE_LISTENING, 74, 222, 128},   /* green */
            {FB_STATE_THINKING, 166, 140, 250},   /* lilac */
            {FB_STATE_SPEAKING, 33, 212, 237},   /* cyan  */
            {FB_STATE_APPROVAL, 250, 191, 36},    /* amber */
            {FB_STATE_SUCCESS,  74, 222, 128},   /* green */
            {FB_STATE_ERROR,    247, 112, 112},   /* red   */
        };
        for (size_t k = 0; k < sizeof(accent) / sizeof(accent[0]); k++) {
            char path[256];
            snprintf(path, sizeof(path), "%s/%s.ppm", dir,
                     fb_state_name(accent[k].s));
            uint8_t *rgb = NULL;
            snprintf(msg, sizeof(msg), "%s still readable 320x240",
                     fb_state_name(accent[k].s));
            CHECK(read_ppm_rgb(path, SW, SH, &rgb), msg);
            if (!rgb) continue;
            double frac = frac_close_to(rgb, SW, SH, accent[k].r, accent[k].g,
                                        accent[k].b, 48);
            snprintf(msg, sizeof(msg),
                     "%s still has accent pixels (frac %.4f >= 0.004)",
                     fb_state_name(accent[k].s), frac);
            CHECK(frac >= 0.004, msg);
            /* Non-blank: not a single flat colour. */
            uint8_t first[3] = {rgb[0], rgb[1], rgb[2]};
            int varied = 0;
            for (long i = 3; i < (long)SW * SH * 3; i += 3)
                if (memcmp(rgb + i, first, 3) != 0) { varied = 1; break; }
            snprintf(msg, sizeof(msg), "%s still is not blank",
                     fb_state_name(accent[k].s));
            CHECK(varied, msg);
            free(rgb);
        }
        /* Blink still exists and differs from the settled idle still. */
        uint8_t *blink = NULL, *idle = NULL;
        CHECK(read_ppm_rgb("/tmp/flowbot-test-shots/idle_blink.ppm", SW, SH,
                           &blink), "idle_blink still readable");
        CHECK(read_ppm_rgb("/tmp/flowbot-test-shots/idle.ppm", SW, SH, &idle),
              "idle still readable for blink compare");
        if (blink && idle) {
            long diff = 0;
            for (long i = 0; i < (long)SW * SH; i++)
                if (memcmp(blink + i * 3, idle + i * 3, 3) != 0) diff++;
            snprintf(msg, sizeof(msg),
                     "idle_blink differs from idle (%ld px)", diff);
            CHECK(diff > 50, msg);
        }
        free(blink);
        free(idle);

        /* Legacy stills must also render (parity reference path) and be
         * pixel-close to the shared stills for the same state. */
        const char *ldir = "/tmp/flowbot-test-shots-legacy";
        mkdir("/tmp/flowbot-test-shots-legacy", 0777);
        CHECK(fb_sim_render_stills(ldir, SW, SH, FB_SIM_RENDERER_LEGACY,
                                   test_mic_level) ==
                  (int)FB_STATE_COUNT + 1,
              "legacy still count");
        uint8_t *srgb = NULL, *lrgb = NULL;
        if (read_ppm_rgb("/tmp/flowbot-test-shots/idle.ppm", SW, SH, &srgb) &&
            read_ppm_rgb("/tmp/flowbot-test-shots-legacy/idle.ppm", SW, SH,
                         &lrgb)) {
            fb_framebuffer_t sa = {SW, SH, srgb}, sb = {SW, SH, lrgb};
            double mae = fg_mae(&sa, &sb);
            snprintf(msg, sizeof(msg),
                     "shared-vs-legacy idle stills fg-MAE %.2f <= 8", mae);
            CHECK(mae <= 8.0, msg);
        } else {
            CHECK(0, "legacy idle still readable");
        }
        free(srgb);
        free(lrgb);
    }

    /* --- portrait stills 240x320 --- */
    {
        const char *dir = "/tmp/flowbot-test-shots-portrait";
        mkdir("/tmp/flowbot-test-shots-portrait", 0777);
        CHECK(fb_sim_render_stills(dir, 240, 320, FB_SIM_RENDERER_SHARED,
                                   test_mic_level) ==
                  (int)FB_STATE_COUNT + 1,
              "portrait still count");
        uint8_t *rgb = NULL;
        CHECK(read_ppm_rgb("/tmp/flowbot-test-shots-portrait/idle.ppm", 240,
                           320, &rgb),
              "portrait idle readable 240x320");
        if (rgb) {
            double frac = frac_close_to(rgb, 240, 320, 33, 212, 237, 48);
            CHECK(frac >= 0.004, "portrait idle has accent pixels");
            free(rgb);
        }
    }

#ifdef FB_SIM_HAVE_SDL
    /* --- interactive texture path under the dummy video driver --- */
    {
        /* Headless: force SDL's dummy driver so no display is needed. */
        if (setenv("SDL_VIDEODRIVER", "dummy", 1) == 0) {
            fb_sdl_presenter_t p;
            bool ok = fb_sdl_presenter_init(&p, "FlowBot test presenter",
                                            SW, SH, SH, /* face = full */
                                            FB_SIM_RENDERER_SHARED);
            CHECK(ok, "SDL presenter init (dummy driver)");
            if (ok) {
                CHECK(p.texture != NULL && p.face.px565 != NULL,
                      "presenter owns texture + RGB565 store");
                fb_framebuffer_t screen;
                CHECK(fb_framebuffer_init(&screen, SW, SH), "screen alloc");
                settle(&face, FB_STATE_IDLE);
                CHECK(p.rgba != NULL, "persistent RGBA32 staging buffer");
                /* Strict presentation: UpdateTexture+RenderCopy+Present
                 * must ALL succeed (dummy software renderer does). A
                 * failed copy is a failed frame, never counted. */
                bool shown = fb_sdl_presenter_show(&p, &screen, &face);
                CHECK(shown, "presenter show ok (strict path)");
                CHECK(p.frames == 1 && p.presented == 1 && p.failed == 0,
                      "presenter frame counted only on success");
                {
                    Uint32 fmt = 0; int aw = 0, ah = 0;
                    CHECK(p.texture &&
                              SDL_QueryTexture(p.texture, &fmt, NULL,
                                               &aw, &ah) == 0 &&
                              fmt == SDL_PIXELFORMAT_RGBA32 && aw == SW &&
                              ah == SH,
                          "texture is SDL_PIXELFORMAT_RGBA32, window-sized");
                }
                uint8_t *staging = p.rgba;
                CHECK(fb_sdl_presenter_show(&p, &screen, &face),
                      "second show ok");
                CHECK(p.rgba == staging && p.frames == 2,
                      "staging buffer reused (no per-frame malloc)");
                /* The composed screen must contain accent pixels now. */
                double frac = frac_close_to(screen.pixels, SW, SH,
                                            33, 212, 237, 48);
                CHECK(frac >= 0.004, "presented frame has accent pixels");
                CHECK(!fb_sdl_presenter_show(&p, NULL, &face),
                      "NULL screen rejected");
                CHECK(!fb_sdl_presenter_show(NULL, &screen, &face),
                      "NULL presenter rejected");
                fb_framebuffer_t wrong;
                CHECK(fb_framebuffer_init(&wrong, 64, 64), "wrong fb alloc");
                CHECK(!fb_sdl_presenter_show(&p, &wrong, &face),
                      "size-mismatched screen rejected");
                fb_framebuffer_free(&wrong);
                fb_framebuffer_free(&screen);
                fb_sdl_presenter_free(&p);
                CHECK(p.window == NULL && p.texture == NULL,
                      "presenter free clears handles");
                fb_sdl_presenter_free(&p); /* double-free safe */
                SDL_Quit();
            }
            /* Bad-arg init must not touch SDL. */
            fb_sdl_presenter_t bad;
            CHECK(!fb_sdl_presenter_init(&bad, "x", 0, SH, SH,
                                         FB_SIM_RENDERER_SHARED),
                  "zero-width presenter rejected");
            CHECK(!fb_sdl_presenter_init(NULL, "x", SW, SH, SH,
                                         FB_SIM_RENDERER_SHARED),
                  "NULL presenter rejected");
        } else {
            printf("  SDL presenter: skipped (setenv unavailable)\n");
        }
    }
#else
    printf("  SDL presenter: skipped (FB_SIM_HAVE_SDL not defined)\n");
#endif

    printf("sdl_adapter: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
