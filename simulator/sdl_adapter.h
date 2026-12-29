/*
 * FlowBot SDL adapter — shared presentation on SDL2, and the headless
 * stills path used by screenshot tests.
 *
 * This module is the desktop twin of the LVGL device view
 * (src/lvgl_view.c): both are THIN adapters over the one shared painter
 * (src/lvgl_paint.c, RGB565 + dirty rects). Neither adapter owns drawing
 * logic; each only moves pixels from the painter's RGB565 backing store to
 * its surface:
 *   - LVGL view:  RGB565 -> lv_img (device flush callback)
 *   - SDL adapter: RGB565 -> RGB888 framebuffer (headless stills, CI),
 *                  expanded into an SDL streaming texture in interactive
 *                  mode (simulator/main.c compositions controls on top).
 *
 * The legacy RGB888 renderer (src/render.c) remains selectable as a parity
 * reference (`--renderer legacy`); the screenshot tests pin how close the
 * two are (RGB565 quantisation only) so a visual regression in either
 * path fails loudly instead of silently changing CI stills.
 *
 * SDL2 is required only by the interactive presentation half
 * (fb_sdl_presenter_*). The headless stills half (fb_sim_face_renderer_*,
 * PPM writer) deliberately has no SDL dependency so the screenshot tests
 * run everywhere, including headless CI jobs and the dummy video driver.
 */
#ifndef FLOWBOT_SDL_ADAPTER_H
#define FLOWBOT_SDL_ADAPTER_H

#include <stdbool.h>
#include <stdint.h>

#include "flowbot/face.h"
#include "flowbot/lvgl_paint.h"
#include "flowbot/render.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Which painter backs the face. SHARED is the shipping presentation
 * (same painter as the ESP32-S3 LVGL view); LEGACY is the RGB888
 * software reference used for parity checks. */
typedef enum {
    FB_SIM_RENDERER_LEGACY = 0,
    FB_SIM_RENDERER_SHARED = 1
} fb_sim_renderer_t;

/* Aliases matching the names used in simulator/main.c's draft. */
#define FB_SIM_RENDER_SHARED FB_SIM_RENDERER_SHARED
#define FB_SIM_RENDER_LEGACY FB_SIM_RENDERER_LEGACY

/*
 * Stateful face presenter: owns the painter + RGB565 backing store (shared
 * path) and cumulative dirty-pixel stats for perf reporting. One instance
 * per surface size; init/free pairs must match (free is idempotent-safe on
 * a zeroed struct).
 */
typedef struct {
    fb_sim_renderer_t renderer;
    fb_painter_t painter;      /* shared path only */
    uint16_t *px565;           /* RGB565 backing store, w*h (shared only) */
    int w, h;
    fb_dirty_rect_t last_dirty; /* dirty rect of the most recent frame */
    uint64_t dirty_px_total;   /* sum of dirty areas over all frames */
    uint32_t frames;           /* frames successfully rendered */
    uint32_t full_repaints;    /* frames that fell back to a full repaint */
} fb_sim_face_renderer_t;

/* Allocate the backing store (shared path) and reset painter state.
 * Returns false on bad args / OOM; on failure the struct is zeroed. */
bool fb_sim_face_renderer_init(fb_sim_face_renderer_t *r,
                               fb_sim_renderer_t renderer, int w, int h);
void fb_sim_face_renderer_free(fb_sim_face_renderer_t *r);
const char *fb_sim_renderer_name(fb_sim_renderer_t renderer);

/*
 * Render one face frame into the RGB888 framebuffer `fb` (must be r->w x
 * r->h). Shared path: paint RGB565 via the shared painter, then expand to
 * RGB888 (the device flushes RGB565 directly). Legacy path: direct
 * fb_render_face(). Updates frames/dirty stats. No-op on bad args.
 */
void fb_sim_face_render(fb_sim_face_renderer_t *r, fb_framebuffer_t *fb,
                        const fb_face_t *face);

/* Average dirty pixels per rendered frame (0 when no frames yet). */
double fb_sim_face_renderer_avg_dirty_px(const fb_sim_face_renderer_t *r);

/* ---- headless stills (no SDL) ---- */

/* Write `fb` as a binary PPM (P6). Returns false on bad args / IO error. */
bool fb_sim_write_ppm(const char *path, const fb_framebuffer_t *fb);

/*
 * Render the canonical screenshot set for one surface size into `out_dir`
 * (created if needed): one settled still per fb_state_t plus one mid-blink
 * still ("idle_blink"). Mirrors simulator/main.c's headless sequence exactly
 * (170 x 16 ms settle steps per state, simulated mic level for
 * listening/speaking) so CI artifacts and tests see identical frames.
 * `mic_level_fn` supplies the simulated audio level for a given engine
 * time; NULL means "0.45 + wander" is replaced by a flat 0.3 (tests pass
 * their own deterministic callback).
 * Returns the number of stills written (FB_STATE_COUNT + 1) or -1 on error.
 */
typedef float (*fb_sim_mic_level_fn)(uint64_t now_ms);
int fb_sim_render_stills(const char *out_dir, int width, int height,
                         fb_sim_renderer_t renderer,
                         fb_sim_mic_level_fn mic_level_fn);

#ifdef __cplusplus
}
#endif

/* ---- interactive SDL presentation (only when built with SDL2) ---- */
#ifdef FB_SIM_HAVE_SDL
#include <SDL.h>

/*
 * SDL window/texture owner for the interactive simulator. Holds the face
 * presenter plus the streaming texture the main loop uploads the composed
 * RGBA frame into. Separated from the event loop so the main program keeps
 * only input/voice/demo logic (simulator/main.c).
 */
typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture; /* SDL_PIXELFORMAT_RGBA32 streaming, window-sized */
    uint8_t *rgba;        /* persistent RGBA32 staging buffer (reused per frame) */
    uint32_t presented;   /* frames fully presented (== frames) */
    uint32_t failed;      /* frames rejected by UpdateTexture/RenderCopy */
    fb_sim_face_renderer_t face;
    int win_w, win_h;     /* texture/surface size in pixels */
    int face_h;           /* face region height (controls below) */
    uint32_t frames;      /* presented frames */
} fb_sdl_presenter_t;

/* Create window+renderer+texture and the face presenter for the face
 * region. `title` may be NULL. Returns false on any failure (everything
 * created so far is torn down; SDL_Init is the caller's responsibility
 * when driving multiple windows — this helper initialises video itself
 * and the caller must not double-init). */
bool fb_sdl_presenter_init(fb_sdl_presenter_t *p, const char *title,
                           int win_w, int win_h, int face_h,
                           fb_sim_renderer_t renderer_kind);
/* Destroy texture/renderer/window and free the face presenter.
 * Safe on a zeroed/failed presenter; does NOT call SDL_Quit. */
void fb_sdl_presenter_free(fb_sdl_presenter_t *p);

/*
 * Paint the face into `screen` (win_w x win_h RGB888, caller-composed:
 * the caller draws controls/labels on top via draw_controls etc. before
 * presenting). Expands RGB888 -> RGBA32 into the persistent staging buffer, uploads,
 * and presents. Returns false on bad args / ANY SDL error (update,
 * copy or present); failed frames are counted in `failed`, never in
 * `frames`. Callers must treat false as a rendering failure.
 */
bool fb_sdl_presenter_show(fb_sdl_presenter_t *p, fb_framebuffer_t *screen,
                           const fb_face_t *face);

#endif /* FB_SIM_HAVE_SDL */

#endif /* FLOWBOT_SDL_ADAPTER_H */
