/*
 * FlowBot <-> FlowSynt wire protocol, version 1 (see docs/API.md).
 *
 * This header is the shared contract between the device firmware, the
 * desktop simulator and the mock backend. It defines message-type names
 * and state names only; JSON encoding/decoding lives behind the
 * transport layer (HTTPS/WebSocket) on each platform.
 */
#ifndef FLOWBOT_PROTOCOL_H
#define FLOWBOT_PROTOCOL_H

#include <stdbool.h>

#include "flowbot/face.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FB_PROTOCOL_VERSION 1

/* Device -> server message types (WebSocket JSON, field "type"). */
#define FB_MSG_PING              "ping"
#define FB_MSG_VOICE_START       "voice.start"
#define FB_MSG_VOICE_AUDIO       "voice.audio"
#define FB_MSG_VOICE_END         "voice.end"
#define FB_MSG_APPROVAL_DECISION "approval.decision"

/* Server -> device message types. */
#define FB_MSG_HELLO_ACK          "hello_ack"
#define FB_MSG_PONG               "pong"
#define FB_MSG_VOICE_READY        "voice.ready"
#define FB_MSG_VOICE_TRANSCRIPT   "voice.transcript"
#define FB_MSG_AGENT_STATE        "agent.state"
#define FB_MSG_NOTIFICATION       "notification"
#define FB_MSG_APPROVAL_REQUEST   "approval.request"
#define FB_MSG_APPROVAL_DECIDED   "approval.decided"
#define FB_MSG_APPROVAL_RECEIVED  "approval.decision_received"
#define FB_MSG_ERROR              "error"

/* Parse a wire state name ("idle", "listening", ...). Returns false and
 * leaves *out untouched if the name is not a known state. */
bool fb_state_from_name(const char *name, fb_state_t *out);

/* Parse a voice/agent state name used by agent.state messages
 * ("thinking", "speaking", "success", "idle", ...). Same contract. */
bool fb_agent_state_from_name(const char *name, fb_state_t *out);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_PROTOCOL_H */
