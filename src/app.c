/* Application controller — see include/flowbot/app.h. Single-owner:
 * only the task calling fb_app_poll() mutates voice/face/playback state. */
#include "flowbot/app.h"

#include <stdio.h>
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

bool fb_app_capture_feed(fb_app_t *app, const int16_t *pcm, size_t count) {
    if (!app || (!pcm && count)) return false;
    if (count > FB_APP_CAPTURE_SLOT_SAMPLES) return false; /* producer chunks to 20 ms */
    app_lock(app);
    if (app->capture_stage_count >= FB_APP_CAPTURE_SLOTS) {
        app->stats.queue_dropped++;
        app_unlock(app);
        return false;
    }
    size_t slot = app->capture_stage_prod;
    memcpy(app->capture_stage[slot], pcm, count * sizeof(int16_t));
    app->capture_stage_counts[slot] = count;
    fb_app_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.kind = FB_APP_CMD_CAPTURE_CHUNK;
    c.arg = (int32_t)slot;
    if (!post_unlocked(app, &c)) {
        /* Roll back publish: an orphaned slot would wedge the ring head. */
        app->capture_stage_counts[slot] = 0;
        app_unlock(app);
        return false;
    }
    app->capture_stage_prod = (slot + 1) % FB_APP_CAPTURE_SLOTS;
    app->capture_stage_count++;
    app_unlock(app);
    return true;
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
            app->stats.stale_events_dropped++; /* previous unconsumed */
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
        c.event.audio.pcm = NULL;
    }
    if (!post_unlocked(app, &c)) {
        app->stats.queue_dropped++;
        app->pending_audio_count = 0; /* event lost: never wedge staging */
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
    app->playback_level = 0.0f;
}

static void handle_client_event(fb_app_t *app, const fb_app_cmd_t *cmd) {
    const fb_client_event_t *ev = &cmd->event;
    uint32_t sid = fb_voice_session_id(&app->voice);
    switch (ev->kind) {
    case FB_CLIENT_EV_VOICE_READY:
        /* Backend session ready for this turn (session already matched
         * by the client layer; still verify against live voice id via
         * backend binding recorded at create time). */
        if (sid && app->client && app->client->backend_session[0] &&
            ev->session_id[0] &&
            strcmp(ev->session_id, app->client->backend_session) != 0) {
            app->stats.stale_events_dropped++;
            return;
        }
        break;
    case FB_CLIENT_EV_VOICE_RESPONSE_AUDIO: {
        /* Validate session, then BUFFER (not play) into the pool. */
        if (app->client && app->client->backend_session[0] && ev->session_id[0] &&
            strcmp(ev->session_id, app->client->backend_session) != 0) {
            app->stats.stale_events_dropped++;
            app_lock(app);
            app->pending_audio_count = 0; /* never wedge the staging slot */
            app_unlock(app);
            return;
        }
        size_t n = cmd->arg > 0 ? (size_t)cmd->arg : 0;
        app_lock(app);
        if (n == 0 || n > FB_VOICE_RESPONSE_MAX_SAMPLES ||
            n != app->pending_audio_count) {
            app->stats.stale_events_dropped++;
            app->pending_audio_count = 0;
            app_unlock(app);
            return;
        }
        size_t off = 0;
        while (off < n) {
            if (app->pb_count >= FB_APP_PLAYBACK_SLOTS) break; /* drop rest */
            size_t slot = app->pb_tail;
            size_t chunk = n - off;
            if (chunk > FB_APP_PLAYBACK_SLOT_SAMPLES) chunk = FB_APP_PLAYBACK_SLOT_SAMPLES;
            memcpy(app->playback_pool[slot], app->pending_audio + off,
                   chunk * sizeof(int16_t));
            app->playback_counts[slot] = chunk;
            app->pb_tail = (slot + 1) % FB_APP_PLAYBACK_SLOTS;
            app->pb_count++;
            off += chunk;
        }
        app->pending_audio_count = 0;
        app_unlock(app);
        if (app->voice.state == FB_VOICE_THINKING && sid)
            (void)fb_voice_response_started(&app->voice, sid);
        break;
    }
    case FB_CLIENT_EV_AGENT_STATE: {
        /* Map agent states onto the voice turn only when session-valid.
         * speaking/success/idle from agent.state never fake playback:
         * SPEAKING face comes solely from voice.playing. */
        if (ev->state == FB_STATE_THINKING && sid &&
            app->voice.state == FB_VOICE_LISTENING) {
            /* backend moved on; ignore (PTT release drives THINKING) */
        }
        if (ev->state == FB_STATE_SUCCESS) {
            if (app->voice.state == FB_VOICE_SPEAKING &&
                !app->voice.playing) {
                /* success after buffered-but-unplayed audio: only show
                 * success once playback finished; otherwise just idle face */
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
    char aid[FB_CLIENT_ID_MAX];
    copy_str(aid, sizeof(aid), app->pending_approval);
    /* HTTP is authoritative; the client enforces idempotency (a second
     * tap is a counted no-op, never a duplicate send). */
    fb_client_result_t r =
        fb_client_decide_approval_http(app->client, aid, decision);
    if (r == FB_CLIENT_OK) {
        app->pending_approval[0] = '\0';
        app->stats.approvals_decided++;
    }
}

bool fb_app_playback_next(fb_app_t *app, int16_t *dst, size_t cap,
                          size_t *count_out) {
    if (!app || !dst || !count_out) return false;
    if (app->pb_count == 0) return false;
    size_t n = app->playback_counts[app->pb_head];
    if (n > cap) n = cap;
    memcpy(dst, app->playback_pool[app->pb_head], n * sizeof(int16_t));
    *count_out = n;
    return true;
}


bool fb_app_playback_claim(fb_app_t *app, const int16_t **pcm_out,
                           size_t *count_out) {
    if (!app || !pcm_out || !count_out) return false;
    app_lock(app);
    if (app->pb_inflight_slot >= 0 || app->pb_count == 0) {
        app_unlock(app);
        return false;
    }
    size_t slot = app->pb_head;
    app->pb_inflight_slot = (int)slot;
    *pcm_out = app->playback_pool[slot];
    *count_out = app->playback_counts[slot];
    app_unlock(app);
    return true;
}

void fb_app_playback_done_claimed(fb_app_t *app, bool ok) {
    if (!app) return;
    app_lock(app);
    if (app->pb_inflight_slot < 0) { app_unlock(app); return; }
    app->pb_inflight_slot = -1;
    fb_app_playback_chunk_done(app, ok);
    app_unlock(app);
}

void fb_app_playback_chunk_done(fb_app_t *app, bool ok) {
    if (!app) return;
    if (app->pb_inflight_slot >= 0) return; /* claimed: use done_claimed */
    if (app->pb_count == 0) return;
    size_t slot = app->pb_head;
    /* Level of what was actually written drives the speaking mouth. */
    float peak = 0.0f;
    for (size_t i = 0; i < app->playback_counts[slot]; i++) {
        float a = (app->playback_pool[slot][i] < 0
                       ? -(float)app->playback_pool[slot][i]
                       : (float)app->playback_pool[slot][i]) / 32768.0f;
        if (a > peak) peak = a;
    }
    app->playback_level = ok ? peak : 0.0f;
    app->playback_counts[slot] = 0;
    app->pb_head = (app->pb_head + 1) % FB_APP_PLAYBACK_SLOTS;
    app->pb_count--;
    app->stats.playback_chunks_written++;
    app->pb_started_sent = true;
    uint32_t sid = fb_voice_session_id(&app->voice);
    if (!ok) {
        /* Write failure: surface as a failed turn (never fake completion). */
        app->playback_level = 0.0f;
        if (sid && app->voice.state == FB_VOICE_SPEAKING) {
            (void)fb_voice_fail(&app->voice, sid, FB_VOICE_ERR_TRANSPORT);
            app->stats.failed_turns++;
        }
        return;
    }
    if (sid && app->voice.state == FB_VOICE_SPEAKING && !app->voice.playing)
        (void)fb_voice_playback_started(&app->voice, sid);
    if (ok && app->pb_count == 0 && sid &&
        app->voice.state == FB_VOICE_SPEAKING && app->voice.playing) {
        (void)fb_voice_playback_completed(&app->voice, sid);
        app->stats.played_turns++;
        app->success_until_ms = app->now_ms + 1500;
        app->playback_level = 0.0f;
    }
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
    set_face(app, FB_STATE_IDLE);
}

void fb_app_poll(fb_app_t *app, uint64_t now_ms, uint32_t dt_ms) {
    if (!app) return;
    app->now_ms = now_ms;
    /* 1. Drain command queue (bounded per tick to keep animation live). */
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
                /* barge-in: stop HAL playback first */
                if (app->hal && app->hal->audio.interrupt_playback)
                    (void)app->hal->audio.interrupt_playback(app->hal->audio.ctx);
                drain_playback(app);
                app->stats.interrupted_turns++;
            }
            if (fb_voice_ptt_begin(&app->voice, 0) == FB_VOICE_OK) {
                uint32_t sid = fb_voice_session_id(&app->voice);
                (void)fb_voice_capture_started(&app->voice, sid);
                app->state_since_ms = now_ms;
                /* Open backend voice session (bounded, non-blocking here:
                 * transport is the client's; failure -> error face). */
                if (app->client && app->client->paired) {
                    fb_client_result_t r =
                        fb_client_create_voice_session(app->client, "en");
                    if (r == FB_CLIENT_OK) {
                        app->backend_turn_open = true;
                        (void)fb_client_voice_start(app->client, NULL);
                    } else {
                        (void)fb_voice_fail(&app->voice, sid,
                                            FB_VOICE_ERR_TRANSPORT);
                        app->stats.failed_turns++;
                    }
                }
            }
            break;
        }
        case FB_APP_CMD_PTT_UP: {
            uint32_t sid = fb_voice_session_id(&app->voice);
            if (sid && fb_voice_ptt_end(&app->voice, sid) == FB_VOICE_OK) {
                app->state_since_ms = now_ms;
                if (app->client && !app->backend_turn_open) {
                    /* Offline/deferred: poll retries upload on reconnect
                     * (frames stay queued in the voice pool meanwhile). */
                    app->deferred_upload = true;
                }
                if (app->client && app->backend_turn_open) {
                    /* Upload queued capture frames (bounded pop loop). */
                    fb_voice_frame_t fr;
                    size_t guard = 0;
                    while (fb_voice_pop_frame(&app->voice, &fr) &&
                           guard++ < FB_VOICE_QUEUE_FRAMES) {
                        (void)fb_client_voice_feed_audio(app->client,
                                                         fr.samples, fr.count);
                        app->stats.uploaded_frames++;
                        app->stats.captured_samples += fr.count;
                        fb_voice_frame_dispose(&fr);
                    }
                    (void)fb_voice_request_submitted(&app->voice, sid);
                    (void)fb_client_voice_end(app->client);
                    app->backend_turn_open = false;
                }
            }
            break;
        }
        case FB_APP_CMD_CAPTURE_CHUNK: {
            uint32_t sid = fb_voice_session_id(&app->voice);
            size_t slot = cmd.arg >= 0 ? (size_t)cmd.arg : 0;
            app_lock(app);
            if (app->capture_stage_count > 0 &&
                slot == app->capture_stage_head) {
                size_t n = app->capture_stage_counts[slot];
                if (sid)
                    (void)fb_voice_feed_pcm(&app->voice, sid,
                                            app->capture_stage[slot], n);
                else
                    app->stats.queue_dropped++; /* no live turn: discard, never wedge */
                app->capture_stage_counts[slot] = 0;
                app->capture_stage_head =
                    (app->capture_stage_head + 1) % FB_APP_CAPTURE_SLOTS;
                app->capture_stage_count--;
            } else {
                app->stats.queue_dropped++;
            }
            app_unlock(app);
            app->stats.capture_chunks++;
            break;
        }
        case FB_APP_CMD_APPROVE: decide_approval(app, "approve"); break;
        case FB_APP_CMD_DENY: decide_approval(app, "deny"); break;
        case FB_APP_CMD_ACK_NOTIFICATION:
            if (app->client && app->last_notification_id[0] &&
                fb_client_ack_notification(app->client,
                                           app->last_notification_id) ==
                    FB_CLIENT_OK)
                app->stats.notifications_acked++;
            break;
        case FB_APP_CMD_CLIENT_EVENT: handle_client_event(app, &cmd); break;
        case FB_APP_CMD_PLAYBACK_CHUNK_DONE:
            fb_app_playback_chunk_done(app, cmd.arg != 0);
            break;
        case FB_APP_CMD_FACTORY_RESET: fb_app_factory_reset(app); break;
        case FB_APP_CMD_DIAG_TOGGLE:
            app->diag_mode = !app->diag_mode;
            app->stats.diag_ticks++;
            break;
        default: break;
        }
    }

    /* 2. Timeout ladder: stuck turns fail visibly, never hang. */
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
        }
    }

    /* 3. Internal playback (host/simulator): ONE 200 ms chunk per poll.
     * Polls run every ~16 ms, so audio always stays far ahead of real
     * time, and the SPEAKING face / playing flag remain observable for a
     * full frame between writes (the firmware playback task claims one
     * chunk at a time the same way). Draining everything in one tick
     * would make "speaking" unobservable and is not how I2S behaves. */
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

    /* 4. Heartbeat + reconnect backoff (never blocks animation: one
     * transport attempt per poll tick at most, gated by next_reconnect).
     * While provisioning owns the link (AP/STA connect), poll defers:
     * no post_status traffic until the platform reports link + pairing. */
    if (app->client && app->client->paired && app->net_connected &&
        !app->defer_reconnect) {
        if (app->deferred_upload && app->voice.state == FB_VOICE_THINKING &&
            sid) {
            bool ok = true;
            if (!app->backend_turn_open) {
                ok = fb_client_create_voice_session(app->client, "en") ==
                     FB_CLIENT_OK;
                if (ok) {
                    app->backend_turn_open = true;
                    (void)fb_client_voice_start(app->client, NULL);
                }
            }
            if (ok && app->backend_turn_open) {
                fb_voice_frame_t fr;
                size_t guard = 0;
                while (fb_voice_pop_frame(&app->voice, &fr) &&
                       guard++ < FB_VOICE_QUEUE_FRAMES) {
                    (void)fb_client_voice_feed_audio(app->client,
                                                     fr.samples, fr.count);
                    app->stats.uploaded_frames++;
                    app->stats.captured_samples += fr.count;
                    fb_voice_frame_dispose(&fr);
                }
                (void)fb_voice_request_submitted(&app->voice, sid);
                (void)fb_client_voice_end(app->client);
                app->backend_turn_open = false;
                app->deferred_upload = false;
            } else {
                fb_client_backoff_advance(app->client);
                app->next_reconnect_ms =
                    now_ms + fb_client_backoff_delay_ms(app->client);
            }
        }
        if (now_ms - app->last_heartbeat_ms >= FB_APP_HEARTBEAT_MS &&
            app->last_heartbeat_ms != 0) {
            if (fb_client_ws_ping(app->client) == FB_CLIENT_OK)
                app->stats.heartbeats++;
            app->last_heartbeat_ms = now_ms;
        } else if (app->last_heartbeat_ms == 0) {
            app->last_heartbeat_ms = now_ms;
        }
        if (!app->online && now_ms >= app->next_reconnect_ms) {
            if (fb_client_post_status(app->client, "idle", -1,
                                      "flowbot-app") == FB_CLIENT_OK) {
                app->online = true;
                fb_client_backoff_reset(app->client);
                app->stats.reconnects++;
            } else {
                fb_client_backoff_advance(app->client);
                app->next_reconnect_ms =
                    now_ms + fb_client_backoff_delay_ms(app->client);
            }
        }
    }
    app->stats.persist_failures =
        app->client ? app->client->persist_failures : 0;

    if (!sid) app->deferred_upload = false;
    /* 5. Face from REAL state: SPEAKING only while actually playing. */
    fb_state_t want;
    if (app->voice.state == FB_VOICE_ERROR) want = FB_STATE_ERROR;
    else if (app->voice.state == FB_VOICE_LISTENING) want = FB_STATE_LISTENING;
    else if (app->voice.state == FB_VOICE_THINKING) want = FB_STATE_THINKING;
    else if (app->voice.state == FB_VOICE_SPEAKING && app->voice.playing)
        want = FB_STATE_SPEAKING;
    else if (app->voice.state == FB_VOICE_SPEAKING)
        want = FB_STATE_THINKING; /* buffered, not yet audible */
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
}

void fb_app_set_net_connected(fb_app_t *app, bool connected) {
    if (!app) return;
    app->net_connected = connected;
    if (!connected) app->online = false;
}

void fb_app_diag_line(const fb_app_t *app, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!app) { out[0] = '\0'; return; }
    const fb_app_stats_t *st = &app->stats;
    snprintf(out, cap,
             "st=%s cap=%u/%u up=%u pb_w=%u/%u played=%u fail=%u stale=%u "
             "drop=%u hb=%u rec=%u prov=%s net=%d diag=%u",
             fb_state_name(app->face.state), app->voice.frames_fed,
             app->voice.frames_dropped, st->uploaded_frames,
             st->playback_chunks_written, st->playback_samples_written,
             st->played_turns, st->failed_turns, st->stale_events_dropped,
             st->queue_dropped, st->heartbeats, st->reconnects,
             fb_prov_state_name(app->prov.state),
             app->net_connected ? 1 : 0, st->diag_ticks);
}

fb_state_t fb_app_face_state(const fb_app_t *app) {
    return app ? fb_face_state(&app->face) : FB_STATE_IDLE;
}

const fb_app_stats_t *fb_app_stats(const fb_app_t *app) {
    return app ? &app->stats : NULL;
}
