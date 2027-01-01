/* Bounded strict JSON field extraction for protocol v1 (no allocation).
 * fb_json_get requires a well-formed document, rejects duplicate keys,
 * trailing garbage and silent truncation. */
#ifndef FLOWBOT_JSON_MIN_H
#define FLOWBOT_JSON_MIN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FB_JSON_MAX_DEPTH 4
#define FB_JSON_TEXT_MAX 1024
bool fb_json_validate(const char *json);
bool fb_json_get(const char *json, const char *path, char *out, size_t cap);
/* A whole number from 0 to 999999999. Text that looks like one is none. */
bool fb_json_get_count(const char *json, const char *path, uint32_t *out);
#ifdef __cplusplus
}
#endif
#endif
