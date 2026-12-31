/*
 * The network side of the firmware: Wi-Fi, the setup page, pairing and the
 * connection to FlowSynt. One task (net.c) owns all of it. Everything else,
 * including the Wi-Fi, web page and WebSocket callbacks, only posts events.
 */
#ifndef FLOWBOT_FW_NET_H
#define FLOWBOT_FW_NET_H

#include <stdbool.h>
#include <stdint.h>

/* How long the board waits for the owner's touch before the web consent
 * alone is left unanswered. */
#define FB_NET_KEY_WAIT_MS 30000

/* A factory reset is a hold this long, then act at once, after which the
 * board restarts into the setup page with nothing saved. */
#define FB_NET_FACTORY_RESET_HOLD_MS 10000

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "flowbot/device_client.h"
#include "flowbot/provisioning.h"

typedef enum {
    FB_NET_WIFI_UP = 1,
    FB_NET_WIFI_DOWN,
    FB_NET_PAGE_SENT,   /* page */
    FB_NET_WS_OPENED,   /* connection */
    FB_NET_WS_TEXT,     /* connection, text: the task frees it */
    FB_NET_WS_CLOSED,   /* connection, http_status, close_code */
    FB_NET_CONFIRM_KEY, /* the owner held the screen for the key's sake */
    FB_NET_FACTORY_RESET, /* the owner asks to forget this board's secrets */
    FB_NET_OPEN_SETUP,  /* the owner asks for the setup page */
} fb_net_event_kind_t;

typedef struct {
    fb_net_event_kind_t kind;
    uint32_t connection; /* which one: events of an ended one are dropped */
    int http_status;
    int close_code;
    char *text;
    struct {
        char ssid[FB_WIFI_SSID_MAX];
        char password[FB_WIFI_PASSWORD_MAX];
        char code[FB_CLIENT_CODE_MAX];
    } page;
} fb_net_event_t;

/* Starts the task. It sends fb_app_event_t to `app_events`. On a board that
 * cannot save safely it only says so. ask_confirm: tells whoever owns the
 * screen that a touch is needed before the chip's key may be made; the
 * answer comes back as FB_NET_CONFIRM_KEY. NULL in the standard build,
 * where no key is ever made. */
void fb_net_start(QueueHandle_t app_events,
                  void (*ask_confirm)(void *ctx), void *confirm_ctx);
/* False when the event could not be taken. Never waits long. */
bool fb_net_post(const fb_net_event_t *event);

#endif
