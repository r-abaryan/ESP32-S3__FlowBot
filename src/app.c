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
    snprintf(app->caption, sizeof(app->caption),
             "Join Wi-Fi %s\nPassword %s\nThen open 192.168.4.1",
             app->setup_ssid, app->setup_password);
    if (app->wifi_refused)
        app->detail = "That Wi-Fi name or password did not work.";
    else if (app->link == FB_LINK_UNPAIRED)
        app->detail = unpaired_text(app->unpaired);
    else
        app->detail = "";
    return FB_STATE_IDLE;
}

static fb_state_t show_waiting(fb_app_t *app, const char *text) {
    copy_text(app->caption, sizeof(app->caption), text);
    app->detail = "Hold the screen to change the Wi-Fi.";
    return FB_STATE_IDLE;
}

static fb_state_t show_flowbot(fb_app_t *app) {
    app->detail = app->saving == FB_SAVING_FAILED
                      ? "Not saved. Set it up again after a restart."
                      : app->bot_name;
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

static void refresh(fb_app_t *app) {
    fb_state_t face = show(app);
    if (face != fb_face_state(&app->face)) fb_face_set_state(&app->face, face);
}

/* -- What happened -- */

static void notice(fb_app_t *app, fb_state_t face, const char *text) {
    app->noticed = true;
    app->notice_face = face;
    copy_text(app->notice, sizeof(app->notice), text);
}

static fb_state_t notice_face(fb_notice_t kind) {
    switch (kind) {
    case FB_NOTICE_FINISHED: return FB_STATE_SUCCESS;
    case FB_NOTICE_FAILED: return FB_STATE_ERROR;
    default: return FB_STATE_IDLE;
    }
}

static void handle_press(fb_app_t *app, fb_press_t press) {
    switch (press) {
    case FB_PRESS_STARTED: return; /* the FlowBot's state says it */
    case FB_PRESS_BUSY:
        /* "Waiting for you" and "Paused" say more than this would. */
        if (app->state == FB_STATE_THINKING) notice(app, app->state, "Already working");
        return;
    case FB_PRESS_STOPPED: notice(app, FB_STATE_IDLE, "This FlowBot is stopped"); return;
    case FB_PRESS_WAIT: notice(app, FB_STATE_IDLE, "Just started. Try again soon"); return;
    case FB_PRESS_LIMIT: notice(app, FB_STATE_IDLE, "Today's limit is reached"); return;
    case FB_PRESS_NO_TASK: notice(app, FB_STATE_IDLE, "This button has no task yet"); return;
    case FB_PRESS_FAILED: notice(app, FB_STATE_ERROR, "Could not start. Press again."); return;
    case FB_PRESS_RESULTS: return;
    }
}

static void handle_client(fb_app_t *app, const fb_client_event_t *event) {
    switch (event->kind) {
    case FB_CLIENT_EV_LINK:
        app->link = event->link;
        app->unpaired = event->unpaired;
        app->noticed = false;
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
    case FB_CLIENT_EV_PRESS:
        handle_press(app, event->press);
        return;
    }
}

static void handle_wifi(fb_app_t *app, const fb_app_event_t *event) {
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
    case FB_APP_EV_PRESS_FAILED:
        notice(app, FB_STATE_IDLE, "Not sent. Press again.");
        break;
    case FB_APP_EV_SAVING:
        app->saving = event->saving;
        break;
    }
    refresh(app);
}

/* -- Touch -- */

fb_gesture_t fb_app_touch(fb_app_t *app, bool pressed, bool on_button,
                        uint64_t now_ms) {
    if (app->saving == FB_SAVING_UNSAFE) return FB_GESTURE_NONE;
    if (pressed && !app->touched) {
        app->touched = true;
        app->held = false;
        app->on_button = on_button;
        app->touched_since_ms = now_ms;
        app->noticed = false;
        refresh(app);
        return FB_GESTURE_NONE;
    }
    if (pressed) {
        if (app->held || now_ms - app->touched_since_ms < FB_APP_HOLD_MS)
            return FB_GESTURE_NONE;
        app->held = true;
        return FB_GESTURE_OPEN_SETUP;
    }
    if (!app->touched) return FB_GESTURE_NONE;
    app->touched = false;
    /* The button acts when the finger lifts, so holding it is no press. */
    bool ready = app->wifi == FB_WIFI_CONNECTED && app->link == FB_LINK_ONLINE;
    return app->on_button && !app->held && ready ? FB_GESTURE_BUTTON : FB_GESTURE_NONE;
}

/* -- The rest -- */

void fb_app_init(fb_app_t *app, const fb_config_t *config) {
    memset(app, 0, sizeof(*app));
    fb_face_init(&app->face, config);
    app->wifi = FB_WIFI_CONNECTING;
    refresh(app);
}

void fb_app_animate(fb_app_t *app, uint32_t dt_ms) {
    fb_face_update(&app->face, dt_ms, 0.0f);
}

const char *fb_app_caption(const fb_app_t *app) { return app->caption; }
const char *fb_app_detail(const fb_app_t *app) { return app->detail; }
