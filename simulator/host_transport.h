/*
 * The network for flowbot/device_client.h on a computer: HTTP and the
 * WebSocket over POSIX sockets, encrypted with OpenSSL for https://. For
 * the simulator and the tests, never for the firmware.
 */
#ifndef FLOWBOT_HOST_TRANSPORT_H
#define FLOWBOT_HOST_TRANSPORT_H

#include <stdbool.h>
#include <stdint.h>

#include "flowbot/device_client.h"
#include "flowbot/ws_reasm.h"

typedef struct {
    int socket; /* -1: none */
    void *tls;  /* SSL *, or NULL on an unencrypted connection */
} fb_host_stream_t;

typedef struct {
    const char *key_file; /* NULL: the key is not kept */
    fb_host_stream_t stream;
    bool opening; /* fb_client_opened or fb_client_closed is still to be told */
    int http_status;
    uint64_t pinged_ms;
    uint64_t answered_ms;
    fb_ws_reasm_t message;
    char message_bytes[FB_WS_REASM_MAX];
    fb_client_t *client;
} fb_host_t;

void fb_host_init(fb_host_t *host, fb_client_t *client, const char *key_file);
fb_client_platform_t fb_host_platform(fb_host_t *host);
/* The key that was kept, if any. */
void fb_host_restore(fb_host_t *host);
/* Waits up to wait_ms for the connection and tells the client what came. */
void fb_host_poll(fb_host_t *host, int wait_ms);
uint64_t fb_host_now_ms(void);

#endif
