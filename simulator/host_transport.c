/* POSIX HTTP transport for host tests -- see host_transport.h. */
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "host_transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

char fb_test_store_device[FB_CLIENT_ID_MAX];
char fb_test_store_access[FB_CLIENT_TOKEN_MAX];
char fb_test_store_refresh[FB_CLIENT_TOKEN_MAX];
int fb_test_store_saves;
int fb_test_store_clears;

void fb_test_creds_reset(void) {
    memset(fb_test_store_device, 0, sizeof(fb_test_store_device));
    memset(fb_test_store_access, 0, sizeof(fb_test_store_access));
    memset(fb_test_store_refresh, 0, sizeof(fb_test_store_refresh));
    fb_test_store_saves = 0;
    fb_test_store_clears = 0;
}

static bool test_store(void *ctx, const char *dev, const char *acc,
                       const char *ref, bool save) {
    (void)ctx;
    if (!save) {
        fb_test_store_clears++;
        memset(fb_test_store_access, 0, sizeof(fb_test_store_access));
        memset(fb_test_store_refresh, 0, sizeof(fb_test_store_refresh));
        fb_test_store_device[0] = '\0';
        return true;
    }
    fb_test_store_saves++;
    snprintf(fb_test_store_device, sizeof(fb_test_store_device), "%s", dev);
    snprintf(fb_test_store_access, sizeof(fb_test_store_access), "%s", acc);
    snprintf(fb_test_store_refresh, sizeof(fb_test_store_refresh), "%s", ref);
    return true;
}

void fb_host_transport_init(fb_host_transport_t *t, const char *base_url) {
    memset(t, 0, sizeof(*t));
    t->port = 8765;
    const char *p = base_url;
    const char *scheme = strstr(p, "://");
    if (scheme) p = scheme + 3;
    /* host[:port][/path] -- take up to first '/' */
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", p);
    char *slash = strchr(buf, '/');
    if (slash) *slash = '\0';
    char *colon = strrchr(buf, ':');
    if (colon) {
        t->port = atoi(colon + 1);
        *colon = '\0';
    }
    snprintf(t->host, sizeof(t->host), "%.*s", (int)sizeof(t->host) - 1, buf);
}

/* Minimal HTTP/1.1 client: one fresh connection per request. */
static bool host_http(void *ctx, const char *method, const char *url,
                      const char *bearer, const char *body, int *status_out,
                      char *resp, size_t resp_cap, size_t *resp_len) {
    fb_host_transport_t *t = (fb_host_transport_t *)ctx;
    (void)url; /* host/port already parsed; url carries the path */
    const char *path = strstr(url, "/api/");
    if (!path) path = strstr(url, "/health");
    if (!path) path = "/";
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return false;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)t->port);
    if (inet_pton(AF_INET, t->host, &addr.sin_addr) != 1) {
        struct hostent *he = gethostbyname(t->host);
        if (!he) { close(sock); return false; }
        memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(addr.sin_addr));
    }
    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(sock);
        return false;
    }
    char req[8192];
    int n = snprintf(req, sizeof(req),
                     "%s %s HTTP/1.1\r\nHost: %s:%d\r\n", method, path,
                     t->host, t->port);
    if (bearer && bearer[0])
        n += snprintf(req + n, sizeof(req) - (size_t)n,
                      "Authorization: Bearer %s\r\n", bearer);
    const char *b = body ? body : "";
    n += snprintf(req + n, sizeof(req) - (size_t)n,
                  "Content-Type: application/json\r\nContent-Length: %zu\r\n"
                  "Connection: close\r\n\r\n%s",
                  strlen(b), b);
    if (send(sock, req, (size_t)n, 0) != n) { close(sock); return false; }
    /* Read until EOF (Connection: close). */
    size_t total = 0;
    char tmp[2048];
    char *acc = (char *)malloc(resp_cap + 65536);
    if (!acc) { close(sock); return false; }
    size_t acc_cap = resp_cap + 65536;
    ssize_t r;
    while ((r = recv(sock, tmp, sizeof(tmp), 0)) > 0) {
        if (total + (size_t)r < acc_cap) {
            memcpy(acc + total, tmp, (size_t)r);
            total += (size_t)r;
        }
    }
    close(sock);
    acc[total < acc_cap ? total : acc_cap - 1] = '\0';
    /* Parse status line. */
    int status = 0;
    if (sscanf(acc, "HTTP/%*s %d", &status) != 1) { free(acc); return false; }
    *status_out = status;
    /* Body after \r\n\r\n, honouring Content-Length if present. */
    char *hdr_end = strstr(acc, "\r\n\r\n");
    const char *body_str = hdr_end ? hdr_end + 4 : acc;
    size_t blen = strlen(body_str);
    /* Chunked encoding not used by the mock; Content-Length applies. */
    size_t take = blen < resp_cap - 1 ? blen : resp_cap - 1;
    memcpy(resp, body_str, take);
    resp[take] = '\0';
    if (resp_len) *resp_len = take;
    free(acc);
    return true;
}

static bool host_ws_send(void *ctx, const char *text) {
    fb_host_transport_t *t = (fb_host_transport_t *)ctx;
    /* Host tests capture frames; a real WS client would frame+send. */
    snprintf(t->last_ws, sizeof(t->last_ws), "%s", text);
    t->ws_frames++;
    t->connected = true;
    return true;
}

void fb_host_transport_fill(fb_host_transport_t *t,
                            fb_client_transport_t *out) {
    memset(out, 0, sizeof(*out));
    out->http = host_http;
    out->ws_send = host_ws_send;
    out->creds_store = test_store;
    out->ctx = t;
}
