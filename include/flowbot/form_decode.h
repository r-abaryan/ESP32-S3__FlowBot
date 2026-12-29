#ifndef FLOWBOT_FORM_DECODE_H
#define FLOWBOT_FORM_DECODE_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Extract one decoded form field. False = absent, malformed escape, or
 * decoded value would overflow cap (never silently truncated). */
bool fb_form_field(const char *body, size_t body_len, const char *key,
                   char *out, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
