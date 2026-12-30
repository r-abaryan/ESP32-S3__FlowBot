/* What the screen shows, and what a touch means. */
#include <string.h>

#include "check.h"
#include "flowbot/app.h"

static fb_app_t app;

static void wifi(fb_wifi_state_t state) {
    fb_app_event_t event = {.kind = FB_APP_EV_WIFI, .wifi = state,
                            .setup_ssid = "FlowBot-1A2B", .setup_password = "ABCD2345EFGH"};
    fb_app_handle(&app, &event);
}
static void link_is(fb_link_t link, fb_unpaired_t why) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT,
                            .client = {.kind = FB_CLIENT_EV_LINK, .link = link, .unpaired = why, .text = "Weather bot"}};
    fb_app_handle(&app, &event);
}
static void state(fb_state_t face, const char *text) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT, .client = {.kind = FB_CLIENT_EV_STATE, .state = face}};
    snprintf(event.client.text, sizeof(event.client.text), "%s", text);
    fb_app_handle(&app, &event);
}
static void notice(fb_notice_t kind, const char *text) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT, .client = {.kind = FB_CLIENT_EV_NOTICE, .notice = kind}};
    snprintf(event.client.text, sizeof(event.client.text), "%s", text);
    fb_app_handle(&app, &event);
}
static void pressed(fb_press_t result) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT, .client = {.kind = FB_CLIENT_EV_PRESS, .press = result}};
    fb_app_handle(&app, &event);
}
static void saving(fb_saving_t how) {
    fb_app_event_t event = {.kind = FB_APP_EV_SAVING, .saving = how};
    fb_app_handle(&app, &event);
}
static bool shows(fb_state_t face, const char *caption, const char *detail) {
    bool same = fb_face_state(&app.face) == face && strcmp(fb_app_caption(&app), caption) == 0 &&
                strcmp(fb_app_detail(&app), detail) == 0;
    if (!same)
        printf("  shows [%s] %s | %s\n", fb_state_name(fb_face_state(&app.face)),
               fb_app_caption(&app), fb_app_detail(&app));
    return same;
}
static void online(void) {
    fb_app_init(&app, NULL);
    wifi(FB_WIFI_CONNECTED);
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
}

static void test_setup(void) {
    static const char how[] = "Join Wi-Fi FlowBot-1A2B\nPassword ABCD2345EFGH\nThen open 192.168.4.1";
    fb_app_init(&app, NULL);
    CHECK(shows(FB_STATE_IDLE, "Connecting to Wi-Fi", "Hold the screen to change the Wi-Fi."), "at the start");
    wifi(FB_WIFI_SETUP);
    CHECK(shows(FB_STATE_IDLE, how, "Press Add device in FlowSynt to get a code."), "a new device");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_CODE_REFUSED);
    CHECK(shows(FB_STATE_IDLE, how, "That code did not work. Make a new one in FlowSynt."), "a refused code");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_TOO_MANY_CODES);
    CHECK(shows(FB_STATE_IDLE, how, "Too many codes. Wait 15 minutes, then make a new one."), "too many codes");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_REMOVED);
    CHECK(shows(FB_STATE_IDLE, how, "This device was removed. Add it again in FlowSynt."), "removed");
    fb_app_event_t refused = {.kind = FB_APP_EV_WIFI, .wifi = FB_WIFI_SETUP, .wifi_refused = true,
                              .setup_ssid = "FlowBot-1A2B", .setup_password = "ABCD2345EFGH"};
    fb_app_handle(&app, &refused);
    CHECK(shows(FB_STATE_IDLE, how, "That Wi-Fi name or password did not work."), "a wrong password");
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
    wifi(FB_WIFI_SETUP);
    CHECK(shows(FB_STATE_IDLE, how, ""), "a paired device whose owner opened the page");
}

static void test_face(void) {
    online();
    CHECK(shows(FB_STATE_IDLE, "Connected", "Weather bot"), "before the first state");
    state(FB_STATE_THINKING, "Working");
    CHECK(shows(FB_STATE_THINKING, "Working", "Weather bot"), "working");
    state(FB_STATE_APPROVAL, "Waiting for you");
    CHECK(shows(FB_STATE_APPROVAL, "Waiting for you", "Weather bot"), "waiting");
    link_is(FB_LINK_CONNECTING, FB_UNPAIRED_NEW);
    CHECK(shows(FB_STATE_IDLE, "Connecting to FlowSynt", "Hold the screen to change the Wi-Fi."),
          "offline it shows nothing old");
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
    CHECK(shows(FB_STATE_IDLE, "Connected", "Weather bot"), "nor right after");
    state(FB_STATE_THINKING, "Working");
    wifi(FB_WIFI_CONNECTING);
    CHECK(shows(FB_STATE_IDLE, "Connecting to Wi-Fi", "Hold the screen to change the Wi-Fi."), "nor without Wi-Fi");
}

static void test_notices(void) {
    online();
    state(FB_STATE_IDLE, "Ready");
    notice(FB_NOTICE_FINISHED, "Finished");
    CHECK(shows(FB_STATE_SUCCESS, "Finished", "Weather bot"), "finished");
    fb_app_touch(&app, true, false, 0);
    CHECK(shows(FB_STATE_IDLE, "Ready", "Weather bot"), "a touch ends it");
    fb_app_touch(&app, false, false, 10);
    notice(FB_NOTICE_FAILED, "Failed");
    CHECK(shows(FB_STATE_ERROR, "Failed", "Weather bot"), "failed");
    state(FB_STATE_THINKING, "Working");
    CHECK(shows(FB_STATE_THINKING, "Working", "Weather bot"), "so does what comes next");
    notice(FB_NOTICE_PARTIAL, "Partly finished");
    CHECK(shows(FB_STATE_IDLE, "Partly finished", "Weather bot"), "partly finished is neither");
    link_is(FB_LINK_CONNECTING, FB_UNPAIRED_NEW);
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
    CHECK(shows(FB_STATE_IDLE, "Connected", "Weather bot"), "an old notice does not come back");
}

static void test_button(void) {
    online();
    state(FB_STATE_IDLE, "Ready");
    CHECK(fb_app_touch(&app, true, true, 100) == FB_GESTURE_NONE, "nothing while the finger is down");
    CHECK(fb_app_touch(&app, false, false, 200) == FB_GESTURE_BUTTON, "a press when it lifts");
    CHECK(fb_app_touch(&app, false, false, 210) == FB_GESTURE_NONE, "once");
    fb_app_touch(&app, true, false, 300);
    CHECK(fb_app_touch(&app, false, false, 400) == FB_GESTURE_NONE, "elsewhere it is no press");

    fb_app_touch(&app, true, true, 1000);
    CHECK(fb_app_touch(&app, true, true, 5999) == FB_GESTURE_NONE, "not yet held long enough");
    CHECK(fb_app_touch(&app, true, true, 6000) == FB_GESTURE_OPEN_SETUP, "holding opens the page");
    CHECK(fb_app_touch(&app, true, true, 60000) == FB_GESTURE_NONE, "once");
    CHECK(fb_app_touch(&app, false, false, 60001) == FB_GESTURE_NONE, "and is no press");

    link_is(FB_LINK_CONNECTING, FB_UNPAIRED_NEW);
    fb_app_touch(&app, true, true, 70000);
    CHECK(fb_app_touch(&app, false, false, 70100) == FB_GESTURE_NONE, "no press while offline");

    online();
    state(FB_STATE_THINKING, "Working");
    pressed(FB_PRESS_BUSY);
    CHECK(shows(FB_STATE_THINKING, "Already working", "Weather bot"), "busy");
    state(FB_STATE_APPROVAL, "Waiting for you");
    pressed(FB_PRESS_BUSY);
    CHECK(shows(FB_STATE_APPROVAL, "Waiting for you", "Weather bot"), "busy, but it still says that it waits");
    state(FB_STATE_IDLE, "Paused");
    pressed(FB_PRESS_BUSY);
    CHECK(shows(FB_STATE_IDLE, "Paused", "Weather bot"), "or that it is paused");
    pressed(FB_PRESS_NO_TASK);
    CHECK(shows(FB_STATE_IDLE, "This button has no task yet", "Weather bot"), "no task");
    pressed(FB_PRESS_WAIT);
    CHECK(shows(FB_STATE_IDLE, "Just started. Try again soon", "Weather bot"), "too soon");
    pressed(FB_PRESS_FAILED);
    CHECK(shows(FB_STATE_ERROR, "Could not start. Press again.", "Weather bot"), "FlowSynt could not start it");
    pressed(FB_PRESS_STOPPED);
    CHECK(shows(FB_STATE_IDLE, "This FlowBot is stopped", "Weather bot"), "stopped");
    pressed(FB_PRESS_LIMIT);
    CHECK(shows(FB_STATE_IDLE, "Today's limit is reached", "Weather bot"), "the limit");
    online();
    state(FB_STATE_IDLE, "Ready");
    pressed(FB_PRESS_STARTED);
    CHECK(shows(FB_STATE_IDLE, "Ready", "Weather bot"), "started: the state says it");
    fb_app_event_t failed = {.kind = FB_APP_EV_PRESS_FAILED};
    fb_app_handle(&app, &failed);
    CHECK(shows(FB_STATE_IDLE, "Not sent. Press again.", "Weather bot"), "not sent");
}

static void test_saving(void) {
    static const char stopped[] = "This board cannot save safely";
    static const char guide[] = "It has stopped. The guide says what to do.";
    online();
    state(FB_STATE_IDLE, "Ready");
    saving(FB_SAVING_FAILED);
    CHECK(shows(FB_STATE_IDLE, "Ready", "Not saved. Set it up again after a restart."), "not saved");
    link_is(FB_LINK_CONNECTING, FB_UNPAIRED_NEW);
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
    state(FB_STATE_THINKING, "Working");
    CHECK(shows(FB_STATE_THINKING, "Working", "Not saved. Set it up again after a restart."), "it keeps saying so");
    saving(FB_SAVING_WORKS);
    CHECK(shows(FB_STATE_THINKING, "Working", "Weather bot"), "until it is saved");

    saving(FB_SAVING_UNSAFE);
    CHECK(shows(FB_STATE_ERROR, stopped, guide), "it cannot save safely");
    wifi(FB_WIFI_SETUP);
    CHECK(shows(FB_STATE_ERROR, stopped, guide), "that hides the setup page's password");
    state(FB_STATE_IDLE, "Ready");
    CHECK(shows(FB_STATE_ERROR, stopped, guide), "and whatever else happens");
    wifi(FB_WIFI_CONNECTED);
    fb_app_touch(&app, true, true, 0);
    CHECK(fb_app_touch(&app, true, true, 6000) == FB_GESTURE_NONE, "holding opens no page");
    CHECK(fb_app_touch(&app, false, false, 6001) == FB_GESTURE_NONE, "and there is no press");
}

int main(void) {
    test_setup();
    test_face();
    test_notices();
    test_button();
    test_saving();
    return finish("app");
}
