/*
 * What the board keeps over a restart: the home Wi-Fi and the key from
 * FlowSynt. Two builds, kept apart on purpose (docs/ARCHITECTURE.md):
 *
 *  - standard (default): plain NVS. No eFuse is touched, nothing is made,
 *    nothing is inherited as "encrypted". Anyone with physical access can
 *    read it out of the flash; the README says so.
 *  - secured (FB_STORAGE_SECURED): HMAC-backed encrypted NVS. The chip's
 *    key in slot 5 is made only after the owner says yes on the setup
 *    page *and* holds the screen (net.c asks; the caller decides), and
 *    only ever into that one slot. A board whose slot holds something
 *    else, or whose storage cannot be opened, fails closed.
 *
 * Neither build silently downgrades: the standard build refuses a board
 * that carries encrypted storage, and the secured build refuses to save
 * anything unencrypted. Replacing a pair of values is recoverable in
 * both: the new values are written beside the old ones, checked, and only
 * then become the ones that are read, so a power cut keeps one whole set.
 */
#ifndef FLOWBOT_FW_STORAGE_H
#define FLOWBOT_FW_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

#ifndef FB_STORAGE_SECURED
#define FB_STORAGE_SECURED 0
#endif

typedef enum {
    FB_STORAGE_READY = 0,  /* values can be saved and read */
    FB_STORAGE_NEW,        /* secured only: no key yet, nothing saved */
    FB_STORAGE_FAILED,     /* cannot be used under this build's promise */
} fb_storage_t;

/* Opens what this build may use. Never makes a key, never erases, never
 * writes. Standard: FB_STORAGE_READY, or FB_STORAGE_FAILED when the
 * storage carries encrypted data from a secured install. Secured:
 * FB_STORAGE_NEW when slot 5 is unused, FB_STORAGE_READY when it holds
 * the HMAC key and the storage opens, else FB_STORAGE_FAILED. */
fb_storage_t fb_storage_open(void);
/* Secured only, and only when fb_storage_open() said FB_STORAGE_NEW:
 * makes the key in slot 5 and erases whatever an earlier program left in
 * the save space. False in the standard build, which must never program
 * an eFuse. The caller has already collected the owner's consent. */
bool fb_storage_make_key(void);

bool fb_storage_load(const char *space, const char *name, char *value, size_t cap);
/* Both values replaced together, or neither (NULL, NULL: forget them).
 * A pair already saved is kept until its replacement is complete. */
bool fb_storage_save(const char *space, const char *name, const char *value,
                      const char *name2, const char *value2);
/* Forgets every saved space. True only when nothing is left saved. */
bool fb_storage_clear_all(void);

#endif
