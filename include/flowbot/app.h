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
#include "flowbot/sent.h"
#include "flowbot/setup.h"
#include "flowbot/talk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_APP_EV_CLIENT = 1, /* client: from fb_client_event_cb */
    FB_APP_EV_WIFI,       /* wifi, wifi_refused, wifi_name; for its page setup_... */
    FB_APP_EV_NETWORKS,   /* networks, network_count: a search has ended */
    FB_APP_EV_SAVING,     /* saving */
    FB_APP_EV_MIC_FULL,   /* the recording is as long as it may be */
    FB_APP_EV_MIC_FAILED,
    FB_APP_EV_SENT,       /* sent: after each FB_TALK_SEND */
} fb_app_event_kind_t;

/* Whether the device can keep the Wi-Fi and its key over a restart. */
typedef enum {
    FB_SAVING_WORKS = 0,
    FB_SAVING_FAILED, /* one of them was not saved: it works until then */
    FB_SAVING_UNSAFE, /* the storage cannot be read, and is left as it is */
} fb_saving_t;

typedef struct {
    fb_app_event_kind_t kind;
    fb_client_event_t client;
    fb_wifi_state_t wifi;
    bool wifi_refused;
    char wifi_name[FB_WIFI_SSID_MAX]; /* the Wi-Fi it has, or empty */
    char setup_ssid[FB_WIFI_SSID_MAX];
    char setup_password[16]; /* empty while the page is closed */
    fb_wifi_network_t networks[FB_WIFI_NETWORKS_MAX];
    int network_count;
    fb_saving_t saving;
    fb_sent_t sent;
} fb_app_event_t;

/* What the owner did with the screen. */
typedef enum {
    FB_GESTURE_NONE = 0,
    FB_GESTURE_OPEN_SETUP, /* set up the Wi-Fi */
    FB_GESTURE_FACTORY_RESET, /* held very long: erase what the board saved */
} fb_gesture_t;

/* Holding the screen this long asks for the setup. */
#define FB_APP_HOLD_MS 5000
/* Holding past the setup hold, this long, forgets what the board saved
 * (continuing the same hold after the setup page was asked for). */
#define FB_APP_FACTORY_RESET_MS 10000

/* "Finished", and what became of a recording, leave by themselves after this
 * long. A task that went wrong stays. */
#define FB_APP_FINISHED_MS 8000

typedef struct {
    fb_face_t face;
    fb_wifi_state_t wifi;
    bool wifi_refused;
    char setup_ssid[FB_WIFI_SSID_MAX];
    char setup_password[16];
    fb_saving_t saving;
    bool screen_setup; /* the board's screen is big enough to type on */
    fb_setup_t setup;
    char wifi_name[FB_WIFI_SSID_MAX];
    fb_wifi_network_t networks[FB_WIFI_NETWORKS_MAX];
    int network_count;
    uint32_t networks_version; /* grows with each change of what is listed */
    bool searching;
    fb_link_t link;
    fb_unpaired_t unpaired;
    char bot_name[FB_CLIENT_NAME_MAX];
    fb_state_t state; /* the FlowBot's, while online */
    char state_text[FB_CLIENT_TEXT_MAX];
    /* A notice. It stays until the FlowBot does something new or the
     * screen is touched. */
    bool noticed;
    bool notice_leaves;
    uint32_t noticed_for_ms;
    fb_state_t notice_face;
    char notice[FB_CLIENT_TEXT_MAX];

    fb_talk_t talk;

    bool touched;
    bool held; /* this touch has already opened the page */
    bool reset_done; /* this touch has already asked to forget */
    uint64_t touched_since_ms;

    char caption[128];
    const char *detail;
} fb_app_t;

/* config: the face's look, or NULL for the standard one. */
void fb_app_init(fb_app_t *app, const fb_config_t *config);
/* For a board that can be set up on its own screen. */
void fb_app_use_screen_setup(fb_app_t *app);
void fb_app_handle(fb_app_t *app, const fb_app_event_t *event);
fb_gesture_t fb_app_touch(fb_app_t *app, bool pressed, uint64_t now_ms);
/* The same on a screen that may show the microphone button (app->talk, once
 * fb_talk_place() has put it there). A touch that begins on the button is its
 * own: holding it opens no setup and erases nothing. */
fb_gesture_t fb_app_touch_at(fb_app_t *app, bool pressed, int x, int y, uint64_t now_ms);
/* Moves the face on by dt_ms. */
void fb_app_animate(fb_app_t *app, uint32_t dt_ms);

/* The text on the screen: `caption`, and `detail` in a line of its own (may
 * be empty). Both are the app's, until its next call. */
const char *fb_app_caption(const fb_app_t *app);
const char *fb_app_detail(const fb_app_t *app);

/* Whether the setup (app->setup) covers the screen. Touches are its own then. */
bool fb_app_setup_shown(const fb_app_t *app);
/* What stands above its step. */
void fb_app_setup_text(const fb_app_t *app, char *text, size_t cap);
fb_setup_action_t fb_app_search(fb_app_t *app);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_APP_H */
