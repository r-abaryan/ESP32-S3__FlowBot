/*
 * Setting up on the device's own screen: choose the Wi-Fi, type its
 * password and the code from FlowSynt. For boards whose touch screen is big
 * enough to type on; every board has the page for a phone (portal.h).
 */
#ifndef FLOWBOT_SETUP_H
#define FLOWBOT_SETUP_H

#include <stdbool.h>

#include "flowbot/device_client.h"
#include "flowbot/provisioning.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_SETUP_NETWORKS = 0, /* choose one */
    FB_SETUP_NAME,         /* type the name of one that is not listed */
    FB_SETUP_PASSWORD,
    FB_SETUP_CODE,
    FB_SETUP_PHONE,        /* the page for a phone took over */
} fb_setup_step_t;

/* What the platform does after a step. */
typedef enum {
    FB_SETUP_NOTHING = 0,
    FB_SETUP_SEND,      /* ssid, password and code are complete */
    FB_SETUP_OPEN_PAGE, /* open the page for a phone */
    FB_SETUP_SEARCH,    /* look for Wi-Fi again */
} fb_setup_action_t;

typedef struct {
    fb_setup_step_t step;
    bool needs_code; /* not paired yet */
    char ssid[FB_WIFI_SSID_MAX]; /* empty: keep the Wi-Fi it has */
    char password[FB_WIFI_PASSWORD_MAX];
    char code[FB_CLIENT_CODE_MAX];
    const char *problem; /* with what was typed last, or NULL */
} fb_setup_t;

void fb_setup_open(fb_setup_t *setup, bool needs_code);
/* On FB_SETUP_NETWORKS. */
fb_setup_action_t fb_setup_choose(fb_setup_t *setup, const fb_wifi_network_t *network);
fb_setup_action_t fb_setup_keep(fb_setup_t *setup); /* the Wi-Fi it has */
fb_setup_action_t fb_setup_other(fb_setup_t *setup); /* one that is not listed */
fb_setup_action_t fb_setup_phone(fb_setup_t *setup);
/* The name, password or code was typed. */
fb_setup_action_t fb_setup_typed(fb_setup_t *setup, const char *text);
void fb_setup_back(fb_setup_t *setup);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_SETUP_H */
