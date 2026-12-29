/* Device client core — see include/flowbot/device_client.h. */
#include "flowbot/device_client.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flowbot/protocol.h"
#include "flowbot/json_min.h"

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

/* Strict field extraction via the bounded parser (no substring match). */
static bool json_get_string(const char *json, const char *path, char *out,
                            size_t cap) {
    return fb_json_get(json, path, out, cap);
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


bool fb_b64_decode(const char *in, uint8_t *out, size_t out_cap,
                   size_t *out_len) {
    if (!in || (!out && out_cap) ) return false;
    size_t n = strlen(in);
    if (n % 4 != 0) return false;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        uint32_t v = 0; int pad = 0;
        for (int k = 0; k < 4; k++) {
            char ch = in[i + k]; uint32_t d = 0;
            if (ch >= 'A' && ch <= 'Z') d = ch - 'A';
            else if (ch >= 'a' && ch <= 'z') d = ch - 'a' + 26;
            else if (ch >= '0' && ch <= '9') d = ch - '0' + 52;
            else if (ch == '+') d = 62;
            else if (ch == '/') d = 63;
            else if (ch == '=') { d = 0; pad++; if (k < 2) return false; }
            else return false;
            v = (v << 6) | d;
        }
        if (pad > 2) return false;
        if (i + 4 < n && pad) return false; /* padding only in final group */
        uint8_t bytes[3] = {(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
        size_t take = 3 - (size_t)pad;
        if (o + take > out_cap) return false;
        if (out) memcpy(out + o, bytes, take);
        o += take;
    }
    if (out_len) *out_len = o;
    return true;
}

bool fb_client_approval_already_decided(const fb_client_t *c,
                                        const char *approval_id) {
    if (!c || !approval_id || !approval_id[0]) return false;
    for (size_t i = 0; i < FB_CLIENT_APPROVAL_HISTORY; i++)
        if (c->decided_ids[i][0] && strcmp(c->decided_ids[i], approval_id) == 0)
            return true;
    return false;
}

static void remember_decision(fb_client_t *c, const char *approval_id) {
    if (!c || !approval_id || !approval_id[0]) return;
    copy_str(c->decided_ids[c->decided_head], FB_CLIENT_ID_MAX, approval_id);
    c->decided_head = (c->decided_head + 1) % FB_CLIENT_APPROVAL_HISTORY;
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
    uint32_t h = 2166136261u;
    for (const char *q = c->base_url; *q; q++) { h ^= (unsigned char)*q; h *= 16777619u; }
    c->backoff_seed = h ? h : 1u;
}

void fb_client_set_backoff_seed(fb_client_t *c, uint32_t seed) {
    if (c) c->backoff_seed = seed ? seed : 1u;
}

static void persist(fb_client_t *c, bool save) {
    if (c->transport.creds_store) {
        /* A store that reports failure must not be treated as saved:
         * count it so boot recovery can detect unverified persistence.
         * (Tokens stay usable in RAM; surface via persist_failures.) */
        bool ok = c->transport.creds_store(c->transport.ctx, c->device_id,
                                           c->access_token, c->refresh_token,
                                           save);
        if (!ok) c->persist_failures++;
    }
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
    { uint32_t h = c->backoff_seed ? c->backoff_seed : 2166136261u;
      for (const char *q = c->device_id; *q; q++) { h ^= (unsigned char)*q; h *= 16777619u; }
      c->backoff_seed = h ? h : 1u; }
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
    if (strcmp(decision, "approve") != 0 && strcmp(decision, "deny") != 0)
        return FB_CLIENT_ERR_INVALID;
    if (fb_client_approval_already_decided(c, aid)) return FB_CLIENT_OK; /* idempotent no-op */
    char path[256], body[128], resp[1024];
    snprintf(path, sizeof(path), "/api/v1/devices/%s/approvals/%s/decision",
             c->device_id, aid);
    snprintf(body, sizeof(body), "{\"decision\":\"%s\"}", decision);
    fb_client_result_t r = authed(c, "POST", path, body, resp, sizeof(resp));
    /* Remember only a confirmed decision (2xx, or 409 already-decided
     * == server holds the same terminal state). Never on transport error. */
    if (r == FB_CLIENT_OK || c->last_http_status == 409) {
        remember_decision(c, aid);
        return FB_CLIENT_OK;
    }
    return r;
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
    if (r == FB_CLIENT_OK) c->upload_seq_next = 0; /* per-session sequence */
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
    if (sid && sid[0] && strcmp(sid, c->backend_session) != 0) {
        copy_str(c->backend_session, sizeof(c->backend_session), sid);
        c->upload_seq_next = 0;
    }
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
    if (!c->backend_session[0]) return FB_CLIENT_ERR_INVALID;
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
             "\"seq\":%" PRIu32 ","
             "\"audio_b64\":\"%s\",\"format\":\"pcm_s16le\"}",
             c->backend_session, c->upload_seq_next++, b64);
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
    if (strcmp(decision, "approve") != 0 && strcmp(decision, "deny") != 0)
        return FB_CLIENT_ERR_INVALID;
    if (fb_client_approval_already_decided(c, aid)) return FB_CLIENT_OK; /* never duplicate */
    char msg[320];
    snprintf(msg, sizeof(msg),
             "{\"v\":1,\"type\":\"approval.decision\","
             "\"approval_id\":\"%s\",\"decision\":\"%s\"}",
             aid, decision);
    fb_client_result_t r = ws_send(c, msg);
    if (r == FB_CLIENT_OK) remember_decision(c, aid);
    return r;
}

uint32_t fb_client_backoff_delay_ms(const fb_client_t *c) {
    if (!c) return 500;
    uint32_t shift = c->backoff_attempt > 6 ? 6 : c->backoff_attempt;
    uint32_t base = 500u << shift;
    if (base > 30000u) base = 30000u;
    uint32_t jitter =
        ((c->backoff_seed ^ ((c->backoff_attempt + 1u) * 2654435761u)) >> 16) % 250u;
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
    /* Strict bounded parse: malformed JSON, trailing garbage, duplicate
     * keys or an unsupported version never reach the application. */
    if (!fb_json_validate(json)) {
        copy_str(ev.code, sizeof(ev.code), "bad_json");
        ev.kind = FB_CLIENT_EV_ERROR;
        emit(c, &ev);
        return FB_CLIENT_ERR_PARSE;
    }
    char ver[16];
    if (fb_json_get(json, "v", ver, sizeof(ver)) && strcmp(ver, "1") != 0) {
        copy_str(ev.code, sizeof(ev.code), "unsupported_version");
        ev.kind = FB_CLIENT_EV_ERROR;
        c->stale_events_dropped++;
        emit(c, &ev);
        return FB_CLIENT_ERR_PARSE;
    }
    char type[64];
    if (!json_get_string(json, "type", type, sizeof(type))) {
        copy_str(ev.code, sizeof(ev.code), "bad_json");
        ev.kind = FB_CLIENT_EV_ERROR;
        emit(c, &ev);
        return FB_CLIENT_ERR_PARSE;
    }
    /* Session scoping: any message carrying session_id must match the
     * live backend session (when one is bound). Agent/state/transcript/
     * response events without a session are accepted only when no
     * session is bound (proactive announcements); with a bound session
     * they must match when present, and voice-scoped types must carry it. */
    bool has_sid = json_get_string(json, "session_id", ev.session_id,
                                   sizeof(ev.session_id));
    bool voice_scoped =
        strcmp(type, "voice.transcript") == 0 ||
        strcmp(type, "voice.ready") == 0 ||
        strcmp(type, "voice.response_audio") == 0 ||
        strcmp(type, "voice.response_complete") == 0 ||
        strcmp(type, "agent.state") == 0;
    if (voice_scoped && c->enforce_sessions && c->backend_session[0]) {
        if (!has_sid || strcmp(ev.session_id, c->backend_session) != 0) {
            c->stale_events_dropped++;
            copy_str(ev.code, sizeof(ev.code), "stale_session");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_OK; /* dropped, documented + counted */
        }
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
            copy_str(ev.code, sizeof(ev.code), "unknown_state");
            copy_str(ev.text, sizeof(ev.text), state_name);
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        (void)json_get_string(json, "text", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "voice.transcript") == 0) {
        ev.kind = FB_CLIENT_EV_TRANSCRIPT;
        (void)json_get_string(json, "text", ev.text, sizeof(ev.text));
        copy_str(ev.id, sizeof(ev.id), ev.session_id);
    } else if (strcmp(type, "voice.ready") == 0) {
        ev.kind = FB_CLIENT_EV_VOICE_READY;
        copy_str(ev.id, sizeof(ev.id), ev.session_id);
    } else if (strcmp(type, "voice.response_audio") == 0) {
        /* Decode bounded base64 PCM into a caller-visible view. The
         * staging buffer is client-owned and reused on the next such
         * message; callbacks must copy out (app controller does). */
        static int16_t stage[FB_VOICE_RESPONSE_MAX_SAMPLES]; /* single-owner staging; copy out in callback */
        char fmt[24];
        if (!json_get_string(json, "format", fmt, sizeof(fmt)) ||
            strcmp(fmt, "pcm_s16le") != 0) {
            copy_str(ev.code, sizeof(ev.code), "bad_audio_format");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        char rate[16], chans[8];
        uint32_t rate_hz = 16000;
        if (json_get_string(json, "sample_rate_hz", rate, sizeof(rate)))
            rate_hz = (uint32_t)strtoul(rate, NULL, 10);
        uint32_t nch = 1;
        if (json_get_string(json, "channels", chans, sizeof(chans)))
            nch = (uint32_t)strtoul(chans, NULL, 10);
        if (rate_hz == 0 || nch != 1) {
            copy_str(ev.code, sizeof(ev.code), "bad_audio_format");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        char *b64 = NULL;
        /* audio_b64 lives in the message; decode in place from a copy
         * bounded by FB_JSON_TEXT_MAX via fb_json_get. */
        static char b64buf[FB_CLIENT_AUDIO_B64_MAX];
        if (!json_get_string(json, "audio_b64", b64buf, sizeof(b64buf))) {
            copy_str(ev.code, sizeof(ev.code), "audio_too_large");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        b64 = b64buf;
        size_t raw_len = 0;
        if (!fb_b64_decode(b64, (uint8_t *)stage,
                           sizeof(stage), &raw_len) ||
            (raw_len % 2u) != 0) {
            copy_str(ev.code, sizeof(ev.code), "bad_audio_b64");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
        ev.kind = FB_CLIENT_EV_VOICE_RESPONSE_AUDIO;
        ev.audio.pcm = stage;
        ev.audio.count = raw_len / 2u;
        ev.audio.sample_rate_hz = rate_hz;
        ev.audio.channels = 1;
        { char sq[16];
          if (json_get_string(json, "seq", sq, sizeof(sq)))
              ev.audio.seq = (uint32_t)strtoul(sq, NULL, 10); }
        copy_str(ev.id, sizeof(ev.id), ev.session_id);
    } else if (strcmp(type, "voice.response_complete") == 0) {
        /* Explicit session-scoped end-of-stream: the ONLY signal (with
         * a drained pool) that permits playback completion. */
        ev.kind = FB_CLIENT_EV_VOICE_RESPONSE_COMPLETE;
        copy_str(ev.id, sizeof(ev.id), ev.session_id);
    } else if (strcmp(type, "notification") == 0) {
        ev.kind = FB_CLIENT_EV_NOTIFICATION;
        (void)json_get_string(json, "notification.notification_id", ev.id,
                              sizeof(ev.id));
        if (!ev.id[0])
            (void)json_get_string(json, "notification_id", ev.id, sizeof(ev.id));
        (void)json_get_string(json, "notification.title", ev.title,
                              sizeof(ev.title));
        (void)json_get_string(json, "notification.body", ev.text,
                              sizeof(ev.text));
        if (!ev.id[0]) {
            copy_str(ev.code, sizeof(ev.code), "bad_notification");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
    } else if (strcmp(type, "approval.request") == 0) {
        ev.kind = FB_CLIENT_EV_APPROVAL_REQUEST;
        (void)json_get_string(json, "approval.approval_id", ev.id, sizeof(ev.id));
        if (!ev.id[0])
            (void)json_get_string(json, "approval_id", ev.id, sizeof(ev.id));
        (void)json_get_string(json, "approval.summary", ev.summary,
                              sizeof(ev.summary));
        (void)json_get_string(json, "approval.risk", ev.risk, sizeof(ev.risk));
        if (!ev.id[0]) {
            copy_str(ev.code, sizeof(ev.code), "bad_approval");
            ev.kind = FB_CLIENT_EV_ERROR;
            emit(c, &ev);
            return FB_CLIENT_ERR_PARSE;
        }
    } else if (strcmp(type, "approval.decided") == 0 ||
               strcmp(type, "approval.decision_received") == 0) {
        ev.kind = FB_CLIENT_EV_APPROVAL_DECIDED;
        (void)json_get_string(json, "approval.approval_id", ev.id, sizeof(ev.id));
        if (!ev.id[0])
            (void)json_get_string(json, "approval_id", ev.id, sizeof(ev.id));
        (void)json_get_string(json, "approval.decision", ev.text, sizeof(ev.text));
        if (!ev.text[0])
            (void)json_get_string(json, "decision", ev.text, sizeof(ev.text));
    } else if (strcmp(type, "error") == 0) {
        ev.kind = FB_CLIENT_EV_ERROR;
        (void)json_get_string(json, "code", ev.code, sizeof(ev.code));
        if (!ev.code[0]) copy_str(ev.code, sizeof(ev.code), "error");
    } else if (strcmp(type, "pong") == 0) {
        return FB_CLIENT_OK; /* heartbeat ack: no app event */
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

