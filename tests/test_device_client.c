/* The device client's decisions, on a platform that only writes down what it
 * is asked. test_device_e2e.py runs the client over a real connection. */
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "flowbot/board_es3c28p.h"
#include "flowbot/device_client.h"

#define MINUTE_MS 60000u

static struct {
    int status; /* the answer to pairing; 0: none came */
    const char *answer;
    int posts, opens, closes, saves;
    bool refuse_to_open;
    bool closed_before_post;
    bool refuse_to_send;
    char pair_key[128]; /* the one sent to pair, or "none" */
    char url[192], body[512], sent[256], sent_key[128], saved_key[128];
    uint32_t random;
} net;

static fb_client_event_t last;
static int events;

static bool post(void *ctx, const char *url, const char *key, const char *body,
                 int *status, char *answer, size_t cap) {
    (void)ctx;
    net.posts++;
    net.closed_before_post = net.closes > 0;
    snprintf(net.url, sizeof(net.url), "%s", url);
    snprintf(net.pair_key, sizeof(net.pair_key), "%s", key ? key : "none");
    snprintf(net.body, sizeof(net.body), "%s", body);
    snprintf(answer, cap, "%s", net.answer ? net.answer : "{}");
    *status = net.status;
    return net.status != 0;
}
static bool open_ws(void *ctx, const char *url, const char *key) {
    (void)ctx;
    net.opens++;
    snprintf(net.url, sizeof(net.url), "%s", url);
    snprintf(net.sent_key, sizeof(net.sent_key), "%s", key);
    return !net.refuse_to_open;
}
static void close_ws(void *ctx) { (void)ctx; net.closes++; }
static bool send_text(void *ctx, const char *text) {
    (void)ctx;
    if (net.refuse_to_send) return false;
    snprintf(net.sent, sizeof(net.sent), "%s", text);
    return true;
}
static bool save_key(void *ctx, const char *device_id, const char *key) {
    (void)ctx;
    (void)device_id;
    net.saves++;
    snprintf(net.saved_key, sizeof(net.saved_key), "%s", key ? key : "");
    return true;
}
static uint32_t random_number(void *ctx) { (void)ctx; return net.random; }
static void on_event(void *ctx, const fb_client_event_t *event) {
    (void)ctx;
    last = *event;
    events++;
}

static void start(fb_client_t *client) {
    static const fb_client_platform_t platform = {
        .post = post, .open = open_ws, .close = close_ws, .send = send_text,
        .save_key = save_key, .random = random_number,
    };
    memset(&net, 0, sizeof(net));
    memset(&last, 0, sizeof(last));
    fb_client_init(client, "https://example.test", FB_BOARD_NAME, "0.2.0",
                   &platform, on_event, NULL);
}

static const char PAIRED[] = "{\"device_id\":\"device-1\",\"key\":\"key-1\",\"name\":\"Weather bot\"}";
static const char HELLO_ACK[] = "{\"v\":1,\"type\":\"hello_ack\",\"device_id\":\"device-1\",\"name\":\"Weather bot\"}";

static void go_online(fb_client_t *client, uint64_t now) {
    fb_client_restore(client, "device-1", "key-1");
    fb_client_step(client, now);
    fb_client_opened(client, now);
    fb_client_received(client, HELLO_ACK, now);
}

static void test_pairing(void) {
    fb_client_t client;
    start(&client);
    fb_client_step(&client, 0);
    CHECK(net.posts == 0 && net.opens == 0, "without a code or key it asks for nothing");

    net.status = 201;
    net.answer = PAIRED;
    fb_client_use_code(&client, "wdjb-\"mjht");
    CHECK(client.link == FB_LINK_CONNECTING, "a code is on its way");
    fb_client_step(&client, 0);
    CHECK(strcmp(net.url, "https://example.test/api/devices/pair") == 0, "the address to pair");
    CHECK(strcmp(net.body, "{\"code\":\"wdjb-\\\"mjht\",\"board\":\"ES3C28P (ESP32-S3)\",\"firmware\":\"0.2.0\"}") == 0,
          "what it sends to pair, escaped");
    CHECK(strcmp(net.pair_key, "none") == 0, "a new device has no key to send");
    CHECK(strcmp(net.saved_key, "key-1") == 0, "the key is kept");

    fb_client_step(&client, 0);
    CHECK(net.posts == 1, "a code is used once");
    CHECK(net.opens == 1 && strcmp(net.url, "wss://example.test/api/devices/connect") == 0 &&
              strcmp(net.sent_key, "key-1") == 0,
          "then it connects, with the key and not in the address");
    fb_client_step(&client, MINUTE_MS);
    CHECK(net.opens == 1, "one connection at a time");
}

static void test_refused_codes(void) {
    static const struct { int status; const char *answer; fb_unpaired_t reason; } refusals[] = {
        {400, "{}", FB_UNPAIRED_CODE_REFUSED},
        {404, "{}", FB_UNPAIRED_CODE_REFUSED},
        {429, "{}", FB_UNPAIRED_TOO_MANY_CODES},
        {201, "{\"device_id\":\"device-1\"}", FB_UNPAIRED_CODE_REFUSED},
    };
    for (size_t i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
        fb_client_t client;
        start(&client);
        net.status = refusals[i].status;
        net.answer = refusals[i].answer;
        fb_client_use_code(&client, "WDJBMJHT");
        fb_client_step(&client, 0);
        fb_client_step(&client, MINUTE_MS);
        CHECK(net.posts == 1 && net.opens == 0, "a refused code is not tried again");
        CHECK(last.link == FB_LINK_UNPAIRED && last.unpaired == refusals[i].reason,
              "it says why it needs another code");
    }

    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    net.status = 404;
    fb_client_use_code(&client, "WDJBMJHT");
    fb_client_step(&client, 0);
    fb_client_step(&client, 0);
    CHECK(client.link == FB_LINK_CONNECTING && net.opens == 2 && net.saves == 0,
          "a refused code does not cost a paired device its key");
    CHECK(strcmp(net.sent_key, "key-1") == 0, "it connects with it again");
}

static void test_pairing_again(void) {
    /* FlowSynt closes the replaced device as removed. That must not reach
     * the new key. */
    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    net.status = 201;
    net.answer = "{\"device_id\":\"device-2\",\"key\":\"key-2\",\"name\":\"Other\"}";
    fb_client_use_code(&client, "WDJBMJHT");
    fb_client_step(&client, 0);
    CHECK(net.closes == 1, "the old connection ends first");
    CHECK(net.closed_before_post, "before FlowSynt can close it as removed");
    CHECK(strcmp(net.pair_key, "key-1") == 0 && !strstr(net.body, "key-1") && !strstr(net.url, "key-1"),
          "its key goes along, in the header only");
    fb_client_closed(&client, 0, 4401, 0);
    CHECK(strcmp(client.key, "key-2") == 0 && strcmp(net.saved_key, "key-2") == 0,
          "a late end of the old one leaves the new key alone");
}

/* The answer with the new key was lost: the code is used up, and the old key
 * may have ended with it. */
static void test_lost_answer(void) {
    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    fb_client_use_code(&client, "WDJBMJHT");
    fb_client_step(&client, 0);
    CHECK(strcmp(client.key, "key-1") == 0 && net.saves == 0, "without an answer the old key stays");
    net.status = 404;
    fb_client_step(&client, client.retry_at_ms);
    CHECK(net.posts == 2 && strcmp(net.pair_key, "key-1") == 0, "the code is tried again, with it");
    fb_client_step(&client, client.retry_at_ms);
    fb_client_closed(&client, 401, 0, 0);
    CHECK(last.link == FB_LINK_UNPAIRED && last.unpaired == FB_UNPAIRED_REMOVED, "an old key that has ended asks for a new code");
}

static void test_waiting(void) {
    fb_client_t client;
    start(&client);
    fb_client_use_code(&client, "WDJBMJHT");
    uint64_t now = 0, waited[9];
    net.random = 0; /* the shortest waits */
    for (int i = 0; i < 9; i++) {
        fb_client_step(&client, now);
        CHECK(net.posts == i + 1, "without an answer the code is tried again");
        waited[i] = client.retry_at_ms - now;
        fb_client_step(&client, client.retry_at_ms - 1);
        CHECK(net.posts == i + 1, "not before its time");
        now = client.retry_at_ms;
    }
    CHECK(waited[0] == 250 && waited[1] == 500 && waited[5] == 8000, "each wait is twice as long");
    CHECK(waited[6] == 15000 && waited[8] == 15000, "up to half a minute");

    start(&client);
    fb_client_use_code(&client, "WDJBMJHT");
    net.random = 250;
    net.status = 503;
    fb_client_step(&client, 0);
    CHECK(client.retry_at_ms == 500, "half of a wait is random");
    fb_client_use_code(&client, "BCDFGHJK");
    CHECK(client.retry_at_ms == 0, "a new code is tried at once");
}

/* FlowSynt's ceiling of connections for one key rests on this number. */
static void test_tries_in_a_minute(void) {
    int most = 0;
    for (int good = 1; good <= 9; good++) { /* one of the tries holds for half a minute */
        fb_client_t client;
        start(&client); /* with the shortest waits */
        fb_client_restore(&client, "device-1", "key-1");
        for (uint64_t now = 0; now < MINUTE_MS; now = client.retry_at_ms) {
            fb_client_step(&client, now);
            if (net.opens == good) {
                fb_client_received(&client, HELLO_ACK, now);
                now += MINUTE_MS / 2;
            }
            fb_client_closed(&client, 0, 0, now);
        }
        if (net.opens > most) most = net.opens;
    }
    CHECK(most == 12, "it tries to connect at most 12 times in a minute");
}

static void test_the_end_of_a_connection(void) {
    static const struct { int http_status, close_code; bool removed; const char *what; } ends[] = {
        {401, 0, true, "401 when connecting"},
        {0, 4401, true, "closed as removed"},
        {0, 4409, false, "replaced by a newer connection"},
        {0, 1008, false, "too many messages"},
        {0, 0, false, "the network"},
        {502, 0, false, "an update of FlowSynt"},
        {429, 0, false, "too many requests"},
        {302, 0, false, "sent to another address"},
        {0, 1009, false, "a message that was too long"},
    };
    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
        fb_client_t client;
        start(&client);
        go_online(&client, 0);
        fb_client_closed(&client, ends[i].http_status, ends[i].close_code, 10);
        CHECK((client.key[0] == '\0') == ends[i].removed, ends[i].what);
        CHECK(net.saves == (ends[i].removed ? 1 : 0) && net.saved_key[0] == '\0', ends[i].what);
        CHECK(last.link == (ends[i].removed ? FB_LINK_UNPAIRED : FB_LINK_CONNECTING), ends[i].what);
        fb_client_step(&client, 10);
        CHECK(net.opens == 1, "it never tries again at once");
        fb_client_step(&client, 10 + MINUTE_MS);
        CHECK(net.opens == (ends[i].removed ? 1 : 2), ends[i].what);
    }

    /* Two devices with one key replace each other for ever: each time later. */
    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    fb_client_closed(&client, 0, 4409, 10);
    fb_client_step(&client, MINUTE_MS);
    fb_client_received(&client, HELLO_ACK, MINUTE_MS);
    fb_client_closed(&client, 0, 4409, MINUTE_MS + 10);
    CHECK(client.failures == 2, "a connection that ends soon counts as a failure");
    fb_client_step(&client, 2 * MINUTE_MS);
    fb_client_received(&client, HELLO_ACK, 2 * MINUTE_MS);
    fb_client_closed(&client, 0, 0, 3 * MINUTE_MS);
    CHECK(client.failures == 1, "one that lasted starts the waits again");

    start(&client);
    net.refuse_to_open = true;
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_step(&client, 1);
    CHECK(net.opens == 1, "it also waits when it could not even start");
}

static void test_messages(void) {
    fb_client_t client;
    start(&client);
    client.battery = 87;
    go_online(&client, 0);
    CHECK(strcmp(net.sent, "{\"v\":1,\"type\":\"hello\",\"board\":\"ES3C28P (ESP32-S3)\",\"firmware\":\"0.2.0\",\"battery\":87}") == 0,
          "it says what it is");
    CHECK(last.link == FB_LINK_ONLINE && strcmp(last.text, "Weather bot") == 0, "online, with the FlowBot's name");

    fb_client_received(&client, "{\"v\":1,\"type\":\"agent.state\",\"state\":\"approval\",\"text\":\"Waiting for you\",\"later\":[1]}", 0);
    CHECK(last.kind == FB_CLIENT_EV_STATE && last.state == FB_STATE_APPROVAL &&
              strcmp(last.text, "Waiting for you") == 0, "a state");
    fb_client_received(&client, "{\"v\":1,\"type\":\"notification\",\"id\":\"run-1\",\"kind\":\"failed\",\"text\":\"Failed\"}", 0);
    CHECK(last.kind == FB_CLIENT_EV_NOTICE && last.notice == FB_NOTICE_FAILED && strcmp(last.text, "Failed") == 0, "a notice");

    static const char *const ignored[] = {
        "{\"v\":1,\"type\":\"approval.request\",\"id\":\"card-1\"}",
        "{\"v\":1,\"type\":\"agent.state\",\"state\":\"happy\",\"text\":\"Ready\"}",
        "{\"v\":1,\"type\":\"agent.state\",\"state\":\"speaking\",\"text\":\"Ready\"}",
        "{\"v\":1,\"type\":\"agent.state\",\"state\":\"idle\"}",
        "{\"v\":1,\"type\":\"notification\",\"id\":\"1\",\"kind\":\"odd\",\"text\":\"x\"}",
        "{\"v\":1,\"type\":\"error\",\"code\":\"bad_message\"}",
        "{\"v\":2,\"type\":\"agent.state\",\"state\":\"idle\",\"text\":\"Ready\"}",
        "{\"type\":\"agent.state\",\"state\":\"idle\",\"text\":\"Ready\"}",
        "{\"v\":1}", "[1]", "oops", "",
    };
    int before = events;
    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++)
        fb_client_received(&client, ignored[i], 0);
    CHECK(events == before, "what it does not know changes nothing");
    CHECK(client.unreadable == 6 && client.refused == 1, "and is counted");
}


/* A hello that cannot go out, that is never answered, or that is answered
 * for another device: each ends the connection and tries again. */
static void test_handshake(void) {
    fb_client_t client;

    start(&client);
    net.refuse_to_send = true;
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_opened(&client, 0);
    CHECK(!client.connection && net.closes == 1 && client.hello_sent == false,
          "a hello that cannot go out ends the connection");
    CHECK(client.link == FB_LINK_CONNECTING, "and says it is connecting again");
    fb_client_step(&client, 0);
    CHECK(net.opens == 1, "not at once");
    net.refuse_to_send = false;
    fb_client_step(&client, 10 + MINUTE_MS);
    CHECK(net.opens == 2, "then it tries again");

    start(&client);
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_opened(&client, 0);
    CHECK(client.hello_sent && client.connection, "the hello is sent");
    fb_client_step(&client, 5000);
    CHECK(client.connection && net.closes == 0, "5 seconds of silence is still waited for");
    fb_client_step(&client, 10000);
    CHECK(!client.connection && net.closes == 1, "10 seconds: it gives up and closes");
    CHECK(client.link == FB_LINK_CONNECTING, "and is connecting again");
    fb_client_step(&client, 10000);
    CHECK(net.opens == 1, "not at once");
    fb_client_step(&client, 10000 + MINUTE_MS);
    CHECK(net.opens == 2, "then it connects again");
    fb_client_opened(&client, 10000 + MINUTE_MS);
    fb_client_received(&client, HELLO_ACK, 10000 + MINUTE_MS);
    CHECK(client.link == FB_LINK_ONLINE, "and a good answer after that works");

    start(&client);
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_opened(&client, 0);
    fb_client_received(&client, "{\"v\":1,\"type\":\"hello_ack\",\"device_id\":\"device-2\",\"name\":\"Other bot\"}", 0);
    CHECK(!client.connection && net.closes == 1 && client.link == FB_LINK_CONNECTING,
          "another device's hello_ack ends the connection");

    start(&client);
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_opened(&client, 0);
    fb_client_received(&client, "{\"v\":1,\"type\":\"hello_ack\",\"name\":\"Weather bot\"}", 0);
    CHECK(!client.connection && net.closes == 1, "a hello_ack with no device ends it too");

    start(&client);
    go_online(&client, 0);
    int before_closes = net.closes;
    fb_client_received(&client, HELLO_ACK, 1000);
    CHECK(client.link == FB_LINK_ONLINE && net.closes == before_closes,
          "its own answer again does nothing");
}

/* What a false server could send. The message is a copy of its exact size, so
 * the sanitizers see a read past its end. */
static bool survives(fb_client_t *client, const char *bytes, size_t length) {
    char *message = malloc(length + 1);
    memcpy(message, bytes, length);
    message[length] = '\0';
    last.text[0] = '\0';
    int closes = net.closes;
    fb_client_received(client, message, 0);
    free(message);
    /* A broken hello_ack ends the connection by design (and does not go
     * online); everything else broken is ignored and touches nothing. */
    return strcmp(client->key, "key-1") == 0 && net.saves == 0 &&
           (client->connection || net.closes > closes) &&
           (unsigned)last.state < FB_STATE_COUNT && (unsigned)last.notice <= FB_NOTICE_FAILED &&
           memchr(last.text, '\0', sizeof(last.text)) != NULL;
}

static void test_hostile_messages(void) {
    static const char *const messages[] = {
        HELLO_ACK,
        "{\"v\":1,\"type\":\"agent.state\",\"state\":\"approval\",\"text\":\"Waiting for you\"}",
        "{\"v\":1,\"type\":\"notification\",\"id\":\"run-1\",\"kind\":\"finished\",\"text\":\"Fin\\u0069shed\"}",
        "{\"v\":1,\"type\":\"error\",\"code\":\"bad_message\",\"more\":[[{\"a\":-1.5e3}],null]}",
    };
    static const char signs[] = "\"\\{}[],:u0-\x01\x7f\xff";
    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    bool good = true;
    uint32_t seed = 1;
    for (size_t m = 0; m < sizeof(messages) / sizeof(messages[0]); m++) {
        if (!client.connection) { /* a broken hello_ack ended it, by design */
            fb_client_step(&client, 0);
            fb_client_opened(&client, 0);
            fb_client_received(&client, HELLO_ACK, 0);
        }
        size_t length = strlen(messages[m]);
        char changed[256];
        for (size_t at = 0; at < length; at++) {
            good &= survives(&client, messages[m], at);
            for (size_t sign = 0; sign < sizeof(signs) - 1; sign++) {
                memcpy(changed, messages[m], length);
                changed[at] = signs[sign];
                good &= survives(&client, changed, length);
            }
        }
        for (int round = 0; round < 20000; round++) {
            memcpy(changed, messages[m], length);
            for (int edits = 1 + round % 6; edits > 0; edits--) {
                seed = seed * 1664525u + 1013904223u;
                changed[(seed >> 8) % length] = signs[(seed >> 24) % (sizeof(signs) - 1)];
            }
            good &= survives(&client, changed, length);
        }
    }
    CHECK(good, "no broken message ends the connection, touches the key or shows what it does not know");

    /* A value that is far longer than its place, plain and escaped. */
    static const char *const types[] = {"hello_ack", "agent.state", "notification", "x"};
    static const char *const fields[] = {"name", "state", "text", "kind", "id", "v", "type"};
    static const char *const fillers[] = {"x", "\\n", "\\u0041"};
    good = true;
    for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++)
        for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++)
            for (size_t filler = 0; filler < 3; filler++) {
                char message[FB_CLIENT_MESSAGE_MAX + 1], value[901] = "";
                while (strlen(value) + strlen(fillers[filler]) < sizeof(value)) strcat(value, fillers[filler]);
                bool version = strcmp(fields[f], "v") == 0, type = strcmp(fields[f], "type") == 0;
                snprintf(message, sizeof(message), "{%s%s%s%s\"%s\":\"%s\"}", version ? "" : "\"v\":1,",
                         type ? "" : "\"type\":\"", type ? "" : types[t], type ? "" : "\",", fields[f], value);
                /* Of a name, what fits is shown. */
                good &= survives(&client, message, strlen(message)) && (f == 0 || last.text[0] == '\0');
            }
    CHECK(good, "nor does a value that is too long");

    char nested[FB_CLIENT_MESSAGE_MAX + 1] = "{\"v\":1,\"type\":\"agent.state\",\"state\":\"idle\",\"text\":\"Ready\",\"more\":";
    size_t start_of_more = strlen(nested), depth = 400;
    memset(nested + start_of_more, '[', depth);
    memset(nested + start_of_more + depth, ']', depth);
    strcpy(nested + start_of_more + 2 * depth, "}");
    uint32_t unreadable = client.unreadable;
    CHECK(survives(&client, nested, strlen(nested)) && client.unreadable == unreadable + 1,
          "a message that is nested too deep is not read, however well it is formed");
}

static void test_voice(void) {
    fb_client_t client;
    start(&client);
    fb_client_restore(&client, "device-1", "key-1");
    fb_client_step(&client, 0);
    fb_client_opened(&client, 0);
    events = 0;
    fb_client_received(&client, "{\"v\":1,\"type\":\"voice\",\"max_seconds\":60}", 0);
    CHECK(events == 0, "nothing counts before hello_ack");
    fb_client_received(&client, HELLO_ACK, 0);
    fb_client_received(&client, "{\"v\":1,\"type\":\"voice\",\"max_seconds\":60}", 0);
    CHECK(last.kind == FB_CLIENT_EV_VOICE && last.max_seconds == 60, "speaking is on, for a minute");
    fb_client_received(&client, "{\"v\":1,\"type\":\"voice\",\"max_seconds\":30,\"later\":true}", 0);
    CHECK(last.max_seconds == 30, "or for less");
    fb_client_received(&client, "{\"v\":1,\"type\":\"voice\",\"max_seconds\":0}", 0);
    CHECK(last.max_seconds == 0, "and off");
    static const char *const none[] = {"", ",\"max_seconds\":-1", ",\"max_seconds\":1.5", ",\"max_seconds\":null",
                                       ",\"max_seconds\":true", ",\"max_seconds\":\"\"", ",\"max_seconds\":\"60\"", ",\"max_seconds\":99999999999"};
    events = 0;
    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {
        char message[96];
        snprintf(message, sizeof(message), "{\"v\":1,\"type\":\"voice\"%s}", none[i]);
        fb_client_received(&client, message, 0);
    }
    CHECK(events == 0, "one without a usable number changes nothing");
}

static void test_key_refused(void) {
    fb_client_t client;
    start(&client);
    go_online(&client, 0);
    net.saves = net.closes = 0;
    fb_client_key_refused(&client);
    CHECK(net.closes == 1 && net.saves == 1 && !client.key[0], "a key refused elsewhere ends the connection and is forgotten");
    CHECK(last.link == FB_LINK_UNPAIRED && last.unpaired == FB_UNPAIRED_REMOVED, "it says that it was removed");
    fb_client_closed(&client, 0, 4401, 1);
    fb_client_key_refused(&client);
    CHECK(net.saves == 1, "once");
}

/* FlowSynt refuses any other name, and it goes into the JSON as it is. */
static void test_board_name(void) {
    const char *name = FB_BOARD_NAME;
    size_t length = strlen(name);
    CHECK(length >= 1 && length <= 40, "the board's name has 1 to 40 characters");
    bool plain = true;
    for (size_t i = 0; i < length; i++)
        plain = plain && name[i] >= ' ' && name[i] <= '~' && name[i] != '"' && name[i] != '\\';
    CHECK(plain, "the board's name is printable ASCII that needs no escaping");
}

int main(void) {
    test_board_name();
    test_voice();
    test_key_refused();
    test_pairing();
    test_refused_codes();
    test_pairing_again();
    test_lost_answer();
    test_waiting();
    test_tries_in_a_minute();
    test_the_end_of_a_connection();
    test_messages();
    test_hostile_messages();
    test_handshake();
    return finish("device_client");
}
