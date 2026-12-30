/*
 * The names of the messages between a device and FlowSynt, version 1
 * (docs/API.md). Encoding and decoding live in device_client.c.
 */
#ifndef FLOWBOT_PROTOCOL_H
#define FLOWBOT_PROTOCOL_H

#include <stdbool.h>

#include "flowbot/face.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FB_PROTOCOL_VERSION 1

#define FB_PATH_PAIR    "/api/devices/pair"
#define FB_PATH_CONNECT "/api/devices/connect"

/* From the device. */
#define FB_MSG_HELLO         "hello"
#define FB_MSG_BUTTON        "button"

/* From FlowSynt. */
#define FB_MSG_HELLO_ACK     "hello_ack"
#define FB_MSG_AGENT_STATE   "agent.state"
#define FB_MSG_NOTIFICATION  "notification"
#define FB_MSG_BUTTON_RESULT "button.result"
#define FB_MSG_ERROR         "error"

/* The owner removed the device: it forgets its key. */
#define FB_HTTP_NOT_PAIRED 401
#define FB_CLOSE_REMOVED   4401

/* The name of any face ("idle", "listening", ...). False, with *out left
 * alone, for any other name. */
bool fb_state_from_name(const char *name, fb_state_t *out);

/* The state in an agent.state message: "thinking", "approval" or "idle". */
bool fb_agent_state_from_name(const char *name, fb_state_t *out);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_PROTOCOL_H */
