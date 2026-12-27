/* FlowBot wire-protocol helpers - see include/flowbot/protocol.h. */
#include "flowbot/protocol.h"

#include <string.h>

bool fb_state_from_name(const char *name, fb_state_t *out) {
    /* Exact, case-sensitive match: wire names are lowercase by contract
     * (protocol.h). *out is left untouched on any failure. */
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
    /* Agent states are a subset of face states today; aliasing keeps one
     * vocabulary. If the server ever needs distinct names, special-case
     * them here rather than changing the wire format. */
    return fb_state_from_name(name, out);
}
