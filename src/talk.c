/* The microphone button - see include/flowbot/talk.h. */
#include "flowbot/talk.h"

static bool on(const fb_talk_t *talk, int centre_x, int x, int y) {
    int dx = x - centre_x, dy = y - talk->y, reach = FB_TALK_SIZE / 2 + FB_TALK_NEAR;
    return dx * dx + dy * dy <= reach * reach;
}

static void end(fb_talk_t *talk, fb_talk_command_t command) {
    talk->recording = talk->leaving = talk->locked = talk->asking = false;
    talk->level = 0.0f;
    talk->command = command;
    talk->sending = command == FB_TALK_SEND;
}

void fb_talk_place(fb_talk_t *talk, int screen_w, int screen_h) {
    talk->x = screen_w - FB_TALK_MARGIN - FB_TALK_SIZE / 2;
    talk->cancel_x = FB_TALK_MARGIN + FB_TALK_SIZE / 2;
    talk->y = screen_h - FB_TALK_MARGIN - FB_TALK_SIZE / 2;
}

void fb_talk_limit(fb_talk_t *talk, uint32_t max_seconds) {
    talk->max_seconds = max_seconds < FB_TALK_MAX_SECONDS ? max_seconds : FB_TALK_MAX_SECONDS;
    /* At 0 it is cancelled: fb_talk_allow. */
    if (!talk->recording || !max_seconds || max_seconds >= talk->limit_seconds) return;
    talk->limit_seconds = max_seconds;
    if (talk->command == FB_TALK_NOTHING) talk->command = FB_TALK_SHORTEN;
}

void fb_talk_allow(fb_talk_t *talk, bool allowed) {
    talk->allowed = allowed;
    if (allowed) return;
    talk->hint_ms = 0;
    if (talk->recording) end(talk, FB_TALK_CANCEL);
}

static void lifted(fb_talk_t *talk) {
    talk->finger = false;
    if (!talk->recording) return;
    if (talk->locked) {
        if (talk->pressed != FB_TALK_NOTHING) end(talk, talk->pressed);
        return;
    }
    bool tap = talk->recorded_ms < FB_TALK_TAP_MS;
    if (tap && !talk->leaving) talk->hint_ms = FB_TALK_HINT_MS;
    end(talk, tap || talk->leaving ? FB_TALK_CANCEL : FB_TALK_SEND);
}

static fb_talk_command_t button_at(const fb_talk_t *talk, int x, int y) {
    if (on(talk, talk->x, x, y)) return FB_TALK_SEND;
    return on(talk, talk->cancel_x, x, y) ? FB_TALK_CANCEL : FB_TALK_NOTHING;
}

static bool pressed_now(fb_talk_t *talk, int x, int y) {
    if (talk->locked) {
        talk->pressed = button_at(talk, x, y);
        talk->finger = true;
        return true;
    }
    if (!talk->allowed || !on(talk, talk->x, x, y)) return false;
    talk->finger = true;
    if (talk->sending) return true;
    talk->recording = true;
    talk->limit_seconds = talk->max_seconds;
    talk->recorded_ms = talk->hint_ms = 0;
    talk->command = FB_TALK_START;
    return true;
}

static void slid(fb_talk_t *talk, int x, int y) {
    int left = talk->x - x, up = talk->y - y;
    if (talk->locked) {
        /* Sliding off a button is no press, nor is the finger that locked it. */
        if (talk->pressed != button_at(talk, x, y)) talk->pressed = FB_TALK_NOTHING;
        return;
    }
    talk->locked = up >= FB_TALK_SLIDE && up > left;
    talk->leaving = !talk->locked && left >= FB_TALK_SLIDE;
    talk->pressed = FB_TALK_NOTHING;
}

bool fb_talk_touch(fb_talk_t *talk, bool pressed, int x, int y) {
    if (!talk->finger) return pressed && pressed_now(talk, x, y);
    if (!pressed) lifted(talk);
    else if (talk->recording) slid(talk, x, y);
    return true;
}

void fb_talk_pass(fb_talk_t *talk, uint32_t dt_ms) {
    if (talk->asking) {
        talk->asked_ms += dt_ms;
        if (talk->asked_ms >= FB_TALK_ANSWER_MS) end(talk, FB_TALK_CANCEL);
    } else if (talk->recording) {
        talk->recorded_ms += dt_ms;
    }
    talk->hint_ms -= dt_ms < talk->hint_ms ? dt_ms : talk->hint_ms;
}

void fb_talk_full(fb_talk_t *talk) {
    if (!talk->recording) return;
    if (!talk->locked) {
        end(talk, talk->leaving ? FB_TALK_CANCEL : FB_TALK_SEND);
        return;
    }
    talk->asking = true;
    talk->asked_ms = 0;
}

void fb_talk_failed(fb_talk_t *talk) {
    if (talk->recording) end(talk, FB_TALK_CANCEL);
}

void fb_talk_sent(fb_talk_t *talk) { talk->sending = false; }

fb_talk_look_t fb_talk_look(const fb_talk_t *talk) {
    if (!talk->allowed) return FB_TALK_HIDDEN;
    if (talk->sending) return FB_TALK_SENDING;
    if (!talk->recording) return FB_TALK_READY;
    if (talk->asking) return FB_TALK_ASKING;
    if (talk->locked) return FB_TALK_LOCKED;
    return talk->leaving ? FB_TALK_LEAVING : FB_TALK_LISTENING;
}

uint32_t fb_talk_seconds_left(const fb_talk_t *talk) {
    uint32_t limit_ms = talk->limit_seconds * 1000;
    return talk->recorded_ms < limit_ms ? (limit_ms - talk->recorded_ms + 999) / 1000 : 0;
}

fb_talk_command_t fb_talk_next(fb_talk_t *talk) {
    fb_talk_command_t command = talk->command;
    talk->command = FB_TALK_NOTHING;
    return command;
}
