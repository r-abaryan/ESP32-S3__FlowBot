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

/* A Wi-Fi that did not work gives its place back to the one that worked
 * before it, if there is one. */
static void give_back(fb_wifi_t *wifi) {
    if (!wifi->trying_new) return;
    strcpy(wifi->ssid, wifi->tried_ssid);
    strcpy(wifi->password, wifi->tried_password);
    wifi->tried_ssid[0] = '\0';
    wifi->tried_password[0] = '\0';
    wifi->trying_new = false;
    wifi->proven = true;
    wifi->failures = 0;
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
    } else if (!wifi->ssid[0]) {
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
        give_back(wifi);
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
    /* Opened while a new Wi-Fi was still being tried: back to the old one. */
    give_back(wifi);
    if (wifi->state != FB_WIFI_SETUP || !wifi->proven) return;
    wifi->refused = false;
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

/* -- The Wi-Fi in reach -- */

/* The font has no other letters, and anyone near may have chosen the name. */
static bool can_be_shown(const char *text) {
    if (!text[0] || strlen(text) >= FB_WIFI_SSID_MAX) return false;
    for (; *text; text++)
        if (*text < ' ' || *text > '~') return false;
    return true;
}

void fb_wifi_add_network(fb_wifi_network_t *list, int *count, const char *ssid,
                         int strength, bool open) {
    if (!can_be_shown(ssid)) return;
    for (int i = 0; i < *count; i++) {
        if (strcmp(list[i].ssid, ssid) != 0) continue;
        if (list[i].strength >= strength) return;
        memmove(&list[i], &list[i + 1], (size_t)(*count - i - 1) * sizeof(list[0]));
        (*count)--;
        break;
    }
    int at = 0;
    while (at < *count && list[at].strength >= strength) at++;
    if (at == FB_WIFI_NETWORKS_MAX) return;
    if (*count == FB_WIFI_NETWORKS_MAX) (*count)--;
    memmove(&list[at + 1], &list[at], (size_t)(*count - at) * sizeof(list[0]));
    strcpy(list[at].ssid, ssid);
    list[at].strength = strength;
    list[at].open = open;
    (*count)++;
}
