/* The icons: whole, smooth, and inside their square. */
#include <math.h>
#include <string.h>

#include "check.h"
#include "flowbot/icons.h"

int main(void) {
    static uint8_t cover[FB_ICON_COUNT][64 * 64 + 1];
    float covered[FB_ICON_COUNT] = {0};
    static const int sizes[] = {16, 20, 30, 64};
    for (int s = 0; s < 4; s++) {
        int size = sizes[s];
        for (int icon = 0; icon < FB_ICON_COUNT; icon++) {
            uint8_t *at = cover[icon];
            memset(at, 0xA5, sizeof(cover[icon]));
            fb_icon_draw((fb_icon_t)icon, size, at);
            int full = 0, partly = 0, edge = 0;
            float area = 0.0f;
            for (int i = 0; i < size * size; i++) {
                int x = i % size, y = i / size;
                full += at[i] == 255;
                area += (float)at[i] / 255.0f / (float)(size * size);
                partly += at[i] > 0 && at[i] < 255;
                if (x == 0 || y == 0 || x == size - 1 || y == size - 1) edge += at[i];
            }
            CHECK(full > 0 && partly > size / 2, "it is there, with smooth edges");
            if (s == 0) covered[icon] = area;
            CHECK(area > 0.05f && fabsf(area - covered[icon]) < 0.05f * area, "it is as big in every size");
            CHECK(edge == 0, "nothing is cut off");
            CHECK(at[size * size] == 0xA5, "nothing is written behind it");
            for (int other = 0; other < icon; other++)
                CHECK(memcmp(cover[other], at, (size_t)(size * size)) != 0, "no two are the same");
        }
    }
    const uint8_t *close = cover[FB_ICON_CLOSE], *plane = cover[FB_ICON_SEND];
    CHECK(close[32 * 64 + 32] == 255 && close[32 * 64 + 12] == 0, "a cross");
    CHECK(plane[32 * 64 + 50] == 255 && plane[32 * 64 + 10] == 0, "the plane flies to the right");
    return finish("icons");
}
