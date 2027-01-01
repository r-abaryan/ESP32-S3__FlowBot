/* What became of a recording: FlowSynt's answers to POST /api/devices/voice
 * (docs/API.md), and what the screen says about them. */
#ifndef FLOWBOT_SENT_H
#define FLOWBOT_SENT_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FB_SENT_TO_FLOWBOT = 0,
    FB_SENT_NOT_STARTED,
    FB_SENT_NOTHING_HEARD,
    FB_SENT_OFF,
    FB_SENT_BUSY,
    FB_SENT_STOPPED,
    FB_SENT_LIMIT,
    FB_SENT_BAD_RECORDING,
    FB_SENT_FAILED,     /* also any answer that is not one of these */
    FB_SENT_NOT_PAIRED, /* 401: the only one that ends the key */
    /* Without an answer: */
    FB_SENT_NO_ANSWER,     /* FlowSynt may have it */
    FB_SENT_NOT_CONNECTED, /* FlowSynt cannot have it */
} fb_sent_t;

fb_sent_t fb_sent_from_answer(int status, const char *body);
/* NULL when there is nothing to say: the FlowBot's own state shows it. */
const char *fb_sent_text(fb_sent_t sent);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_SENT_H */
