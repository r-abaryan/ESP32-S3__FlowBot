/* Wi-Fi provisioning FSM — see include/flowbot/provisioning.h. */
#include "flowbot/provisioning.h"

#include <stdio.h>
#include <string.h>

static void copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void queue(fb_prov_t *p, fb_prov_cmd_t cmd) {
    if (p->pending_count < sizeof(p->pending_cmds) / sizeof(p->pending_cmds[0]))
        p->pending_cmds[p->pending_count++] = cmd;
}

void fb_prov_init(fb_prov_t *p, bool have_stored_creds,
                  const char *stored_ssid) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->state = FB_PROV_UNPROVISIONED;
    p->have_creds = have_stored_creds;
    if (stored_ssid) copy(p->ssid, sizeof(p->ssid), stored_ssid);
}

fb_prov_state_t fb_prov_handle(fb_prov_t *p, fb_prov_event_t ev,
                               const char *ssid, const char *password,
                               const char *pairing_code) {
    if (!p) return FB_PROV_UNPROVISIONED;
    switch (ev) {
        case FB_PROV_EV_BOOT_NO_CREDS:
            if (p->state == FB_PROV_UNPROVISIONED) {
                p->state = FB_PROV_AP_MODE;
                queue(p, FB_PROV_CMD_START_AP);
            }
            break;
        case FB_PROV_EV_BOOT_WITH_CREDS:
            if (p->state == FB_PROV_UNPROVISIONED) {
                p->state = FB_PROV_CONNECTING;
                queue(p, FB_PROV_CMD_CONNECT_STA);
            }
            break;
        case FB_PROV_EV_PORTAL_SUBMIT:
            if (p->state == FB_PROV_AP_MODE && ssid && ssid[0]) {
                copy(p->ssid, sizeof(p->ssid), ssid);
                copy(p->password, sizeof(p->password),
                     password ? password : "");
                bool has_code = pairing_code && pairing_code[0];
                if (has_code)
                    copy(p->pairing_code, sizeof(p->pairing_code),
                         pairing_code);
                p->have_pairing_code = has_code;
                /* attempts intentionally NOT reset here: repeated bad
                 * submissions must exhaust to ERROR. Reset happens on
                 * successful association. */
                p->state = FB_PROV_CONNECTING;
                queue(p, FB_PROV_CMD_SAVE_CREDS);
                queue(p, FB_PROV_CMD_STOP_AP);
                queue(p, FB_PROV_CMD_CONNECT_STA);
            }
            break;
        case FB_PROV_EV_STA_CONNECTED:
            if (p->state == FB_PROV_CONNECTING) {
                p->connects++;
                p->attempts = 0;
                p->have_creds = true;
                if (p->have_pairing_code) {
                    p->state = FB_PROV_PAIRING;
                    queue(p, FB_PROV_CMD_START_PAIRING);
                } else {
                    p->state = FB_PROV_CONNECTED;
                }
            }
            break;
        case FB_PROV_EV_STA_FAILED:
            if (p->state == FB_PROV_CONNECTING) {
                p->attempts++;
                if (p->attempts >= FB_PROV_MAX_ATTEMPTS) {
                    p->state = FB_PROV_ERROR;
                } else {
                    /* Back to portal: likely wrong password/SSID. */
                    p->state = FB_PROV_AP_MODE;
                    queue(p, FB_PROV_CMD_START_AP);
                }
            }
            break;
        case FB_PROV_EV_PAIR_OK:
            if (p->state == FB_PROV_PAIRING ||
                p->state == FB_PROV_CONNECTED) {
                p->state = FB_PROV_ONLINE;
                /* Pairing code is single-use: never retain it. */
                memset(p->pairing_code, 0, sizeof(p->pairing_code));
                p->have_pairing_code = false;
            }
            break;
        case FB_PROV_EV_PAIR_FAILED:
            if (p->state == FB_PROV_PAIRING) {
                /* Connected but unpaired: portal again for a new code. */
                p->state = FB_PROV_AP_MODE;
                queue(p, FB_PROV_CMD_START_AP);
            }
            break;
        case FB_PROV_EV_DISCONNECTED:
            if (p->state == FB_PROV_CONNECTED ||
                p->state == FB_PROV_ONLINE ||
                p->state == FB_PROV_PAIRING) {
                p->state = FB_PROV_CONNECTING;
                queue(p, FB_PROV_CMD_CONNECT_STA);
            }
            break;
        case FB_PROV_EV_RESET:
            memset(p->ssid, 0, sizeof(p->ssid));
            memset(p->password, 0, sizeof(p->password));
            memset(p->pairing_code, 0, sizeof(p->pairing_code));
            p->have_creds = false;
            p->have_pairing_code = false;
            p->attempts = 0;
            p->state = FB_PROV_AP_MODE;
            queue(p, FB_PROV_CMD_CLEAR_CREDS);
            queue(p, FB_PROV_CMD_START_AP);
            break;
    }
    return p->state;
}

fb_prov_cmd_t fb_prov_next_cmd(fb_prov_t *p) {
    if (!p || p->pending_count == 0) return FB_PROV_CMD_NONE;
    fb_prov_cmd_t c = p->pending_cmds[0];
    memmove(&p->pending_cmds[0], &p->pending_cmds[1],
            (p->pending_count - 1) * sizeof(p->pending_cmds[0]));
    p->pending_count--;
    return c;
}

const char *fb_prov_state_name(fb_prov_state_t s) {
    switch (s) {
        case FB_PROV_UNPROVISIONED: return "unprovisioned";
        case FB_PROV_AP_MODE: return "ap_mode";
        case FB_PROV_CONNECTING: return "connecting";
        case FB_PROV_CONNECTED: return "connected";
        case FB_PROV_PAIRING: return "pairing";
        case FB_PROV_ONLINE: return "online";
        case FB_PROV_ERROR: return "error";
        default: return "unknown";
    }
}

void fb_prov_wipe_secrets(fb_prov_t *p) {
    if (!p) return;
    memset(p->password, 0, sizeof(p->password));
    memset(p->pairing_code, 0, sizeof(p->pairing_code));
    p->have_pairing_code = false;
}
