/* Production ESP-IDF transport for fb_client_t (firmware-only).
 * HTTPS via esp_http_client with certificate verification, WSS via
 * esp_websocket_client. Kept strictly separate from the host transport
 * in simulator/host_transport.c (plain HTTP to the mock).
 *
 * GPT-sol P0-6/P1-10: inbound WS fragments are reassembled using
 * payload_len/payload_offset/fin before JSON parsing; oversized or
 * interleaved messages are rejected safely. Sends check mutex
 * acquisition and handle partial sends; connection lifecycle is
 * serialised by the same mutex. P1-16: plain http:// endpoints are
 * rejected in production builds unless FB_ALLOW_INSECURE_TRANSPORT is
 * defined at build time (mock/dev only). */
#ifndef FLOWBOT_FW_TRANSPORT_H
#define FLOWBOT_FW_TRANSPORT_H
#include "flowbot/device_client.h"
#include "flowbot/app.h"
#ifdef __cplusplus
extern "C" {
#endif

#define FB_FW_WS_MAX_MESSAGE (96 * 1024) /* bounded reassembly buffer */

typedef struct {
    char base_url[192];     /* https://host[:port] (no trailing slash) */
    void *ws;               /* esp_websocket_client_handle_t */
    void *ws_lock;          /* SemaphoreHandle_t (send + lifecycle serialisation) */
    fb_app_t *app;          /* event sink owner (inbound dispatch) */
    bool ws_connected;
    uint32_t rx_overflow;   /* WS messages dropped for size */
    uint32_t rx_fragments;  /* fragmented messages reassembled */
    uint32_t rx_incomplete; /* incomplete/interleaved messages rejected */
    uint32_t tx_partial;    /* sends that needed multiple chunks */
    /* Fragment reassembly state (WS task-owned) */
    char rx_buf[FB_FW_WS_MAX_MESSAGE];
    size_t rx_len;
    int rx_opcode;          /* test-harness visible fragment opcode */
    bool rx_in_progress;
} fb_fw_transport_t;

/* Build fb_client_transport_t callbacks bound to `t` (not started). */
void fb_fw_transport_init(fb_fw_transport_t *t, const char *base_url,
                          fb_app_t *app);
void fb_fw_transport_fill(fb_fw_transport_t *t, fb_client_transport_t *out);
/* Start/stop the WSS connection (Authorization: Bearer at handshake). */
bool fb_fw_ws_start(fb_fw_transport_t *t, const char *access_token);
void fb_fw_ws_stop(fb_fw_transport_t *t);
/* Feed one WS fragment (also used by host tests for the reassembly
 * logic against a stubbed client): fin=1 marks the last fragment. */
void fb_fw_ws_feed_fragment(fb_fw_transport_t *t, int opcode,
                            const uint8_t *data, size_t len, int fin);
/* Provisioning helpers implemented in provisioning_portal.c:
 * SoftAP + captive portal HTTP server on the AP netif. */
bool fb_fw_portal_start(void);
bool fb_fw_portal_window_open_impl(void);
void fb_fw_portal_stop(void);
/* Boot credential restore (encrypted NVS partition "fbcreds_cfg"). */
bool fb_fw_creds_load(char *device_id, size_t dcap, char *access, size_t acap,
                      char *refresh, size_t rcap);
void fb_fw_creds_wipe(void);
#ifdef __cplusplus
}
#endif
#endif
