/* The device's side of docs/API.md - see include/flowbot/device_client.h. */
#include "flowbot/device_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/json_min.h"
#include "flowbot/protocol.h"

/* The wait before trying again: half a second, doubling up to half a minute. */
#define RETRY_FIRST_MS 500u
#define RETRY_LONGEST_MS 30000u
/* How long to wait for hello_ack after the hello. FlowSynt answers at once,
 * so a connection that stays silent this long is ended and tried again. */
#define HELLO_TIMEOUT_MS 10000u

static void copy_text(char *to, size_t cap, const char *from) {
    size_t length = strlen(from);
    if (length >= cap) length = cap - 1;
    memcpy(to, from, length);
    to[length] = '\0';
}

/* -- Writing JSON -- */

/* `text` as the inside of a JSON string. False when it does not fit. */
static bool escape(const char *text, char *out, size_t cap) {
    size_t used = 0;
    for (; *text; text++) {
        unsigned char c = (unsigned char)*text;
        char piece[8];
        if (c == '"' || c == '\\')
            snprintf(piece, sizeof(piece), "\\%c", c);
        else if (c < 0x20)
            snprintf(piece, sizeof(piece), "\\u%04x", c);
        else
            snprintf(piece, sizeof(piece), "%c", c);
        size_t length = strlen(piece);
        if (used + length >= cap) return false;
        memcpy(out + used, piece, length);
        used += length;
    }
    out[used] = '\0';
    return true;
}

/* -- Telling the app -- */

static void tell(fb_client_t *client, const fb_client_event_t *event) {
    if (client->on_event) client->on_event(client->event_ctx, event);
}

static void tell_link(fb_client_t *client, fb_link_t link,
                      fb_unpaired_t unpaired, const char *name) {
    client->link = link;
    fb_client_event_t event = {.kind = FB_CLIENT_EV_LINK, .link = link,
                               .unpaired = unpaired};
    copy_text(event.text, sizeof(event.text), name);
    tell(client, &event);
}

/* -- Trying again -- */

static void wait_before_retry(fb_client_t *client, uint64_t now_ms) {
    uint32_t longest = RETRY_FIRST_MS << (client->failures < 6 ? client->failures : 6);
    if (longest > RETRY_LONGEST_MS) longest = RETRY_LONGEST_MS;
    client->failures++;
    /* The second half is random: devices cut off together come back apart. */
    uint32_t half = longest / 2;
    client->retry_at_ms = now_ms + half +
        client->platform.random(client->platform.ctx) % (half + 1);
}

static void retry_now(fb_client_t *client) {
    client->failures = 0;
    client->retry_at_ms = 0;
}

/* -- The key -- */

static void save_key(fb_client_t *client) {
    bool paired = client->key[0] != '\0';
    if (!client->platform.save_key(client->platform.ctx,
                                   paired ? client->device_id : NULL,
                                   paired ? client->key : NULL))
        client->save_failures++;
}

static void forget_key(fb_client_t *client) {
    memset(client->key, 0, sizeof(client->key));
    client->device_id[0] = '\0';
    save_key(client);
}

/* -- Pairing -- */

static void code_refused(fb_client_t *client, fb_unpaired_t reason) {
    client->code[0] = '\0';
    retry_now(client);
    /* A refused code does not cost a paired device its key. */
    tell_link(client, client->key[0] ? FB_LINK_CONNECTING : FB_LINK_UNPAIRED,
              reason, "");
}

static bool take_key(fb_client_t *client, const char *answer) {
    char device_id[FB_CLIENT_ID_MAX], key[FB_CLIENT_KEY_MAX];
    if (!fb_json_get(answer, "device_id", device_id, sizeof(device_id)) ||
        !fb_json_get(answer, "key", key, sizeof(key)))
        return false;
    copy_text(client->device_id, sizeof(client->device_id), device_id);
    copy_text(client->key, sizeof(client->key), key);
    save_key(client);
    return true;
}

static void pair(fb_client_t *client, uint64_t now_ms) {
    /* Pairing replaces the FlowBot's device. If that is this one, its old
     * connection is closed as removed, which must not end the new key. */
    if (client->connection) {
        client->platform.close(client->platform.ctx);
        client->connection = false;
        client->hello_sent = false;
        tell_link(client, FB_LINK_CONNECTING, FB_UNPAIRED_NEW, "");
    }

    char url[192], code[FB_CLIENT_CODE_MAX * 6], body[512];
    if (!escape(client->code, code, sizeof(code))) {
        code_refused(client, FB_UNPAIRED_CODE_REFUSED);
        return;
    }
    snprintf(url, sizeof(url), "%s" FB_PATH_PAIR, client->base_url);
    snprintf(body, sizeof(body),
             "{\"code\":\"%s\",\"board\":\"%s\",\"firmware\":\"%s\"}",
             code, client->board, client->firmware);

    /* The key it has tells FlowSynt which device moves. It stays until the
     * new one is here: a refused code changes nothing. */
    const char *key = client->key[0] ? client->key : NULL;
    int status = 0;
    char answer[FB_CLIENT_MESSAGE_MAX] = "";
    if (!client->platform.post(client->platform.ctx, url, key, body, &status,
                               answer, sizeof(answer)))
        status = 0;
    switch (status) {
    case 201:
        client->code[0] = '\0';
        if (!take_key(client, answer)) {
            code_refused(client, FB_UNPAIRED_CODE_REFUSED);
            return;
        }
        retry_now(client);
        return;
    case 400:
    case 404:
        code_refused(client, FB_UNPAIRED_CODE_REFUSED);
        return;
    case 429:
        code_refused(client, FB_UNPAIRED_TOO_MANY_CODES);
        return;
    default:
        wait_before_retry(client, now_ms);
    }
}

/* -- The connection -- */

static void connect(fb_client_t *client, uint64_t now_ms) {
    /* "https://host" becomes "wss://host", "http://host" becomes "ws://host". */
    char url[192];
    snprintf(url, sizeof(url), "ws%s" FB_PATH_CONNECT, client->base_url + strlen("http"));
    client->hello_sent = false;
    client->connection = client->platform.open(client->platform.ctx, url, client->key);
    if (!client->connection) wait_before_retry(client, now_ms);
}

/* The hello could not go out, or its answer never came: end it and try
 * again, as fb_client_closed() would. The close tells nobody anything
 * more, so the link and its failures are settled here. */
static void hello_failed(fb_client_t *client, uint64_t now_ms) {
    client->hello_sent = false;
    if (client->connection) {
        client->connection = false;
        client->platform.close(client->platform.ctx);
    }
    wait_before_retry(client, now_ms);
    tell_link(client, client->key[0] ? FB_LINK_CONNECTING : FB_LINK_UNPAIRED,
              FB_UNPAIRED_NEW, "");
}

void fb_client_step(fb_client_t *client, uint64_t now_ms) {
    if (now_ms < client->retry_at_ms) return;
    if (client->code[0])
        pair(client, now_ms);
    else if (client->key[0] && !client->connection)
        connect(client, now_ms);
    else if (client->hello_sent && client->link != FB_LINK_ONLINE &&
             now_ms - client->hello_at_ms >= HELLO_TIMEOUT_MS)
        /* online_since_ms is the hello_ack's time, so the link test keeps
         * a late answer's client from re-closing a good connection. */
        hello_failed(client, now_ms);
}

void fb_client_opened(fb_client_t *client, uint64_t now_ms) {
    char battery[12] = "null", hello[256];
    if (client->battery >= 0)
        snprintf(battery, sizeof(battery), "%d", client->battery);
    snprintf(hello, sizeof(hello),
             "{\"v\":1,\"type\":\"" FB_MSG_HELLO "\",\"board\":\"%s\","
             "\"firmware\":\"%s\",\"battery\":%s}",
             client->board, client->firmware, battery);
    if (!client->connection || !client->platform.send(client->platform.ctx, hello)) {
        hello_failed(client, now_ms);
        return;
    }
    client->hello_sent = true;
    client->hello_at_ms = now_ms;
}

static void removed(fb_client_t *client) {
    forget_key(client);
    retry_now(client);
    tell_link(client, FB_LINK_UNPAIRED, FB_UNPAIRED_REMOVED, "");
}

void fb_client_key_refused(fb_client_t *client) {
    if (!client->key[0]) return;
    if (client->connection) client->platform.close(client->platform.ctx);
    client->connection = false;
    client->hello_sent = false;
    removed(client);
}

void fb_client_closed(fb_client_t *client, int http_status, int close_code,
                      uint64_t now_ms) {
    if (!client->connection) return;
    client->connection = false;
    client->hello_sent = false;
    if (http_status == FB_HTTP_NOT_PAIRED || close_code == FB_CLOSE_REMOVED) {
        removed(client);
        return;
    }
    /* Only a connection that lasted counts as good: otherwise one that is
     * closed as soon as it opens would be tried without a pause. */
    if (client->link == FB_LINK_ONLINE &&
        now_ms - client->online_since_ms >= RETRY_LONGEST_MS)
        client->failures = 0;
    wait_before_retry(client, now_ms);
    tell_link(client, FB_LINK_CONNECTING, FB_UNPAIRED_NEW, "");
}

/* -- Messages from FlowSynt. What this version does not know is ignored. -- */

/* The place of `name` in `names`, or -1. */
static int place_of(const char *name, const char *const names[], int count) {
    for (int i = 0; i < count; i++)
        if (strcmp(name, names[i]) == 0) return i;
    return -1;
}

static void received_state(fb_client_t *client, const char *message) {
    fb_client_event_t event = {.kind = FB_CLIENT_EV_STATE};
    char state[16];
    if (!fb_json_get(message, "state", state, sizeof(state)) ||
        !fb_agent_state_from_name(state, &event.state) ||
        !fb_json_get(message, "text", event.text, FB_CLIENT_TEXT_MAX))
        return;
    tell(client, &event);
}

static void received_notice(fb_client_t *client, const char *message) {
    static const char *const kinds[] = {
        [FB_NOTICE_FINISHED] = "finished",
        [FB_NOTICE_PARTIAL] = "partial",
        [FB_NOTICE_FAILED] = "failed",
    };
    fb_client_event_t event = {.kind = FB_CLIENT_EV_NOTICE};
    char kind[16];
    if (!fb_json_get(message, "kind", kind, sizeof(kind)) ||
        !fb_json_get(message, "text", event.text, FB_CLIENT_TEXT_MAX))
        return;
    int place = place_of(kind, kinds, 3);
    if (place < 0) return;
    event.notice = (fb_notice_t)place;
    tell(client, &event);
}

static void received_voice(fb_client_t *client, const char *message) {
    char seconds[8];
    if (client->link != FB_LINK_ONLINE ||
        !fb_json_get(message, "max_seconds", seconds, sizeof(seconds)) ||
        !seconds[0] || strspn(seconds, "0123456789") != strlen(seconds))
        return;
    fb_client_event_t event = {.kind = FB_CLIENT_EV_VOICE};
    event.max_seconds = (uint32_t)strtoul(seconds, NULL, 10);
    tell(client, &event);
}

void fb_client_received(fb_client_t *client, const char *message,
                        uint64_t now_ms) {
    char version[8], type[32];
    if (!client->connection) return;
    if (!fb_json_get(message, "v", version, sizeof(version)) ||
        strcmp(version, "1") != 0 ||
        !fb_json_get(message, "type", type, sizeof(type))) {
        client->unreadable++;
        return;
    }
    if (strcmp(type, FB_MSG_HELLO_ACK) == 0) {
        /* Its answer, for this device: another device's name goes with a
         * connection that is not ours to use, so it is ended like a hello
         * that never came. Once online, though, a repeated or garbled
         * answer is just noise on a good connection. */
        char device_id[FB_CLIENT_ID_MAX], name[FB_CLIENT_NAME_MAX] = "";
        if (client->link != FB_LINK_ONLINE &&
            (!fb_json_get(message, "device_id", device_id, sizeof(device_id)) ||
             strcmp(device_id, client->device_id) != 0)) {
            hello_failed(client, now_ms);
            return;
        }
        fb_json_get(message, "name", name, sizeof(name));
        client->hello_sent = false;
        client->online_since_ms = now_ms;
        tell_link(client, FB_LINK_ONLINE, FB_UNPAIRED_NEW, name);
    } else if (strcmp(type, FB_MSG_AGENT_STATE) == 0) {
        received_state(client, message);
    } else if (strcmp(type, FB_MSG_NOTIFICATION) == 0) {
        received_notice(client, message);
    } else if (strcmp(type, FB_MSG_VOICE) == 0) {
        received_voice(client, message);
    } else if (strcmp(type, FB_MSG_ERROR) == 0) {
        client->refused++;
    }
}

/* -- Setting up -- */

void fb_client_init(fb_client_t *client, const char *base_url,
                    const char *board, const char *firmware,
                    const fb_client_platform_t *platform,
                    fb_client_event_cb on_event, void *event_ctx) {
    memset(client, 0, sizeof(*client));
    client->platform = *platform;
    client->on_event = on_event;
    client->event_ctx = event_ctx;
    client->battery = -1;
    copy_text(client->base_url, sizeof(client->base_url), base_url);
    copy_text(client->board, sizeof(client->board), board);
    copy_text(client->firmware, sizeof(client->firmware), firmware);
}

void fb_client_restore(fb_client_t *client, const char *device_id,
                       const char *key) {
    copy_text(client->device_id, sizeof(client->device_id), device_id);
    copy_text(client->key, sizeof(client->key), key);
    if (client->key[0])
        tell_link(client, FB_LINK_CONNECTING, FB_UNPAIRED_NEW, "");
}

void fb_client_use_code(fb_client_t *client, const char *code) {
    copy_text(client->code, sizeof(client->code), code);
    retry_now(client);
    if (client->code[0] && client->link == FB_LINK_UNPAIRED)
        tell_link(client, FB_LINK_CONNECTING, FB_UNPAIRED_NEW, "");
}
