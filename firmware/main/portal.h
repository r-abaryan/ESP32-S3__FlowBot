/*
 * The device's own Wi-Fi with its setup page, at http://192.168.4.1. The
 * page asks for the home Wi-Fi and the code from FlowSynt.
 */
#ifndef FLOWBOT_FW_PORTAL_H
#define FLOWBOT_FW_PORTAL_H

#include <stdbool.h>

/* Each time with a new password. */
bool fb_portal_start(void);
void fb_portal_stop(void);
/* For the screen only: whoever can read it stands in front of the device.
 * Never log the password. */
const char *fb_portal_ssid(void);
const char *fb_portal_password(void);

#endif
