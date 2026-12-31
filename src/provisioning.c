/* When to open the Wi-Fi page and which Wi-Fi to join - see
 * include/flowbot/provisioning.h. */
#include "flowbot/provisioning.h"

#include <string.h>

/* A right password can fail once or twice. Espressif's own example tries
 * five times too. */
#define TRIES_OF_NEW_WIFI 5

static void command(fb_wifi_t *wifi, fb_wifi_command_t next) {
    int count = wifi->command_count;
    if (count > 0 && wifi->commands[count - 1] == next) return;
    if (count == FB_WIFI_COMMANDS_MAX) return;
    wifi->commands[wifi->command_count++] = next;
}

static void join(fb_wifi_t *wifi) {
    wifi->state = FB_WIFI_CONNECTING;
    command(wifi, FB_WIFI_JOIN);
}

/* A Wi-Fi that did not work: its place is taken by the one that worked
 * before it, and that one is joined again. Without one there is nothing
 * to give back, and the page stays open. */
static void give_back(fb_wifi_t *wifi) {
    if (!wifi->trying_new || !wifi->tried_ssid[0]) return;
    strcpy(wifi->ssid, wifi->tried_ssid);
    strcpy(wifi->password, wifi->tried_password);
    wifi->tried_ssid[0] = '\0';
    wifi->tried_password[0] = '\0';
    wifi->trying_new = false;
    wifi->proven = true;
    wifi->failures = 0;
    wifi->refused = false;
}

void fb_wifi_init(fb_wifi_t *wifi, const char *ssid, const char *password) {
    memset(wifi, 0, sizeof(*wifi));
    if (!ssid || !ssid[0]) {
        command(wifi, FB_WIFI_OPEN_SETUP);
        return;
    }
    strncpy(wifi->ssid, ssid, sizeof(wifi->ssid) - 1);
    strncpy(wifi->password, password, sizeof(wifi->password) - 1);
    wifi->proven = true;
    join(wifi);
}

bool fb_wifi_submitted(fb_wifi_t *wifi, const char *ssid, const char *password) {
    if (wifi->state != FB_WIFI_SETUP) return false;
    if (strlen(ssid) >= sizeof(wifi->ssid) ||
        strlen(password) >= sizeof(wifi->password))
        return false;
    if (ssid[0]) {
        /* The Wi-Fi that worked is kept aside until its replacement does:
         * a wrong new password must not lose a connection that worked. */
        if (!wifi->trying_new && wifi->proven && wifi->ssid[0] &&
            (strcmp(wifi->ssid, ssid) != 0 || strcmp(wifi->password, password) != 0)) {
            strcpy(wifi->tried_ssid, wifi->ssid);
            strcpy(wifi->tried_password, wifi->password);
            wifi->trying_new = true;
        }
        strcpy(wifi->ssid, ssid);
        strcpy(wifi->password, password);
        wifi->proven = false;
    } else if (!wifi->ssid[0] || wifi->trying_new) {
        return false;
    }
    wifi->failures = 0;
    wifi->refused = false;
    command(wifi, FB_WIFI_CLOSE_SETUP);
    join(wifi);
    return true;
}

void fb_wifi_up(fb_wifi_t *wifi) {
    if (wifi->state != FB_WIFI_CONNECTING) return;
    wifi->state = FB_WIFI_CONNECTED;
    if (wifi->proven) return;
    wifi->proven = true;
    wifi->trying_new = false;
    wifi->tried_ssid[0] = '\0';
    wifi->tried_password[0] = '\0';
    command(wifi, FB_WIFI_SAVE);
}

void fb_wifi_down(fb_wifi_t *wifi) {
    if (wifi->state == FB_WIFI_SETUP) return;
    if (!wifi->proven && ++wifi->failures >= TRIES_OF_NEW_WIFI) {
        if (wifi->trying_new && wifi->tried_ssid[0]) {
            /* The new Wi-Fi was refused: go back to the one that worked,
             * behind the page, and say so there. The page then closes
             * unused, and the old Wi-Fi is joined. */
            wifi->refused = true;
            fb_wifi_open_setup(wifi);
            give_back(wifi);
            /* The page was closing; open it again, so it can say why and
             * be left correctly. */
            wifi->state = FB_WIFI_SETUP;
            command(wifi, FB_WIFI_OPEN_SETUP);
            return;
        }
        wifi->refused = true;
        fb_wifi_open_setup(wifi);
        return;
    }
    /* A Wi-Fi that has worked is waited for, however long it is away. */
    join(wifi);
}

void fb_wifi_open_setup(fb_wifi_t *wifi) {
    if (wifi->state == FB_WIFI_SETUP) return;
    wifi->state = FB_WIFI_SETUP;
    command(wifi, FB_WIFI_OPEN_SETUP);
}

void fb_wifi_leave_setup(fb_wifi_t *wifi) {
    /* Left half-tried, behind a refusal: the Wi-Fi that worked comes back
     * too, not only its page closing. */
    if (wifi->trying_new) give_back(wifi);
    if (wifi->state != FB_WIFI_SETUP || !wifi->proven) return;
    command(wifi, FB_WIFI_CLOSE_SETUP);
    join(wifi);
}

bool fb_wifi_next_command(fb_wifi_t *wifi, fb_wifi_command_t *next) {
    if (wifi->command_count == 0) return false;
    *next = wifi->commands[0];
    wifi->command_count--;
    memmove(wifi->commands, wifi->commands + 1,
            (size_t)wifi->command_count * sizeof(wifi->commands[0]));
    return true;
}
