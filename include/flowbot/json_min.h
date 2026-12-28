/* Bounded strict JSON field extraction for protocol v1 (no allocation).
 * fb_json_get requires a well-formed document, rejects duplicate keys,
 * trailing garbage and silent truncation. */
#ifndef FLOWBOT_JSON_MIN_H
#define FLOWBOT_JSON_MIN_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FB_JSON_MAX_DEPTH 4
#define FB_JSON_TEXT_MAX 1024
bool fb_json_validate(const char *json);
bool fb_json_get(const char *json, const char *path, char *out, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
