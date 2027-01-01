/* The microphone button, with a finger that is made up: through the app, as on
 * the board. */
#include <string.h>

#include "check.h"
#include "flowbot/app.h"

static fb_app_t app;
static uint64_t now;
static int asked; /* for the setup, or to erase */
#define ON app.talk.x, app.talk.y

static void event(fb_app_event_kind_t kind) {
    fb_app_event_t event = {.kind = kind};
    fb_app_handle(&app, &event);
}
static void voice(uint32_t seconds) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT, .client = {.kind = FB_CLIENT_EV_VOICE, .max_seconds = seconds}};
    fb_app_handle(&app, &event);
}
static void answered(fb_sent_t sent) {
    fb_app_event_t event = {.kind = FB_APP_EV_SENT, .sent = sent};
    fb_app_handle(&app, &event);
}
static void wifi(fb_wifi_state_t state) {
    fb_app_event_t event = {.kind = FB_APP_EV_WIFI, .wifi = state};
    fb_app_handle(&app, &event);
}
static void link_is(fb_link_t link) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT,
                            .client = {.kind = FB_CLIENT_EV_LINK, .link = link, .text = "Weather bot"}};
    fb_app_handle(&app, &event);
}
static void state(fb_state_t face, const char *text) {
    fb_app_event_t event = {.kind = FB_APP_EV_CLIENT, .client = {.kind = FB_CLIENT_EV_STATE, .state = face}};
    snprintf(event.client.text, sizeof(event.client.text), "%s", text);
    fb_app_handle(&app, &event);
}
/* One picture, as in the display's task. */
static void frame(bool pressed, int x, int y) {
    now += 50;
    if (fb_app_touch_at(&app, pressed, x, y, now) != FB_GESTURE_NONE) asked++;
    fb_app_animate(&app, 50);
}
static void hold(int x, int y, uint32_t ms) {
    for (uint32_t i = 0; i < ms; i += 50) frame(true, x, y);
}
static void lift(void) { frame(false, 0, 0); }
static bool looks(fb_talk_look_t look) { return fb_talk_look(&app.talk) == look; }
static bool next_is(fb_talk_command_t command) { return fb_talk_next(&app.talk) == command; }
static bool says(const char *caption) {
    bool same = strcmp(fb_app_caption(&app), caption) == 0;
    if (!same) printf("  says: %s\n", fb_app_caption(&app));
    return same;
}
static void online(uint32_t seconds) {
    fb_app_init(&app, NULL);
    fb_talk_place(&app.talk, 320, 240);
    wifi(FB_WIFI_CONNECTED);
    link_is(FB_LINK_ONLINE);
    state(FB_STATE_IDLE, "Ready");
    asked = 0;
    if (seconds) voice(seconds);
}

static void test_hidden(void) {
    online(0);
    CHECK(looks(FB_TALK_HIDDEN), "hidden until FlowSynt says that speaking is on");
    hold(ON, 1000);
    lift();
    CHECK(next_is(FB_TALK_NOTHING), "a press where it would be records nothing");
    hold(ON, 5100);
    CHECK(asked == 1, "there, holding still opens the setup");
    lift();

    online(60);
    CHECK(looks(FB_TALK_READY), "shown when it is on");
    voice(0);
    CHECK(looks(FB_TALK_HIDDEN), "0 hides it again");
    voice(30);
    link_is(FB_LINK_CONNECTING);
    CHECK(looks(FB_TALK_HIDDEN), "not without a connection");
    link_is(FB_LINK_ONLINE);
    CHECK(looks(FB_TALK_HIDDEN), "a new connection has to say it anew");
    voice(30);
    wifi(FB_WIFI_SETUP);
    CHECK(looks(FB_TALK_HIDDEN), "not during the setup");
}

static void test_send(void) {
    online(60);
    frame(true, ON);
    CHECK(next_is(FB_TALK_START) && app.talk.limit_seconds == 60, "pressing records, up to a minute");
    CHECK(next_is(FB_TALK_NOTHING), "asked for once");
    CHECK(looks(FB_TALK_LISTENING) && says("Listening   1:00"), "it says so at once");
    CHECK(fb_face_state(&app.face) == FB_STATE_LISTENING, "with the face that listens");
    hold(ON, 3000);
    CHECK(says("Listening   0:57"), "and how long is left");
    CHECK(strcmp(fb_app_detail(&app), "Slide up to lock, left to cancel.") == 0, "and how it ends");
    state(FB_STATE_THINKING, "Working");
    CHECK(says("Listening   0:57"), "the FlowBot's news wait");
    CHECK(next_is(FB_TALK_NOTHING), "it goes on");
    lift();
    CHECK(next_is(FB_TALK_SEND) && looks(FB_TALK_SENDING) && says("Sending"), "letting go sends it");
    answered(FB_SENT_TO_FLOWBOT);
    CHECK(looks(FB_TALK_READY) && says("Working") && fb_face_state(&app.face) == FB_STATE_THINKING, "back to the FlowBot");
    frame(true, ON);
    CHECK(next_is(FB_TALK_START), "it can be pressed again");
}

static void test_cancel(void) {
    online(60);
    hold(ON, 1000);
    (void)fb_talk_next(&app.talk);
    frame(true, app.talk.x - FB_TALK_SLIDE + 1, app.talk.y - FB_TALK_SLIDE + 1);
    CHECK(looks(FB_TALK_LISTENING), "a finger may move a little");
    frame(true, 100, 100);
    CHECK(looks(FB_TALK_LEAVING) && says("Let go to cancel"), "sliding left says what happens");
    CHECK(next_is(FB_TALK_NOTHING), "but does nothing yet");
    frame(true, ON);
    CHECK(looks(FB_TALK_LISTENING), "one can come back");
    frame(true, 100, 100);
    lift();
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_READY) && says("Ready"), "letting go there cancels");
    lift();
    CHECK(next_is(FB_TALK_NOTHING), "once");
}

static void lock(uint32_t seconds) {
    online(seconds);
    hold(ON, 500);
    (void)fb_talk_next(&app.talk);
    frame(true, app.talk.x, app.talk.y - FB_TALK_SLIDE);
    lift();
}

static void test_locked(void) {
    lock(60);
    CHECK(looks(FB_TALK_LOCKED) && next_is(FB_TALK_NOTHING), "sliding up goes on without the finger");
    CHECK(says("Listening   1:00") && strcmp(fb_app_detail(&app), "You can let go. Send or cancel below.") == 0,
          "it says so");
    for (int i = 0; i < 200; i++) lift();
    CHECK(looks(FB_TALK_LOCKED) && says("Listening   0:50"), "for as long as one likes");
    hold(100, 100, 15000);
    lift();
    CHECK(asked == 0 && looks(FB_TALK_LOCKED) && next_is(FB_TALK_NOTHING),
          "holding the screen elsewhere opens no setup, erases nothing and ends nothing");
    hold(ON, 100);
    frame(true, 160, 100);
    frame(true, ON);
    lift();
    CHECK(looks(FB_TALK_LOCKED), "sliding off the button is no press");
    hold(ON, 100);
    CHECK(next_is(FB_TALK_NOTHING), "it is sent when the finger lifts");
    lift();
    CHECK(next_is(FB_TALK_SEND) && looks(FB_TALK_SENDING), "a tap sends it");
    lift();
    CHECK(next_is(FB_TALK_NOTHING), "once");

    lock(60);
    hold(app.talk.cancel_x, app.talk.y, 100);
    lift();
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_READY) && says("Ready"), "the other one cancels");
    hold(app.talk.cancel_x, app.talk.y, 100);
    lift();
    CHECK(next_is(FB_TALK_NOTHING), "and is not there otherwise");

    online(60);
    hold(ON, 500);
    (void)fb_talk_next(&app.talk);
    frame(true, app.talk.x, app.talk.y - FB_TALK_SLIDE);
    frame(true, ON);
    lift();
    CHECK(looks(FB_TALK_LOCKED) && next_is(FB_TALK_NOTHING), "the finger that locked it sends nothing by sliding back");
    voice(0);
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_HIDDEN), "speaking switched off drops it");
    lock(60);
    link_is(FB_LINK_CONNECTING);
    CHECK(next_is(FB_TALK_CANCEL), "so does a lost connection");
    lock(60);
    event(FB_APP_EV_MIC_FAILED);
    CHECK(looks(FB_TALK_READY) && says("The microphone did not work"), "and a microphone that fails");
}

static void test_locked_and_full(void) {
    lock(5);
    event(FB_APP_EV_MIC_FULL);
    CHECK(looks(FB_TALK_ASKING) && next_is(FB_TALK_NOTHING), "nobody may be there: it is not sent by itself");
    CHECK(says("The time is up") && strcmp(fb_app_detail(&app), "Send it or cancel?") == 0, "it asks");
    hold(ON, 100);
    lift();
    CHECK(next_is(FB_TALK_SEND), "it can still be sent");
    lock(5);
    event(FB_APP_EV_MIC_FULL);
    for (int ms = 50; ms < FB_TALK_ANSWER_MS; ms += 50) lift();
    CHECK(looks(FB_TALK_ASKING) && next_is(FB_TALK_NOTHING), "it waits for an answer");
    lift();
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_READY) && says("Ready"), "without one it is erased");
}

static void test_tap(void) {
    online(60);
    hold(ON, 200);
    (void)fb_talk_next(&app.talk);
    lift();
    CHECK(next_is(FB_TALK_CANCEL) && says("Hold the button to speak"), "a tap sends nothing and explains");
    for (int i = 0; i < 60; i++) lift();
    CHECK(says("Ready"), "for a moment");
}

static void test_full(void) {
    online(5);
    hold(ON, 5000);
    (void)fb_talk_next(&app.talk);
    CHECK(says("Listening   0:00") && next_is(FB_TALK_NOTHING), "the microphone says when it is full");
    event(FB_APP_EV_MIC_FULL);
    CHECK(next_is(FB_TALK_SEND) && looks(FB_TALK_SENDING), "then it is sent");
    answered(FB_SENT_TO_FLOWBOT);
    hold(ON, 1000);
    CHECK(next_is(FB_TALK_NOTHING), "the same finger records nothing more");
    lift();
    CHECK(next_is(FB_TALK_NOTHING), "nor sends anything twice");
    event(FB_APP_EV_MIC_FULL);
    CHECK(next_is(FB_TALK_NOTHING), "nor does a late report");
    hold(ON, 1000);
    (void)fb_talk_next(&app.talk);
    frame(true, 100, 100);
    event(FB_APP_EV_MIC_FULL);
    CHECK(next_is(FB_TALK_CANCEL), "full while the finger is away is cancelled");
}

static void speak(void) {
    online(60);
    hold(ON, 1000);
    lift();
    (void)fb_talk_next(&app.talk);
}

static void test_answers(void) {
    speak();
    hold(ON, 15000);
    lift();
    CHECK(next_is(FB_TALK_NOTHING) && asked == 0 && looks(FB_TALK_SENDING), "one at a time: pressing it does nothing meanwhile");
    voice(0);
    CHECK(looks(FB_TALK_HIDDEN) && next_is(FB_TALK_NOTHING) && says("Sending"), "switched off meanwhile: the answer is awaited");
    voice(60);
    link_is(FB_LINK_CONNECTING);
    CHECK(says("Connecting to FlowSynt"), "a lost connection shows");
    link_is(FB_LINK_ONLINE);
    voice(60);
    CHECK(looks(FB_TALK_SENDING), "but the recording is on its own way");
    answered(FB_SENT_NOTHING_HEARD);
    CHECK(looks(FB_TALK_READY) && says("I heard nothing") && fb_face_state(&app.face) == FB_STATE_IDLE, "the answer is shown");
    for (uint32_t ms = 0; ms < FB_APP_FINISHED_MS; ms += 50) lift();
    CHECK(!says("I heard nothing") && fb_face_state(&app.face) == FB_STATE_IDLE, "for a while");

    speak();
    answered(FB_SENT_FAILED);
    CHECK(says("That did not work. Look in FlowSynt") && fb_face_state(&app.face) == FB_STATE_ERROR, "a failure has its face");
    frame(true, ON);
    CHECK(says("Listening   1:00") && next_is(FB_TALK_START), "one can speak again at once");
    lift();

    speak();
    state(FB_STATE_THINKING, "Working");
    CHECK(fb_face_state(&app.face) == FB_STATE_THINKING && says("Sending"), "the face goes on while it is sent");
    answered(FB_SENT_TO_FLOWBOT);
    CHECK(says("Working"), "then it says what the FlowBot does");
    answered(FB_SENT_NOT_PAIRED);
    link_is(FB_LINK_UNPAIRED);
    CHECK(looks(FB_TALK_HIDDEN), "a removed device has no button");
}

static void test_ends_without_the_finger(void) {
    online(60);
    hold(ON, 1000);
    (void)fb_talk_next(&app.talk);
    voice(5);
    hold(ON, 1000);
    CHECK(looks(FB_TALK_LISTENING) && says("Listening   0:03"), "a shorter limit counts at once");
    voice(0);
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_HIDDEN), "speaking switched off: it is dropped");
    voice(60);
    hold(ON, 1000);
    CHECK(next_is(FB_TALK_NOTHING), "that finger does not start another");
    lift();

    static const fb_wifi_state_t lost[] = {FB_WIFI_CONNECTING, FB_WIFI_SETUP};
    for (int i = 0; i < 2; i++) {
        online(60);
        hold(ON, 1000);
        (void)fb_talk_next(&app.talk);
        wifi(lost[i]);
        CHECK(next_is(FB_TALK_CANCEL), "without Wi-Fi it is dropped");
    }
    online(60);
    hold(ON, 1000);
    (void)fb_talk_next(&app.talk);
    link_is(FB_LINK_CONNECTING);
    CHECK(next_is(FB_TALK_CANCEL) && says("Connecting to FlowSynt"), "without the connection too");

    online(60);
    hold(ON, 100);
    event(FB_APP_EV_MIC_FAILED);
    CHECK(says("The microphone did not work") && fb_face_state(&app.face) == FB_STATE_ERROR, "a microphone that fails");
    hold(ON, 500);
    lift();
    frame(true, ON);
    CHECK(says("Listening   1:00"), "can be tried again");
}

static void test_holding(void) {
    online(60);
    hold(ON, 15000);
    lift();
    CHECK(asked == 0, "holding the button for 15 s opens no setup and erases nothing");
    hold(ON, 300);
    hold(100, 100, 15000);
    lift();
    CHECK(asked == 0, "nor does sliding away from it");
    (void)fb_talk_next(&app.talk);
    hold(100, 100, 300);
    hold(ON, 1000);
    CHECK(next_is(FB_TALK_NOTHING), "a finger that comes from elsewhere does not press it");
    hold(ON, 4000);
    CHECK(asked == 1, "and still opens the setup");
}

static void test_shortened(void) {
    online(60);
    frame(true, ON);
    next_is(FB_TALK_START);
    hold(ON, 3000);
    voice(60);
    CHECK(next_is(FB_TALK_NOTHING), "the same again changes nothing");
    voice(30);
    CHECK(next_is(FB_TALK_SHORTEN) && app.talk.limit_seconds == 30, "less time counts at once");
    CHECK(says("Listening   0:27"), "and shows");
    voice(60);
    CHECK(next_is(FB_TALK_NOTHING) && app.talk.limit_seconds == 30, "more does not, for this one");
    voice(0);
    CHECK(next_is(FB_TALK_CANCEL) && looks(FB_TALK_HIDDEN), "off cancels it");

    online(60);
    frame(true, ON);
    voice(30);
    CHECK(next_is(FB_TALK_START) && app.talk.limit_seconds == 30, "a start not yet carried out is not lost");
}

static void test_limits(void) {
    online(3600);
    CHECK(app.talk.max_seconds == FB_TALK_MAX_SECONDS, "never more than a minute");
    fb_talk_place(&app.talk, 320, 240);
    CHECK(app.talk.x + FB_TALK_SIZE / 2 <= 320 && app.talk.y + FB_TALK_SIZE / 2 <= 240, "it is on the screen");
}

int main(void) {
    test_hidden();
    test_send();
    test_cancel();
    test_locked();
    test_locked_and_full();
    test_tap();
    test_full();
    test_answers();
    test_ends_without_the_finger();
    test_holding();
    test_shortened();
    test_limits();
    return finish("talk");
}
