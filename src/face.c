/*
 * FlowBot face/animation core - see include/flowbot/face.h.
 * Pure C11, no OS/hardware dependencies. Deterministic per seed.
 */
#include "flowbot/face.h"

#include <math.h>
#include <string.h>

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Frame-rate independent exponential smoothing. */
static float smooth(float cur, float target, uint32_t dt_ms, float tau_ms) {
    if (dt_ms == 0) return cur;
    float alpha = 1.0f - expf(-(float)dt_ms / tau_ms);
    return cur + (target - cur) * alpha;
}

static uint32_t rng_next(fb_face_t *f) {
    uint32_t x = f->rng_state ? f->rng_state : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    f->rng_state = x;
    return x;
}

static float rng_unit(fb_face_t *f) { /* 0..1 */
    return (float)(rng_next(f) >> 8) * (1.0f / 16777216.0f);
}

static float rng_range(fb_face_t *f, float lo, float hi) {
    return lo + (hi - lo) * rng_unit(f);
}

void fb_config_default(fb_config_t *config) {
    if (!config) return;
    memset(config, 0, sizeof(*config));
    strncpy(config->name, "FlowBot", sizeof(config->name) - 1);
    config->eye_r = 64;   /* friendly cyan-blue */
    config->eye_g = 196;
    config->eye_b = 255;
    config->eye_size = 1.0f;
    config->eye_spacing = 1.0f;
    config->blink_enabled = true;
}

bool fb_config_validate(const fb_config_t *config) {
    if (!config) return false;
    /* name must be NUL-terminated within its fixed field; a fully-packed
     * 32-byte name would make every %s user read out of bounds. */
    bool terminated = false;
    for (size_t i = 0; i < sizeof(config->name); i++) {
        if (config->name[i] == '\0') { terminated = (i > 0); break; }
    }
    if (!terminated) return false;
    if (!isfinite(config->eye_size) || !isfinite(config->eye_spacing)) return false;
    if (config->eye_size < 0.5f || config->eye_size > 2.0f) return false;
    if (config->eye_spacing < 0.5f || config->eye_spacing > 2.0f) return false;
    return true;
}

typedef struct {
    float openness, pupil, brow_raise, brow_angle;
    float mouth_open, mouth_width, mouth_curve, head_tilt;
    float bg_r, bg_g, bg_b;
    float gaze_tau_ms;
    float accent_r, accent_g, accent_b;
    float eye_pill, eye_arc, eye_x;
    float mouth_smile_w, mouth_dots_w, mouth_wave_w, mouth_question_w, mouth_check_w;
} target_t;

static target_t target_for(fb_state_t s) {
    /* Accent colours follow the character sheet (docs/CHARACTER.md).
       bg_* stays a dim version of the accent for back-compat tinting. */
    switch (s) {
        case FB_STATE_LISTENING: /* green pills + small smile */
            return (target_t){1.00f, 1.15f, 0.30f, 0.10f, 0.08f, 0.40f, 0.10f, 0.08f,
                              0.03f, 0.09f, 0.05f, 120.0f,
                              0.29f, 0.87f, 0.50f, 1, 0, 0, 1, 0, 0, 0, 0};
        case FB_STATE_THINKING: /* purple pills + three dots */
            return (target_t){0.55f, 0.85f, 0.15f, 0.30f, 0.10f, 0.30f, -0.10f, -0.15f,
                              0.06f, 0.05f, 0.09f, 200.0f,
                              0.65f, 0.55f, 0.98f, 1, 0, 0, 0, 1, 0, 0, 0};
        case FB_STATE_SPEAKING: /* cyan happy arcs + waveform */
            return (target_t){0.90f, 1.05f, 0.15f, 0.00f, 0.30f, 0.55f, 0.25f, 0.05f,
                              0.03f, 0.06f, 0.11f, 100.0f,
                              0.13f, 0.83f, 0.93f, 0, 1, 0, 0, 0, 1, 0, 0};
        case FB_STATE_APPROVAL: /* amber pills + "?" */
            return (target_t){0.95f, 1.20f, 0.60f, 0.20f, 0.12f, 0.70f, 0.30f, 0.20f,
                              0.11f, 0.08f, 0.03f, 150.0f,
                              0.98f, 0.75f, 0.14f, 1, 0, 0, 0, 0, 0, 1, 0};
        case FB_STATE_SUCCESS: /* green happy arcs + check */
            return (target_t){0.75f, 1.10f, 0.40f, 0.00f, 0.25f, 0.80f, 0.90f, 0.00f,
                              0.03f, 0.10f, 0.05f, 150.0f,
                              0.29f, 0.87f, 0.50f, 0, 1, 0, 0, 0, 0, 0, 1};
        case FB_STATE_ERROR: /* red x-eyes + frown (added in sheet style) */
            return (target_t){0.90f, 0.80f, -0.60f, -0.70f, 0.15f, 0.40f, -0.80f, -0.10f,
                              0.11f, 0.04f, 0.04f, 150.0f,
                              0.97f, 0.44f, 0.44f, 0, 0, 1, 1, 0, 0, 0, 0};
        case FB_STATE_IDLE:
        default: /* cyan pills + smile */
            return (target_t){0.85f, 1.00f, 0.00f, 0.00f, 0.05f, 0.50f, 0.15f, 0.00f,
                              0.04f, 0.05f, 0.07f, 130.0f,
                              0.13f, 0.83f, 0.93f, 1, 0, 0, 1, 0, 0, 0, 0};
    }
}

void fb_face_init(fb_face_t *face, const fb_config_t *config) {
    if (!face) return;
    memset(face, 0, sizeof(*face));
    if (config && fb_config_validate(config)) {
        face->config = *config;
    } else {
        fb_config_default(&face->config);
    }
    face->state = FB_STATE_IDLE;
    face->rng_state = 0x12345678u;
    face->blink_next_ms = 1800;
    face->wander_next_ms = 1200;
    face->time_ms = 0;
    face->state_since_ms = 0;

    target_t t = target_for(FB_STATE_IDLE);
    face->params.eye_openness = t.openness;
    face->params.blink_factor = 1.0f;
    face->params.eye_open_effective = t.openness;
    face->params.pupil_scale = t.pupil;
    face->params.mouth_open = t.mouth_open;
    face->params.mouth_width = t.mouth_width;
    face->params.mouth_curve = t.mouth_curve;
    face->params.bg_r = t.bg_r;
    face->params.bg_g = t.bg_g;
    face->params.bg_b = t.bg_b;
    face->params.accent_r = t.accent_r;
    face->params.accent_g = t.accent_g;
    face->params.accent_b = t.accent_b;
    face->params.eye_pill = t.eye_pill;
    face->params.eye_arc = t.eye_arc;
    face->params.eye_x = t.eye_x;
    face->params.mouth_smile_w = t.mouth_smile_w;
    face->params.mouth_dots_w = t.mouth_dots_w;
    face->params.mouth_wave_w = t.mouth_wave_w;
    face->params.mouth_question_w = t.mouth_question_w;
    face->params.mouth_check_w = t.mouth_check_w;
    face->params.head_tilt = t.head_tilt;
}

void fb_face_set_state(fb_face_t *face, fb_state_t state) {
    if (!face) return;
    if ((int)state < 0 || state >= FB_STATE_COUNT) state = FB_STATE_IDLE;
    if (face->state == state) return;
    face->state = state;
    face->state_since_ms = face->time_ms;
    /* Slight anticipatory blink on a state change feels alive. */
    if (face->config.blink_enabled && !face->blink_active) {
        face->blink_active = true;
        face->blink_start_ms = face->time_ms;
    }
    if (state == FB_STATE_THINKING) {
        face->wander_next_ms = face->time_ms;
    }
}

fb_state_t fb_face_state(const fb_face_t *face) {
    return face ? face->state : FB_STATE_IDLE;
}

const char *fb_state_name(fb_state_t state) {
    switch (state) {
        case FB_STATE_IDLE: return "idle";
        case FB_STATE_LISTENING: return "listening";
        case FB_STATE_THINKING: return "thinking";
        case FB_STATE_SPEAKING: return "speaking";
        case FB_STATE_APPROVAL: return "approval";
        case FB_STATE_SUCCESS: return "success";
        case FB_STATE_ERROR: return "error";
        default: return "idle";
    }
}

void fb_face_update(fb_face_t *face, uint32_t dt_ms, float audio_level) {
    if (!face) return;
    if (!(audio_level == audio_level)) audio_level = 0.0f; /* NaN */
    audio_level = clampf(audio_level, 0.0f, 1.0f);
    uint64_t now = face->time_ms + dt_ms;
    face->time_ms = now;
    float t = (float)now / 1000.0f;
    uint64_t in_state = now - face->state_since_ms;
    target_t tg = target_for(face->state);

    /* Audio smoothing (fast attack via tau above is fine for level viz). */
    face->audio_smoothed = smooth(face->audio_smoothed, audio_level, dt_ms, 90.0f);

    /* ---- Blinking ---- */
    if (face->config.blink_enabled) {
        if (!face->blink_active && now >= face->blink_next_ms) {
            face->blink_active = true;
            face->blink_start_ms = now;
        }
        if (face->blink_active) {
            const uint64_t kDur = 190;
            uint64_t e = now - face->blink_start_ms;
            if (e >= kDur) {
                face->blink_active = false;
                face->params.blink_factor = 1.0f;
                face->blink_next_ms = now + 1800 + (uint64_t)(rng_unit(face) * 3200.0f);
            } else {
                float p = sinf(3.14159265f * (float)e / (float)kDur);
                face->params.blink_factor = clampf(1.0f - p, 0.0f, 1.0f);
            }
        } else {
            face->params.blink_factor = 1.0f;
        }
    } else {
        face->params.blink_factor = 1.0f;
        face->blink_active = false;
    }

    /* ---- Gaze ---- */
    float gx_t = 0.0f, gy_t = 0.0f;
    switch (face->state) {
        case FB_STATE_IDLE:
            if (now >= face->wander_next_ms) {
                /* A look to one side, or back to the middle. */
                float where = rng_unit(face);
                if (where < 0.3f) face->wander_gaze_x = rng_range(face, -0.15f, 0.15f);
                else if (where < 0.65f) face->wander_gaze_x = rng_range(face, -1.0f, -0.55f);
                else face->wander_gaze_x = rng_range(face, 0.55f, 1.0f);
                face->wander_gaze_y = rng_range(face, -0.6f, 0.6f);
                face->wander_next_ms = now + 900 + (uint64_t)(rng_unit(face) * 2000.0f);
            }
            gx_t = face->wander_gaze_x;
            gy_t = face->wander_gaze_y;
            break;
        case FB_STATE_THINKING: { /* slow scanning gaze, up-left bias */
            float a = t * 0.9f;
            gx_t = -0.20f + 0.70f * sinf(a);
            gy_t = -0.40f + 0.25f * cosf(a * 0.7f);
            break;
        }
        case FB_STATE_LISTENING:
            gx_t = 0.12f * sinf(t * 0.7f);
            gy_t = 0.05f;
            break;
        case FB_STATE_APPROVAL:
            gx_t = 0.0f; gy_t = 0.05f;
            break;
        case FB_STATE_ERROR:
            gx_t = 0.0f; gy_t = 0.15f;
            break;
        default:
            gx_t = 0.0f; gy_t = 0.0f;
            break;
    }
    face->params.gaze_x = smooth(face->params.gaze_x, clampf(gx_t, -1, 1), dt_ms, tg.gaze_tau_ms);
    face->params.gaze_y = smooth(face->params.gaze_y, clampf(gy_t, -1, 1), dt_ms, tg.gaze_tau_ms);

    /* Breathing / micro-motion so the face never feels frozen. */
    float breathe = 0.02f * sinf(t * 1.4f);
    float tilt_t = tg.head_tilt + 0.04f * sinf(t * 0.5f);
    if (face->state == FB_STATE_SUCCESS) {
        /* Gentle celebratory bob in the first 1.2 s, then settle. */
        tilt_t += (in_state < 1200) ? 0.10f * sinf((float)in_state / 90.0f) : 0.0f;
    }

    /* ---- Mouth ---- */
    float mouth_open_t = tg.mouth_open;
    if (face->state == FB_STATE_SPEAKING) {
        float lvl = face->audio_smoothed;
        if (lvl < 0.02f) { /* no live level: built-in speech cadence */
            lvl = 0.35f + 0.25f * sinf(t * 9.0f) * sinf(t * 3.7f + 1.3f)
                + 0.15f * sinf(t * 23.0f);
            lvl = clampf(lvl, 0.0f, 1.0f);
        }
        mouth_open_t = 0.08f + 0.55f * lvl;
    } else if (face->state == FB_STATE_LISTENING) {
        mouth_open_t = 0.06f + 0.10f * face->audio_smoothed;
    }

    /* ---- Smooth everything toward targets ---- */
    fb_face_params_t *p = &face->params;
    p->eye_openness = smooth(p->eye_openness, clampf(tg.openness + breathe, 0, 1), dt_ms, 140.0f);
    p->pupil_scale = smooth(p->pupil_scale, tg.pupil, dt_ms, 180.0f);
    p->brow_raise = smooth(p->brow_raise, tg.brow_raise, dt_ms, 160.0f);
    p->brow_angle = smooth(p->brow_angle, tg.brow_angle, dt_ms, 160.0f);
    p->mouth_open = smooth(p->mouth_open, clampf(mouth_open_t, 0, 1), dt_ms, 70.0f);
    p->mouth_width = smooth(p->mouth_width, tg.mouth_width, dt_ms, 160.0f);
    p->mouth_curve = smooth(p->mouth_curve, tg.mouth_curve, dt_ms, 180.0f);
    p->head_tilt = smooth(p->head_tilt, tilt_t, dt_ms, 220.0f);
    p->bg_r = smooth(p->bg_r, tg.bg_r, dt_ms, 250.0f);
    p->bg_g = smooth(p->bg_g, tg.bg_g, dt_ms, 250.0f);
    p->bg_b = smooth(p->bg_b, tg.bg_b, dt_ms, 250.0f);
    p->accent_r = smooth(p->accent_r, tg.accent_r, dt_ms, 250.0f);
    p->accent_g = smooth(p->accent_g, tg.accent_g, dt_ms, 250.0f);
    p->accent_b = smooth(p->accent_b, tg.accent_b, dt_ms, 250.0f);
    p->eye_pill = smooth(p->eye_pill, tg.eye_pill, dt_ms, 180.0f);
    p->eye_arc = smooth(p->eye_arc, tg.eye_arc, dt_ms, 180.0f);
    p->eye_x = smooth(p->eye_x, tg.eye_x, dt_ms, 180.0f);
    p->mouth_smile_w = smooth(p->mouth_smile_w, tg.mouth_smile_w, dt_ms, 180.0f);
    p->mouth_dots_w = smooth(p->mouth_dots_w, tg.mouth_dots_w, dt_ms, 180.0f);
    p->mouth_wave_w = smooth(p->mouth_wave_w, tg.mouth_wave_w, dt_ms, 180.0f);
    p->mouth_question_w = smooth(p->mouth_question_w, tg.mouth_question_w, dt_ms, 180.0f);
    p->mouth_check_w = smooth(p->mouth_check_w, tg.mouth_check_w, dt_ms, 180.0f);
    p->eye_open_effective = clampf(p->eye_openness * p->blink_factor, 0.0f, 1.0f);
}
