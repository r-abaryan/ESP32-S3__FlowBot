/* The button's icons, drawn from their geometry with smooth edges, in any size. */
#ifndef FLOWBOT_ICONS_H
#define FLOWBOT_ICONS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_ICON_MICROPHONE = 0,
    FB_ICON_SEND,
    FB_ICON_CLOSE,
    FB_ICON_LOCK,
    FB_ICON_UP,
    FB_ICON_COUNT
} fb_icon_t;

/* Fills size x size bytes: how much of each pixel the icon covers, 0..255. */
void fb_icon_draw(fb_icon_t icon, int size, uint8_t *cover);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_ICONS_H */
