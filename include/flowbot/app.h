/*
 * What the device shows, and what a touch means.
 *
 * One task owns it: the display's. It gets what the network side reports
 * as events, so nothing here waits for the network.
 */
#ifndef FLOWBOT_APP_H
#define FLOWBOT_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "flowbot/device_client.h"
#include "flowbot/face.h"
#include "flowbot/provisioning.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_APP_EV_CLIENT = 1, /* client: from fb_client_event_cb */
    FB_APP_EV_WIFI,       /* wifi, wifi_refused; for its page setup_... */
    FB_APP_EV_SAVING,     /* saving */
    FB_APP_EV_CONFIRM_KEY, /* making the chip's key now needs a touch here */
    FB_APP_EV_CANCEL_CONFIRM, /* that wait ended without the touch */
} fb_app_event_kind_t;

/* Whether the device can keep the Wi-Fi and its key over a restart. */
typedef enum {
    FB_SAVING_WORKS = 0,
    FB_SAVING_FAILED, /* one of them was not saved: it works until then */
    FB_SAVING_UNSAFE, /* they cannot be saved under this build's promise:
                         the standard build on an encrypted board, or the
                         secured build on a board that cannot be read */
} fb_saving_t;

typedef struct {
    fb_app_event_kind_t kind;
    fb_client_event_t client;
    fb_wifi_state_t wifi;
    bool wifi_refused;
    char setup_ssid[FB_WIFI_SSID_MAX];
    char setup_password[16];
    fb_saving_t saving;
} fb_app_event_t;

/* What the owner did with the screen. */
typedef enum {
    FB_GESTURE_NONE = 0,
    FB_GESTURE_OPEN_SETUP, /* open the Wi-Fi page */
    FB_GESTURE_CONFIRM_KEY, /* held long enough: make the chip's key */
    FB_GESTURE_FACTORY_RESET, /* held very long: forget this board's secrets */
} fb_gesture_t;

/* Holding the screen this long asks for the Wi-Fi page. */
#define FB_APP_HOLD_MS 5000
/* A key confirmation has to be a deliberate hold of this long. */
#define FB_APP_KEY_CONFIRM_MS 3000
/* Holding past the setup hold, this long, forgets what the board saved
 * (continuing the same hold after the setup page was asked for). */
#define FB_APP_FACTORY_RESET_MS 10000

typedef struct {
    fb_face_t face;
    fb_wifi_state_t wifi;
    bool wifi_refused;
    char setup_ssid[FB_WIFI_SSID_MAX];
    char setup_password[16];
    fb_saving_t saving;
    fb_link_t link;
    fb_unpaired_t unpaired;
    char bot_name[FB_CLIENT_NAME_MAX];
    fb_state_t state; /* the FlowBot's, while online */
    char state_text[FB_CLIENT_TEXT_MAX];
    /* A notice. It stays until the FlowBot does something new or the
     * screen is touched. */
    bool noticed;
    fb_state_t notice_face;
    char notice[FB_CLIENT_TEXT_MAX];

    bool confirm_key; /* a hold on the screen is needed to make the key */
    bool touched;
    bool held; /* this touch has already opened the page */
    bool reset_done; /* this touch has already asked to forget */
    uint64_t touched_since_ms;

    char caption[128];
    const char *detail;
} fb_app_t;

/* config: the face's look, or NULL for the standard one. */
void fb_app_init(fb_app_t *app, const fb_config_t *config);
void fb_app_handle(fb_app_t *app, const fb_app_event_t *event);
fb_gesture_t fb_app_touch(fb_app_t *app, bool pressed, uint64_t now_ms);
/* Moves the face on by dt_ms. */
void fb_app_animate(fb_app_t *app, uint32_t dt_ms);

/* The text on the screen: `caption`, and `detail` in a line of its own (may
 * be empty). Both are the app's, until its next call. */
const char *fb_app_caption(const fb_app_t *app);
const char *fb_app_detail(const fb_app_t *app);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_APP_H */
