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
    static const char how[] = "With a phone, join FlowBot-1A2B\nPassword ABCD2345EFGH\nThen open 192.168.4.1";
    fb_app_init(&app, NULL);
    CHECK(shows(FB_STATE_IDLE, "Connecting to Wi-Fi", "Hold the screen to change the Wi-Fi."), "at the start");
    wifi(FB_WIFI_SETUP);
    CHECK(shows(FB_STATE_IDLE, how, "Press Add device in FlowSynt to get a code."), "a new device");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_CODE_REFUSED);
    CHECK(shows(FB_STATE_ERROR, how, "That code did not work. Make a new one in FlowSynt."), "a refused code wears the error face");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_TOO_MANY_CODES);
    CHECK(shows(FB_STATE_ERROR, how, "Too many codes. Wait 15 minutes, then make a new one."), "too many codes wears the error face");
    link_is(FB_LINK_UNPAIRED, FB_UNPAIRED_REMOVED);
    CHECK(shows(FB_STATE_ERROR, how, "This device was removed. Add it again in FlowSynt."), "removed wears the error face");
    fb_app_event_t refused = {.kind = FB_APP_EV_WIFI, .wifi = FB_WIFI_SETUP, .wifi_refused = true,
                              .setup_ssid = "FlowBot-1A2B", .setup_password = "ABCD2345EFGH"};
    fb_app_handle(&app, &refused);
    CHECK(shows(FB_STATE_ERROR, how, "That Wi-Fi name or password did not work."), "a wrong password wears the error face");
    link_is(FB_LINK_ONLINE, FB_UNPAIRED_NEW);
    wifi(FB_WIFI_SETUP);
    CHECK(shows(FB_STATE_IDLE, how, ""), "a paired device whose owner opened the page");
}

static bool setup_says(const char *expected) {
    char text[96];
    fb_app_setup_text(&app, text, sizeof(text));
    if (strcmp(text, expected) != 0) printf("  setup says: %s\n", text);
    return fb_app_setup_shown(&app) && strcmp(text, expected) == 0;
}
static void on_screen(bool refused, const char *has, const char *page_password) {
    fb_app_event_t event = {.kind = FB_APP_EV_WIFI, .wifi = FB_WIFI_SETUP, .wifi_refused = refused};
    snprintf(event.wifi_name, sizeof(event.wifi_name), "%s", has);
    snprintf(event.setup_password, sizeof(event.setup_password), "%s", page_password);
    fb_app_handle(&app, &event);
}
static void found(int count) {
    fb_app_event_t event = {.kind = FB_APP_EV_NETWORKS, .networks = {{.ssid = "Home"}}, .network_count = count};
    fb_app_handle(&app, &event);
}

static void test_setup_on_screen(void) {
    fb_app_init(&app, NULL);
    wifi(FB_WIFI_SETUP);
    CHECK(!fb_app_setup_shown(&app), "a small board only has the page");

    fb_app_init(&app, NULL);
    fb_app_use_screen_setup(&app);
    CHECK(!fb_app_setup_shown(&app), "nothing to set up yet");
    on_screen(false, "", "");
    CHECK(setup_says("Looking for Wi-Fi..."), "a new device looks for Wi-Fi");
    found(0);
    CHECK(setup_says("No Wi-Fi found"), "none");
    CHECK(fb_app_search(&app) == FB_SETUP_SEARCH && setup_says("Looking for Wi-Fi..."), "again");
    found(1);
    CHECK(setup_says("Choose your Wi-Fi"), "one");
    fb_setup_choose(&app.setup, &app.networks[0]);
    CHECK(setup_says("Password of Home"), "its password");
    on_screen(false, "", "");
    found(1);
    CHECK(setup_says("Password of Home"), "news does not interrupt the typing");
    fb_setup_typed(&app.setup, "short");
    CHECK(setup_says("It has at least 8 characters."), "too short");
    fb_setup_typed(&app.setup, "longenough");
    CHECK(setup_says("Press Add device in FlowSynt to get a code."), "then the code");

    fb_app_touch(&app, true, 1000);
    CHECK(fb_app_touch(&app, true, 60000) == FB_GESTURE_NONE, "holding a key erases nothing");
    wifi(FB_WIFI_CONNECTING);
    CHECK(!fb_app_setup_shown(&app) && app.setup.password[0] == '\0', "sent: it closes and forgets the password");
    CHECK(fb_app_touch(&app, true, 90000) == FB_GESTURE_NONE, "the same finger still asks for nothing");
    fb_app_touch(&app, false, 90001);

    on_screen(true, "", "");
    found(1);
    CHECK(setup_says("That Wi-Fi name or password did not work."), "a refusal says why");
    fb_setup_phone(&app.setup);
    on_screen(false, "", "ABCD");
    CHECK(!fb_app_setup_shown(&app) && strstr(fb_app_caption(&app), "ABCD"), "a phone instead");
    fb_app_touch(&app, true, 100000);
    CHECK(fb_app_touch(&app, true, 105000) == FB_GESTURE_OPEN_SETUP, "holding asks for the screen again");
    on_screen(false, "Home", "");
    CHECK(setup_says("Looking for Wi-Fi...") && strcmp(app.wifi_name, "Home") == 0, "and it is back");
    CHECK(fb_app_touch(&app, true, 109999) == FB_GESTURE_NONE, "the same hold");
    CHECK(fb_app_touch(&app, true, 110000) == FB_GESTURE_FACTORY_RESET, "kept going, still erases");
    fb_app_touch(&app, false, 110001);
    fb_app_touch(&app, true, 120000);
    CHECK(fb_app_touch(&app, true, 140000) == FB_GESTURE_NONE, "a new one on the setup does not");
    fb_app_touch(&app, false, 140001);
    saving(FB_SAVING_UNSAFE);
    CHECK(!fb_app_setup_shown(&app), "not on a board that cannot save");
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
    fb_app_touch(&app, true, 0);
    CHECK(shows(FB_STATE_IDLE, "Ready", "Weather bot"), "a touch ends it");
    fb_app_touch(&app, false, 10);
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

static void wait_ms(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i += 50) fb_app_animate(&app, 50);
}

static void test_finished_leaves(void) {
    online();
    state(FB_STATE_IDLE, "Ready");
    notice(FB_NOTICE_FINISHED, "Finished");
    wait_ms(FB_APP_FINISHED_MS - 50);
    CHECK(shows(FB_STATE_SUCCESS, "Finished", "Weather bot"), "long enough to be seen");
    notice(FB_NOTICE_FINISHED, "Finished again");
    wait_ms(FB_APP_FINISHED_MS - 50);
    CHECK(shows(FB_STATE_SUCCESS, "Finished again", "Weather bot"), "a second one has its own time");
    wait_ms(50);
    CHECK(shows(FB_STATE_IDLE, "Ready", "Weather bot"), "then the face rests again");
    notice(FB_NOTICE_FAILED, "Failed");
    wait_ms(10 * FB_APP_FINISHED_MS);
    CHECK(shows(FB_STATE_ERROR, "Failed", "Weather bot"), "a failure waits to be seen");
    notice(FB_NOTICE_PARTIAL, "Partly finished");
    wait_ms(10 * FB_APP_FINISHED_MS);
    CHECK(shows(FB_STATE_IDLE, "Partly finished", "Weather bot"), "so does half a success");
}

static void test_touch(void) {
    online();
    state(FB_STATE_IDLE, "Ready");
    CHECK(fb_app_touch(&app, true, 100) == FB_GESTURE_NONE, "nothing while the finger is down");
    CHECK(fb_app_touch(&app, false, 200) == FB_GESTURE_NONE, "and nothing when it lifts: there is no button");
    CHECK(fb_app_touch(&app, false, 210) == FB_GESTURE_NONE, "once");

    fb_app_touch(&app, true, 1000);
    CHECK(fb_app_touch(&app, true, 5999) == FB_GESTURE_NONE, "not yet held long enough");
    CHECK(fb_app_touch(&app, true, 6000) == FB_GESTURE_OPEN_SETUP, "holding opens the page");
    /* The same hold, kept going: first asking again is not repeated, then
     * forgetting everything the board saved is asked for, just once. */
    CHECK(fb_app_touch(&app, true, 10999) == FB_GESTURE_NONE, "still holding asks for nothing more");
    CHECK(fb_app_touch(&app, true, 11000) == FB_GESTURE_FACTORY_RESET, "holding on forgets what was saved");
    CHECK(fb_app_touch(&app, true, 60000) == FB_GESTURE_NONE, "once");
    CHECK(fb_app_touch(&app, false, 60001) == FB_GESTURE_NONE, "and is no press");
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
    fb_app_touch(&app, true, 0);
    CHECK(fb_app_touch(&app, true, 6000) == FB_GESTURE_NONE, "holding opens no page");
    CHECK(fb_app_touch(&app, false, 6001) == FB_GESTURE_NONE, "and there is no press");
}

int main(void) {
    test_setup();
    test_setup_on_screen();
    test_face();
    test_notices();
    test_finished_leaves();
    test_touch();
    test_saving();
    return finish("app");
}
