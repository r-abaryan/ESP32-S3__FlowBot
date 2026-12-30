/*
 * The device's side of docs/API.md: pairing, the device's key, its one
 * connection and the messages on it.
 *
 * It has no socket, clock or task of its own. The platform gives it the
 * operations below, calls fb_client_step() regularly, and tells it what
 * happened on the connection. One task makes all calls.
 */
#ifndef FLOWBOT_DEVICE_CLIENT_H
#define FLOWBOT_DEVICE_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flowbot/face.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FB_CLIENT_ID_MAX 72
#define FB_CLIENT_KEY_MAX 128
#define FB_CLIENT_CODE_MAX 48
#define FB_CLIENT_LABEL_MAX 41  /* board, firmware: 40 characters */
#define FB_CLIENT_NAME_MAX 256
#define FB_CLIENT_TEXT_MAX 64
#define FB_CLIENT_PRESS_MAX 24  /* 8 hexadecimal digits, a dash, a count */
#define FB_CLIENT_MESSAGE_MAX 1024

typedef struct {
    /* POSTs JSON. True once an answer came, whatever its status. */
    bool (*post)(void *ctx, const char *url, const char *body, int *status,
                 char *answer, size_t answer_cap);
    /* Starts opening a WebSocket with the header "Authorization: Bearer
     * <key>". True: fb_client_opened or fb_client_closed follows. */
    bool (*open)(void *ctx, const char *url, const char *key);
    /* Ends the connection. Nothing more is told of it. */
    void (*close)(void *ctx);
    bool (*send)(void *ctx, const char *text);
    /* Keeps the key over a restart. NULL for both: forget it. */
    bool (*save_key)(void *ctx, const char *device_id, const char *key);
    uint32_t (*random)(void *ctx);
    void *ctx;
} fb_client_platform_t;

typedef enum {
    FB_LINK_UNPAIRED = 0, /* needs a code */
    FB_LINK_CONNECTING,   /* pairing, or connecting with its key */
    FB_LINK_ONLINE,
} fb_link_t;

/* Why a device is unpaired. */
typedef enum {
    FB_UNPAIRED_NEW = 0,
    FB_UNPAIRED_CODE_REFUSED,
    FB_UNPAIRED_TOO_MANY_CODES,
    FB_UNPAIRED_REMOVED,
} fb_unpaired_t;

typedef enum { FB_NOTICE_FINISHED, FB_NOTICE_PARTIAL, FB_NOTICE_FAILED } fb_notice_t;

typedef enum {
    FB_PRESS_STARTED,
    FB_PRESS_BUSY,
    FB_PRESS_STOPPED,
    FB_PRESS_WAIT, /* too soon after the last start */
    FB_PRESS_LIMIT,
    FB_PRESS_NO_TASK,
    FB_PRESS_FAILED, /* FlowSynt could not start it */
    FB_PRESS_RESULTS,
} fb_press_t;

typedef enum {
    FB_CLIENT_EV_LINK = 1, /* link, unpaired; online: text is the FlowBot's name */
    FB_CLIENT_EV_STATE,    /* state, text */
    FB_CLIENT_EV_NOTICE,   /* notice, text */
    FB_CLIENT_EV_PRESS,    /* press: what the button did */
} fb_client_event_kind_t;

typedef struct {
    fb_client_event_kind_t kind;
    fb_link_t link;
    fb_unpaired_t unpaired;
    fb_state_t state;
    fb_notice_t notice;
    fb_press_t press;
    char text[FB_CLIENT_NAME_MAX];
} fb_client_event_t;

typedef void (*fb_client_event_cb)(void *ctx, const fb_client_event_t *event);

typedef struct {
    fb_client_platform_t platform;
    fb_client_event_cb on_event;
    void *event_ctx;
    char base_url[128];
    char board[FB_CLIENT_LABEL_MAX];
    char firmware[FB_CLIENT_LABEL_MAX];
    int battery; /* percent, or -1 when not known */

    char device_id[FB_CLIENT_ID_MAX];
    char key[FB_CLIENT_KEY_MAX];
    char code[FB_CLIENT_CODE_MAX]; /* typed, not used yet */

    fb_link_t link;
    bool connection; /* opening or open */
    uint64_t online_since_ms;
    uint32_t failures; /* in a row: each doubles the wait */
    uint64_t retry_at_ms;
    uint32_t presses;
    char press[FB_CLIENT_PRESS_MAX]; /* the last one's ID, until its answer */

    /* For the diagnostics line. */
    uint32_t unreadable;    /* messages from FlowSynt that were none */
    uint32_t refused;       /* messages that FlowSynt did not take */
    uint32_t save_failures; /* the key is lost at the next restart */
} fb_client_t;

/* base_url: "https://host", without a path. */
void fb_client_init(fb_client_t *client, const char *base_url,
                    const char *board, const char *firmware,
                    const fb_client_platform_t *platform,
                    fb_client_event_cb on_event, void *event_ctx);
/* The key that save_key kept. */
void fb_client_restore(fb_client_t *client, const char *device_id,
                       const char *key);
/* The code the owner typed. The next step pairs with it. */
void fb_client_use_code(fb_client_t *client, const char *code);

/* Pairs or connects when it is time to. Call it while the network is up. */
void fb_client_step(fb_client_t *client, uint64_t now_ms);

/* What happened on the connection. */
void fb_client_opened(fb_client_t *client);
void fb_client_received(fb_client_t *client, const char *text, uint64_t now_ms);
/* It ended, or never opened. http_status: the answer to opening it, 0 when
 * there was none. close_code: from FlowSynt's close frame, or 0. */
void fb_client_closed(fb_client_t *client, int http_status, int close_code,
                      uint64_t now_ms);

/* The button. False when it could not be sent. */
bool fb_client_press(fb_client_t *client);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_DEVICE_CLIENT_H */
