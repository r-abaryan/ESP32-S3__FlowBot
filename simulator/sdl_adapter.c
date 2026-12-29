/*
 * FlowBot SDL adapter implementation — see simulator/sdl_adapter.h.
 *
 * Extracted from simulator/main.c's in-progress shared-presentation work:
 * the face presenter (shared RGB565 painter vs legacy RGB888 reference,
 * dirty-pixel accounting, RGB565->RGB888 expansion) plus the SDL2
 * window/texture presentation used by the interactive simulator. The
 * headless stills half (fb_sim_render_stills/fb_sim_write_ppm) needs no
 * SDL and is what the screenshot regression tests drive.
 */
#include "sdl_adapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool fb_sim_face_renderer_init(fb_sim_face_renderer_t *r,
                               fb_sim_renderer_t renderer, int w, int h) {
    if (!r) return false;
    /* Zero first so a failed init (bad size / OOM) leaves a struct that
     * fb_sim_face_renderer_free() can safely be called on, even if the
     * caller passed uninitialised memory. */
    memset(r, 0, sizeof(*r));
    if (w <= 0 || h <= 0) return false;
    r->renderer = renderer;
    r->w = w;
    r->h = h;
    if (renderer == FB_SIM_RENDERER_SHARED) {
        /* Overflow-safe: fb_framebuffer_init caps at 16384/axis elsewhere;
         * keep the same practical guard here. */
        if (w > 16384 || h > 16384 ||
            (size_t)w > SIZE_MAX / (size_t)h / 2u) {
            memset(r, 0, sizeof(*r));
            return false;
        }
        r->px565 = (uint16_t *)malloc((size_t)w * (size_t)h * 2u);
        if (!r->px565) {
            memset(r, 0, sizeof(*r));
            return false;
        }
        fb_painter_init(&r->painter, w, h);
    }
    return true;
}

void fb_sim_face_renderer_free(fb_sim_face_renderer_t *r) {
    if (!r) return;
    free(r->px565);
    r->px565 = NULL;
}

const char *fb_sim_renderer_name(fb_sim_renderer_t renderer) {
    return renderer == FB_SIM_RENDERER_SHARED ? "shared" : "legacy";
}

void fb_sim_face_render(fb_sim_face_renderer_t *r, fb_framebuffer_t *fb,
                        const fb_face_t *face) {
    if (!r || !fb || !fb->pixels || !face) return;
    if (fb->width != r->w || fb->height != r->h) return;
    if (r->renderer == FB_SIM_RENDERER_SHARED && r->px565) {
        fb_dirty_rect_t dirty;
        memset(&dirty, 0, sizeof(dirty));
        if (!fb_painter_update(&r->painter, r->px565, &face->params,
                               &face->config, &dirty))
            return;
        r->frames++;
        r->last_dirty = dirty;
        if (dirty.valid) {
            uint64_t area = (uint64_t)(dirty.x1 - dirty.x0 + 1) *
                            (uint64_t)(dirty.y1 - dirty.y0 + 1);
            r->dirty_px_total += area;
            if (dirty.x0 <= 0 && dirty.y0 <= 0 &&
                dirty.x1 >= r->w - 1 && dirty.y1 >= r->h - 1)
                r->full_repaints++;
        }
        /* Expand RGB565 -> RGB888. The frame is small (320x240 nominal);
         * a bit-exact expansion keeps screenshot comparisons honest. */
        for (int i = 0, n = r->w * r->h; i < n; i++) {
            uint16_t v = r->px565[i];
            fb->pixels[(size_t)i * 3] =
                (uint8_t)(((v >> 11) & 31) * 255 / 31);
            fb->pixels[(size_t)i * 3 + 1] =
                (uint8_t)(((v >> 5) & 63) * 255 / 63);
            fb->pixels[(size_t)i * 3 + 2] =
                (uint8_t)((v & 31) * 255 / 31);
        }
        return;
    }
    fb_render_face(fb, &face->params, &face->config);
    r->frames++;
    r->last_dirty.valid = false;
}

double fb_sim_face_renderer_avg_dirty_px(const fb_sim_face_renderer_t *r) {
    if (!r || r->frames == 0) return 0.0;
    return (double)r->dirty_px_total / (double)r->frames;
}

/* ---- headless stills ---- */

bool fb_sim_write_ppm(const char *path, const fb_framebuffer_t *fb) {
    if (!path || !fb || !fb->pixels || fb->width <= 0 || fb->height <= 0)
        return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", fb->width, fb->height);
    size_t bytes = (size_t)fb->width * (size_t)fb->height * 3u;
    bool ok = fwrite(fb->pixels, 1, bytes, f) == bytes;
    if (fclose(f) != 0) ok = false;
    return ok;
}

static float sim_flat_mic_level(uint64_t now_ms) {
    (void)now_ms;
    return 0.3f;
}

int fb_sim_render_stills(const char *out_dir, int width, int height,
                         fb_sim_renderer_t renderer,
                         fb_sim_mic_level_fn mic_level_fn) {
    if (!out_dir || out_dir[0] == '\0' || width <= 0 || height <= 0)
        return -1;
    if (!mic_level_fn) mic_level_fn = sim_flat_mic_level;

    fb_config_t cfg;
    fb_config_default(&cfg);
    cfg.blink_enabled = true;
    fb_face_t face;
    fb_face_init(&face, &cfg);

    fb_framebuffer_t fb;
    if (!fb_framebuffer_init(&fb, width, height)) return -1;

    fb_sim_face_renderer_t fr;
    if (!fb_sim_face_renderer_init(&fr, renderer, width, height)) {
        fb_framebuffer_free(&fb);
        return -1;
    }

    const uint32_t step_ms = 16;
    const int steps = 170; /* ~2.7 s per state: smoothing settled */
    char path[1024];
    int written = 0;

    for (int s = 0; s < (int)FB_STATE_COUNT; s++) {
        fb_face_set_state(&face, (fb_state_t)s);
        for (int i = 0; i < steps; i++) {
            float audio = (s == FB_STATE_LISTENING ||
                           s == FB_STATE_SPEAKING)
                              ? mic_level_fn(face.time_ms)
                              : 0.0f;
            fb_face_update(&face, step_ms, audio);
        }
        fb_sim_face_render(&fr, &fb, &face);
        snprintf(path, sizeof(path), "%s/%s.ppm", out_dir,
                 fb_state_name((fb_state_t)s));
        if (!fb_sim_write_ppm(path, &fb)) {
            fb_sim_face_renderer_free(&fr);
            fb_framebuffer_free(&fb);
            return -1;
        }
        written++;
    }

    /* Blink capture: settle into idle, then shoot the next blink dip. */
    fb_face_set_state(&face, FB_STATE_IDLE);
    for (int i = 0; i < 150; i++) fb_face_update(&face, step_ms, 0.0f);
    bool shot = false;
    for (int i = 0; i < 600 && !shot; i++) {
        fb_face_update(&face, step_ms, 0.0f);
        if (face.params.blink_factor < 0.35f) {
            fb_sim_face_render(&fr, &fb, &face);
            snprintf(path, sizeof(path), "%s/idle_blink.ppm", out_dir);
            if (!fb_sim_write_ppm(path, &fb)) {
                fb_sim_face_renderer_free(&fr);
                fb_framebuffer_free(&fb);
                return -1;
            }
            shot = true;
            written++;
        }
    }

    fb_sim_face_renderer_free(&fr);
    fb_framebuffer_free(&fb);
    if (!shot) return -1;
    return written;
}

#ifdef FB_SIM_HAVE_SDL

bool fb_sdl_presenter_init(fb_sdl_presenter_t *p, const char *title,
                           int win_w, int win_h, int face_h,
                           fb_sim_renderer_t renderer_kind) {
    if (!p || win_w <= 0 || win_h <= 0 || face_h <= 0 || face_h > win_h)
        return false;
    memset(p, 0, sizeof(*p));
    p->win_w = win_w;
    p->win_h = win_h;
    p->face_h = face_h;

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        memset(p, 0, sizeof(*p));
        return false;
    }
    p->window = SDL_CreateWindow(title ? title : "FlowBot Simulator",
                                 SDL_WINDOWPOS_CENTERED,
                                 SDL_WINDOWPOS_CENTERED, win_w, win_h,
                                 SDL_WINDOW_SHOWN);
    if (!p->window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        fb_sdl_presenter_free(p);
        return false;
    }
    /* Prefer hardware acceleration; fall back to software if the
     * accelerated renderer cannot create a streaming texture (common
     * under headless/dummy drivers). */
    p->renderer = SDL_CreateRenderer(p->window, -1,
                                     SDL_RENDERER_ACCELERATED);
    if (p->renderer) {
        p->texture = SDL_CreateTexture(p->renderer,
                                       SDL_PIXELFORMAT_RGBA32,
                                       SDL_TEXTUREACCESS_STREAMING, win_w,
                                       win_h);
    }
    if (!p->texture) {
        if (p->renderer) SDL_DestroyRenderer(p->renderer);
        p->renderer = SDL_CreateRenderer(p->window, -1,
                                         SDL_RENDERER_SOFTWARE);
        p->texture = p->renderer
            ? SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_RGBA32,
                                SDL_TEXTUREACCESS_STREAMING, win_w, win_h)
            : NULL;
    }
    if (!p->renderer || !p->texture) {
        fprintf(stderr, "SDL renderer/texture failed: %s\n", SDL_GetError());
        fb_sdl_presenter_free(p);
        return false;
    }
    p->rgba = (uint8_t *)malloc((size_t)win_w * (size_t)win_h * 4u);
    if (!p->rgba) {
        fprintf(stderr, "SDL presenter staging buffer alloc failed\n");
        fb_sdl_presenter_free(p);
        return false;
    }
    if (!fb_sim_face_renderer_init(&p->face, renderer_kind, win_w, face_h)) {
        fprintf(stderr, "simulator: face presenter alloc failed\n");
        fb_sdl_presenter_free(p);
        return false;
    }
    return true;
}

void fb_sdl_presenter_free(fb_sdl_presenter_t *p) {
    if (!p) return;
    fb_sim_face_renderer_free(&p->face);
    free(p->rgba);
    p->rgba = NULL;
    if (p->texture) SDL_DestroyTexture(p->texture);
    if (p->renderer) SDL_DestroyRenderer(p->renderer);
    if (p->window) SDL_DestroyWindow(p->window);
    memset(p, 0, sizeof(*p));
}

bool fb_sdl_presenter_show(fb_sdl_presenter_t *p, fb_framebuffer_t *screen,
                           const fb_face_t *face) {
    if (!p || !p->texture || !screen || !screen->pixels || !face)
        return false;
    if (screen->width != p->win_w || screen->height != p->win_h)
        return false;

    /* Paint the face into the top rows of the caller's composed screen
     * buffer: render into a transient face-sized view so the presenter
     * keeps its own (win_w x face_h) geometry. */
    fb_framebuffer_t face_fb;
    face_fb.width = p->win_w;
    face_fb.height = p->face_h;
    face_fb.pixels = screen->pixels; /* top face_h rows are contiguous */
    fb_sim_face_render(&p->face, &face_fb, face);

    /* Expand the full composed RGB888 screen into the persistent
     * RGBA32 staging buffer (allocated once at init; no per-frame
     * malloc/free) and upload it. */
    if (!p->rgba) { p->failed++; return false; }
    uint8_t *rgba = p->rgba;
    for (int i = 0, n = p->win_w * p->win_h; i < n; i++) {
        rgba[(size_t)i * 4] = screen->pixels[(size_t)i * 3];
        rgba[(size_t)i * 4 + 1] = screen->pixels[(size_t)i * 3 + 1];
        rgba[(size_t)i * 4 + 2] = screen->pixels[(size_t)i * 3 + 2];
        rgba[(size_t)i * 4 + 3] = 255;
    }
    if (SDL_UpdateTexture(p->texture, NULL, rgba, p->win_w * 4) != 0) {
        fprintf(stderr, "SDL_UpdateTexture failed: %s\n", SDL_GetError());
        p->failed++;
        return false;
    }
    /* A failed copy is a failed frame: never suppress it, never count
     * it as presented. (Dummy/headless drivers that cannot render
     * report here, which is exactly what smoke tests must catch.) */
    if (SDL_RenderCopy(p->renderer, p->texture, NULL, NULL) != 0) {
        fprintf(stderr, "SDL_RenderCopy failed: %s\n", SDL_GetError());
        p->failed++;
        return false;
    }
    SDL_RenderPresent(p->renderer);
    p->frames++;
    p->presented++;
    return true;
}

#endif /* FB_SIM_HAVE_SDL */
