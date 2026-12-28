/* Wi-Fi provisioning FSM unit tests. */
#include <stdio.h>
#include <string.h>

#include "flowbot/provisioning.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static bool drained_has(fb_prov_t *p, fb_prov_cmd_t want) {
    fb_prov_cmd_t c;
    bool found = false;
    while ((c = fb_prov_next_cmd(p)) != FB_PROV_CMD_NONE)
        if (c == want) found = true;
    return found;
}

int main(void) {
    fb_prov_t p;
    fb_prov_init(&p, false, NULL);
    CHECK(p.state == FB_PROV_UNPROVISIONED, "init unprovisioned");
    CHECK(fb_prov_handle(&p, FB_PROV_EV_BOOT_NO_CREDS, NULL, NULL, NULL) ==
              FB_PROV_AP_MODE,
          "no creds -> AP mode");
    CHECK(drained_has(&p, FB_PROV_CMD_START_AP), "AP start commanded");

    /* Portal submit with pairing code -> connecting (+save, stop AP). */
    CHECK(fb_prov_handle(&p, FB_PROV_EV_PORTAL_SUBMIT, "HomeNet", "secretpw",
                         "246810") == FB_PROV_CONNECTING,
          "submit -> connecting");
    CHECK(strcmp(p.ssid, "HomeNet") == 0 && p.have_pairing_code,
          "creds staged");
    {
        bool save = false, conn = false, stopap = false;
        fb_prov_cmd_t c2;
        while ((c2 = fb_prov_next_cmd(&p)) != FB_PROV_CMD_NONE) {
            if (c2 == FB_PROV_CMD_SAVE_CREDS) save = true;
            if (c2 == FB_PROV_CMD_CONNECT_STA) conn = true;
            if (c2 == FB_PROV_CMD_STOP_AP) stopap = true;
        }
        CHECK(save && conn && stopap, "save+stop-AP+connect commanded");
    }

    /* Wrong password: back to AP, attempts counted. */
    CHECK(fb_prov_handle(&p, FB_PROV_EV_STA_FAILED, NULL, NULL, NULL) ==
              FB_PROV_AP_MODE,
          "STA fail -> AP mode");
    CHECK(p.attempts == 1, "attempt counted");

    fb_prov_handle(&p, FB_PROV_EV_PORTAL_SUBMIT, "HomeNet", "rightpw",
                   "246810");
    (void)drained_has(&p, FB_PROV_CMD_START_AP);
    CHECK(fb_prov_handle(&p, FB_PROV_EV_STA_CONNECTED, NULL, NULL, NULL) ==
              FB_PROV_PAIRING,
          "connected + code -> pairing");
    CHECK(drained_has(&p, FB_PROV_CMD_START_PAIRING), "pairing commanded");
    CHECK(fb_prov_handle(&p, FB_PROV_EV_PAIR_OK, NULL, NULL, NULL) ==
              FB_PROV_ONLINE,
          "pair ok -> online");
    CHECK(p.pairing_code[0] == '\0' && !p.have_pairing_code,
          "single-use code wiped after pairing");
    CHECK(p.password[0] != '\0', "wifi password retained for reconnect");

    /* Disconnect while online: reconnect with stored creds. */
    CHECK(fb_prov_handle(&p, FB_PROV_EV_DISCONNECTED, NULL, NULL, NULL) ==
              FB_PROV_CONNECTING,
          "disconnect -> connecting");
    CHECK(drained_has(&p, FB_PROV_CMD_CONNECT_STA), "reconnect commanded");
    /* Reconnect without code -> CONNECTED (already paired). */
    CHECK(fb_prov_handle(&p, FB_PROV_EV_STA_CONNECTED, NULL, NULL, NULL) ==
              FB_PROV_CONNECTED,
          "reconnect -> connected (no code staged)");

    /* Repeated STA failures exhaust to ERROR. */
    fb_prov_t q;
    fb_prov_init(&q, true, "HomeNet");
    fb_prov_handle(&q, FB_PROV_EV_BOOT_WITH_CREDS, NULL, NULL, NULL);
    (void)drained_has(&q, FB_PROV_CMD_CONNECT_STA);
    for (int i = 0; i < FB_PROV_MAX_ATTEMPTS; i++) {
        fb_prov_handle(&q, FB_PROV_EV_STA_FAILED, NULL, NULL, NULL);
        if (q.state == FB_PROV_AP_MODE) {
            fb_prov_handle(&q, FB_PROV_EV_PORTAL_SUBMIT, "HomeNet", "bad",
                           NULL);
            (void)drained_has(&q, FB_PROV_CMD_START_AP);
        }
    }
    CHECK(q.state == FB_PROV_ERROR, "attempts exhausted -> error");

    /* Factory reset clears everything and reopens the portal. */
    fb_prov_handle(&p, FB_PROV_EV_RESET, NULL, NULL, NULL);
    CHECK(p.state == FB_PROV_AP_MODE && !p.have_creds && p.ssid[0] == '\0' &&
              p.password[0] == '\0',
          "reset clears creds");
    CHECK(drained_has(&p, FB_PROV_CMD_CLEAR_CREDS), "clear commanded");

    /* Bogus events are ignored, NULL safe. */
    fb_prov_handle(&p, FB_PROV_EV_STA_CONNECTED, NULL, NULL, NULL);
    CHECK(p.state == FB_PROV_AP_MODE, "stray connect in AP mode ignored");
    fb_prov_init(NULL, false, NULL);
    fb_prov_wipe_secrets(NULL);
    CHECK(fb_prov_next_cmd(NULL) == FB_PROV_CMD_NONE, "NULL next cmd none");
    CHECK(strcmp(fb_prov_state_name(FB_PROV_ONLINE), "online") == 0, "names");

    printf("provisioning: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
