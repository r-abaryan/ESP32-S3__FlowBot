/* Application controller — see include/flowbot/app.h.
 *
 * Single owner: only the task calling fb_app_poll() mutates voice/face/
 * playback/approval state. Every other task (audio capture/playback,
 * network worker, WS dispatch, touch) communicates through bounded
 * commands (FB_APP_CMD_*) or the network-request queue; results return
 * as commands. Networking NEVER runs inside poll(): poll enqueues
 * fb_netreq_t items through the platform hook and continues animating
 * (GPT-sol P0-2). Playback completes only on an explicit session-scoped
 * end-of-stream PLUS a drained, actually-written pool (P0-4). Upload
 * counters advance only on worker-confirmed sends (P0-5).
 *
 * Publishing: poll() refreshes an immutable snapshot section of fb_app_t
 * each tick; display/touch tasks read ONLY the snapshot (P0-3). */
#include "flowbot/app.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void app_lock(fb_app_t *a) { if (a && a->lock_cb) a->lock_cb(a->lock_ctx); }
static void app_unlock(fb_app_t *a) { if (a && a->unlock_cb) a->unlock_cb(a->lock_ctx); }

void fb_app_set_lock_callbacks(fb_app_t *app, fb_app_lock_fn lock_fn,
                               fb_app_lock_fn unlock_fn, void *ctx) {
    if (!app) return;
    app->lock_cb = lock_fn;
    app->unlock_cb = unlock_fn;
    app->lock_ctx = ctx;
}

void fb_app_set_net_worker(fb_app_t *app, fb_app_net_enqueue_fn fn, void *ctx) {
    if (!app) return;
    app->net_enqueue = fn;
    app->net_ctx = ctx;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void fb_app_init(fb_app_t *app, fb_client_t *client, fb_hal_t *hal,
                 const fb_config_t *config) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
    app->client = client;
    app->hal = hal;
    fb_config_t cfg;
    if (config) cfg = *config; else fb_config_default(&cfg);
    fb_face_init(&app->face, &cfg);
    fb_voice_init(&app->voice);
    fb_prov_init(&app->prov, false, NULL);
    app->pb_inflight_slot = -1;
    app->snap_face = FB_STATE_IDLE;
}

void fb_app_bind_client(fb_app_t *app) {
    if (!app || !app->client) return;
    app->client->on_event = fb_app_on_client_event;
    app->client->event_ctx = app;
    app->client->enforce_sessions = true;
}

static bool post_unlocked(fb_app_t *app, const fb_app_cmd_t *cmd) {
    if (app->q_count >= FB_APP_QUEUE_LEN) {
        app->stats.queue_dropped++;
        return false;
    }
    size_t tail = (app->q_head + app->q_count) % FB_APP_QUEUE_LEN;
    app->queue[tail] = *cmd;
    app->q_count++;
    return true;
}

bool fb_app_post(fb_app_t *app, const fb_app_cmd_t *cmd) {
    if (!app || !cmd) return false;
    app_lock(app);
    bool ok = post_unlocked(app, cmd);
    app_unlock(app);
    return ok;
}

static bool post_simple(fb_app_t *app, fb_app_cmd_kind_t k) {
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = k;
    return fb_app_post(app, &c);
}

bool fb_app_ptt_down(fb_app_t *app) { return post_simple(app, FB_APP_CMD_PTT_DOWN); }
bool fb_app_ptt_up(fb_app_t *app) { return post_simple(app, FB_APP_CMD_PTT_UP); }
bool fb_app_approve(fb_app_t *app) { return post_simple(app, FB_APP_CMD_APPROVE); }
bool fb_app_deny(fb_app_t *app) { return post_simple(app, FB_APP_CMD_DENY); }

/* Capture producer (audio task): copy into the staging ring tagged with
 * the ORIGIN session, then post a CAPTURE_CHUNK command carrying that
 * session. The controller rejects chunks whose origin session is no
 * longer live (P1-13) instead of re-associating them with a new turn. */
bool fb_app_capture_feed_tagged(fb_app_t *app, const int16_t *pcm, size_t count,
                                uint32_t origin_session) {
    if (!app || (!pcm && count)) return false;
    if (count > FB_APP_CAPTURE_SLOT_SAMPLES) return false;
    app_lock(app);
    if (app->capture_stage_count >= FB_APP_CAPTURE_SLOTS) {
        app->stats.queue_dropped++;
        app_unlock(app);
        return false;
    }
    size_t slot = app->capture_stage_prod;
    if (count) memcpy(app->capture_stage[slot], pcm, count * sizeof(int16_t));
    app->capture_stage_counts[slot] = count;
    app->capture_stage_sessions[slot] = origin_session;
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_CAPTURE_CHUNK;
    c.arg = (int32_t)slot;
    c.session = origin_session;
    if (!post_unlocked(app, &c)) {
        app->capture_stage_counts[slot] = 0;
        app->capture_stage_sessions[slot] = 0;
        app_unlock(app);
        return false;
    }
    app->capture_stage_prod = (slot + 1) % FB_APP_CAPTURE_SLOTS;
    app->capture_stage_count++;
    app_unlock(app);
    return true;
}

bool fb_app_capture_feed(fb_app_t *app, const int16_t *pcm, size_t count) {
    /* Legacy convenience: tag with the live session at feed time. The
     * firmware capture task uses fb_app_capture_feed_tagged() with the
     * session it actually captured for (P1-13). */
    if (!app) return false;
    uint32_t sid = fb_voice_session_id(&app->voice);
    return fb_app_capture_feed_tagged(app, pcm, count, sid);
}

void fb_app_on_client_event(void *ctx, const fb_client_event_t *ev) {
    fb_app_t *app = (fb_app_t *)ctx;
    if (!app || !ev) return;
    app_lock(app);
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_CLIENT_EVENT;
    c.event = *ev;
    if (ev->kind == FB_CLIENT_EV_VOICE_RESPONSE_AUDIO && ev->audio.pcm) {
        if (app->pending_audio_count > 0) {
            app->stats.stale_events_dropped++;
            app_unlock(app);
            return;
        }
        size_t cap = FB_VOICE_RESPONSE_MAX_SAMPLES;
        if (ev->audio.count > cap) {
            app->stats.stale_events_dropped++;
            app_unlock(app);
            return;
        }
        memcpy(app->pending_audio, ev->audio.pcm,
               ev->audio.count * sizeof(int16_t));
        app->pending_audio_count = ev->audio.count;
        copy_str(app->pending_audio_session,
                 sizeof(app->pending_audio_session), ev->session_id);
        c.arg = (int32_t)ev->audio.count;
        c.session = ev->audio.seq;
        c.event.audio.pcm = NULL;
        c.event.audio.seq = ev->audio.seq;
    }
    if (ev->session_id[0])
        copy_str(c.event.session_id, sizeof(c.event.session_id), ev->session_id);
    if (!post_unlocked(app, &c)) {
        app->stats.queue_dropped++;
        if (ev->kind == FB_CLIENT_EV_VOICE_RESPONSE_AUDIO)
            app->pending_audio_count = 0;
    }
    app_unlock(app);
}

static void set_face(fb_app_t *app, fb_state_t s) {
    fb_face_set_state(&app->face, s);
}

static void drain_playback(fb_app_t *app) {
    app->pb_head = 0;
    app->pb_count = 0;
    app->pb_tail = 0;
    app->pb_inflight_slot = -1;
    app->pb_started_sent = false;
    app->pb_eos_received = false;
    app->pb_turn_session = 0;
    app->pb_seq_started = false;
    app->pb_next_seq = 0;
    app->pb_chunks_received = 0;
    app->playback_level = 0.0f;
    for (size_t i = 0; i < FB_APP_PLAYBACK_SLOTS; i++) {
        app->playback_counts[i] = 0;
        app->playback_sessions[i] = 0;
    }
}

/* ---- network worker seam -------------------------------------------------
 * The controller enqueues COPIED requests; the worker (firmware net task
 * or host fb_app_net_worker_step) executes them OUTSIDE poll and posts
 * FB_APP_CMD_NET_RESULT back. poll() observes results and only then
 * advances upload counters / turn phases. Default (no hook installed):
 * requests execute through an internal one-slot step executed by the
 * CALLER's task between polls (host tests/simulator), which keeps the
 * same async discipline — poll never blocks on transport. */
static bool internal_net_enqueue(void *ctx, const fb_netreq_t *req);

static bool net_submit(fb_app_t *app, const fb_netreq_t *req) {
    if (!app || !req) return false;
    fb_app_net_enqueue_fn fn =
        app->net_enqueue ? app->net_enqueue : internal_net_enqueue;
    void *ctx = app->net_enqueue ? app->net_ctx : app;
    if (!fn(ctx, req)) {
        app->stats.net_dropped++;
        return false;
    }
    app->stats.net_enqueued++;
    app->net_busy = true;
    app->net_inflight = req->kind;
    app->net_inflight_session = req->voice_session;
    return true;
}

typedef struct {
    fb_netreq_t q[FB_APP_NET_QUEUE_LEN];
    size_t head, count;
} internal_netq_t;
static internal_netq_t s_internal_q;

static bool internal_net_enqueue(void *ctx, const fb_netreq_t *req) {
    (void)ctx;
    internal_netq_t *q = &s_internal_q;
    if (q->count >= FB_APP_NET_QUEUE_LEN) return false;
    q->q[(q->head + q->count) % FB_APP_NET_QUEUE_LEN] = *req;
    q->count++;
    return true;
}

/* Worker-side step: run ONE queued request against the client, then post
 * the result. MUST NOT be called from fb_app_poll. */
bool fb_app_net_worker_step(fb_app_t *app) {
    if (!app || !app->client) return false;
    internal_netq_t *q = &s_internal_q;
    if (q->count == 0) return false;
    fb_netreq_t req = q->q[q->head];
    q->head = (q->head + 1) % FB_APP_NET_QUEUE_LEN;
    q->count--;
    fb_client_t *c = app->client;
    fb_client_result_t r = FB_CLIENT_ERR_INVALID;
    switch (req.kind) {
    case FB_NETREQ_CREATE_SESSION:
        r = fb_client_create_voice_session(c, "en");
        break;
    case FB_NETREQ_VOICE_START:
        r = fb_client_voice_start(c, req.sid[0] ? req.sid : NULL);
        break;
    case FB_NETREQ_VOICE_AUDIO:
        r = req.count ? fb_client_voice_feed_audio(c, req.pcm, req.count)
                      : FB_CLIENT_ERR_INVALID;
        break;
    case FB_NETREQ_VOICE_END:
        r = fb_client_voice_end(c);
        break;
    case FB_NETREQ_APPROVAL_HTTP:
        r = fb_client_decide_approval_http(c, req.id, req.text);
        break;
    case FB_NETREQ_ACK_NOTIFICATION:
        r = fb_client_ack_notification(c, req.id);
        break;
    case FB_NETREQ_POST_STATUS:
        r = fb_client_post_status(c, req.text[0] ? req.text : "idle", -1,
                                  "flowbot-app");
        break;
    case FB_NETREQ_GET_CONFIG:
        r = fb_client_get_config(c);
        break;
    default:
        r = FB_CLIENT_ERR_INVALID;
        break;
    }
    fb_app_net_post_result(app, &req, r == FB_CLIENT_OK);
    return true;
}

void fb_app_net_post_result(fb_app_t *app, const fb_netreq_t *req, bool ok) {
    if (!app || !req) return;
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_NET_RESULT;
    c.session = req->voice_session;
    c.seq = req->seq;
    c.arg = ok ? 1 : 0;
    /* Kind rides in event.code; audio sample count in event.audio.count. */
    snprintf(c.event.code, sizeof(c.event.code), "%d", (int)req->kind);
    c.event.audio.count = req->count;
    c.event.audio.pcm = NULL;
    copy_str(c.event.id, sizeof(c.event.id), req->id);
    copy_str(c.event.session_id, sizeof(c.event.session_id), req->sid);
    (void)fb_app_post(app, &c);
}

static fb_netreq_kind_t net_inflight_kind(fb_app_t *app, const fb_app_cmd_t *cmd) {
    (void)app;
    return (fb_netreq_kind_t)atoi(cmd->event.code);
}

/* Hand one queued capture frame to the worker (copy out of the voice
 * pool slot, which is disposible immediately after the copy). Returns
 * true when the worker accepted it. Counters move only on ack. */
static bool upload_one_frame(fb_app_t *app, uint32_t sid) {
    fb_voice_frame_t fr;
    if (!fb_voice_pop_frame(&app->voice, &fr)) return false;
    fb_netreq_t req;
    memset(&req, 0, sizeof(req));
    req.kind = FB_NETREQ_VOICE_AUDIO;
    req.voice_session = sid;
    req.seq = fr.seq;
    if (app->client) copy_str(req.sid, sizeof(req.sid),
                              app->client->backend_session);
    size_t n = fr.count < FB_APP_CAPTURE_SLOT_SAMPLES
                   ? fr.count
                   : FB_APP_CAPTURE_SLOT_SAMPLES;
    if (n) memcpy(req.pcm, fr.samples, n * sizeof(int16_t));
    req.count = n;
    bool queued = net_submit(app, &req);
    fb_voice_frame_dispose(&fr);
    if (!queued) {
        app->stats.upload_failed_frames++;
    }
    return queued;
}

static void maybe_finalize_upload(fb_app_t *app, uint32_t sid, uint64_t now_ms) {
    if (!app->backend_turn_open || app->audio_upload_pending > 0 ||
        app->net_busy || app->upload_failed) return;
    if (fb_voice_queued_frames(&app->voice) > 0) return;
    if (!app->voice.submitted) return;
    (void)sid; (void)now_ms;
    if (!app->client) { app->backend_turn_open = false; return; }
    fb_netreq_t req;
    memset(&req, 0, sizeof(req));
    req.kind = FB_NETREQ_VOICE_END;
    req.voice_session = sid;
    copy_str(req.sid, sizeof(req.sid), app->client->backend_session);
    (void)net_submit(app, &req);
    app->backend_turn_open = false;
}

static void handle_net_result(fb_app_t *app, const fb_app_cmd_t *cmd) {
    fb_netreq_kind_t kind = net_inflight_kind(app, cmd);
    bool ok = cmd->arg != 0;
    app->net_busy = false;
    app->net_inflight = FB_NETREQ_NONE;
    if (ok) app->stats.net_completed++; else app->stats.net_failed++;
    uint32_t sid = fb_voice_session_id(&app->voice);
    switch (kind) {
    case FB_NETREQ_CREATE_SESSION:
        app->create_pending = false;
        if (ok && sid == cmd->session) { /* flush in LISTENING or THINKING */
            app->backend_turn_open = true;
            fb_netreq_t req;
            memset(&req, 0, sizeof(req));
            req.kind = FB_NETREQ_VOICE_START;
            req.voice_session = sid;
            if (app->client) copy_str(req.sid, sizeof(req.sid),
                                      app->client->backend_session);
            app->voice_start_pending = true;
            (void)net_submit(app, &req);
            /* Flush capture accumulated while create was in flight. */
            size_t guard = 0;
            while (fb_voice_queued_frames(&app->voice) > 0 &&
                   guard++ < FB_VOICE_QUEUE_FRAMES)
                if (upload_one_frame(app, sid)) app->audio_upload_pending++;
        } else if (!ok && sid == cmd->session) {
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TRANSPORT);
            app->stats.failed_turns++;
        }
        break;
    case FB_NETREQ_VOICE_START:
        app->voice_start_pending = false;
        if (!ok) {
            app->upload_failed = true;
            app->stats.upload_failed_frames++;
            if (sid == cmd->session && app->voice.state == FB_VOICE_LISTENING) {
                (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TRANSPORT);
                app->stats.failed_turns++;
            }
        }
        break;
    case FB_NETREQ_VOICE_AUDIO:
        if (app->audio_upload_pending > 0) app->audio_upload_pending--;
        if (ok) {
            app->stats.uploaded_frames++;
            app->stats.captured_samples += (uint32_t)cmd->event.audio.count;
        } else {
            /* NEVER count a failed send as uploaded (P0-5). Bounded
             * retry: one requeue attempt is the caller's policy via
             * upload_failed + deferred re-upload next session. */
            app->stats.upload_failed_frames++;
            app->stats.upload_retries++;
            app->upload_failed = true;
            if (sid == cmd->session &&
                (app->voice.state == FB_VOICE_LISTENING ||
                 app->voice.state == FB_VOICE_THINKING)) {
                (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TRANSPORT);
                app->stats.failed_turns++;
            }
        }
        break;
    case FB_NETREQ_VOICE_END:
        if (!ok) app->upload_failed = true;
        break;
    case FB_NETREQ_APPROVAL_HTTP:
        if (ok) {
            if (app->pending_approval[0] &&
                strcmp(app->pending_approval, cmd->event.id) == 0)
                app->pending_approval[0] = '\0';
            app->stats.approvals_decided++;
        }
        break;
    case FB_NETREQ_ACK_NOTIFICATION:
        if (ok) app->stats.notifications_acked++;
        break;
    case FB_NETREQ_POST_STATUS:
        if (ok && !app->online) {
            app->online = true;
            if (app->client) fb_client_backoff_reset(app->client);
            app->stats.reconnects++;
        }
        break;
    default:
        break;
    }
}

static void handle_client_event(fb_app_t *app, const fb_app_cmd_t *cmd) {
    const fb_client_event_t *ev = &cmd->event;
    uint32_t sid = fb_voice_session_id(&app->voice);
    switch (ev->kind) {
    case FB_CLIENT_EV_VOICE_READY:
        if (sid && app->client && app->client->backend_session[0] &&
            ev->session_id[0] &&
            strcmp(ev->session_id, app->client->backend_session) != 0) {
            app->stats.stale_events_dropped++;
            return;
        }
        break;
    case FB_CLIENT_EV_VOICE_RESPONSE_AUDIO: {
        if (app->client && app->client->backend_session[0] && ev->session_id[0] &&
            strcmp(ev->session_id, app->client->backend_session) != 0) {
            app->stats.stale_events_dropped++;
            app_lock(app);
            app->pending_audio_count = 0;
            app_unlock(app);
            return;
        }
        size_t n = cmd->arg > 0 ? (size_t)cmd->arg : 0;
        uint32_t seq = cmd->session;
        app_lock(app);
        if (n == 0 || n > FB_VOICE_RESPONSE_MAX_SAMPLES ||
            n != app->pending_audio_count) {
            app->stats.stale_events_dropped++;
            app->pending_audio_count = 0;
            app_unlock(app);
            return;
        }
        if (app->pb_turn_session != 0 && sid &&
            app->pb_turn_session != sid) {
            app->stats.stale_events_dropped++;
            app->pending_audio_count = 0;
            app_unlock(app);
            return;
        }
        /* Sequence discipline: sequenced chunks must arrive in order;
         * a gap means missing audio — count it, never play corrupt. */
        if (seq != 0 || app->pb_seq_started) {
            if (app->pb_seq_started && seq != app->pb_next_seq) {
                app->stats.stale_events_dropped++;
                app->pending_audio_count = 0;
                app_unlock(app);
                return;
            }
            app->pb_seq_started = true;
            app->pb_next_seq = seq + 1;
        }
        if (app->pb_turn_session == 0) app->pb_turn_session = sid;
        size_t off = 0;
        size_t dropped = 0;
        while (off < n) {
            if (app->pb_count >= FB_APP_PLAYBACK_SLOTS) { dropped = n - off; break; }
            size_t slot = app->pb_tail;
            size_t chunk = n - off;
            if (chunk > FB_APP_PLAYBACK_SLOT_SAMPLES) chunk = FB_APP_PLAYBACK_SLOT_SAMPLES;
            memcpy(app->playback_pool[slot], app->pending_audio + off,
                   chunk * sizeof(int16_t));
            app->playback_counts[slot] = chunk;
            app->playback_sessions[slot] = sid;
            app->pb_tail = (slot + 1) % FB_APP_PLAYBACK_SLOTS;
            app->pb_count++;
            app->pb_chunks_received++;
            off += chunk;
        }
        if (dropped) app->stats.playback_overflow++;
        app->pending_audio_count = 0;
        app_unlock(app);
        if (app->voice.state == FB_VOICE_THINKING && sid)
            (void)fb_voice_response_started(&app->voice, sid);
        break;
    }
    case FB_CLIENT_EV_VOICE_RESPONSE_COMPLETE: {
        /* P0-4: explicit end-of-stream. Only now may a drained pool
         * complete the turn (checked in the playback-apply path). */
        if (sid && app->client && app->client->backend_session[0] &&
            ev->session_id[0] &&
            strcmp(ev->session_id, app->client->backend_session) != 0) {
            app->stats.stale_events_dropped++;
            return;
        }
        if (app->pb_turn_session && sid && app->pb_turn_session != sid) {
            app->stats.stale_events_dropped++;
            return;
        }
        app->pb_eos_received = true;
        app->stats.eos_received++;
        break;
    }
    case FB_CLIENT_EV_AGENT_STATE: {
        if (ev->state == FB_STATE_SUCCESS) {
            if (app->voice.state == FB_VOICE_SPEAKING &&
                !app->voice.playing) {
                app->success_until_ms = app->now_ms + 1500;
            } else if (app->voice.state != FB_VOICE_SPEAKING) {
                app->success_until_ms = app->now_ms + 1500;
            }
        }
        (void)ev;
        break;
    }
    case FB_CLIENT_EV_TRANSCRIPT:
        copy_str(app->last_transcript, sizeof(app->last_transcript), ev->text);
        break;
    case FB_CLIENT_EV_NOTIFICATION:
        copy_str(app->last_notification_id, sizeof(app->last_notification_id), ev->id);
        copy_str(app->last_notification_title, sizeof(app->last_notification_title), ev->title);
        app->stats.notifications_shown++;
        break;
    case FB_CLIENT_EV_APPROVAL_REQUEST:
        copy_str(app->pending_approval, sizeof(app->pending_approval), ev->id);
        copy_str(app->pending_summary, sizeof(app->pending_summary), ev->summary);
        copy_str(app->pending_risk, sizeof(app->pending_risk), ev->risk);
        break;
    case FB_CLIENT_EV_APPROVAL_DECIDED:
        if (app->pending_approval[0] && ev->id[0] &&
            strcmp(ev->id, app->pending_approval) == 0)
            app->pending_approval[0] = '\0';
        break;
    case FB_CLIENT_EV_ERROR:
        if (sid && (app->voice.state == FB_VOICE_THINKING ||
                    app->voice.state == FB_VOICE_SPEAKING ||
                    app->voice.state == FB_VOICE_LISTENING)) {
            if (strcmp(ev->code, "stale_session") != 0) {
                (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_BACKEND);
                drain_playback(app);
                app->stats.failed_turns++;
            }
        }
        break;
    default:
        break;
    }
}

static void decide_approval(fb_app_t *app, const char *decision) {
    if (!app->client || !app->pending_approval[0]) return;
    if (fb_client_approval_already_decided(app->client, app->pending_approval))
        return; /* idempotent: never re-send (client-side history too) */
    fb_netreq_t req;
    memset(&req, 0, sizeof(req));
    req.kind = FB_NETREQ_APPROVAL_HTTP;
    copy_str(req.id, sizeof(req.id), app->pending_approval);
    copy_str(req.text, sizeof(req.text), decision);
    (void)net_submit(app, &req);
}

bool fb_app_playback_next(fb_app_t *app, int16_t *dst, size_t cap,
                          size_t *count_out) {
    if (!app || !dst || !count_out) return false;
    app_lock(app);
    bool ok = false;
    if (app->pb_count > 0) {
        size_t slot = app->pb_head;
        size_t n = app->playback_counts[slot];
        if (n > cap) n = cap;
        memcpy(dst, app->playback_pool[slot], n * sizeof(int16_t));
        *count_out = n;
        ok = true;
    }
    app_unlock(app);
    return ok;
}

/* Audio-task claim: hand out the head slot (borrowed until done via
 * queue). The slot cannot be overwritten while in flight (P1-13). */
bool fb_app_playback_claim(fb_app_t *app, const int16_t **pcm_out,
                           size_t *count_out, uint32_t *session_out) {
    if (!app || !pcm_out || !count_out) return false;
    app_lock(app);
    if (app->pb_inflight_slot >= 0 || app->pb_count == 0) {
        app_unlock(app);
        return false;
    }
    size_t slot = app->pb_head;
    uint32_t sid = fb_voice_session_id(&app->voice);
    if (app->playback_sessions[slot] != sid) {
        /* Stale slot from a previous turn: drop it, never claim. */
        app->stats.stale_events_dropped++;
        app->playback_counts[slot] = 0;
        app->playback_sessions[slot] = 0;
        app->pb_head = (slot + 1) % FB_APP_PLAYBACK_SLOTS;
        app->pb_count--;
        app_unlock(app);
        return false;
    }
    app->pb_inflight_slot = (int)slot;
    *pcm_out = app->playback_pool[slot];
    *count_out = app->playback_counts[slot];
    if (session_out) *session_out = app->playback_sessions[slot];
    app_unlock(app);
    return true;
}

void fb_app_playback_done_via_queue(fb_app_t *app, bool ok) {
    if (!app) return;
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_PLAYBACK_CLAIM_DONE;
    c.arg = ok ? 1 : 0;
    (void)fb_app_post(app, &c);
}

/* Controller-applied playback completion (runs inside poll only). */
static void apply_playback_done(fb_app_t *app, bool ok) {
    if (app->pb_inflight_slot < 0 || app->pb_count == 0) return;
    size_t slot = (size_t)app->pb_inflight_slot;
    app->pb_inflight_slot = -1;
    float peak = 0.0f;
    for (size_t i = 0; i < app->playback_counts[slot]; i++) {
        float a = (app->playback_pool[slot][i] < 0
                       ? -(float)app->playback_pool[slot][i]
                       : (float)app->playback_pool[slot][i]) / 32768.0f;
        if (a > peak) peak = a;
    }
    app->playback_level = ok ? peak : 0.0f;
    app->playback_counts[slot] = 0;
    app->playback_sessions[slot] = 0;
    app->pb_head = (slot + 1) % FB_APP_PLAYBACK_SLOTS;
    app->pb_count--;
    app->stats.playback_chunks_written++;
    app->pb_started_sent = true;
    uint32_t sid = fb_voice_session_id(&app->voice);
    if (!ok) {
        app->playback_level = 0.0f;
        if (sid && app->voice.state == FB_VOICE_SPEAKING) {
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TRANSPORT);
            app->stats.failed_turns++;
        }
        return;
    }
    if (sid && app->voice.state == FB_VOICE_SPEAKING && !app->voice.playing)
        (void)fb_voice_playback_started(&app->voice, sid);
    /* P0-4 completion gate: pool drained AND explicit EOS received.
     * Queue starvation alone never completes the turn. */
    if (ok && app->pb_count == 0 && app->pb_eos_received && sid &&
        app->voice.state == FB_VOICE_SPEAKING && app->voice.playing) {
        (void)fb_voice_playback_completed(&app->voice, sid);
        app->stats.played_turns++;
        app->success_until_ms = app->now_ms + 1500;
        app->playback_level = 0.0f;
        drain_playback(app);
    } else if (ok && app->pb_count == 0 && !app->pb_eos_received &&
               app->voice.state == FB_VOICE_SPEAKING) {
        app->stats.playback_underruns++; /* starved: awaiting EOS/stream */
    }
}

/* Legacy direct-apply entry points retained for host-internal playback
 * (simulator poll drives them from the controller task itself). They
 * apply under the app lock but are documented controller-task only. */
void fb_app_playback_done_claimed(fb_app_t *app, bool ok) {
    if (!app) return;
    app_lock(app);
    apply_playback_done(app, ok);
    app_unlock(app);
}

void fb_app_playback_chunk_done(fb_app_t *app, bool ok) {
    /* Internal (unclaimed) completion path: the simulator's inline
     * playback copies via fb_app_playback_next then reports done here.
     * Equivalent to releasing the head slot without a claim. */
    if (!app) return;
    app_lock(app);
    if (app->pb_inflight_slot >= 0 || app->pb_count == 0) {
        app_unlock(app);
        return;
    }
    app->pb_inflight_slot = (int)app->pb_head;
    apply_playback_done(app, ok);
    app_unlock(app);
}

void fb_app_factory_reset(fb_app_t *app) {
    if (!app) return;
    if (app->pending_approval[0]) app->pending_approval[0] = '\0';
    drain_playback(app);
    fb_voice_cancel(&app->voice);
    fb_voice_reset(&app->voice);
    if (app->client) fb_client_clear_credentials(app->client);
    fb_prov_init(&app->prov, false, NULL);
    (void)fb_prov_handle(&app->prov, FB_PROV_EV_RESET, NULL, NULL, NULL);
    app->online = false;
    app->backend_turn_open = false;
    app->create_pending = false;
    app->voice_start_pending = false;
    app->upload_failed = false;
    app->audio_upload_pending = 0;
    app->net_busy = false;
    set_face(app, FB_STATE_IDLE);
}

static void publish_snapshot(fb_app_t *app, fb_state_t face_state) {
    app->snap_face = face_state;
    app->snap_is_approval = app->pending_approval[0] != '\0';
    copy_str(app->snap_approval_id, sizeof(app->snap_approval_id),
             app->pending_approval);
    copy_str(app->snap_approval_summary, sizeof(app->snap_approval_summary),
             app->pending_summary);
    copy_str(app->snap_approval_risk, sizeof(app->snap_approval_risk),
             app->pending_risk);
    copy_str(app->snap_notification_id, sizeof(app->snap_notification_id),
             app->last_notification_id);
    copy_str(app->snap_notification_title, sizeof(app->snap_notification_title),
             app->last_notification_title);
    app->snap_online = app->online;
    app->snap_net_connected = app->net_connected;
    app->snap_recording = app->voice.state == FB_VOICE_LISTENING &&
                          app->voice.capturing;
    app->snap_playing = app->voice.state == FB_VOICE_SPEAKING &&
                        app->voice.playing;
    app->snap_diag = app->diag_mode;
    app->snap_ms = app->now_ms;
    fb_app_diag_line(app, app->snap_diag_line, sizeof(app->snap_diag_line));
    copy_str(app->snap_prov_state, sizeof(app->snap_prov_state),
             fb_prov_state_name(app->prov.state));
    app->snap_persist_failures = app->client ? app->client->persist_failures : 0;
}

void fb_app_poll(fb_app_t *app, uint64_t now_ms, uint32_t dt_ms) {
    if (!app) return;
    app->now_ms = now_ms;
    /* Bounded dequeue under lock; handling (incl. worker submits) runs
     * unlocked so producers never wait on controller work. */
    size_t budget = FB_APP_QUEUE_LEN;
    while (budget-- > 0) {
        fb_app_cmd_t cmd;
        app_lock(app);
        if (app->q_count == 0) { app_unlock(app); break; }
        cmd = app->queue[app->q_head];
        app->q_head = (app->q_head + 1) % FB_APP_QUEUE_LEN;
        app->q_count--;
        app_unlock(app);
        switch (cmd.kind) {
        case FB_APP_CMD_PTT_DOWN: {
            if (app->voice.state == FB_VOICE_SPEAKING) {
                if (app->hal && app->hal->audio.interrupt_playback)
                    (void)app->hal->audio.interrupt_playback(app->hal->audio.ctx);
                drain_playback(app);
                app->stats.interrupted_turns++;
            }
            /* Any new turn invalidates in-flight capture/playback tags. */
            app->backend_turn_open = false;
            app->create_pending = false;
            app->voice_start_pending = false;
            app->upload_failed = false;
            app->audio_upload_pending = 0;
            app->deferred_upload = false;
            drain_playback(app);
            if (fb_voice_ptt_begin(&app->voice, 0) == FB_VOICE_OK) {
                uint32_t sid = fb_voice_session_id(&app->voice);
                (void)fb_voice_capture_started(&app->voice, sid);
                app->state_since_ms = now_ms;
                app->pb_eos_received = false;
                if (app->client && app->client->paired) {
                    fb_netreq_t req;
                    memset(&req, 0, sizeof(req));
                    req.kind = FB_NETREQ_CREATE_SESSION;
                    req.voice_session = sid;
                    app->create_pending = true;
                    (void)net_submit(app, &req);
                }
            }
            break;
        }
        case FB_APP_CMD_PTT_UP: {
            uint32_t sid = fb_voice_session_id(&app->voice);
            if (sid && fb_voice_ptt_end(&app->voice, sid) == FB_VOICE_OK) {
                app->state_since_ms = now_ms;
                /* Request committed: upload streams async via the worker,
                 * but the turn is submitted from here (gates response). */
                (void)fb_voice_request_submitted(&app->voice, sid);
                if (app->client && !app->backend_turn_open &&
                    !app->create_pending) {
                    app->deferred_upload = true;
                }
            }
            break;
        }
        case FB_APP_CMD_CAPTURE_CHUNK: {
            uint32_t sid = fb_voice_session_id(&app->voice);
            size_t slot = cmd.arg >= 0 ? (size_t)cmd.arg : 0;
            app_lock(app);
            bool consumed = false;
            if (app->capture_stage_count > 0 &&
                slot == app->capture_stage_head) {
                uint32_t origin = app->capture_stage_sessions[slot];
                size_t n = app->capture_stage_counts[slot];
                /* P1-13: origin session must be the live session (or the
                 * producer tagged 0 = live-at-feed). Stale chunks from a
                 * cancelled/previous turn are dropped + counted. */
                if (sid && (origin == 0 || origin == sid) &&
                    app->voice.state == FB_VOICE_LISTENING) {
                    fb_voice_result_t r =
                        fb_voice_feed_pcm(&app->voice, sid,
                                          app->capture_stage[slot], n);
                    if (r == FB_VOICE_ERR_QUEUE_FULL)
                        app->deferred_upload = true; /* backpressure noted */
                } else {
                    app->stats.stale_events_dropped++;
                }
                app->capture_stage_counts[slot] = 0;
                app->capture_stage_sessions[slot] = 0;
                app->capture_stage_head =
                    (app->capture_stage_head + 1) % FB_APP_CAPTURE_SLOTS;
                app->capture_stage_count--;
                consumed = true;
            } else {
                app->stats.queue_dropped++;
            }
            app_unlock(app);
            if (consumed) {
                app->stats.capture_chunks++;
                /* P1-14: stream continuously while recording (bounded by
                 * the voice pool); enforce the communicated limit. */
                if (sid && app->voice.state == FB_VOICE_LISTENING) {
                    size_t held_ms = (size_t)(app->voice.samples_captured * 1000 /
                                              FB_VOICE_SAMPLE_RATE_HZ);
                    if (held_ms >= FB_APP_MAX_RECORD_MS) {
                        app->stats.recording_limit_hits++;
                        uint32_t s2 = fb_voice_session_id(&app->voice);
                        if (s2 && fb_voice_ptt_end(&app->voice, s2) == FB_VOICE_OK) {
                            app->state_since_ms = now_ms;
                            (void)fb_voice_request_submitted(&app->voice, s2);
                            if (!app->backend_turn_open && !app->create_pending)
                                app->deferred_upload = true;
                        }
                    } else if (app->backend_turn_open &&
                               !app->voice_start_pending) {
                        size_t guard = 0;
                        while (fb_voice_queued_frames(&app->voice) > 0 &&
                               app->audio_upload_pending < 8 &&
                               guard++ < FB_VOICE_QUEUE_FRAMES) {
                            if (upload_one_frame(app, sid))
                                app->audio_upload_pending++;
                            else
                                break;
                        }
                    }
                }
            }
            break;
        }
        case FB_APP_CMD_APPROVE: decide_approval(app, "approve"); break;
        case FB_APP_CMD_DENY: decide_approval(app, "deny"); break;
        case FB_APP_CMD_ACK_NOTIFICATION:
            if (app->client && app->last_notification_id[0]) {
                fb_netreq_t req;
                memset(&req, 0, sizeof(req));
                req.kind = FB_NETREQ_ACK_NOTIFICATION;
                copy_str(req.id, sizeof(req.id), app->last_notification_id);
                (void)net_submit(app, &req);
            }
            break;
        case FB_APP_CMD_CLIENT_EVENT: handle_client_event(app, &cmd); break;
        case FB_APP_CMD_NET_RESULT: handle_net_result(app, &cmd); break;
        case FB_APP_CMD_PLAYBACK_CLAIM_DONE:
            app_lock(app);
            apply_playback_done(app, cmd.arg != 0);
            app_unlock(app);
            break;
        case FB_APP_CMD_PLAYBACK_STARTED:
        case FB_APP_CMD_PLAYBACK_CHUNK_DONE:
            /* Legacy audio-task notifications now route through the
             * controller-owned CLAIM_DONE path; CHUNK_DONE with arg is
             * treated as a claim completion for compatibility. */
            if (cmd.kind == FB_APP_CMD_PLAYBACK_CHUNK_DONE) {
                app_lock(app);
                if (app->pb_inflight_slot >= 0)
                    apply_playback_done(app, cmd.arg != 0);
                else
                    fb_app_playback_chunk_done(app, cmd.arg != 0);
                app_unlock(app);
            }
            break;
        case FB_APP_CMD_NET_CONNECTED:
            app->net_connected = cmd.arg != 0;
            if (!cmd.arg) app->online = false;
            break;
        case FB_APP_CMD_PLAYBACK_DRAINED:
            break; /* completion requires EOS + drained pool (P0-4) */
        case FB_APP_CMD_FACTORY_RESET: fb_app_factory_reset(app); break;
        case FB_APP_CMD_DIAG_TOGGLE:
            app->diag_mode = !app->diag_mode;
            app->stats.diag_ticks++;
            break;
        case FB_APP_CMD_DEFER_RECONNECT:
            app->defer_reconnect = cmd.arg != 0;
            break;
        case FB_APP_CMD_ONLINE_SET:
            app->online = cmd.arg != 0;
            break;
        case FB_APP_CMD_WS_CONNECTED:
            app->snap_ws_connected = cmd.arg != 0;
            break;
        default: break;
        }
    }

    uint32_t sid = fb_voice_session_id(&app->voice);
    if (sid) {
        uint64_t held = now_ms - app->state_since_ms;
        if (app->voice.state == FB_VOICE_LISTENING &&
            held > FB_APP_LISTEN_MAX_MS) {
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TIMEOUT);
            app->stats.failed_turns++;
        } else if (app->voice.state == FB_VOICE_THINKING &&
                   held > FB_APP_THINK_MAX_MS) {
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TIMEOUT);
            app->stats.failed_turns++;
        } else if (app->voice.state == FB_VOICE_SPEAKING &&
                   held > FB_APP_THINK_MAX_MS && !app->pb_eos_received) {
            /* No EOS within the think window: fail visibly, never hang. */
            app->stats.eos_missing_timeouts++;
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TIMEOUT);
            app->stats.failed_turns++;
            drain_playback(app);
        }
    }

    /* Deferred upload / EOS finalization, once per tick, worker-only IO.
     * Streaming is gated on pairing + provisioning policy, NOT on the
     * platform link flag (heartbeat/reconnect below keep that gate):
     * the worker reports failures honestly either way (P0-5). */
    if (app->client && app->client->paired && !app->defer_reconnect) {
        if ((app->deferred_upload || app->backend_turn_open) && sid &&
            app->voice.state == FB_VOICE_THINKING &&
            app->voice.submitted == false) {
            /* submit phase */
        }
        if (app->backend_turn_open && sid &&
            (app->voice.state == FB_VOICE_THINKING ||
             app->voice.state == FB_VOICE_LISTENING)) {
            size_t guard = 0;
            while (fb_voice_queued_frames(&app->voice) > 0 &&
                   app->audio_upload_pending < 8 &&
                   guard++ < FB_VOICE_QUEUE_FRAMES) {
                if (upload_one_frame(app, sid)) app->audio_upload_pending++;
                else break;
            }
            if (app->voice.state == FB_VOICE_THINKING)
                maybe_finalize_upload(app, sid, now_ms);
        }
        if (app->deferred_upload && sid &&
            app->voice.state == FB_VOICE_THINKING &&
            !app->backend_turn_open && !app->net_busy) {
            /* Offline-captured turn: open backend session then upload. */
            fb_netreq_t req;
            memset(&req, 0, sizeof(req));
            req.kind = FB_NETREQ_CREATE_SESSION;
            req.voice_session = sid;
            app->create_pending = true;
            app->deferred_upload = false;
            (void)net_submit(app, &req);
        }
        if (now_ms - app->last_heartbeat_ms >= FB_APP_HEARTBEAT_MS &&
            app->last_heartbeat_ms != 0 && !app->net_busy) {
            fb_netreq_t req;
            memset(&req, 0, sizeof(req));
            req.kind = FB_NETREQ_POST_STATUS;
            copy_str(req.text, sizeof(req.text), "idle");
            (void)net_submit(app, &req);
            app->last_heartbeat_ms = now_ms;
        } else if (app->last_heartbeat_ms == 0) {
            app->last_heartbeat_ms = now_ms;
        }
        if (!app->online && now_ms >= app->next_reconnect_ms &&
            !app->net_busy) {
            fb_netreq_t req;
            memset(&req, 0, sizeof(req));
            req.kind = FB_NETREQ_POST_STATUS;
            copy_str(req.text, sizeof(req.text), "idle");
            if (net_submit(app, &req)) {
                /* online flips only on the worker result */
            } else {
                fb_client_backoff_advance(app->client);
                app->next_reconnect_ms =
                    now_ms + fb_client_backoff_delay_ms(app->client);
            }
        }
    }

    /* Internal playback (host/simulator) — controller task only, one
     * chunk per poll so the SPEAKING face stays observable. */
    if (!app->external_playback && app->pb_count > 0 &&
        app->voice.state == FB_VOICE_SPEAKING) {
        int16_t buf[FB_APP_PLAYBACK_SLOT_SAMPLES];
        size_t n = 0;
        if (fb_app_playback_next(app, buf, sizeof(buf) / sizeof(buf[0]), &n)) {
            bool ok = true;
            if (app->hal && app->hal->audio.write_pcm)
                ok = app->hal->audio.write_pcm(app->hal->audio.ctx, buf, n) ==
                     FB_HAL_OK;
            app->stats.playback_samples_written += (uint32_t)n;
            fb_app_playback_chunk_done(app, ok);
        }
    }

    app->stats.persist_failures =
        app->client ? app->client->persist_failures : 0;
    if (!sid) app->deferred_upload = false;

    fb_state_t want;
    if (app->voice.state == FB_VOICE_ERROR) want = FB_STATE_ERROR;
    else if (app->voice.state == FB_VOICE_LISTENING) want = FB_STATE_LISTENING;
    else if (app->voice.state == FB_VOICE_THINKING) want = FB_STATE_THINKING;
    else if (app->voice.state == FB_VOICE_SPEAKING && app->voice.playing)
        want = FB_STATE_SPEAKING;
    else if (app->voice.state == FB_VOICE_SPEAKING)
        want = FB_STATE_THINKING;
    else if (app->pending_approval[0]) want = FB_STATE_APPROVAL;
    else if (now_ms < app->success_until_ms) want = FB_STATE_SUCCESS;
    else want = FB_STATE_IDLE;
    if (want != fb_face_state(&app->face)) set_face(app, want);

    float level = 0.0f;
    if (app->voice.state == FB_VOICE_LISTENING)
        level = fb_voice_level(&app->voice);
    else if (app->voice.state == FB_VOICE_SPEAKING && app->voice.playing)
        level = app->playback_level;
    fb_face_update(&app->face, dt_ms, level);
    fb_voice_update(&app->voice, dt_ms, level);
    publish_snapshot(app, fb_face_state(&app->face));
}

void fb_app_set_net_connected(fb_app_t *app, bool connected) {
    /* Direct field write is kept ONLY for single-task host use; the
     * firmware routes through fb_app_set_net_connected_cmd(). */
    if (!app) return;
    app->net_connected = connected;
    if (!connected) app->online = false;
}

void fb_app_set_net_connected_cmd(fb_app_t *app, bool connected) {
    if (!app) return;
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_NET_CONNECTED;
    c.arg = connected ? 1 : 0;
    (void)fb_app_post(app, &c);
}

void fb_app_set_defer_reconnect_cmd(fb_app_t *app, bool defer) {
    if (!app) return;
    fb_app_cmd_t c; memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_DEFER_RECONNECT; c.arg = defer ? 1 : 0;
    (void)fb_app_post(app, &c);
}
void fb_app_set_online_cmd(fb_app_t *app, bool online) {
    if (!app) return;
    fb_app_cmd_t c; memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_ONLINE_SET; c.arg = online ? 1 : 0;
    (void)fb_app_post(app, &c);
}
void fb_app_set_ws_connected_cmd(fb_app_t *app, bool connected) {
    if (!app) return;
    fb_app_cmd_t c; memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_WS_CONNECTED; c.arg = connected ? 1 : 0;
    (void)fb_app_post(app, &c);
}

void fb_app_diag_line(const fb_app_t *app, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!app) { out[0] = '\0'; return; }
    const fb_app_stats_t *st = &app->stats;
    snprintf(out, cap,
             "st=%s cap=%" PRIu32 "/%" PRIu32 " up=%" PRIu32 " pb_w=%" PRIu32
             "/%" PRIu32 " played=%" PRIu32 " fail=%" PRIu32 " stale=%" PRIu32
             " drop=%" PRIu32 " hb=%" PRIu32 " rec=%" PRIu32
             " prov=%s net=%d diag=%" PRIu32,
             fb_state_name(app->face.state), app->voice.frames_fed,
             app->voice.frames_dropped, st->uploaded_frames,
             st->playback_chunks_written, st->playback_samples_written,
             st->played_turns, st->failed_turns, st->stale_events_dropped,
             st->queue_dropped, st->heartbeats, st->reconnects,
             fb_prov_state_name(app->prov.state),
             app->net_connected ? 1 : 0, st->diag_ticks);
}

void fb_app_diag_snapshot(const fb_app_t *app, fb_app_diag_snapshot_t *out) {
    if (!app || !out) return;
    /* Copy snap_* under the app lock so diag/touch tasks never race
     * publish_snapshot(). app_lock takes hooks via a non-const alias. */
    fb_app_t *a = (fb_app_t *)app;
    app_lock(a);
    memset(out, 0, sizeof(*out));
    copy_str(out->line, sizeof(out->line), app->snap_diag_line);
    copy_str(out->prov_state, sizeof(out->prov_state), app->snap_prov_state);
    out->persist_failures = app->snap_persist_failures;
    out->ws_connected = app->snap_ws_connected;
    out->recording = app->snap_recording;
    out->is_approval = app->snap_is_approval;
    copy_str(out->approval_summary, sizeof(out->approval_summary),
             app->snap_approval_summary);
    copy_str(out->approval_risk, sizeof(out->approval_risk), app->snap_approval_risk);
    app_unlock(a);
}

fb_state_t fb_app_face_state(const fb_app_t *app) {
    return app ? fb_face_state(&app->face) : FB_STATE_IDLE;
}

const fb_app_stats_t *fb_app_stats(const fb_app_t *app) {
    return app ? &app->stats : NULL;
}
