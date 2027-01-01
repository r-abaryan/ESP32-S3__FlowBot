/* See include/flowbot/icons.h. Each shape is a distance to its edge, negative
 * inside, on a grid of 24 x 24. */
#include "flowbot/icons.h"

#include <math.h>
#include <stdbool.h>

#define GRID 24.0f
#define LINE 1.15f /* half the width of a line */

/* To a line with round ends. */
static float line(float x, float y, float ax, float ay, float bx, float by, float half) {
    float dx = bx - ax, dy = by - ay;
    float t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
    t = fmaxf(0.0f, fminf(1.0f, t));
    return hypotf(x - ax - t * dx, y - ay - t * dy) - half;
}

/* To half a circle's line: its lower half, or its upper one. */
static float half_circle(float x, float y, float cx, float cy, float radius, bool lower) {
    if (lower ? y >= cy : y <= cy) return fabsf(hypotf(x - cx, y - cy) - radius) - LINE;
    return hypotf(fabsf(x - cx) - radius, y - cy) - LINE;
}

static float rounded_box(float x, float y, float cx, float cy, float w, float h, float round) {
    float dx = fabsf(x - cx) - w + round, dy = fabsf(y - cy) - h + round;
    return hypotf(fmaxf(dx, 0.0f), fmaxf(dy, 0.0f)) + fminf(fmaxf(dx, dy), 0.0f) - round;
}

/* A paper plane that flies to the right: a filled outline, a little rounded. */
static float plane(float x, float y) {
    static const float at[][2] = {{4.6f, 4.8f}, {20.4f, 12.0f}, {4.6f, 19.2f}, {7.4f, 12.0f}};
    float nearest = 1e9f;
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        nearest = fminf(nearest, line(x, y, at[i][0], at[i][1], at[j][0], at[j][1], 0.0f));
        if ((at[i][1] > y) != (at[j][1] > y) &&
            x < (at[j][0] - at[i][0]) * (y - at[i][1]) / (at[j][1] - at[i][1]) + at[i][0])
            inside = !inside;
    }
    return (inside ? -nearest : nearest) - 1.0f;
}

static float distance(fb_icon_t icon, float x, float y) {
    switch (icon) {
    case FB_ICON_MICROPHONE:
        return fminf(line(x, y, 12, 5.6f, 12, 11, 3.5f),
                     fminf(half_circle(x, y, 12, 11, 7, true), line(x, y, 12, 18, 12, 21.4f, LINE)));
    case FB_ICON_SEND:
        return plane(x, y);
    case FB_ICON_CLOSE:
        return fminf(line(x, y, 6.5f, 6.5f, 17.5f, 17.5f, LINE), line(x, y, 17.5f, 6.5f, 6.5f, 17.5f, LINE));
    case FB_ICON_LOCK:
        return fminf(rounded_box(x, y, 12, 15.5f, 7, 5.5f, 2),
                     fminf(half_circle(x, y, 12, 7.5f, 4, false),
                           fminf(line(x, y, 8, 7.5f, 8, 11, LINE), line(x, y, 16, 7.5f, 16, 11, LINE))));
    case FB_ICON_UP:
        return fminf(line(x, y, 6, 15, 12, 9, LINE), line(x, y, 12, 9, 18, 15, LINE));
    case FB_ICON_COUNT:
        break;
    }
    return 1e9f;
}

void fb_icon_draw(fb_icon_t icon, int size, uint8_t *cover) {
    float step = GRID / (float)size;
    for (int row = 0; row < size; row++)
        for (int column = 0; column < size; column++) {
            float d = distance(icon, ((float)column + 0.5f) * step, ((float)row + 0.5f) * step);
            float part = 0.5f - d / step;
            *cover++ = (uint8_t)(255.0f * fmaxf(0.0f, fminf(1.0f, part)) + 0.5f);
        }
}
