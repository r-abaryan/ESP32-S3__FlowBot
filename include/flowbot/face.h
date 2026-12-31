/*
 * FlowBot face/animation core.
 *
 * Hardware-independent: no LVGL, SDL, ESP-IDF or OS calls. The same file is
 * compiled into the desktop simulator and into the ESP32-S3 firmware.
 * A renderer (LVGL view on device, software framebuffer in the simulator)
 * consumes fb_face_params_t each frame and draws it however it likes.
 *
 * Behaviour is a pure function of (state, elapsed time, audio level), so
 * animations keep running smoothly regardless of networking.
 */
#ifndef FLOWBOT_FACE_H
#define FLOWBOT_FACE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_STATE_IDLE = 0,
    FB_STATE_LISTENING,
    FB_STATE_THINKING,
    FB_STATE_SPEAKING,
    FB_STATE_APPROVAL,
    FB_STATE_SUCCESS,
    FB_STATE_ERROR,
    FB_STATE_COUNT
} fb_state_t;

/* Static, user-configurable identity/appearance. */
typedef struct {
    char name[32];          /* Bot display name, e.g. "FlowBot". */
    uint8_t eye_r, eye_g, eye_b; /* Iris colour. */
    float eye_size;         /* Relative eye size, 0.5..2.0 enforced (1.0 = default). */
    float eye_spacing;      /* Relative eye spacing, 0.5..2.0 enforced (1.0 = default). */
    bool blink_enabled;     /* Set false only for tests/portraits. */
} fb_config_t;

/* How far the eyes move when they look all the way to one side, as a part of
 * the screen's shorter side. They stay on the screen, upright or on its side. */
#define FB_GAZE_X 0.13f
#define FB_GAZE_Y 0.045f

/*
 * Resolved expression for one frame. All float fields are normalised:
 * openness 0..1, gaze -1..1, curve -1 (frown) .. +1 (smile), etc.
 */
typedef struct {
    float eye_openness;        /* Smoothed base openness, 0..1. */
    float blink_factor;        /* 1 = eyes fully as open as base, 0 = shut. */
    float eye_open_effective;  /* eye_openness * blink_factor (use to draw). */
    float gaze_x, gaze_y;      /* -1..1: where the eyes look, FB_GAZE_X/Y */
    float pupil_scale;         /* ~0.6..1.4 */
    float brow_raise;          /* -1 lowered/furrowed .. +1 raised. */
    float brow_angle;          /* -1..+1, inner brow ends up (+) / down (-). */
    float mouth_open;          /* 0..1 */
    float mouth_width;         /* 0..1 */
    float mouth_curve;         /* -1 frown .. +1 smile */
    float head_tilt;           /* -1..+1 */
    float bg_r, bg_g, bg_b;    /* Background tint for the state, 0..1. */
    /* Character-sheet glyphs (docs/CHARACTER.md): a flat neon accent colour
     * plus morph weights renderer may cross-fade between symbols.
     * Weights are ~0..1 and normally sum to ~1 within each group. */
    float accent_r, accent_g, accent_b;  /* 0..1 */
    float eye_pill;            /* upright capsule eyes (idle/listen/think/approval) */
    float eye_arc;             /* happy closed arcs (speaking/success) */
    float eye_x;               /* crossed eyes (error) */
    float mouth_smile_w;       /* smile/frown arc, sign from mouth_curve */
    float mouth_dots_w;        /* "..." thinking dots */
    float mouth_wave_w;        /* voice waveform bars (speaking) */
    float mouth_question_w;    /* "?" needs-approval */
    float mouth_check_w;       /* tick task-completed */
} fb_face_params_t;

typedef struct {
    fb_config_t config;
    fb_state_t state;
    fb_face_params_t params;   /* Current (smoothed) params. */
    uint64_t time_ms;          /* Accumulated engine time. */
    uint64_t state_since_ms;   /* Engine time when the state was entered. */

    float audio_smoothed;      /* Last audio level after smoothing, 0..1. */

    /* Internal animation bookkeeping. */
    uint32_t rng_state;
    uint64_t blink_start_ms;
    uint64_t blink_next_ms;
    bool blink_active;
    uint64_t wander_next_ms;
    float wander_gaze_x, wander_gaze_y;
} fb_face_t;

void fb_config_default(fb_config_t *config);
bool fb_config_validate(const fb_config_t *config);

void fb_face_init(fb_face_t *face, const fb_config_t *config);
void fb_face_set_state(fb_face_t *face, fb_state_t state);
fb_state_t fb_face_state(const fb_face_t *face);

/*
 * Advance the animation by dt_ms (frame-rate independent) and refresh
 * face->params. audio_level is the current mic/playback level, 0..1;
 * pass 0 when there is none (speaking then uses a built-in cadence).
 */
void fb_face_update(fb_face_t *face, uint32_t dt_ms, float audio_level);

const char *fb_state_name(fb_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_FACE_H */
