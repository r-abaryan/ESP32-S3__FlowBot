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

bool fb_transport_post(void *ctx, const char *url, const char *body,
                       int *status, char *answer, size_t answer_cap);
bool fb_transport_open(void *ctx, const char *url, const char *key);
void fb_transport_close(void *ctx);
bool fb_transport_send(void *ctx, const char *text);
/* The number of the connection opened last, as in fb_net_event_t. */
uint32_t fb_transport_connection(void);
/* A WebSocket event could not be given to the network task. The network
 * task ends that connection itself when it finds this set, so a lost
 * disconnect is never left to stale state. */
bool fb_transport_lost(void);

#endif
