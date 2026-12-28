/* Production ESP-IDF transport for fb_client_t (firmware-only).
 * HTTPS via esp_http_client with certificate verification, WSS via
 * esp_websocket_client. Kept strictly separate from the host transport
 * in simulator/host_transport.c (plain HTTP to the mock). */
#ifndef FLOWBOT_FW_TRANSPORT_H
#define FLOWBOT_FW_TRANSPORT_H
#include "flowbot/device_client.h"
#include "flowbot/app.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    char base_url[192];     /* https://host[:port] (no trailing slash) */
    void *ws;               /* esp_websocket_client_handle_t */
    void *ws_lock;          /* SemaphoreHandle_t (send serialisation) */
    fb_app_t *app;          /* event sink owner (inbound dispatch) */
    bool ws_connected;
    uint32_t rx_overflow;   /* WS payloads dropped for size */
} fb_fw_transport_t;
/* Build fb_client_transport_t callbacks bound to `t` (not started). */
void fb_fw_transport_init(fb_fw_transport_t *t, const char *base_url,
                          fb_app_t *app);
void fb_fw_transport_fill(fb_fw_transport_t *t, fb_client_transport_t *out);
/* Start/stop the WSS connection (Authorization: Bearer at handshake). */
bool fb_fw_ws_start(fb_fw_transport_t *t, const char *access_token);
void fb_fw_ws_stop(fb_fw_transport_t *t);
/* Provisioning helpers implemented in provisioning_portal.c:
 * SoftAP + captive portal HTTP server on the AP netif. */
bool fb_fw_portal_start(void);
void fb_fw_portal_stop(void);
/* Boot credential restore (NVS "fbcreds"). */
bool fb_fw_creds_load(char *device_id, size_t dcap, char *access, size_t acap,
                      char *refresh, size_t rcap);
void fb_fw_creds_wipe(void);
#ifdef __cplusplus
}
#endif
#endif
