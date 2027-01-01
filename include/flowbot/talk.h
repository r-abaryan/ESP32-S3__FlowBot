/*
 * The microphone button: hold it to speak and let go to send, or slide left and
 * let go to cancel. Sliding up locks it: it goes on without the finger, the
 * button becomes the one to send, and one to cancel appears at the left. Part
 * of the app (app.h), which says when it may be shown.
 */
#ifndef FLOWBOT_TALK_H
#define FLOWBOT_TALK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* In pixels. A finger needs about 7 mm, which is 39 of them on a 2.8 inch
 * screen. It is at the bottom right: the mouth is in the middle. */
#define FB_TALK_SIZE 56
#define FB_TALK_MARGIN 8
/* So far beside it still counts as pressing it. */
#define FB_TALK_NEAR 8
/* Sliding so far, up or to the left, means it. */
#define FB_TALK_SLIDE 60

#define FB_TALK_MAX_SECONDS 60
/* Shorter is a tap by someone who does not know yet that it is held. */
#define FB_TALK_TAP_MS 400
#define FB_TALK_HINT_MS 2500
/* A locked recording whose time is up waits so long for an answer. Nobody may
 * be there any more, so then it is erased and not sent. */
#define FB_TALK_ANSWER_MS 15000

typedef enum {
    FB_TALK_HIDDEN = 0,
    FB_TALK_READY,
    FB_TALK_LISTENING,
    FB_TALK_LEAVING, /* still recording, but letting go now cancels */
    FB_TALK_LOCKED,  /* recording without the finger */
    FB_TALK_ASKING,  /* the time is up: send or cancel? */
    FB_TALK_SENDING, /* one at a time: it cannot be pressed */
} fb_talk_look_t;

/* What the microphone has to do. */
typedef enum {
    FB_TALK_NOTHING = 0,
    FB_TALK_START, /* record, for at most fb_talk_t.limit_seconds */
    FB_TALK_SHORTEN, /* limit_seconds got less */
    FB_TALK_SEND,
    FB_TALK_CANCEL, /* stop and erase */
} fb_talk_command_t;

typedef struct {
    int x, y;             /* its centre */
    int cancel_x;         /* of the one to cancel, at the same height */
    uint32_t max_seconds; /* what FlowSynt allows now. 0: speaking is off */
    bool allowed;         /* the app shows the FlowBot, and it is not off */
    bool finger;          /* this touch belongs to the buttons */
    bool recording;       /* also while it waits for an answer */
    bool leaving, locked, asking;
    bool sending;
    fb_talk_command_t pressed; /* what lifting the finger here does, once locked */
    uint32_t limit_seconds; /* of this recording: never raised, but it can get less */
    uint32_t recorded_ms, asked_ms;
    uint32_t hint_ms; /* how much longer it says "Hold to speak" */
    float level;
    fb_talk_command_t command;
} fb_talk_t;

void fb_talk_place(fb_talk_t *talk, int screen_w, int screen_h);
/* What FlowSynt allows from now on, also for a recording that goes on. */
void fb_talk_limit(fb_talk_t *talk, uint32_t max_seconds);
/* Without permission, a recording that goes on is cancelled. */
void fb_talk_allow(fb_talk_t *talk, bool allowed);
/* True: the touch is the buttons', and nobody else's. While it is locked, all are. */
bool fb_talk_touch(fb_talk_t *talk, bool pressed, int x, int y);
void fb_talk_pass(fb_talk_t *talk, uint32_t dt_ms);
/* The recording is as long as it may be. */
void fb_talk_full(fb_talk_t *talk);
void fb_talk_failed(fb_talk_t *talk);
/* What was sent is done with, however it went. */
void fb_talk_sent(fb_talk_t *talk);

fb_talk_look_t fb_talk_look(const fb_talk_t *talk);
uint32_t fb_talk_seconds_left(const fb_talk_t *talk);
/* Each command is given once. */
fb_talk_command_t fb_talk_next(fb_talk_t *talk);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_TALK_H */
