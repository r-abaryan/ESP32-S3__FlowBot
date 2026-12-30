/*
 * What the board keeps over a restart: the home Wi-Fi and the key from
 * FlowSynt. It is encrypted, or not kept at all (docs/ARCHITECTURE.md).
 *
 * The key that encrypts it is made by the board, once, and stays inside the
 * chip: it takes one of the chip's six key slots for good. So the board
 * makes it only when its owner asks for it.
 */
#ifndef FLOWBOT_FW_STORAGE_H
#define FLOWBOT_FW_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    FB_STORAGE_READY = 0,
    FB_STORAGE_NEW,    /* no key yet: nothing can be kept */
    FB_STORAGE_FAILED, /* the slot holds something else, or nothing can be read */
} fb_storage_t;

/* Never makes the key, and never erases what it cannot read. */
fb_storage_t fb_storage_open(void);
/* Only for FB_STORAGE_NEW, and with the radio on: its noise makes the key
 * random. Clears what an earlier program left, and opens the storage. */
bool fb_storage_make_key(void);

bool fb_storage_load(const char *space, const char *name, char *value, size_t cap);
/* Both values, or neither. NULL: forget them. */
bool fb_storage_save(const char *space, const char *name, const char *value,
                     const char *name2, const char *value2);

#endif
