/*
 * HTTPS and the WebSocket, for flowbot/device_client.h (ESP-IDF 5.3).
 * Certificates are always checked against Espressif's bundle. An http://
 * address works only in a build with FB_ALLOW_INSECURE_TRANSPORT=1, for
 * tools/mock_backend.py on your own network.
 */
#ifndef FLOWBOT_FW_TRANSPORT_H
#define FLOWBOT_FW_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/sent.h"

bool fb_transport_post(void *ctx, const char *url, const char *key,
                       const char *body, int *status, char *answer, size_t answer_cap);
/* Sends a recording, once, with its age since started_us (esp_timer_get_time).
 * Waits for the answer, for up to two minutes. */
fb_sent_t fb_transport_voice(const char *url, const char *key, const void *wav,
                             size_t length, int64_t started_us);
bool fb_transport_open(void *ctx, const char *url, const char *key);
void fb_transport_close(void *ctx);
bool fb_transport_send(void *ctx, const char *text);
/* The number of the connection opened last, as in fb_net_event_t. */
uint32_t fb_transport_connection(void);
/* An event of this connection did not reach the network task, which then
 * ends the connection: the next one starts with the state as it is. */
bool fb_transport_lost(void);

#endif
