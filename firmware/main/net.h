/*
 * The network side of the firmware: Wi-Fi, the setup page, pairing and the
 * connection to FlowSynt. One task (net.c) owns all of it. Everything else,
 * including the Wi-Fi, web page and WebSocket callbacks, only posts events.
 */
#ifndef FLOWBOT_FW_NET_H
#define FLOWBOT_FW_NET_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "flowbot/device_client.h"
#include "flowbot/provisioning.h"

#ifndef FB_BACKEND_URL
#define FB_BACKEND_URL "https://api.flowsynt.com"
#endif

typedef enum {
    FB_NET_WIFI_UP = 1,
    FB_NET_WIFI_DOWN,
    FB_NET_PAGE_SENT,   /* page: from the phone or the screen */
    FB_NET_WS_OPENED,   /* connection */
    FB_NET_WS_TEXT,     /* connection, text: the task frees it */
    FB_NET_WS_CLOSED,   /* connection, http_status, close_code */
    FB_NET_FACTORY_RESET, /* the owner asks to erase what the board saved */
    FB_NET_OPEN_SETUP,  /* the owner asks to set it up */
    FB_NET_IN_USE,      /* somebody is setting it up on the screen */
    FB_NET_SEARCH,      /* look for Wi-Fi */
    FB_NET_SEARCHED,    /* the radio has looked */
    FB_NET_OPEN_PAGE,   /* set it up with a phone instead */
    FB_NET_KEY_REFUSED, /* key_number: FlowSynt answered 401 to this key */
} fb_net_event_kind_t;

typedef struct {
    fb_net_event_kind_t kind;
    uint32_t connection; /* which one: events of an ended one are dropped */
    int http_status;
    int close_code;
    uint32_t key_number;
    char *text;
    struct {
        char ssid[FB_WIFI_SSID_MAX];
        char password[FB_WIFI_PASSWORD_MAX];
        char code[FB_CLIENT_CODE_MAX];
    } page;
} fb_net_event_t;

/* Starts the task. It sends fb_app_event_t to `app_events`. On a board that
 * cannot save it only says so. on_screen: it is set up on its own screen, and
 * the page for a phone opens only when asked for. */
void fb_net_start(QueueHandle_t app_events, bool on_screen);
/* False when the event could not be taken. Never waits long. */
bool fb_net_post(const fb_net_event_t *event);
/* Copies the present key, for any task. Returns its number, which another key
 * never has, or 0 when there is none. */
uint32_t fb_net_key(char key[FB_CLIENT_KEY_MAX]);

#endif
