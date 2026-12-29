/*
 * Wi-Fi provisioning + device pairing state machine (hardware-free).
 *
 * Platform adapters (ESP-IDF SoftAP/STA, simulator) drive this FSM with
 * events and execute its commands (start AP, connect STA, save
 * credentials). The machine owns no radio and no storage: persistence
 * goes through callbacks, exactly like fb_client_t's credential store.
 *
 * Flow: UNPROVISIONED -> AP_MODE (user joins FlowBot-XXXX AP, submits
 * SSID/password + pairing code) -> CONNECTING -> CONNECTED ->
 * PAIRING (device client pairs) -> ONLINE. Fallbacks: bad credentials
 * -> AP_MODE (config portal again) with attempt counting; no stored
 * credentials at boot -> AP_MODE; stored credentials -> CONNECTING.
 */
#ifndef FLOWBOT_PROVISIONING_H
#define FLOWBOT_PROVISIONING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FB_PROV_SSID_MAX 64
#define FB_PROV_PASS_MAX 128
#define FB_PROV_CODE_MAX 64
#define FB_PROV_MAX_ATTEMPTS 5

typedef enum {
    FB_PROV_UNPROVISIONED = 0, /* nothing stored */
    FB_PROV_AP_MODE,            /* config portal open */
    FB_PROV_CONNECTING,         /* STA associating */
    FB_PROV_CONNECTED,          /* IP up, not yet paired/online */
    FB_PROV_PAIRING,            /* device pairing in progress */
    FB_PROV_ONLINE,             /* paired + connected */
    FB_PROV_ERROR,              /* gave up; inspect via reset */
} fb_prov_state_t;

typedef enum {
    FB_PROV_EV_BOOT_NO_CREDS = 1,
    FB_PROV_EV_BOOT_WITH_CREDS,
    FB_PROV_EV_PORTAL_SUBMIT,   /* ssid/password(/pairing_code) posted */
    FB_PROV_EV_STA_CONNECTED,
    FB_PROV_EV_STA_FAILED,      /* auth/timeout failure */
    FB_PROV_EV_PAIR_OK,
    FB_PROV_EV_PAIR_FAILED,
    FB_PROV_EV_DISCONNECTED,    /* lost association while connected */
    FB_PROV_EV_RESET,           /* factory reset request */
} fb_prov_event_t;

typedef enum {
    FB_PROV_CMD_NONE = 0,
    FB_PROV_CMD_START_AP,
    FB_PROV_CMD_STOP_AP,
    FB_PROV_CMD_CONNECT_STA,    /* use pending ssid/pass */
    FB_PROV_CMD_SAVE_CREDS,     /* persist pending ssid/pass (+code) */
    FB_PROV_CMD_CLEAR_CREDS,    /* wipe stored credentials */
    FB_PROV_CMD_START_PAIRING,  /* use pending pairing code */
} fb_prov_cmd_t;

typedef struct {
    fb_prov_state_t state;
    char ssid[FB_PROV_SSID_MAX];
    char password[FB_PROV_PASS_MAX];
    char pairing_code[FB_PROV_CODE_MAX];
    bool have_creds;
    bool have_pairing_code;
    uint32_t attempts;          /* consecutive STA failures */
    uint32_t connects;          /* successful associations */
    /* One-shot command queue (platform drains after each event). */
    fb_prov_cmd_t pending_cmds[8];
    size_t pending_count;
} fb_prov_t;

void fb_prov_init(fb_prov_t *p, bool have_stored_creds,
                  const char *stored_ssid);
/* Feed one event. `ssid/pass/code` apply to PORTAL_SUBMIT. Returns the
 * new state. Commands accumulate in pending_cmds for the platform. */
fb_prov_state_t fb_prov_handle(fb_prov_t *p, fb_prov_event_t ev,
                               const char *ssid, const char *password,
                               const char *pairing_code);
/* Drain one pending command (FIFO). FB_PROV_CMD_NONE when empty. */
fb_prov_cmd_t fb_prov_next_cmd(fb_prov_t *p);
const char *fb_prov_state_name(fb_prov_state_t s);
/* STA credentials are secrets: wipe password/code from RAM. */
void fb_prov_wipe_secrets(fb_prov_t *p);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_PROVISIONING_H */
