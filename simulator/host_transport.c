/* The network on a computer - see host_transport.h. */
#define _GNU_SOURCE
#include "host_transport.h"

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

/* The same as the firmware's (transport.c). */
#define NETWORK_TIMEOUT_S 10
#define PING_MS 10000
#define NO_PONG_MS 30000

#define OP_CONTINUATION 0x0
#define OP_TEXT 0x1
#define OP_CLOSE 0x8
#define OP_PING 0x9
#define OP_PONG 0xA

uint64_t fb_host_now_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static uint32_t random_number(void *ctx) {
    (void)ctx;
    uint32_t number = 0;
    if (getrandom(&number, sizeof(number), 0) != sizeof(number)) abort();
    return number;
}

/* -- A stream: TCP, with TLS for https and wss -- */

typedef struct {
    bool encrypted;
    char host[136];
    char port[8];
    char path[128];
} address_t;

static bool read_address(const char *url, address_t *address) {
    char scheme[8], host_port[136];
    address->path[0] = '\0';
    if (sscanf(url, "%7[a-z]://%135[^/]%127s", scheme, host_port, address->path) < 3)
        return false;
    address->encrypted = strcmp(scheme, "https") == 0 || strcmp(scheme, "wss") == 0;
    char *port = strrchr(host_port, ':');
    if (port) *port++ = '\0';
    snprintf(address->port, sizeof(address->port), "%s",
             port ? port : address->encrypted ? "443" : "80");
    snprintf(address->host, sizeof(address->host), "%s", host_port);
    return true;
}

static void stream_close(fb_host_stream_t *stream) {
    if (stream->tls) SSL_free(stream->tls);
    if (stream->socket >= 0) close(stream->socket);
    stream->tls = NULL;
    stream->socket = -1;
}

static int connect_socket(const address_t *address) {
    struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *found;
    if (getaddrinfo(address->host, address->port, &hints, &found) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *one = found; one && fd < 0; one = one->ai_next) {
        fd = socket(one->ai_family, one->ai_socktype | SOCK_CLOEXEC, one->ai_protocol);
        if (fd < 0) continue;
        struct timeval limit = {.tv_sec = NETWORK_TIMEOUT_S};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
        if (connect(fd, one->ai_addr, one->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(found);
    return fd;
}

static bool start_tls(fb_host_stream_t *stream, const char *host) {
    static SSL_CTX *context;
    if (!context) {
        context = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_verify(context, SSL_VERIFY_PEER, NULL);
        SSL_CTX_set_default_verify_paths(context);
    }
    SSL *tls = SSL_new(context);
    stream->tls = tls;
    SSL_set_tlsext_host_name(tls, host);
    SSL_set1_host(tls, host);
    SSL_set_fd(tls, stream->socket);
    if (SSL_connect(tls) == 1) return true;
    fprintf(stderr, "TLS: ");
    ERR_print_errors_fp(stderr);
    return false;
}

static bool stream_open(fb_host_stream_t *stream, const address_t *address) {
    stream->tls = NULL;
    stream->socket = connect_socket(address);
    if (stream->socket < 0) return false;
    if (!address->encrypted || start_tls(stream, address->host)) return true;
    stream_close(stream);
    return false;
}

/* Bytes read, 0 at the end, negative on failure. */
static long stream_read(fb_host_stream_t *stream, void *to, size_t size) {
    if (stream->tls) return SSL_read(stream->tls, to, (int)size);
    return recv(stream->socket, to, size, 0);
}

static bool stream_write(fb_host_stream_t *stream, const void *from, size_t size) {
    if (stream->tls) return SSL_write(stream->tls, from, (int)size) == (int)size;
    return send(stream->socket, from, size, MSG_NOSIGNAL) == (ssize_t)size;
}

static bool stream_read_all(fb_host_stream_t *stream, void *to, size_t size) {
    for (size_t have = 0; have < size;) {
        long got = stream_read(stream, (char *)to + have, size - have);
        if (got <= 0) return false;
        have += (size_t)got;
    }
    return true;
}

static bool stream_ready(fb_host_stream_t *stream, int wait_ms) {
    if (stream->tls && SSL_pending(stream->tls) > 0) return true;
    struct pollfd waiting = {.fd = stream->socket, .events = POLLIN};
    return poll(&waiting, 1, wait_ms) > 0;
}

/* The answer's status and headers, up to the empty line. 0: none came. */
static int read_status(fb_host_stream_t *stream) {
    char head[4096];
    size_t have = 0;
    while (have < sizeof(head) - 1) {
        if (stream_read(stream, head + have, 1) != 1) return 0;
        head[++have] = '\0';
        if (have >= 4 && strcmp(head + have - 4, "\r\n\r\n") == 0) break;
    }
    int status = 0;
    return sscanf(head, "HTTP/1.%*d %d", &status) == 1 ? status : 0;
}

/* -- HTTP -- */

static bool host_post(void *ctx, const char *url, const char *key,
                      const char *body, int *status, char *answer, size_t answer_cap) {
    (void)ctx;
    address_t address;
    fb_host_stream_t stream;
    if (!read_address(url, &address) || !stream_open(&stream, &address)) return false;
    /* HTTP/1.0: the answer ends with the connection, and is not chunked. */
    char request[1024];
    int length = snprintf(request, sizeof(request),
                          "POST %s HTTP/1.0\r\nHost: %s\r\nContent-Type: application/json\r\n"
                          "Content-Length: %zu\r\nConnection: close\r\n%s%s%s\r\n%s",
                          address.path, address.host, strlen(body),
                          key ? "Authorization: Bearer " : "", key ? key : "",
                          key ? "\r\n" : "", body);
    if (length < (int)sizeof(request) && stream_write(&stream, request, (size_t)length))
        *status = read_status(&stream);
    size_t have = 0;
    while (*status && have < answer_cap - 1) {
        long got = stream_read(&stream, answer + have, answer_cap - 1 - have);
        if (got <= 0) break;
        have += (size_t)got;
    }
    answer[have] = '\0';
    stream_close(&stream);
    return *status != 0;
}

/* -- The WebSocket (RFC 6455), the client's side -- */

static bool send_frame(fb_host_t *host, int opcode, const void *payload, size_t size) {
    uint8_t frame[8 + FB_CLIENT_MESSAGE_MAX];
    size_t at = 0;
    if (host->stream.socket < 0 || size > FB_CLIENT_MESSAGE_MAX) return false;
    frame[at++] = (uint8_t)(0x80 | opcode);
    if (size < 126) {
        frame[at++] = (uint8_t)(0x80 | size);
    } else {
        frame[at++] = 0x80 | 126;
        frame[at++] = (uint8_t)(size >> 8);
        frame[at++] = (uint8_t)size;
    }
    uint32_t mask = random_number(NULL);
    const uint8_t *key = memcpy(frame + at, &mask, sizeof(mask));
    at += sizeof(mask);
    for (size_t i = 0; i < size; i++)
        frame[at + i] = ((const uint8_t *)payload)[i] ^ key[i % 4];
    return stream_write(&host->stream, frame, at + size);
}

static bool host_send(void *ctx, const char *text) {
    return send_frame(ctx, OP_TEXT, text, strlen(text));
}

static void host_close(void *ctx) {
    fb_host_t *host = ctx;
    stream_close(&host->stream);
    host->opening = false;
}

static bool host_open(void *ctx, const char *url, const char *key) {
    fb_host_t *host = ctx;
    address_t address;
    host_close(host);
    if (!read_address(url, &address)) return false;
    host->opening = true;
    host->http_status = 0;
    if (!stream_open(&host->stream, &address)) return true;
    /* The server only echoes this value, so it need not be a new one. */
    char request[768];
    int length = snprintf(request, sizeof(request),
                          "GET %s HTTP/1.1\r\nHost: %s:%s\r\nUpgrade: websocket\r\n"
                          "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                          "Authorization: Bearer %s\r\n\r\n",
                          address.path, address.host, address.port, key);
    if (stream_write(&host->stream, request, (size_t)length))
        host->http_status = read_status(&host->stream);
    if (host->http_status != 101) stream_close(&host->stream);
    fb_ws_reasm_init(&host->message, host->message_bytes, sizeof(host->message_bytes));
    host->pinged_ms = host->answered_ms = fb_host_now_ms();
    return true;
}

static void ended(fb_host_t *host, int close_code) {
    int status = host->http_status == 101 ? 0 : host->http_status;
    host_close(host);
    fb_client_closed(host->client, status, close_code, fb_host_now_ms());
}

static void whole_message(void *ctx, int opcode, const char *data, size_t length) {
    fb_host_t *host = ctx;
    (void)length;
    if (opcode == OP_TEXT) fb_client_received(host->client, data, fb_host_now_ms());
}

static void read_frame(fb_host_t *host) {
    uint8_t head[2], wide[2], payload[FB_WS_REASM_MAX];
    if (!stream_read_all(&host->stream, head, 2)) { ended(host, 0); return; }
    size_t size = head[1] & 0x7F;
    if (size == 126) {
        if (!stream_read_all(&host->stream, wide, 2)) { ended(host, 0); return; }
        size = (size_t)(wide[0] << 8 | wide[1]);
    }
    if (size > sizeof(payload) || !stream_read_all(&host->stream, payload, size)) {
        ended(host, 0);
        return;
    }
    switch (head[0] & 0x0F) {
    case OP_CLOSE:
        send_frame(host, OP_CLOSE, payload, size);
        ended(host, size >= 2 ? payload[0] << 8 | payload[1] : 0);
        return;
    case OP_PING:
        send_frame(host, OP_PONG, payload, size);
        return;
    case OP_PONG:
        host->answered_ms = fb_host_now_ms();
        return;
    default:
        fb_ws_reasm_feed(&host->message, head[0] & 0x0F, payload, size, SIZE_MAX,
                         SIZE_MAX, head[0] & 0x80, whole_message, host);
    }
}

void fb_host_poll(fb_host_t *host, int wait_ms) {
    if (host->opening) {
        host->opening = false;
        if (host->stream.socket >= 0) fb_client_opened(host->client, fb_host_now_ms());
        else ended(host, 0);
        return;
    }
    if (host->stream.socket < 0) {
        poll(NULL, 0, wait_ms);
        return;
    }
    if (stream_ready(&host->stream, wait_ms)) read_frame(host);
    if (host->stream.socket < 0) return;
    uint64_t now = fb_host_now_ms();
    if (now - host->pinged_ms >= PING_MS) {
        host->pinged_ms = now;
        send_frame(host, OP_PING, NULL, 0);
    }
    if (now - host->answered_ms >= PING_MS + NO_PONG_MS) ended(host, 0);
}

/* -- The key -- */

static bool host_save_key(void *ctx, const char *device_id, const char *key) {
    fb_host_t *host = ctx;
    if (!host->key_file) return true;
    if (!key) return unlink(host->key_file) == 0;
    int fd = open(host->key_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    int written = dprintf(fd, "%s\n%s\n", device_id, key);
    return close(fd) == 0 && written > 0;
}

void fb_host_restore(fb_host_t *host) {
    char device_id[FB_CLIENT_ID_MAX], key[FB_CLIENT_KEY_MAX];
    FILE *file = host->key_file ? fopen(host->key_file, "r") : NULL;
    if (!file) return;
    if (fscanf(file, "%71s %127s", device_id, key) == 2)
        fb_client_restore(host->client, device_id, key);
    fclose(file);
}

void fb_host_init(fb_host_t *host, fb_client_t *client, const char *key_file) {
    memset(host, 0, sizeof(*host));
    host->client = client;
    host->key_file = key_file;
    host->stream.socket = -1;
}

fb_client_platform_t fb_host_platform(fb_host_t *host) {
    return (fb_client_platform_t){
        .post = host_post,
        .open = host_open,
        .close = host_close,
        .send = host_send,
        .save_key = host_save_key,
        .random = random_number,
        .ctx = host,
    };
}
