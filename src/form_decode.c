/* Bounded application/x-www-form-urlencoded field extraction (shared by
 * the firmware captive portal and host tests — one implementation).
 * Exact key matching, %XX validation, '+' -> space, overflow rejected. */
#include "flowbot/form_decode.h"
#include <string.h>

static int fb_form_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Bounded application/x-www-form-urlencoded field extraction with exact
 * key matching (key must start at body start or after '&' and be followed
 * by '='). Percent-decoding validates both hex digits. Returns false on
 * malformed escape or overflow — never a silently truncated secret. */
bool fb_form_field(const char *body, size_t body_len, const char *key,
                       char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    size_t klen = strlen(key);
    for (size_t i = 0; i + klen + 1 <= body_len; i++) {
        if (i != 0 && body[i - 1] != '&') continue;
        if (strncmp(body + i, key, klen) != 0 || body[i + klen] != '=')
            continue;
        size_t j = i + klen + 1;
        size_t n = 0;
        while (j < body_len && body[j] != '&') {
            char c = body[j];
            if (c == '+') {
                c = ' ';
            } else if (c == '%') {
                if (j + 2 >= body_len) return false;
                int h1 = fb_form_hexval(body[j + 1]), h2 = fb_form_hexval(body[j + 2]);
                if (h1 < 0 || h2 < 0) return false;
                c = (char)((h1 << 4) | h2);
                j += 2;
            }
            if (n + 1 >= cap) return false; /* overflow: reject, don't truncate */
            out[n++] = c;
            j++;
        }
        out[n] = '\0';
        return true;
    }
    return false; /* field absent */
}
