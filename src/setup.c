/* Setting up on the device's own screen - see include/flowbot/setup.h. */
#include "flowbot/setup.h"

#include <string.h>

#define WPA_PASSWORD_MIN 8

static bool take(char *to, size_t cap, const char *text) {
    size_t length = strlen(text);
    if (length >= cap) return false;
    memcpy(to, text, length + 1);
    return true;
}

void fb_setup_open(fb_setup_t *setup, bool needs_code) {
    memset(setup, 0, sizeof(*setup));
    setup->needs_code = needs_code;
}

static void go(fb_setup_t *setup, fb_setup_step_t step) {
    setup->step = step;
    setup->problem = NULL;
}

static fb_setup_action_t wifi_known(fb_setup_t *setup) {
    if (!setup->needs_code) return FB_SETUP_SEND;
    go(setup, FB_SETUP_CODE);
    return FB_SETUP_NOTHING;
}

fb_setup_action_t fb_setup_choose(fb_setup_t *setup, const fb_wifi_network_t *network) {
    if (!take(setup->ssid, sizeof(setup->ssid), network->ssid)) return FB_SETUP_NOTHING;
    setup->password[0] = '\0';
    if (network->open) return wifi_known(setup);
    go(setup, FB_SETUP_PASSWORD);
    return FB_SETUP_NOTHING;
}

fb_setup_action_t fb_setup_keep(fb_setup_t *setup) {
    setup->ssid[0] = setup->password[0] = '\0';
    return wifi_known(setup);
}

fb_setup_action_t fb_setup_other(fb_setup_t *setup) {
    go(setup, FB_SETUP_NAME);
    return FB_SETUP_NOTHING;
}

fb_setup_action_t fb_setup_phone(fb_setup_t *setup) {
    go(setup, FB_SETUP_PHONE);
    return FB_SETUP_OPEN_PAGE;
}

static fb_setup_action_t problem(fb_setup_t *setup, const char *text) {
    setup->problem = text;
    return FB_SETUP_NOTHING;
}

fb_setup_action_t fb_setup_typed(fb_setup_t *setup, const char *text) {
    switch (setup->step) {
    case FB_SETUP_NAME:
        if (!text[0]) return problem(setup, "Type the name of your Wi-Fi.");
        if (!take(setup->ssid, sizeof(setup->ssid), text))
            return problem(setup, "That name is too long.");
        go(setup, FB_SETUP_PASSWORD);
        return FB_SETUP_NOTHING;
    case FB_SETUP_PASSWORD:
        /* Empty: a Wi-Fi without a password, whose name was typed. */
        if (text[0] && strlen(text) < WPA_PASSWORD_MIN)
            return problem(setup, "It has at least 8 characters.");
        if (!take(setup->password, sizeof(setup->password), text))
            return problem(setup, "That password is too long.");
        return wifi_known(setup);
    case FB_SETUP_CODE:
        if (!text[0]) return problem(setup, "Type the code from FlowSynt.");
        if (!take(setup->code, sizeof(setup->code), text))
            return problem(setup, "That code is too long.");
        return FB_SETUP_SEND;
    case FB_SETUP_NETWORKS:
    case FB_SETUP_PHONE:
        break;
    }
    return FB_SETUP_NOTHING;
}

void fb_setup_back(fb_setup_t *setup) { fb_setup_open(setup, setup->needs_code); }
