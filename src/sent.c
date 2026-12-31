/* See include/flowbot/sent.h. */
#include "flowbot/sent.h"

#include <stddef.h>
#include <string.h>

#include "flowbot/json_min.h"
#include "flowbot/protocol.h"

static const struct {
    int status;
    const char *result;
    fb_sent_t sent;
} answers[] = {
    {200, "sent", FB_SENT_TO_FLOWBOT},
    {200, "not_started", FB_SENT_NOT_STARTED},
    {200, "nothing_heard", FB_SENT_NOTHING_HEARD},
    {400, "bad_recording", FB_SENT_BAD_RECORDING},
    {403, "off", FB_SENT_OFF},
    {409, "busy", FB_SENT_BUSY},
    {409, "stopped", FB_SENT_STOPPED},
    {429, "limit", FB_SENT_LIMIT},
};

fb_sent_t fb_sent_from_answer(int status, const char *body) {
    char result[24];
    if (status == FB_HTTP_NOT_PAIRED) return FB_SENT_NOT_PAIRED;
    if (status == 413) return FB_SENT_BAD_RECORDING;
    if (!fb_json_get(body, "result", result, sizeof(result))) return FB_SENT_FAILED;
    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++)
        if (answers[i].status == status && strcmp(answers[i].result, result) == 0)
            return answers[i].sent;
    return FB_SENT_FAILED;
}

const char *fb_sent_text(fb_sent_t sent) {
    switch (sent) {
    case FB_SENT_TO_FLOWBOT: return NULL;
    case FB_SENT_NOT_STARTED: return "Look in FlowSynt";
    case FB_SENT_NOTHING_HEARD: return "I heard nothing";
    case FB_SENT_OFF: return "Speaking is off in FlowSynt";
    case FB_SENT_BUSY: return "Still writing down the last one";
    case FB_SENT_STOPPED: return "The FlowBot is stopped";
    case FB_SENT_LIMIT: return "Limit reached, try later";
    case FB_SENT_BAD_RECORDING: return "That did not work";
    case FB_SENT_NOT_PAIRED: return "That did not work";
    case FB_SENT_NO_ANSWER: return "Look in FlowSynt";
    case FB_SENT_NOT_CONNECTED: return "Not sent. Try again";
    case FB_SENT_FAILED: break;
    }
    return "That did not work. Look in FlowSynt";
}
