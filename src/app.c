/* What the device shows, and what a touch means - see
 * include/flowbot/app.h. */
#include "flowbot/app.h"

#include <stdio.h>
#include <string.h>

static void copy_text(char *to, size_t cap, const char *from) {
    size_t length = strlen(from);
    if (length >= cap) length = cap - 1;
    memcpy(to, from, length);
    to[length] = '\0';
}

/* -- The screen -- */

static const char *unpaired_text(fb_unpaired_t reason) {
    switch (reason) {
    case FB_UNPAIRED_CODE_REFUSED:
        return "That code did not work. Make a new one in FlowSynt.";
    case FB_UNPAIRED_TOO_MANY_CODES:
        return "Too many codes. Wait 15 minutes, then make a new one.";
    case FB_UNPAIRED_REMOVED:
        return "This device was removed. Add it again in FlowSynt.";
    default:
        return "Press Add device in FlowSynt to get a code.";
    }
}

static fb_state_t show_unsafe(fb_app_t *app) {
    copy_text(app->caption, sizeof(app->caption), "This board cannot save safely");
    app->detail = "It has stopped. The guide says what to do.";
    return FB_STATE_ERROR;
}

static fb_state_t show_setup(fb_app_t *app) {
    if (app->setup_password[0])
        snprintf(app->caption, sizeof(app->caption),
                 "With a phone, join %s\nPassword %s\nThen open 192.168.4.1",
                 app->setup_ssid, app->setup_password);
    else
        copy_text(app->caption, sizeof(app->caption), "One moment");
    if (app->wifi_refused) {
        app->detail = "That Wi-Fi name or password did not work.";
        return FB_STATE_ERROR;
    }
    if (app->link == FB_LINK_UNPAIRED) {
        app->detail = unpaired_text(app->unpaired);
        return app->unpaired == FB_UNPAIRED_NEW ? FB_STATE_IDLE : FB_STATE_ERROR;
    }
    app->detail = "";
    return FB_STATE_IDLE;
}

static fb_state_t show_waiting(fb_app_t *app, const char *text) {
    copy_text(app->caption, sizeof(app->caption), text);
    app->detail = "Hold the screen to change the Wi-Fi.";
    return FB_STATE_IDLE;
}

static fb_state_t show_talk(fb_app_t *app, fb_talk_look_t look) {
    if (look == FB_TALK_LEAVING) {
        copy_text(app->caption, sizeof(app->caption), "Let go to cancel");
        app->detail = "Slide back to go on.";
        return FB_STATE_LISTENING;
    }
    if (look == FB_TALK_ASKING) {
        copy_text(app->caption, sizeof(app->caption), "The time is up");
        app->detail = "Send it or cancel?";
        return FB_STATE_LISTENING;
    }
    unsigned left = (unsigned)fb_talk_seconds_left(&app->talk);
    snprintf(app->caption, sizeof(app->caption), "Listening   %u:%02u", left / 60, left % 60);
    app->detail = look == FB_TALK_LOCKED ? "You can let go. Send or cancel below."
                                         : "Slide up to lock, left to cancel.";
    return FB_STATE_LISTENING;
}

static fb_state_t show_flowbot(fb_app_t *app) {
    fb_talk_look_t look = fb_talk_look(&app->talk);
    if (app->talk.recording) return show_talk(app, look);
    if (app->talk.sending) {
        copy_text(app->caption, sizeof(app->caption), "Sending");
        app->detail = "";
        return app->state;
    }
    app->detail = app->saving == FB_SAVING_FAILED
                      ? "Not saved. Set it up again after a restart."
                      : app->bot_name;
    if (app->talk.hint_ms) {
        copy_text(app->caption, sizeof(app->caption), "Hold the button to speak");
        return app->state;
    }
    if (app->noticed) {
        copy_text(app->caption, sizeof(app->caption), app->notice);
        return app->notice_face;
    }
    copy_text(app->caption, sizeof(app->caption), app->state_text);
    return app->state;
}

/* The face for how things are, with its text. */
static fb_state_t show(fb_app_t *app) {
    if (app->saving == FB_SAVING_UNSAFE) return show_unsafe(app);
    if (app->wifi == FB_WIFI_SETUP) return show_setup(app);
    if (app->wifi == FB_WIFI_CONNECTING)
        return show_waiting(app, "Connecting to Wi-Fi");
    /* What the FlowBot did last may be long over: nothing old is shown. */
    if (app->link != FB_LINK_ONLINE)
        return show_waiting(app, "Connecting to FlowSynt");
    return show_flowbot(app);
}

static bool may_talk(const fb_app_t *app) {
    return app->talk.max_seconds > 0 && app->link == FB_LINK_ONLINE &&
           app->wifi == FB_WIFI_CONNECTED && app->saving != FB_SAVING_UNSAFE;
}

static void refresh(fb_app_t *app) {
    fb_talk_allow(&app->talk, may_talk(app));
    fb_state_t face = show(app);
    if (face != fb_face_state(&app->face)) fb_face_set_state(&app->face, face);
}

/* -- What happened -- */

static void notice(fb_app_t *app, fb_state_t face, const char *text) {
    app->noticed = true;
    app->notice_leaves = face == FB_STATE_SUCCESS;
    app->noticed_for_ms = 0;
    app->notice_face = face;
    copy_text(app->notice, sizeof(app->notice), text);
}

static void handle_sent(fb_app_t *app, fb_sent_t sent) {
    const char *text = fb_sent_text(sent);
    fb_talk_sent(&app->talk);
    if (!text) return;
    bool wrong = sent == FB_SENT_FAILED || sent == FB_SENT_BAD_RECORDING ||
                 sent == FB_SENT_NOT_PAIRED || sent == FB_SENT_NOT_CONNECTED;
    notice(app, wrong ? FB_STATE_ERROR : FB_STATE_IDLE, text);
    app->notice_leaves = true;
}

static fb_state_t notice_face(fb_notice_t kind) {
    switch (kind) {
    case FB_NOTICE_FINISHED: return FB_STATE_SUCCESS;
    case FB_NOTICE_FAILED: return FB_STATE_ERROR;
    default: return FB_STATE_IDLE;
    }
}

static void handle_networks(fb_app_t *app, const fb_app_event_t *event) {
    memcpy(app->networks, event->networks, sizeof(app->networks));
    app->network_count = event->network_count;
    app->networks_version++;
    app->searching = false;
}

static void handle_client(fb_app_t *app, const fb_client_event_t *event) {
    switch (event->kind) {
    case FB_CLIENT_EV_LINK:
        app->link = event->link;
        app->setup.needs_code = event->link == FB_LINK_UNPAIRED;
        app->unpaired = event->unpaired;
        app->noticed = false;
        /* Each connection says it anew. */
        if (event->link != FB_LINK_ONLINE) app->talk.max_seconds = 0;
        app->state = FB_STATE_IDLE;
        copy_text(app->state_text, sizeof(app->state_text), "Connected");
        copy_text(app->bot_name, sizeof(app->bot_name), event->text);
        return;
    case FB_CLIENT_EV_STATE:
        app->state = event->state;
        copy_text(app->state_text, sizeof(app->state_text), event->text);
        app->noticed = false;
        return;
    case FB_CLIENT_EV_NOTICE:
        notice(app, notice_face(event->notice), event->text);
        return;
    case FB_CLIENT_EV_VOICE:
        app->talk.max_seconds = event->max_seconds < FB_TALK_MAX_SECONDS
                                    ? event->max_seconds : FB_TALK_MAX_SECONDS;
        return;
    }
}

static void open_setup(fb_app_t *app) {
    fb_setup_open(&app->setup, app->link == FB_LINK_UNPAIRED);
    app->network_count = 0;
    app->networks_version++;
    app->searching = true;
}

static void handle_wifi(fb_app_t *app, const fb_app_event_t *event) {
    bool page_closed = app->setup_password[0] && !event->setup_password[0];
    if (event->wifi != FB_WIFI_SETUP)
        fb_setup_open(&app->setup, false); /* forgets what was typed */
    else if (app->wifi != FB_WIFI_SETUP || page_closed)
        open_setup(app);
    if (strcmp(app->wifi_name, event->wifi_name) != 0) app->networks_version++;
    copy_text(app->wifi_name, sizeof(app->wifi_name), event->wifi_name);
    app->wifi = event->wifi;
    app->wifi_refused = event->wifi_refused;
    copy_text(app->setup_ssid, sizeof(app->setup_ssid), event->setup_ssid);
    copy_text(app->setup_password, sizeof(app->setup_password),
              event->setup_password);
}

void fb_app_handle(fb_app_t *app, const fb_app_event_t *event) {
    switch (event->kind) {
    case FB_APP_EV_CLIENT:
        handle_client(app, &event->client);
        break;
    case FB_APP_EV_WIFI:
        handle_wifi(app, event);
        break;
    case FB_APP_EV_NETWORKS:
        handle_networks(app, event);
        break;
    case FB_APP_EV_SAVING:
        app->saving = event->saving;
        break;
    case FB_APP_EV_MIC_FULL:
        fb_talk_full(&app->talk);
        break;
    case FB_APP_EV_MIC_FAILED:
        if (app->talk.recording) notice(app, FB_STATE_ERROR, "The microphone did not work");
        fb_talk_failed(&app->talk);
        break;
    case FB_APP_EV_SENT:
        handle_sent(app, event->sent);
        break;
    }
    refresh(app);
}

/* -- Touch -- */

fb_gesture_t fb_app_touch(fb_app_t *app, bool pressed, uint64_t now_ms) {
    if (app->saving == FB_SAVING_UNSAFE) return FB_GESTURE_NONE;
    /* The hold that opened the setup, still going on. */
    bool holding_on = pressed && app->touched && app->held && !app->reset_done;
    if (fb_app_setup_shown(app) && !holding_on) {
        /* Typing. A finger that is still down when it closes asks for nothing. */
        app->touched = pressed;
        app->held = app->reset_done = true;
        return FB_GESTURE_NONE;
    }
    if (pressed && !app->touched) {
        app->touched = true;
        app->held = false;
        app->reset_done = false;
        app->touched_since_ms = now_ms;
        app->noticed = false;
        refresh(app);
        return FB_GESTURE_NONE;
    }
    if (pressed) {
        uint64_t held_for = now_ms - app->touched_since_ms;
        if (!app->reset_done && held_for >= FB_APP_FACTORY_RESET_MS) {
            app->reset_done = true;
            return FB_GESTURE_FACTORY_RESET;
        }
        if (app->held || held_for < FB_APP_HOLD_MS)
            return FB_GESTURE_NONE;
        app->held = true;
        return FB_GESTURE_OPEN_SETUP;
    }
    if (!app->touched) return FB_GESTURE_NONE;
    app->touched = false;
    return FB_GESTURE_NONE;
}

fb_gesture_t fb_app_touch_at(fb_app_t *app, bool pressed, int x, int y, uint64_t now_ms) {
    /* A finger that came from elsewhere does not press the button. */
    if (app->touched || !fb_talk_touch(&app->talk, pressed, x, y))
        return fb_app_touch(app, pressed, now_ms);
    if (app->talk.command == FB_TALK_START) app->noticed = false;
    refresh(app);
    return FB_GESTURE_NONE;
}

/* -- The setup on the screen -- */

void fb_app_use_screen_setup(fb_app_t *app) { app->screen_setup = true; }

bool fb_app_setup_shown(const fb_app_t *app) {
    return app->screen_setup && app->wifi == FB_WIFI_SETUP &&
           app->saving != FB_SAVING_UNSAFE && app->setup.step != FB_SETUP_PHONE;
}

fb_setup_action_t fb_app_search(fb_app_t *app) {
    app->searching = true;
    return FB_SETUP_SEARCH;
}

static const char *networks_text(const fb_app_t *app) {
    if (app->searching) return "Looking for Wi-Fi...";
    /* Why the last try did not work. */
    if (fb_face_state(&app->face) == FB_STATE_ERROR) return app->detail;
    return app->network_count ? "Choose your Wi-Fi" : "No Wi-Fi found";
}

void fb_app_setup_text(const fb_app_t *app, char *text, size_t cap) {
    if (app->setup.problem) {
        copy_text(text, cap, app->setup.problem);
        return;
    }
    switch (app->setup.step) {
    case FB_SETUP_NAME:
        copy_text(text, cap, "Name of your Wi-Fi");
        return;
    case FB_SETUP_PASSWORD:
        snprintf(text, cap, "Password of %s", app->setup.ssid);
        return;
    case FB_SETUP_CODE:
        copy_text(text, cap, unpaired_text(app->unpaired));
        return;
    case FB_SETUP_NETWORKS:
    case FB_SETUP_PHONE:
        break;
    }
    copy_text(text, cap, networks_text(app));
}

/* -- The rest -- */

void fb_app_init(fb_app_t *app, const fb_config_t *config) {
    memset(app, 0, sizeof(*app));
    fb_face_init(&app->face, config);
    app->wifi = FB_WIFI_CONNECTING;
    refresh(app);
}

void fb_app_animate(fb_app_t *app, uint32_t dt_ms) {
    if (app->noticed && app->notice_leaves) {
        app->noticed_for_ms += dt_ms;
        if (app->noticed_for_ms >= FB_APP_FINISHED_MS) {
            app->noticed = false;
            refresh(app);
        }
    }
    if (app->talk.recording || app->talk.hint_ms) {
        fb_talk_pass(&app->talk, dt_ms);
        refresh(app);
    }
    fb_face_update(&app->face, dt_ms, app->talk.level);
}

const char *fb_app_caption(const fb_app_t *app) { return app->caption; }
const char *fb_app_detail(const fb_app_t *app) { return app->detail; }
