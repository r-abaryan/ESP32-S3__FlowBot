/*
 * Minimal software (RGB888 framebuffer) renderer for fb_face_params_t.
 *
 * This is deliberately NOT the shipping UI: on the ESP32-S3 the same
 * params drive an LVGL view. The framebuffer renderer exists so the
 * simulator, headless tests and screenshots all share one drawing of the
 * expression, and so behaviour can be verified without a display.
 */
#ifndef FLOWBOT_RENDER_H
#define FLOWBOT_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

typedef struct {
    int width;
    int height;
    uint8_t *pixels; /* width*height*3, RGBRGB..., origin top-left. */
} fb_framebuffer_t;

/* Allocates the pixel buffer. Returns false on bad size / OOM. */
bool fb_framebuffer_init(fb_framebuffer_t *fb, int width, int height);
void fb_framebuffer_free(fb_framebuffer_t *fb);

/* Draws the face described by params using config colours. */
void fb_render_face(fb_framebuffer_t *fb, const fb_face_params_t *params,
                    const fb_config_t *config);

/* Primitive helpers, also used by the simulator UI overlay. */
void fb_fb_fill_rect(fb_framebuffer_t *fb, int x, int y, int w, int h,
                     uint8_t r, uint8_t g, uint8_t b);
void fb_fb_set_pixel(fb_framebuffer_t *fb, int x, int y,
                     uint8_t r, uint8_t g, uint8_t b);

#endif /* FLOWBOT_RENDER_H */
