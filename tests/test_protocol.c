/*
 * Host unit tests for the wire-protocol name contract (src/protocol.c).
 * protocol.h is the single vocabulary shared by firmware, simulator and
 * mock backend; a typo here desynchronises all three, so every name is
 * pinned against its literal wire string and the failure contract
 * (*out untouched, exact case-sensitive match) is asserted.
 */
#include <stdio.h>
#include <string.h>

#include "flowbot/protocol.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static void test_wire_names(void) {
    CHECK(strcmp(FB_MSG_HELLO, "hello") == 0, "FB_MSG_HELLO");
    CHECK(strcmp(FB_MSG_BUTTON, "button") == 0, "FB_MSG_BUTTON");
    CHECK(strcmp(FB_MSG_HELLO_ACK, "hello_ack") == 0, "FB_MSG_HELLO_ACK");
    CHECK(strcmp(FB_MSG_AGENT_STATE, "agent.state") == 0, "FB_MSG_AGENT_STATE");
    CHECK(strcmp(FB_MSG_NOTIFICATION, "notification") == 0, "FB_MSG_NOTIFICATION");
    CHECK(strcmp(FB_MSG_BUTTON_RESULT, "button.result") == 0, "FB_MSG_BUTTON_RESULT");
    CHECK(strcmp(FB_MSG_ERROR, "error") == 0, "FB_MSG_ERROR");
    CHECK(FB_PROTOCOL_VERSION == 1, "protocol version is 1");
}

static void test_state_round_trip(void) {
    static const char *names[FB_STATE_COUNT] = {
        "idle", "listening", "thinking", "speaking",
        "approval", "success", "error",
    };
    for (int i = 0; i < (int)FB_STATE_COUNT; i++) {
        CHECK(strcmp(fb_state_name((fb_state_t)i), names[i]) == 0,
              "fb_state_name literal");
        fb_state_t out = FB_STATE_ERROR;
        CHECK(fb_state_from_name(names[i], &out) && out == (fb_state_t)i,
              "fb_state_from_name round-trip");
        /* agent.state has only three of them (docs/API.md). */
        bool agent = i == FB_STATE_IDLE || i == FB_STATE_THINKING || i == FB_STATE_APPROVAL;
        fb_state_t aout = FB_STATE_ERROR;
        CHECK(fb_agent_state_from_name(names[i], &aout) == agent, "an agent state or not");
        CHECK(aout == (agent ? (fb_state_t)i : FB_STATE_ERROR), "and its face");
    }
}

static void test_name_rejection(void) {
    /* Unknown / malformed names: false, and *out left untouched. */
    static const char *bad[] = {
        "", "IDLE", "Idle", " idle", "idle ", "iden",
        "agent.idle", "unknown", "speaking\n", "0",
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        fb_state_t out = FB_STATE_THINKING;
        CHECK(!fb_state_from_name(bad[i], &out) && out == FB_STATE_THINKING,
              "bad state name rejected, out untouched");
        fb_state_t aout = FB_STATE_THINKING;
        CHECK(!fb_agent_state_from_name(bad[i], &aout) && aout == FB_STATE_THINKING,
              "bad agent state name rejected, out untouched");
    }
    CHECK(!fb_state_from_name(NULL, &(fb_state_t){0}), "NULL name rejected");
    CHECK(!fb_state_from_name("idle", NULL), "NULL out rejected");
    CHECK(!fb_agent_state_from_name(NULL, NULL), "NULL/NULL rejected");
    /* Repeated rejection does not poison later parses. */
    fb_state_t out;
    CHECK(fb_state_from_name("success", &out) && out == FB_STATE_SUCCESS,
          "parse works after rejections");
    /* Out-of-range enum has a defined name ("idle") so logs never crash. */
    CHECK(strcmp(fb_state_name((fb_state_t)999), "idle") == 0,
          "out-of-range state name falls back to idle");
    CHECK(strcmp(fb_state_name((fb_state_t)-1), "idle") == 0,
          "negative state name falls back to idle");
}

int main(void) {
    test_wire_names();
    test_state_round_trip();
    test_name_rejection();
    printf("protocol: %d checks, %d failures\n", checks, failures);
    if (failures == 0) printf("ALL PROTOCOL TESTS PASSED\n");
    return failures ? 1 : 0;
}
