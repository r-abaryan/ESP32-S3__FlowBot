/*
 * Host unit tests for the shared face core + software renderer.
 * Plain C, no test framework: exits non-zero on the first failure count > 0.
 * Run via: ctest --test-dir build --output-on-failure
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/face.h"
#include "flowbot/render.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg)                                                \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg);       \
        }                                                               \
    } while (0)

static bool finite_params(const fb_face_params_t *p) {
    const float *v = &p->eye_openness;
    for (size_t i = 0; i < sizeof(*p) / sizeof(float); i++)
        if (!isfinite(v[i])) return false;
    return true;
}

/* Advance face by total_ms in step_ms frames; returns max mouth_open seen. */
static float run_for(fb_face_t *f, uint32_t total_ms, uint32_t step_ms, float audio) {
    float max_mouth = 0.0f;
    for (uint32_t t = 0; t < total_ms; t += step_ms) {
        float a = audio;
        if (a < 0) a = 0.45f + 0.3f * sinf((float)f->time_ms / 1000.0f * 7.0f); /* sim mic */
        if (a < 0) a = 0;
        if (a > 1) a = 1;
        fb_face_update(f, step_ms, a);
        if (f->params.mouth_open > max_mouth) max_mouth = f->params.mouth_open;
    }
    return max_mouth;
}

static void test_config(void) {
    fb_config_t c;
    fb_config_default(&c);
    CHECK(fb_config_validate(&c), "default config valid");
    CHECK(c.name[0] != '\0', "default name set");
    fb_config_t bad = c;
    bad.eye_size = 99.0f;
    CHECK(!fb_config_validate(&bad), "absurd eye_size rejected");
    bad = c;
    bad.eye_size = NAN;
    CHECK(!fb_config_validate(&bad), "NaN eye_size rejected");
    bad = c;
    bad.name[0] = '\0';
    CHECK(!fb_config_validate(&bad), "empty name rejected");

    /* Invalid config passed to init falls back to defaults. */
    fb_face_t f;
    fb_face_init(&f, &bad);
    CHECK(f.config.eye_size == 1.0f, "invalid config falls back to default");
    fb_face_init(&f, NULL);
    CHECK(f.config.eye_size == 1.0f, "NULL config falls back to default");
}

static void test_init_params(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    CHECK(fb_face_state(&f) == FB_STATE_IDLE, "starts idle");
    CHECK(finite_params(&f.params), "init params finite");
    CHECK(f.params.eye_open_effective > 0.7f, "idle eyes mostly open");
    CHECK(f.params.blink_factor == 1.0f, "starts un-blinked");
}

static void test_blink(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    float min_blink = 1.0f;
    for (int i = 0; i < 500; i++) { /* 8 s at 16 ms */
        fb_face_update(&f, 16, 0.0f);
        if (f.params.blink_factor < min_blink) min_blink = f.params.blink_factor;
    }
    CHECK(min_blink < 0.3f, "a blink occurs within 8 s");
    CHECK(finite_params(&f.params), "params finite after blinking");

    /* Blinking disabled stays open (except state-change blink suppressed). */
    fb_config_t c;
    fb_config_default(&c);
    c.blink_enabled = false;
    fb_face_t g;
    fb_face_init(&g, &c);
    run_for(&g, 6000, 16, 0.0f);
    CHECK(g.params.blink_factor == 1.0f, "blink disabled keeps factor 1");
}

static void test_states(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);

    fb_face_set_state(&f, FB_STATE_SUCCESS);
    run_for(&f, 2500, 16, 0.0f);
    CHECK(f.params.mouth_curve > 0.5f, "success smiles");
    CHECK(f.params.mouth_width > 0.6f, "success mouth wide");

    fb_face_set_state(&f, FB_STATE_ERROR);
    run_for(&f, 2500, 16, 0.0f);
    CHECK(f.params.mouth_curve < -0.3f, "error frowns");
    CHECK(f.params.brow_raise < -0.2f, "error brows lowered/furrowed");

    fb_face_set_state(&f, FB_STATE_LISTENING);
    run_for(&f, 2000, 16, -1.0f); /* -1 => simulated mic in run_for */
    CHECK(f.params.pupil_scale > 1.0f, "listening pupils enlarge");
    CHECK(f.params.eye_open_effective > 0.6f, "listening eyes open");

    fb_face_set_state(&f, FB_STATE_APPROVAL);
    run_for(&f, 2000, 16, 0.0f);
    CHECK(f.params.brow_raise > 0.3f, "approval brows raised");

    fb_face_set_state(&f, FB_STATE_THINKING);
    run_for(&f, 2000, 16, 0.0f);
    CHECK(f.params.eye_openness < 0.75f, "thinking eyes narrow");
    CHECK(finite_params(&f.params), "params finite across states");
}

static void test_looking_around(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    float left = 0, right = 0;
    int middle = 0;
    for (int i = 0; i < 1800; i++) { /* a minute */
        fb_face_update(&f, 33, 0.0f);
        if (f.params.gaze_x < left) left = f.params.gaze_x;
        if (f.params.gaze_x > right) right = f.params.gaze_x;
        if (fabsf(f.params.gaze_x) < 0.2f) middle++;
    }
    CHECK(left < -0.8f && right > 0.8f, "an idle face looks far to both sides");
    CHECK(left >= -1.0f && right <= 1.0f, "and not further than allowed");
    CHECK(middle > 180, "and at whoever is in front of it");
}

static void test_speaking_mouth(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    fb_face_set_state(&f, FB_STATE_SPEAKING);
    float loud = run_for(&f, 3000, 16, 1.0f);

    fb_face_t g;
    fb_face_init(&g, NULL);
    fb_face_set_state(&g, FB_STATE_SPEAKING);
    float silent_cadence = run_for(&g, 3000, 16, 0.0f); /* built-in cadence */

    CHECK(loud > 0.35f, "speaking mouth opens with audio level");
    CHECK(silent_cadence > 0.15f, "speaking mouth animates on built-in cadence");
    CHECK(loud >= silent_cadence, "live audio drives mouth at least as much");
}

static void test_determinism_and_framerate(void) {
    fb_face_t a, b;
    fb_face_init(&a, NULL);
    fb_face_init(&b, NULL);
    for (int i = 0; i < 300; i++) {
        fb_face_update(&a, 16, 0.3f);
        fb_face_update(&b, 16, 0.3f);
    }
    CHECK(fabsf(a.params.eye_openness - b.params.eye_openness) < 1e-6f,
          "same seed/inputs => identical animation");
    CHECK(fabsf(a.params.gaze_x - b.params.gaze_x) < 1e-6f, "deterministic gaze");

    /* Frame-rate independence: 60 Hz vs 30 Hz converge to similar openness. */
    fb_face_t c60, c30;
    fb_face_init(&c60, NULL);
    fb_face_init(&c30, NULL);
    fb_config_t nc;
    fb_config_default(&nc);
    nc.blink_enabled = false;
    fb_face_init(&c60, &nc);
    fb_face_init(&c30, &nc);
    fb_face_set_state(&c60, FB_STATE_LISTENING);
    fb_face_set_state(&c30, FB_STATE_LISTENING);
    run_for(&c60, 3000, 16, 0.0f);
    run_for(&c30, 3000, 33, 0.0f);
    CHECK(fabsf(c60.params.eye_openness - c30.params.eye_openness) < 0.08f,
          "60fps and 30fps converge to same expression");
}

static void test_robustness(void) {
    fb_face_t f;
    fb_face_init(&f, NULL);
    fb_config_default(NULL);
    fb_face_init(NULL, NULL);
    fb_face_set_state(NULL, FB_STATE_LISTENING);
    fb_face_update(NULL, 16, 0.5f);
    CHECK(fb_face_state(NULL) == FB_STATE_IDLE, "NULL face queries are safe");
    fb_face_update(&f, 0, 0.0f);
    CHECK(finite_params(&f.params), "dt=0 keeps params finite");
    fb_face_update(&f, 100000, 5.0f); /* huge dt + out-of-range audio */
    CHECK(finite_params(&f.params), "huge dt / loud audio stays finite");
    CHECK(f.params.eye_open_effective >= 0.0f && f.params.eye_open_effective <= 1.0f,
          "openness clamped 0..1");
    fb_face_update(&f, 16, -3.0f);
    CHECK(finite_params(&f.params), "negative audio clamped, finite");
    fb_face_update(&f, 16, NAN);
    CHECK(finite_params(&f.params), "NaN audio treated as silence, finite");
    fb_face_set_state(&f, (fb_state_t)999);
    CHECK(fb_face_state(&f) == FB_STATE_IDLE, "invalid state falls back to idle");
    fb_face_set_state(&f, FB_STATE_LISTENING);
    fb_face_set_state(&f, (fb_state_t)-1);
    CHECK(fb_face_state(&f) == FB_STATE_IDLE, "negative state falls back to idle");
    CHECK(fb_state_name(FB_STATE_IDLE) != NULL, "state names exist");
    CHECK(strcmp(fb_state_name(FB_STATE_LISTENING), "listening") == 0, "state name value");
}

/* Mean RGB of a framebuffer region, for state-difference checks. */
static void mean_rgb(const fb_framebuffer_t *fb, double out[3]) {
    double s[3] = {0, 0, 0};
    size_t n = (size_t)fb->width * fb->height;
    for (size_t i = 0; i < n; i++) {
        s[0] += fb->pixels[i * 3];
        s[1] += fb->pixels[i * 3 + 1];
        s[2] += fb->pixels[i * 3 + 2];
    }
    out[0] = s[0] / n; out[1] = s[1] / n; out[2] = s[2] / n;
}


static void test_glyph_targets(void) {
    /* Character-sheet glyphs: settle each state and check dominant
       eye/mouth weights + accent colour dominance (docs/CHARACTER.md). */
    static const struct { fb_state_t s; const char *n;
        float er,eg,eb; } accents[] = {
        {FB_STATE_IDLE, "idle cyan", 0,0,1},
        {FB_STATE_LISTENING, "listening green", 0,1,0},
        {FB_STATE_THINKING, "thinking lilac", 0,0,1},
        {FB_STATE_SPEAKING, "speaking cyan", 0,0,1},
        {FB_STATE_APPROVAL, "approval amber", 1,0,0},
        {FB_STATE_SUCCESS, "success green", 0,1,0},
        {FB_STATE_ERROR, "error red", 1,0,0},
    };
    for (unsigned i=0;i<sizeof(accents)/sizeof(accents[0]);i++){
        fb_face_t f; fb_face_init(&f,NULL);
        fb_face_set_state(&f,accents[i].s);
        run_for(&f,4000,16,0.5f);
        const fb_face_params_t *pp=&f.params;
        CHECK(pp->eye_pill+pp->eye_arc+pp->eye_x>0.8f, accents[i].n);
        CHECK(fabsf(pp->mouth_smile_w+pp->mouth_dots_w+pp->mouth_wave_w+pp->mouth_question_w+pp->mouth_check_w-1.0f)<0.25f, accents[i].n);
        if(accents[i].eg>0.5f) CHECK(pp->accent_g>pp->accent_r && pp->accent_g>pp->accent_b, accents[i].n);
        if(accents[i].er>0.5f && accents[i].s==FB_STATE_ERROR) CHECK(pp->accent_r>pp->accent_g && pp->accent_r>pp->accent_b, accents[i].n);
        if(accents[i].er>0.5f && accents[i].s==FB_STATE_APPROVAL) CHECK(pp->accent_r>pp->accent_g && pp->accent_g>pp->accent_b, accents[i].n);
        if(accents[i].eb>0.5f && accents[i].s==FB_STATE_THINKING) CHECK(pp->accent_b>pp->accent_g && pp->accent_r>pp->accent_g, accents[i].n);
        if(accents[i].s==FB_STATE_ERROR) CHECK(pp->mouth_curve< -0.2f, "error frown");
    }
    /* Dominant glyph per state */
    struct {fb_state_t s; int eye; int mouth;} cases[]={
        {FB_STATE_IDLE,0,0},{FB_STATE_LISTENING,0,0},{FB_STATE_THINKING,0,1},
        {FB_STATE_SPEAKING,1,2},{FB_STATE_APPROVAL,0,3},{FB_STATE_SUCCESS,1,4},{FB_STATE_ERROR,2,0}};
    for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){
        fb_face_t f; fb_face_init(&f,NULL); fb_face_set_state(&f,cases[i].s); run_for(&f,4000,16,0.5f);
        float eyes[3]={f.params.eye_pill,f.params.eye_arc,f.params.eye_x};
        float mouths[5]={f.params.mouth_smile_w,f.params.mouth_dots_w,f.params.mouth_wave_w,f.params.mouth_question_w,f.params.mouth_check_w};
        int be=0,bm=0; for(int k=1;k<3;k++) if(eyes[k]>eyes[be]) be=k; for(int k=1;k<5;k++) if(mouths[k]>mouths[bm]) bm=k;
        CHECK(be==cases[i].eye, "dominant eye glyph per state");
        CHECK(bm==cases[i].mouth, "dominant mouth glyph per state");
    }
}

static void test_render(void) {
    fb_framebuffer_t fb;
    CHECK(fb_framebuffer_init(&fb, 240, 320), "framebuffer alloc");
    CHECK(!fb_framebuffer_init(&fb, 0, 10), "zero-size framebuffer rejected");

    fb_face_t f;
    fb_face_init(&f, NULL);
    run_for(&f, 500, 16, 0.0f);
    fb_render_face(&fb, &f.params, &f.config);

    /* Count colours that differ from the corner background pixel. */
    const uint8_t *bg = fb.pixels;
    long non_bg = 0;
    for (int i = 0; i < fb.width * fb.height; i++) {
        const uint8_t *px = fb.pixels + (size_t)i * 3;
        if (abs(px[0] - bg[0]) + abs(px[1] - bg[1]) + abs(px[2] - bg[2]) > 30) non_bg++;
    }
    CHECK(non_bg > 1000, "rendered face covers a sensible area");
    double idle_mean[3];
    mean_rgb(&fb, idle_mean);

    fb_face_set_state(&f, FB_STATE_ERROR);
    run_for(&f, 2000, 16, 0.0f);
    fb_render_face(&fb, &f.params, &f.config);
    double err_mean[3];
    mean_rgb(&fb, err_mean);
    double dist = fabs(idle_mean[0] - err_mean[0]) + fabs(idle_mean[1] - err_mean[1])
                + fabs(idle_mean[2] - err_mean[2]);
    CHECK(dist > 3.0, "idle and error frames visibly differ (bg tint/expression)");

    fb_framebuffer_free(&fb);
    CHECK(fb.pixels == NULL, "framebuffer freed");
}

int main(void) {
    test_config();
    test_init_params();
    test_blink();
    test_states();
    test_looking_around();
    test_speaking_mouth();
    test_determinism_and_framerate();
    test_robustness();
    test_glyph_targets();
    test_render();
    printf("%d checks, %d failures\n", checks, failures);
    if (failures == 0) printf("ALL TESTS PASSED\n");
    return failures ? 1 : 0;
}
