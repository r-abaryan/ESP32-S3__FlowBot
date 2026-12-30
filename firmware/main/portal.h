/*
 * The device's own Wi-Fi with its setup page, at http://192.168.4.1. The
 * page asks for the home Wi-Fi and the code from FlowSynt.
 */
#ifndef FLOWBOT_FW_PORTAL_H
#define FLOWBOT_FW_PORTAL_H

#include <stdbool.h>

/* Each time with a new password. needs_key: the board has no key of its own
 * (storage.h), so the page asks the owner to agree to it. */
bool fb_portal_start(bool needs_key);
void fb_portal_stop(void);
/* For the screen only: whoever can read it stands in front of the device.
 * Never log the password. */
const char *fb_portal_ssid(void);
const char *fb_portal_password(void);

#endif
