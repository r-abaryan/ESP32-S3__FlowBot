/*
 * FlowBot desktop simulator.
 *
 * Interactive mode (default): SDL2 window. The face area is rendered by the
 * shared fb_render_face() framebuffer renderer; the bottom strip is a
 * simulated touchscreen: state buttons, hold-to-talk, auto-demo, quit.
 *
 *   Keys: 1-7 states, Space (hold) push-to-talk, D auto-demo, Esc/Q quit
 *   Mouse: click state buttons, hold PTT button, click AUTO DEMO / QUIT
 *
 * Headless mode: renders one still frame per state to PPM files, e.g.
 *   flowbot_sim --headless --out build/shots --size 480
 * This is what CI / automated checks use (no display required).
 *
 * On the ESP32-S3 the same fb_face_t params will drive an LVGL view;
 * this program proves the shared animation core + interaction model.
 */
#include <SDL.h>

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "flowbot/face.h"
#include "flowbot/render.h"

/* Interactive window is a 2x rendering of the target board's 240x320
 * portrait display (see docs/BOARD.md). The control strip below the face
 * is simulator-only; the device UI will use the full panel. */
#define SIM_W 480
#define SIM_H 640
#define FACE_H 400          /* face occupies top 400 px; controls below */
#define CTRL_Y FACE_H
#define CTRL_H (SIM_H - FACE_H)

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ---------- tiny 3x5 block font (uppercase) for touchscreen labels ---------- */
#define G5(a, b, c, d, e) \
    ((uint32_t)(a) << 12 | (uint32_t)(b) << 9 | (uint32_t)(c) << 6 | \
     (uint32_t)(d) << 3 | (uint32_t)(e))

static uint32_t glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    switch (c) {
        case 'A': return G5(2,5,7,5,5);
        case 'B': return G5(6,5,6,5,6);
        case 'C': return G5(3,4,4,4,3);
        case 'D': return G5(6,5,5,5,6);
        case 'E': return G5(7,4,6,4,7);
        case 'F': return G5(7,4,6,4,4);
        case 'G': return G5(3,4,5,5,3);
        case 'H': return G5(5,5,7,5,5);
        case 'I': return G5(7,2,2,2,7);
        case 'K': return G5(5,6,4,6,5);
        case 'L': return G5(4,4,4,4,7);
        case 'M': return G5(7,7,5,5,5);
        case 'N': return G5(5,7,7,5,5);
        case 'O': return G5(2,5,5,5,2);
        case 'P': return G5(6,5,6,4,4);
        case 'Q': return G5(2,5,5,2,1);
        case 'R': return G5(6,5,6,5,5);
        case 'S': return G5(3,4,2,1,6);
        case 'T': return G5(7,2,2,2,2);
        case 'U': return G5(5,5,5,5,7);
        case 'V': return G5(5,5,5,5,2);
        case 'W': return G5(5,5,7,7,5);
        case 'Y': return G5(5,5,2,2,2);
        case '0': return G5(2,5,5,5,2);
        case '1': return G5(2,6,2,2,7);
        case '2': return G5(6,1,2,4,7);
        case '7': return G5(7,1,2,2,2);
        case '-': return G5(0,0,7,0,0);
        case '+': return G5(0,2,7,2,0);
        case ':': return G5(0,2,0,2,0);
        case '.': return G5(0,0,0,0,2);
        case '/': return G5(1,1,2,4,4);
        case ' ': return 0;
        default:  return 0;
    }
}

static int text_width(const char *s, int scale) {
    int n = (int)strlen(s);
    return n > 0 ? n * 4 * scale - scale : 0;
}

static void draw_text(fb_framebuffer_t *fb, int x, int y, int scale,
                      const char *s, uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; s && s[i]; i++) {
        uint32_t bits = glyph(s[i]);
        for (int row = 0; row < 5; row++)
            for (int col = 0; col < 3; col++) {
                uint32_t mask = 1u << (14 - (row * 3 + col));
                if (bits & mask) {
                    fb_fb_fill_rect(fb, x + i * 4 * scale + col * scale,
                                    y + row * scale, scale, scale, r, g, b);
                }
            }
    }
}

static void draw_text_centred(fb_framebuffer_t *fb, int cx, int y, int scale,
                              const char *s, uint8_t r, uint8_t g, uint8_t b) {
    draw_text(fb, cx - text_width(s, scale) / 2, y, scale, s, r, g, b);
}

/* ---------- controls ---------- */
typedef struct { int x, y, w, h; } rect_t;

static rect_t state_btns[FB_STATE_COUNT];
static rect_t ptt_btn, demo_btn, quit_btn;

static const char *state_labels[FB_STATE_COUNT] = {
    "IDLE", "LISTEN", "THINK", "SPEAK", "APPROVE", "SUCCESS", "ERROR"
};
static const uint8_t state_rgb[FB_STATE_COUNT][3] = {
    {52, 70, 92},   {30, 120, 130}, {96, 84, 150}, {36, 130, 80},
    {160, 120, 30}, {40, 150, 70},  {150, 48, 48},
};

static void layout_controls(void) {
    /* Portrait-friendly grid: four state buttons per row (4 + 3). */
    const int margin = 8, gap = 6, bw_h = 30;
    int cols = 4;
    int bw = (SIM_W - margin * 2 - gap * (cols - 1)) / cols;
    for (int i = 0; i < FB_STATE_COUNT; i++) {
        int col = i % cols;
        int row = i / cols;
        state_btns[i] = (rect_t){margin + col * (bw + gap),
                                 CTRL_Y + 8 + row * (bw_h + gap), bw, bw_h};
    }
    int y2 = CTRL_Y + 8 + 2 * (bw_h + gap);
    int action_w = (SIM_W - margin * 2 - gap * 2 - 62) / 2;
    ptt_btn  = (rect_t){margin, y2, action_w, 34};
    demo_btn = (rect_t){margin + action_w + gap, y2, action_w, 34};
    quit_btn = (rect_t){SIM_W - margin - 62, y2, 62, 34};
}

static bool in_rect(int x, int y, rect_t r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void draw_button(fb_framebuffer_t *fb, rect_t r, const char *label,
                        uint8_t cr, uint8_t cg, uint8_t cb, bool active) {
    uint8_t fr = (uint8_t)(active ? clampf(cr * 1.7f + 30, 0, 255) : cr);
    uint8_t fg = (uint8_t)(active ? clampf(cg * 1.7f + 30, 0, 255) : cg);
    uint8_t fbv = (uint8_t)(active ? clampf(cb * 1.7f + 30, 0, 255) : cb);
    fb_fb_fill_rect(fb, r.x, r.y, r.w, r.h, fr, fg, fbv);
    /* light top border */
    fb_fb_fill_rect(fb, r.x, r.y, r.w, 3, 220, 230, 240);
    int scale = text_width(label, 3) <= r.w - 8 ? 3 : 2;
    draw_text_centred(fb, r.x + r.w / 2, r.y + r.h / 2 - 5 * scale / 2, scale,
                      label, 240, 245, 250);
}

static void draw_controls(fb_framebuffer_t *fb, fb_state_t state,
                          bool ptt_active, bool demo_on) {
    fb_fb_fill_rect(fb, 0, CTRL_Y, SIM_W, CTRL_H, 18, 22, 30);
    fb_fb_fill_rect(fb, 0, CTRL_Y, SIM_W, 2, 90, 110, 140);
    for (int i = 0; i < FB_STATE_COUNT; i++) {
        draw_button(fb, state_btns[i], state_labels[i],
                    state_rgb[i][0], state_rgb[i][1], state_rgb[i][2],
                    state == (fb_state_t)i);
    }
    draw_button(fb, ptt_btn, ptt_active ? "LISTENING" : "HOLD TO TALK",
                30, 120, 130, ptt_active);
    draw_button(fb, demo_btn, demo_on ? "DEMO ON" : "AUTO DEMO",
                96, 84, 150, demo_on);
    draw_button(fb, quit_btn, "QUIT", 120, 50, 50, false);
    draw_text(fb, 12, CTRL_Y + CTRL_H - 20, 2,
              "1-7 STATES  SPACE PTT  D DEMO  ESC QUIT",
              150, 165, 185);
}

/* ---------- simulated conversation sequencing ---------- */
typedef enum { SEQ_NONE, SEQ_THINKING, SEQ_SPEAKING, SEQ_SUCCESS } seq_phase_t;

typedef struct {
    bool demo_on;
    int demo_idx;
    uint64_t demo_elapsed_ms;
    bool ptt_active;
    seq_phase_t seq;
    uint64_t seq_elapsed_ms;
} sim_control_t;

static const struct { fb_state_t state; uint32_t ms; } demo_script[] = {
    {FB_STATE_IDLE, 3000},     {FB_STATE_LISTENING, 3000},
    {FB_STATE_THINKING, 2500}, {FB_STATE_SPEAKING, 4000},
    {FB_STATE_SUCCESS, 2200},  {FB_STATE_APPROVAL, 3000},
    {FB_STATE_ERROR, 2200},
};
#define DEMO_N (sizeof(demo_script) / sizeof(demo_script[0]))

static void sim_set_state(fb_face_t *face, sim_control_t *ctl, fb_state_t s) {
    ctl->seq = SEQ_NONE;
    ctl->demo_on = false;
    fb_face_set_state(face, s);
}

static void sim_ptt_begin(fb_face_t *face, sim_control_t *ctl) {
    ctl->ptt_active = true;
    ctl->demo_on = false;
    ctl->seq = SEQ_NONE;
    fb_face_set_state(face, FB_STATE_LISTENING);
}

static void sim_ptt_end(fb_face_t *face, sim_control_t *ctl) {
    if (!ctl->ptt_active) return;
    ctl->ptt_active = false;
    ctl->seq = SEQ_THINKING;
    ctl->seq_elapsed_ms = 0;
    fb_face_set_state(face, FB_STATE_THINKING);
}

static void sim_demo_toggle(fb_face_t *face, sim_control_t *ctl) {
    ctl->demo_on = !ctl->demo_on;
    ctl->seq = SEQ_NONE;
    ctl->ptt_active = false;
    if (ctl->demo_on) {
        ctl->demo_idx = 0;
        ctl->demo_elapsed_ms = 0;
        fb_face_set_state(face, demo_script[0].state);
    }
}

static void sim_update_control(fb_face_t *face, sim_control_t *ctl, uint32_t dt_ms) {
    if (ctl->ptt_active) return;
    if (ctl->demo_on) {
        ctl->demo_elapsed_ms += dt_ms;
        if (ctl->demo_elapsed_ms >= demo_script[ctl->demo_idx].ms) {
            ctl->demo_elapsed_ms = 0;
            ctl->demo_idx = (ctl->demo_idx + 1) % (int)DEMO_N;
            fb_face_set_state(face, demo_script[ctl->demo_idx].state);
        }
        return;
    }
    if (ctl->seq == SEQ_NONE) return;
    ctl->seq_elapsed_ms += dt_ms;
    switch (ctl->seq) {
        case SEQ_THINKING:
            if (ctl->seq_elapsed_ms >= 1500) {
                ctl->seq = SEQ_SPEAKING; ctl->seq_elapsed_ms = 0;
                fb_face_set_state(face, FB_STATE_SPEAKING);
            }
            break;
        case SEQ_SPEAKING:
            if (ctl->seq_elapsed_ms >= 3500) {
                ctl->seq = SEQ_SUCCESS; ctl->seq_elapsed_ms = 0;
                fb_face_set_state(face, FB_STATE_SUCCESS);
            }
            break;
        case SEQ_SUCCESS:
            if (ctl->seq_elapsed_ms >= 1800) {
                ctl->seq = SEQ_NONE;
                fb_face_set_state(face, FB_STATE_IDLE);
            }
            break;
        default: break;
    }
}

/* Simulated microphone level while listening (no real audio input yet). */
static float simulated_mic_level(uint64_t now_ms) {
    float t = (float)now_ms / 1000.0f;
    float v = 0.45f + 0.28f * sinf(t * 7.0f) + 0.15f * sinf(t * 13.7f + 1.0f)
            + 0.08f * sinf(t * 29.0f);
    return clampf(v, 0.0f, 1.0f);
}

/* ---------- headless mode ---------- */
static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool write_ppm(const char *path, const fb_framebuffer_t *fb) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", fb->width, fb->height);
    fwrite(fb->pixels, 1, (size_t)fb->width * (size_t)fb->height * 3, f);
    fclose(f);
    return true;
}

static int run_headless(const char *out_dir, int width, int height) {
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "mkdir -p \"%s\"", out_dir);
    if (system(cmd) != 0) { fprintf(stderr, "cannot create %s\n", out_dir); return 2; }

    fb_config_t cfg;
    fb_config_default(&cfg);
    cfg.blink_enabled = true;
    fb_face_t face;
    fb_face_init(&face, &cfg);

    fb_framebuffer_t fb;
    if (!fb_framebuffer_init(&fb, width, height)) {
        fprintf(stderr, "framebuffer alloc failed\n");
        return 2;
    }

    double t0 = now_seconds();
    long rendered = 0;
    char path[1024];
    const uint32_t step_ms = 16;
    const int steps = 170; /* ~2.7 s per state: enough for smoothing to settle */

    for (int s = 0; s < (int)FB_STATE_COUNT; s++) {
        fb_face_set_state(&face, (fb_state_t)s);
        for (int i = 0; i < steps; i++) {
            float audio = (s == FB_STATE_LISTENING) ? simulated_mic_level(face.time_ms) : 0.0f;
            fb_face_update(&face, step_ms, audio);
        }
        fb_render_face(&fb, &face.params, &face.config);
        rendered++;
        snprintf(path, sizeof(path), "%s/%s.ppm", out_dir, fb_state_name((fb_state_t)s));
        printf("shot %-10s openness=%.2f mouth=%.2f curve=%+.2f -> %s\n",
               fb_state_name((fb_state_t)s), face.params.eye_open_effective,
               face.params.mouth_open, face.params.mouth_curve, path);
        if (!write_ppm(path, &fb)) { fprintf(stderr, "write failed: %s\n", path); return 2; }
    }

    /* Blink capture: run idle until the blink factor dips, then shoot. */
    fb_face_set_state(&face, FB_STATE_IDLE);
    bool shot = false;
    for (int i = 0; i < 600 && !shot; i++) {
        fb_face_update(&face, step_ms, 0.0f);
        if (face.params.blink_factor < 0.35f) {
            fb_render_face(&fb, &face.params, &face.config);
            rendered++;
            snprintf(path, sizeof(path), "%s/idle_blink.ppm", out_dir);
            printf("shot %-10s blink=%.2f -> %s\n", "idle_blink",
                   face.params.blink_factor, path);
            if (!write_ppm(path, &fb)) return 2;
            shot = true;
        }
    }
    if (!shot) { fprintf(stderr, "blink never observed in headless run\n"); fb_framebuffer_free(&fb); return 1; }

    double dt = now_seconds() - t0;
    printf("headless: %ld frames rendered at %dx%d in %.2f s (%.0f fps render-only)\n",
           (long)rendered, width, height,
           dt, dt > 0 ? rendered / dt : 0.0);
    fb_framebuffer_free(&fb);
    return 0;
}

/* ---------- interactive mode ---------- */
static int run_interactive(void) {
    layout_controls();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr,
                "SDL_Init failed: %s\n"
                "This box has no display -- use --headless instead.\n",
                SDL_GetError());
        return 2;
    }

    SDL_Window *win = SDL_CreateWindow(
        "FlowBot Simulator - idle (Space=PTT, 1-7 states, D=demo, Esc=quit)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SIM_W, SIM_H,
        SDL_WINDOW_SHOWN);
    if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); SDL_Quit(); return 2; }
    SDL_Renderer *renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 2; }
    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
                                         SDL_TEXTUREACCESS_STREAMING, SIM_W, SIM_H);
    if (!tex) { fprintf(stderr, "texture: %s\n", SDL_GetError()); return 2; }

    fb_framebuffer_t face_fb, screen_fb;
    if (!fb_framebuffer_init(&face_fb, SIM_W, FACE_H) ||
        !fb_framebuffer_init(&screen_fb, SIM_W, SIM_H)) {
        fprintf(stderr, "framebuffer alloc failed\n");
        return 2;
    }

    fb_config_t cfg;
    fb_config_default(&cfg);
    fb_face_t face;
    fb_face_init(&face, &cfg);
    sim_control_t ctl;
    memset(&ctl, 0, sizeof(ctl));

    uint8_t *rgba = (uint8_t *)malloc((size_t)SIM_W * SIM_H * 4);
    if (!rgba) return 2;

    bool running = true;
    uint32_t last = SDL_GetTicks();
    fb_state_t title_state = FB_STATE_IDLE;
    long frames = 0;
    uint64_t fps_window_start = SDL_GetTicks();
    printf("FlowBot simulator running. Space=hold to talk, 1-7 states, D=demo, Esc=quit.\n");

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_KEYDOWN:
                    if (ev.key.repeat) break;
                    if (ev.key.keysym.sym == SDLK_ESCAPE || ev.key.keysym.sym == SDLK_q)
                        running = false;
                    else if (ev.key.keysym.sym == SDLK_SPACE)
                        sim_ptt_begin(&face, &ctl);
                    else if (ev.key.keysym.sym == SDLK_d)
                        sim_demo_toggle(&face, &ctl);
                    else if (ev.key.keysym.sym >= SDLK_1 && ev.key.keysym.sym <= SDLK_7)
                        sim_set_state(&face, &ctl,
                            (fb_state_t)(ev.key.keysym.sym - SDLK_1));
                    break;
                case SDL_KEYUP:
                    if (ev.key.keysym.sym == SDLK_SPACE)
                        sim_ptt_end(&face, &ctl);
                    break;
                case SDL_MOUSEBUTTONDOWN:
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        int mx = ev.button.x, my = ev.button.y;
                        bool hit = false;
                        for (int i = 0; i < FB_STATE_COUNT && !hit; i++)
                            if (in_rect(mx, my, state_btns[i])) {
                                sim_set_state(&face, &ctl, (fb_state_t)i);
                                hit = true;
                            }
                        if (!hit && in_rect(mx, my, ptt_btn)) sim_ptt_begin(&face, &ctl);
                        else if (!hit && in_rect(mx, my, demo_btn)) sim_demo_toggle(&face, &ctl);
                        else if (!hit && in_rect(mx, my, quit_btn)) running = false;
                    }
                    break;
                case SDL_MOUSEBUTTONUP:
                    if (ev.button.button == SDL_BUTTON_LEFT) sim_ptt_end(&face, &ctl);
                    break;
                default: break;
            }
        }

        uint32_t now = SDL_GetTicks();
        uint32_t dt = now - last;
        last = now;
        if (dt > 50) dt = 50; /* clamp tab-switch spikes */

        sim_update_control(&face, &ctl, dt);
        float audio = (face.state == FB_STATE_LISTENING)
                          ? simulated_mic_level(face.time_ms) : 0.0f;
        fb_face_update(&face, dt, audio);

        /* Render face region, blit into screen buffer, draw controls. */
        fb_render_face(&face_fb, &face.params, &face.config);
        memcpy(screen_fb.pixels, face_fb.pixels,
               (size_t)SIM_W * FACE_H * 3);
        draw_controls(&screen_fb, face.state, ctl.ptt_active, ctl.demo_on);
        /* State label overlay, top-left of the face. */
        char label[64];
        snprintf(label, sizeof(label), "%s", fb_state_name(face.state));
        for (int i = 0; label[i]; i++)
            if (label[i] >= 'a' && label[i] <= 'z') label[i] = (char)(label[i] - 'a' + 'A');
        draw_text(&screen_fb, 16, 14, 3, label, 230, 240, 250);

        for (int i = 0; i < SIM_W * SIM_H; i++) {
            rgba[i * 4] = screen_fb.pixels[i * 3];
            rgba[i * 4 + 1] = screen_fb.pixels[i * 3 + 1];
            rgba[i * 4 + 2] = screen_fb.pixels[i * 3 + 2];
            rgba[i * 4 + 3] = 255;
        }
        SDL_UpdateTexture(tex, NULL, rgba, SIM_W * 4);
        SDL_RenderCopy(renderer, NULL, NULL, NULL);
        SDL_RenderPresent(renderer);

        if (face.state != title_state) {
            title_state = face.state;
            char title[256];
            snprintf(title, sizeof(title),
                     "FlowBot Simulator - %s (Space=PTT, 1-7 states, D=demo, Esc=quit)",
                     fb_state_name(face.state));
            SDL_SetWindowTitle(win, title);
        }

        frames++;
        if (now - fps_window_start >= 2000) {
            printf("  ~%.0f fps, state=%s\n", frames * 1000.0 / (double)(now - fps_window_start),
                   fb_state_name(face.state));
            frames = 0;
            fps_window_start = now;
        }
        SDL_Delay(2);
    }

    free(rgba);
    fb_framebuffer_free(&face_fb);
    fb_framebuffer_free(&screen_fb);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

int main(int argc, char **argv) {
    const char *out_dir = "build/shots";
    int size = 480;
    int width = 0, height = 0;
    bool headless = false;
    bool size_given = false;
    bool out_given = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless") == 0) headless = true;
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) { out_given = true; out_dir = argv[++i]; }
        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) { size_given = true; size = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--portrait") == 0) { width = 240; height = 320; }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) width = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) height = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: flowbot_sim [--headless] [--out DIR] [--size PX] "
                   "[--portrait] [--width PX --height PX]\n");
            return 0;
        } else {
            fprintf(stderr, "unknown arg: %s (try --help)\n", argv[i]);
            return 2;
        }
    }
    if (size < 64 || size > 2048) { fprintf(stderr, "--size must be 64..2048\n"); return 2; }
    if ((width == 0) != (height == 0)) {
        fprintf(stderr, "--width and --height must be given together (or use --portrait)\n");
        return 2;
    }
    if (width == 0) { width = size; height = size; }
    if (width < 64 || width > 2048 || height < 64 || height > 2048) {
        fprintf(stderr, "--width/--height must be 64..2048\n");
        return 2;
    }
    if (!headless && (size_given || out_given || width != 0 || height != 0)) {
        fprintf(stderr, "--size/--portrait/--width/--height/--out are only for --headless mode; "
                        "the interactive window is fixed at %dx%d\n", SIM_W, SIM_H);
        return 2;
    }
    return headless ? run_headless(out_dir, width, height) : run_interactive();
}
