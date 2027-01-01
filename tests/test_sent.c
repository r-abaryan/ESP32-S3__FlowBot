/* Every answer to a recording, and those that are none. */
#include <stdbool.h>
#include <string.h>

#include "check.h"
#include "flowbot/sent.h"

static bool is(int status, const char *body, fb_sent_t sent, const char *text) {
    fb_sent_t got = fb_sent_from_answer(status, body);
    const char *says = fb_sent_text(got);
    bool same = got == sent && (text ? says && strcmp(says, text) == 0 : !says);
    if (!same) printf("  %d %s: %d, %s\n", status, body, (int)got, says ? says : "(nothing)");
    return same;
}

int main(void) {
    static const char failed[] = "That did not work. Look in FlowSynt";
    CHECK(is(200, "{\"result\":\"sent\"}", FB_SENT_TO_FLOWBOT, NULL), "sent");
    CHECK(is(200, "{\"result\":\"not_started\"}", FB_SENT_NOT_STARTED, "Look in FlowSynt"), "not started");
    CHECK(is(200, "{\"result\":\"nothing_heard\"}", FB_SENT_NOTHING_HEARD, "I heard nothing"), "nothing heard");
    CHECK(is(400, "{\"result\":\"bad_recording\"}", FB_SENT_BAD_RECORDING, "That did not work"), "a bad recording");
    CHECK(is(413, "", FB_SENT_BAD_RECORDING, "That did not work"), "413 is one too");
    CHECK(is(401, "{\"error\":\"This device is not paired.\"}", FB_SENT_NOT_PAIRED, "That did not work"), "not paired");
    CHECK(is(403, "{\"result\":\"off\"}", FB_SENT_OFF, "Speaking is off in FlowSynt"), "off");
    CHECK(is(409, "{\"result\":\"busy\"}", FB_SENT_BUSY, "Still writing down the last one"), "busy");
    CHECK(is(409, "{\"result\":\"stopped\"}", FB_SENT_STOPPED, "The FlowBot is stopped"), "stopped");
    CHECK(is(429, "{\"result\":\"limit\"}", FB_SENT_LIMIT, "Limit reached, try later"), "limit");
    CHECK(is(502, "{\"result\":\"failed\"}", FB_SENT_FAILED, failed), "failed");
    CHECK(is(503, "{\"result\":\"failed\"}", FB_SENT_FAILED, failed), "the time ran out");
    CHECK(is(200, "{\"result\":\"sent\",\"later\":1}", FB_SENT_TO_FLOWBOT, NULL), "a later field does not matter");

    static const struct { int status; const char *body; } others[] = {
        {404, "{\"error\":\"Not found\"}"}, {200, ""}, {200, "<html>"}, {200, "{\"result\":\"new\"}"},
        {200, "{\"result\":\"off\"}"}, {403, "{\"error\":\"blocked\"}"}, {403, "{\"result\":\"sent\"}"},
        {409, "{}"}, {429, "slow down"}, {500, "{\"result\":\"sent\"}"}, {301, ""}, {0, ""},
        {200, "{\"result\":\"a result that is much longer than any of ours\"}"},
    };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++)
        CHECK(is(others[i].status, others[i].body, FB_SENT_FAILED, failed), "anything else has failed, and keeps the key");

    CHECK(strcmp(fb_sent_text(FB_SENT_NO_ANSWER), "Look in FlowSynt") == 0, "no answer");
    CHECK(strcmp(fb_sent_text(FB_SENT_NOT_CONNECTED), "Not sent. Try again") == 0, "no connection");
    for (int sent = FB_SENT_NOT_STARTED; sent <= FB_SENT_NOT_CONNECTED; sent++)
        CHECK(strlen(fb_sent_text((fb_sent_t)sent)) < 40, "it fits on the screen");
    return finish("sent");
}
