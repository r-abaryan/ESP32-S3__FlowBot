/*
 * What the board keeps over a restart: the home Wi-Fi and the key from
 * FlowSynt.
 *
 * It is plain NVS: nothing in the chip is changed for good, and whoever
 * holds the board can read it out of the flash. The README says so.
 */
#ifndef FLOWBOT_FW_STORAGE_H
#define FLOWBOT_FW_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

#define FB_STORAGE_WIFI "wifi"         /* name, password */
#define FB_STORAGE_FLOWSYNT "flowsynt" /* device id, key */

/* False when the storage cannot be read. It is then left as it is: what an
 * earlier program saved is never erased without being asked. */
bool fb_storage_open(void);

/* A pair is one record: after a power cut it is the old pair or the new one,
 * never a mixture. */
bool fb_storage_save(const char *name, const char *first, const char *second);
/* False, with both empty, when there is no whole pair or it does not fit. */
bool fb_storage_load(const char *name, char *first, size_t first_cap,
                     char *second, size_t second_cap);
bool fb_storage_forget(const char *name);

/* Erases the whole save space, so that a copy of the flash shows none of
 * it. Nothing can be saved after it until the next start. */
bool fb_storage_erase(void);

#endif
