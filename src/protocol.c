/* The names in messages - see include/flowbot/protocol.h. */
#include "flowbot/protocol.h"

#include <string.h>

bool fb_state_from_name(const char *name, fb_state_t *out) {
    if (!name || !out) return false;
    for (int i = 0; i < (int)FB_STATE_COUNT; i++) {
        if (strcmp(name, fb_state_name((fb_state_t)i)) == 0) {
            *out = (fb_state_t)i;
            return true;
        }
    }
    return false;
}

bool fb_agent_state_from_name(const char *name, fb_state_t *out) {
    fb_state_t state;
    if (!out || !fb_state_from_name(name, &state)) return false;
    if (state != FB_STATE_THINKING && state != FB_STATE_APPROVAL &&
        state != FB_STATE_IDLE)
        return false;
    *out = state;
    return true;
}
