/* Device client core — see include/flowbot/device_client.h. */
#include "flowbot/device_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/protocol.h"

#define FB_CLIENT_RESP_MAX 4096

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void wipe(char *s, size_t cap) {
    if (s && cap) memset(s, 0, cap);
}

/* --- minimal JSON helpers (fixed schema field sets; no allocation) --- */

/* Find "key" then ':' then the string/integer value. Returns false if
 * absent/mistyped. Handles standard escapes in string values. */
static bool json_get_string(const char *json, const char *key, char *out,
                            size_t cap) {
    if (!json || !key || !out || cap == 0) return false;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return *p == '"';
}

static bool json_escape(const char *in, char *out, size_t cap) {
    size_t n = 0;
    for (const char *p = in; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        const char *esc = NULL;
        char buf[8];
        switch (ch) {
            case '"': esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\n': esc = "\\n"; break;
            case '\r': esc = "\\r"; break;
            case '\t': esc = "\\t"; break;
            default:
                if (ch < 0x20) {
                    snprintf(buf, sizeof(buf), "\\u%04x", ch);
                    esc = buf;
                }
                break;
        }
        if (esc) {
            size_t e = strlen(esc);
            if (n + e + 1 > cap) return false;
            memcpy(out + n, esc, e);
            n += e;
        } else {
            if (n + 2 > cap) return false;
            out[n++] = (char)ch;
        }
    }
    out[n] = '\0';
    return true;
}

bool fb_b64_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!out || out_cap == 0 || (len && !in)) return false;
    size_t need = ((len + 2) / 3) * 4 + 1;
    if (need > out_cap) return false;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        size_t rem = len - i;
        uint32_t v = (uint32_t)in[i] << 16;
        if (rem > 1) v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2) v |= in[i + 2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = rem > 1 ? tbl[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? tbl[v & 63] : '=';
    }
    out[o] = '\0';
    return true;
}

/* --- core --- */

void fb_client_init(fb_client_t *c, const char *base_url,
                    const fb_client_transport_t *transport,
                    fb_client_event_cb on_event, void *event_ctx) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    copy_str(c->base_url, sizeof(c->base_url), base_url ? base_url : "");
    /* strip trailing slashes */
    size_t n = strlen(c->base_url);
    while (n && c->base_url[n - 1] == '/') c->base_url[--n] = '\0';
    if (transport) c->transport = *transport;
    c->on_event = on_event;
    c->event_ctx = event_ctx;
}

static void persist(fb_client_t *c, bool save) {
    if (c->transport.creds_store)
        c->transport.creds_store(c->transport.ctx, c->device_id,
                                 c->access_token, c->refresh_token, save);
}

void fb_client_clear_credentials(fb_client_t *c) {
    if (!c) return;
    wipe(c->access_token, sizeof(c->access_token));
    wipe(c->refresh_token, sizeof(c->refresh_token));
    wipe(c->backend_session, sizeof(c->backend_session));
    c->device_id[0] = '\0';
    c->paired = false;
    persist(c, false);
}

bool fb_client_restore_credentials(fb_client_t *c, const char *device_id,
                                   const char *access_token,
                                   const char *refresh_token) {
    if (!c || !device_id || !access_token || !refresh_token) return false;
    copy_str(c->device_id, sizeof(c->device_id), device_id);
    copy_str(c->access_token, sizeof(c->access_token), access_token);
    copy_str(c->refresh_token, sizeof(c->refresh_token), refresh_token);
    c->paired = device_id[0] && access_token[0];
    fb_client_backoff_reset(c);
    return c->paired;
}

static bool do_http(fb_client_t *c, const char *method, const char *path,
                    const char *bearer, const char *body, char *resp,
                    size_t cap) {
    if (!c || !c->transport.http || c->base_url[0] == '\0') return false;
    char url[320];
    if (snprintf(url, sizeof(url), "%s%s", c->base_url, path) >=
        (int)sizeof(url))
        return false;
    int status = 0;
    size_t len = 0;
    bool ok = c->transport.http(c->transport.ctx, method, url, bearer,
                                body, &status, resp, cap, &len);
    c->last_http_status = status;
    return ok;
}

static fb_client_result_t parse_token_response(fb_client_t *c,
                                               const char *resp,
                                               bool need_refresh) {
    char dev[FB_CLIENT_ID_MAX], acc[FB_CLIENT_TOKEN_MAX],
        ref[FB_CLIENT_TOKEN_MAX];
    ref[0] = '\0'; dev[0] = '\0';
    if (!json_get_string(resp, "access_token", acc, sizeof(acc)))
        return FB_CLIENT_ERR_PARSE;
    (void)json_get_string(resp, "refresh_token", ref, sizeof(ref));
    if (need_refresh && !ref[0]) return FB_CLIENT_ERR_PARSE;
    if (!need_refresh &&
        !json_get_string(resp, "device_id", dev, sizeof(dev)))
        return FB_CLIENT_ERR_PARSE;
    copy_str(c->access_token, sizeof(c->access_token), acc);
    if (need_refresh) copy_str(c->refresh_token, sizeof(c->refresh_token), ref);
    else {
        copy_str(c->device_id, sizeof(c->device_id), dev);
        copy_str(c->refresh_token, sizeof(c->refresh_token), ref);
    }
    c->paired = true;
    persist(c, true);
    return FB_CLIENT_OK;
}

fb_client_result_t fb_client_pair(fb_client_t *c, const char *code,
                                  const char *name) {
    if (!c || !code || !code[0]) return FB_CLIENT_ERR_INVALID;
    char esc_code[160], esc_name[160], body[512], resp[FB_CLIENT_RESP_MAX];
    if (!json_escape(code, esc_code, sizeof(esc_code)) ||
        !json_escape(name ? name : "FlowBot", esc_name, sizeof(esc_name)))
        return FB_CLIENT_ERR_INVALID;
    snprintf(body, sizeof(body),
             "{\"pairing_code\":\"%s\",\"device_name\":\"%s\"}", esc_code,
             esc_name);
    if (!do_http(c, "POST", "/api/v1/devices/pair", NULL, body, resp,
                 sizeof(resp)))
        return FB_CLIENT_ERR_TRANSPORT;
    if (c->last_http_status < 200 || c->last_http_status >= 300)
        return c->last_http_status == 401 ? FB_CLIENT_ERR_UNAUTHORIZED
                                          : FB_CLIENT_ERR_HTTP;
    fb_client_result_t r = parse_token_response(c, resp, false);
    if (r == FB_CLIENT_OK) fb_client_backoff_reset(c);
    return r;
}

fb_client_result_t fb_client_refresh(fb_client_t *c) {
    if (!c || !c->paired || !c->refresh_token[0])
        return FB_CLIENT_ERR_INVALID;
    char esc[FB_CLIENT_TOKEN_MAX * 2], body[FB_CLIENT_TOKEN_MAX * 2 + 64],
        resp[FB_CLIENT_RESP_MAX], path[192];
    if (!json_escape(c->refresh_token, esc, sizeof(esc)))
        return FB_CLIENT_ERR_INVALID;
    snprintf(body, sizeof(body), "{\"refresh_token\":\"%s\"}", esc);
    snprintf(path, sizeof(path), "/api/v1/devices/%s/auth/refresh",
             c->device_id);
    if (!do_http(c, "POST", path, NULL, body, resp, sizeof(resp)))
        return FB_CLIENT_ERR_TRANSPORT;
    if (c->last_http_status < 200 || c->last_http_status >= 300)
        return c->last_http_status == 401 ? FB_CLIENT_ERR_UNAUTHORIZED
                                          : FB_CLIENT_ERR_HTTP;
    return parse_token_response(c, resp, true);
}

fb_client_result_t fb_client_revoke(fb_client_t *c) {
    if (!c || !c->paired) return FB_CLIENT_ERR_INVALID;
    char resp[512], path[192];
    snprintf(path, sizeof(path), "/api/v1/devices/%s/auth/revoke",
             c->device_id);
    bool ok = do_http(c, "POST", path, c->access_token, "{}",
                      resp, sizeof(resp));
    fb_client_clear_credentials(c); /* always wipe locally */
    if (!ok) return FB_CLIENT_ERR_TRANSPORT;
    return (c->last_http_status >= 200 && c->last_http_status < 300)
               ? FB_CLIENT_OK
               : FB_CLIENT_ERR_HTTP;
}

/* Authenticated request with one refresh+retry on 401. */
static fb_client_result_t authed(fb_client_t *c, const char *method,
                                 const char *path, const char *body,
                                 char *resp, size_t cap) {
    if (!c || !c->paired) return FB_CLIENT_ERR_INVALID;
    if (!do_http(c, method, path, c->access_token, body, resp, cap))
        return FB_CLIENT_ERR_TRANSPORT;
    if (c->last_http_status == 401) {
        fb_client_result_t r = fb_client_refresh(c);
        if (r != FB_CLIENT_OK) return FB_CLIENT_ERR_UNAUTHORIZED;
        if (!do_http(c, method, path, c->access_token, body, resp, cap))
            return FB_CLIENT_ERR_TRANSPORT;
        if (c->last_http_status == 401)
            return FB_CLIENT_ERR_UNAUTHORIZED;
    }
    if (c->last_http_status < 200 || c->last_http_status >= 300)
        return FB_CLIENT_ERR_HTTP;
    return FB_CLIENT_OK;
}

static void device_path(char *out, size_t cap, const fb_client_t *c,
                        const char *suffix) {
    snprintf(out, cap, "/api/v1/devices/%s%s", c->device_id, suffix);
}

fb_client_result_t fb_client_post_status(fb_client_t *c, const char *state,
                                         int battery,
                                         const char *fw) {
    if (!c || !state) return FB_CLIENT_ERR_INVALID;
    char batt[16];
    const char *batt_json = "null";
    if (battery >= 0 && battery <= 100) {
        snprintf(batt, sizeof(batt), "%d", battery);
        batt_json = batt;
    }
    char body[512], resp[1024], path[192];
    snprintf(body, sizeof(body),
             "{\"state\":\"%s\",\"battery_percent\":%s,"
             "\"firmware_version\":\"%s\"}",
             state, batt_json, fw ? fw : "");
    device_path(path, sizeof(path), c, "/status");
    return authed(c, "POST", path, body, resp, sizeof(resp));
}

fb_client_result_t fb_client_get_agent(fb_client_t *c) {
    if (!c) return FB_CLIENT_ERR_INVALID;
    char resp[1024], path[192];
    device_path(path, sizeof(path), c, "/agent");
    fb_client_result_t r = authed(c, "GET", path, NULL, resp, sizeof(resp));
    if (r == FB_CLIENT_OK)
        (void)json_get_string(resp, "agent_id", c->agent_id,
                              sizeof(c->agent_id));
    return r;
}

fb_client_result_t fb_client_post_capabilities(fb_client_t *c, int w, int h,
                                               int bpp, bool touch, int rate,
                                               int chans, const char *fmt) {
    if (!c || w < 1 || h < 1 || bpp < 1 || rate < 1 || chans < 1 || !fmt)
        return FB_CLIENT_ERR_INVALID;
    char body[512], resp[1024], path[192];
    snprintf(body, sizeof(body),
             "{\"capabilities\":{\"display\":{\"width\":%d,\"height\":%d,"
             "\"color_depth_bpp\":%d,\"touch\":%s},"
             "\"audio\":{\"sample_rate_hz\":%d,\"channels\":%d,"
             "\"format\":\"%s\"},\"protocol\":1}}",
             w, h, bpp, touch ? "true" : "false", rate, chans, fmt);
    device_path(path, sizeof(path), c, "/capabilities");
    return authed(c, "POST", path, body, resp, sizeof(resp));
}

fb_client_result_t fb_client_get_config(fb_client_t *c) {
    if (!c) return FB_CLIENT_ERR_INVALID;
    char resp[1024], path[192];
    device_path(path, sizeof(path), c, "/config");
    fb_client_result_t r = authed(c, "GET", path, NULL, resp, sizeof(resp));
    if (r == FB_CLIENT_OK) {
        (void)json_get_string(resp, "name", c->config_name,
                              sizeof(c->config_name));
        (void)json_get_string(resp, "voice", c->config_voice,
                              sizeof(c->config_voice));
        (void)json_get_string(resp, "eye_color", c->config_eye_color,
                              sizeof(c->config_eye_color));
        (void)json_get_string(resp, "agent_id", c->agent_id,
                              sizeof(c->agent_id));
    }
    return r;
}

fb_client_result_t fb_client_ack_notification(fb_client_t *c,
                                              const char *nid) {
    if (!c || !nid) return FB_CLIENT_ERR_INVALID;
    char path[256], resp[512];
    snprintf(path, sizeof(path), "/api/v1/devices/%s/notifications/%s/ack",
             c->device_id, nid);
    return authed(c, "POST", path, "{}", resp, sizeof(resp));
}

fb_client_result_t fb_client_decide_approval_http(fb_client_t *c,
                                                  const char *aid,
                                                  const char *decision) {
    if (!c || !aid || !decision) return FB_CLIENT_ERR_INVALID;
    char path[256], body[128], resp[1024];
    snprintf(path, sizeof(path), "/api/v1/devices/%s/approvals/%s/decision",
             c->device_id, aid);
    snprintf(body, sizeof(body), "{\"decision\":\"%s\"}", decision);
    return authed(c, "POST", path, body, resp, sizeof(resp));
}

fb_client_result_t fb_client_create_voice_session(fb_client_t *c,
                                                  const char *language) {
    if (!c) return FB_CLIENT_ERR_INVALID;
    char body[128], resp[1024], path[192];
    snprintf(body, sizeof(body), "{\"language\":\"%s\"}",
             language ? language : "en");
    device_path(path, sizeof(path), c, "/voice/sessions");
    fb_client_result_t r = authed(c, "POST", path, body, resp, sizeof(resp));
    if (r == FB_CLIENT_OK &&
        !json_get_string(resp, "session_id", c->backend_session,
                         sizeof(c->backend_session)))
        return FB_CLIENT_ERR_PARSE;
    return r;
}

/* --- WebSocket --- */

static fb_client_result_t ws_send(fb_client_t *c, const char *text) {
    if (!c || !c->transport.ws_send) return FB_CLIENT_ERR_TRANSPORT;
    return c->transport.ws_send(c->transport.ctx, text)
               ? FB_CLIENT_OK
               : FB_CLIENT_ERR_TRANSPORT;
}

fb_client_result_t fb_client_ws_ping(fb_client_t *c) {
    return ws_send(c, "{\"v\":1,\"type\":\"ping\"}");
}

fb_client_result_t fb_client_voice_start(fb_client_t *c, const char *sid) {
    if (!c) return FB_CLIENT_ERR_INVALID;
    if (sid && sid[0])
        copy_str(c->backend_session, sizeof(c->backend_session), sid);
    char msg[256];
    snprintf(msg, sizeof(msg),
             "{\"v\":1,\"type\":\"voice.start\",\"session_id\":\"%s\"}",
             c->backend_session);
    return ws_send(c, msg);
}

fb_client_result_t fb_client_voice_feed_audio(fb_client_t *c,
                                              const int16_t *pcm,
                                              size_t count) {
    if (!c || (!pcm && count)) return FB_CLIENT_ERR_INVALID;
    size_t bytes = count * 2;
    size_t b64cap = ((bytes + 2) / 3) * 4 + 1;
    char *b64 = (char *)malloc(b64cap);
    char *msg = (char *)malloc(b64cap + 256);
    if (!b64 || !msg) {
        free(b64); free(msg);
        return FB_CLIENT_ERR_NOMEM;
    }
    if (!fb_b64_encode((const uint8_t *)pcm, bytes, b64, b64cap)) {
        free(b64); free(msg);
        return FB_CLIENT_ERR_INVALID;
    }
    snprintf(msg, b64cap + 256,
             "{\"v\":1,\"type\":\"voice.audio\",\"session_id\":\"%s\","
             "\"audio_b64\":\"%s\",\"format\":\"pcm_s16le\"}",
             c->backend_session, b64);
    fb_client_result_t r = ws_send(c, msg);
    free(b64); free(msg);
    return r;
}

fb_client_result_t fb_client_voice_end(fb_client_t *c) {
    if (!c) return FB_CLIENT_ERR_INVALID;
    char msg[256];
    snprintf(msg, sizeof(msg),
             "{\"v\":1,\"type\":\"voice.end\",\"session_id\":\"%s\"}",
             c->backend_session);
    return ws_send(c, msg);
}

fb_client_result_t fb_client_approval_decision_ws(fb_client_t *c,
                                                  const char *aid,
                                                  const char *decision) {
    if (!c || !aid || !decision) return FB_CLIENT_ERR_INVALID;
    char msg[320];
    snprintf(msg, sizeof(msg),
             "{\"v\":1,\"type\":\"approval.decision\","
             "\"approval_id\":\"%s\",\"decision\":\"%s\"}",
             aid, decision);
    return ws_send(c, msg);
}

uint32_t fb_client_backoff_delay_ms(const fb_client_t *c) {
    if (!c) return 500;
    uint32_t shift = c->backoff_attempt > 6 ? 6 : c->backoff_attempt;
    uint32_t base = 500u << shift;
    if (base > 30000u) base = 30000u;
    uint32_t jitter =
        ((c->backoff_attempt + 1u) * 2654435761u >> 16) % 250u;
    uint32_t d = base + jitter;
    return d > 30000u ? 30000u : d;
}

void fb_client_backoff_reset(fb_client_t *c) {
    if (c) c->backoff_attempt = 0;
}

void fb_client_backoff_advance(fb_client_t *c) {
    if (c && c->backoff_attempt < 1000) c->backoff_attempt++;
}

static void emit(fb_client_t *c, const fb_client_event_t *ev) {
    if (c->on_event) c->on_event(c->event_ctx, ev);
}

fb_client_result_t fb_client_handle_ws_message(fb_client_t *c,
                                               const char *json) {
    if (!c || !json) return FB_CLIENT_ERR_INVALID;
    fb_client_event_t ev;
    memset(&ev, 0, sizeof(ev));
    char type[64];
    if (!json_get_string(json, "type", type, sizeof(type))) {
        copy_str(ev.code, sizeof(ev.code), "bad_json");
        ev.kind = FB_CLIENT_EV_ERROR;
        emit(c, &ev);
        return FB_CLIENT_ERR_PARSE;
    }
    if (strcmp(type, "agent.state") == 0) {
        char state_name[32];
        if (!json_get_string(json, "state", state_name,
                             sizeof(state_name))) {
            copy_str(ev.code, sizeof(ev.code), "bad_agent_state");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        ev.kind = FB_CLIENT_EV_AGENT_STATE;
        if (!fb_agent_state_from_name(state_name, &ev.state)) {
            /* Unknown state: surface as error, never guess a face. */
            copy_str(ev.code, sizeof(ev.code), "unknown_state");
            (void)json_get_string(json, "state", ev.text, sizeof(ev.text));
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        (void)json_get_string(json, "text", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "voice.transcript") == 0) {
        ev.kind = FB_CLIENT_EV_TRANSCRIPT;
        (void)json_get_string(json, "text", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "voice.ready") == 0) {
        ev.kind = FB_CLIENT_EV_VOICE_READY;
        (void)json_get_string(json, "session_id", ev.id, sizeof(ev.id));
    } else if (strcmp(type, "notification") == 0) {
        ev.kind = FB_CLIENT_EV_NOTIFICATION;
        const char *n = strstr(json, "\"notification\"");
        const char *scope = n ? n : json;
        (void)json_get_string(scope, "notification_id", ev.id, sizeof(ev.id));
        (void)json_get_string(scope, "title", ev.title, sizeof(ev.title));
        (void)json_get_string(scope, "body", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "approval.request") == 0) {
        ev.kind = FB_CLIENT_EV_APPROVAL_REQUEST;
        const char *a = strstr(json, "\"approval\"");
        const char *scope = a ? a : json;
        (void)json_get_string(scope, "approval_id", ev.id, sizeof(ev.id));
        (void)json_get_string(scope, "summary", ev.summary, sizeof(ev.summary));
        (void)json_get_string(scope, "risk", ev.risk, sizeof(ev.risk));
    } else if (strcmp(type, "approval.decided") == 0 ||
               strcmp(type, "approval.decision_received") == 0) {
        ev.kind = FB_CLIENT_EV_APPROVAL_DECIDED;
        const char *scope = strstr(json, "\"approval\"");
        if (!scope) scope = json;
        (void)json_get_string(scope, "approval_id", ev.id, sizeof(ev.id));
        (void)json_get_string(json, "decision", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "error") == 0) {
        ev.kind = FB_CLIENT_EV_ERROR;
        (void)json_get_string(json, "code", ev.code, sizeof(ev.code));
    } else {
        ev.kind = FB_CLIENT_EV_ERROR;
        copy_str(ev.code, sizeof(ev.code), "unknown_type");
        copy_str(ev.text, sizeof(ev.text), type);
        emit(c, &ev);
        return FB_CLIENT_OK;
    }
    emit(c, &ev);
    return FB_CLIENT_OK;
}
