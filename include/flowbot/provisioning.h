/*
 * When the device opens its Wi-Fi page, and which Wi-Fi it joins.
 *
 * It has no radio and no storage: the platform tells it what happened and
 * carries out the commands it gives. Pairing with FlowSynt is not its
 * concern (device_client.h).
 */
#ifndef FLOWBOT_PROVISIONING_H
#define FLOWBOT_PROVISIONING_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FB_WIFI_SSID_MAX 33     /* 32 bytes (IEEE 802.11) */
#define FB_WIFI_PASSWORD_MAX 65 /* 63 characters, or 64 hex digits (WPA2) */
/* The platform carries them out after each event, which gives two at most. */
#define FB_WIFI_COMMANDS_MAX 6

/* A Wi-Fi in reach. */
typedef struct {
    char ssid[FB_WIFI_SSID_MAX];
    int strength; /* dBm */
    bool open;    /* it has no password */
} fb_wifi_network_t;
#define FB_WIFI_NETWORKS_MAX 12

/* Puts one into the list: the strongest first, each name once. A name that
 * the screen cannot show is left out. */
void fb_wifi_add_network(fb_wifi_network_t *list, int *count, const char *ssid,
                         int strength, bool open);

typedef enum {
    FB_WIFI_SETUP = 0,  /* it is being set up: on its screen or its page */
    FB_WIFI_CONNECTING,
    FB_WIFI_CONNECTED,
} fb_wifi_state_t;

typedef enum {
    FB_WIFI_OPEN_SETUP = 1,
    FB_WIFI_CLOSE_SETUP,
    FB_WIFI_JOIN, /* `ssid` with `password` */
    FB_WIFI_SAVE, /* they worked: keep them over a restart */
} fb_wifi_command_t;

typedef struct {
    fb_wifi_state_t state;
    char ssid[FB_WIFI_SSID_MAX];
    char password[FB_WIFI_PASSWORD_MAX];
    /* The Wi-Fi that worked last, kept while a new one is tried, so a
     * refusal gives it back. Empty until one has worked. */
    char tried_ssid[FB_WIFI_SSID_MAX];
    char tried_password[FB_WIFI_PASSWORD_MAX];
    bool trying_new; /* ssid/password are new, not yet proven */
    bool proven;  /* this Wi-Fi has worked, so a failure means that it is away */
    bool refused; /* the Wi-Fi typed last did not work */
    int failures; /* of a Wi-Fi that is not proven */
    fb_wifi_command_t commands[FB_WIFI_COMMANDS_MAX];
    int command_count;
} fb_wifi_t;

/* ssid, password: what FB_WIFI_SAVE kept, or NULL for a new device. */
void fb_wifi_init(fb_wifi_t *wifi, const char *ssid, const char *password);
/* The page was sent. No ssid: keep the Wi-Fi it has, for a new code only.
 * False when it has none, or a value is too long. */
bool fb_wifi_submitted(fb_wifi_t *wifi, const char *ssid, const char *password);
void fb_wifi_up(fb_wifi_t *wifi);
/* The connection ended, or could not be made. */
void fb_wifi_down(fb_wifi_t *wifi);
/* The owner asks for the page, or the device needs a code. */
void fb_wifi_open_setup(fb_wifi_t *wifi);
/* Nobody used the page. It stays open on a device that has no Wi-Fi yet. */
void fb_wifi_leave_setup(fb_wifi_t *wifi);
/* The next command to carry out. False when there is none. */
bool fb_wifi_next_command(fb_wifi_t *wifi, fb_wifi_command_t *command);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_PROVISIONING_H */
