/* Host (POSIX) transport for fb_client_t — used by host tests and the
 * simulator's --connect mode. Plain HTTP over TCP to the mock backend;
 * the ESP32-S3 build uses esp_http_client/esp_websocket_client instead.
 * Not linked into firmware. */
#ifndef FLOWBOT_HOST_TRANSPORT_H
#define FLOWBOT_HOST_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "flowbot/device_client.h"

typedef struct {
    char host[128];
    int port;
    bool connected;
    /* captured outbound WS frames (test inspection) */
    char last_ws[4096];
    int ws_frames;
} fb_host_transport_t;

/* Parse "http://host[:port]" from base_url and initialise ctx. */
void fb_host_transport_init(fb_host_transport_t *t, const char *base_url);
void fb_host_transport_fill(fb_host_transport_t *t,
                            fb_client_transport_t *out);
/* Test creds store: remembers last saved credentials in memory. */
extern char fb_test_store_device[FB_CLIENT_ID_MAX];
extern char fb_test_store_access[FB_CLIENT_TOKEN_MAX];
extern char fb_test_store_refresh[FB_CLIENT_TOKEN_MAX];
extern int fb_test_store_saves;
extern int fb_test_store_clears;
void fb_test_creds_reset(void);

#endif
