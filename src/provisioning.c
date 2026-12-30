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
    command(wifi, FB_WIFI_SAVE);
}

void fb_wifi_down(fb_wifi_t *wifi) {
    if (wifi->state == FB_WIFI_SETUP) return;
    if (!wifi->proven && ++wifi->failures >= TRIES_OF_NEW_WIFI) {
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
