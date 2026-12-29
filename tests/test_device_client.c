/* Device-client E2E against the live mock backend (real HTTP via the
 * host transport). argv[1] = base URL. Also covers offline protocol
 * behaviour (WS frame building, backoff, b64, inbound dispatch). */
#include <stdio.h>
#include <string.h>

#include "flowbot/device_client.h"
#include "flowbot/face.h"
#include "host_transport.h"

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL [%s:%d] %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static fb_client_event_t last_ev;
static int ev_count;
static void on_ev(void *ctx, const fb_client_event_t *ev) {
    (void)ctx;
    last_ev = *ev;
    ev_count++;
}

int main(int argc, char **argv) {
    /* Offline units first. */
    {
        char out[64];
        const uint8_t bytes[6] = {0x00, 0x01, 0x02, 0xfd, 0xfe, 0xff};
        CHECK(fb_b64_encode(bytes, 6, out, sizeof(out)) && strcmp(out, "AAEC/f7/") == 0,
              "b64 encodes");
        CHECK(!fb_b64_encode(bytes, 6, out, 4), "b64 undersized rejected");
        fb_client_t c;
        fb_client_transport_t tr;
        memset(&tr, 0, sizeof(tr));
        fb_client_init(&c, "http://127.0.0.1:9", &tr, on_ev, NULL);
        CHECK(fb_client_backoff_delay_ms(&c) >= 500 &&
                  fb_client_backoff_delay_ms(&c) <= 30000,
              "backoff in range");
        uint32_t prev = 0; bool growing = true;
        for (int i = 0; i < 8; i++) {
            uint32_t d = fb_client_backoff_delay_ms(&c);
            if (d < prev) growing = false;
            prev = d;
            fb_client_backoff_advance(&c);
        }
        CHECK(growing, "backoff grows with attempts");
        /* WS builders with capturing transport. */
        fb_host_transport_t ht;
        fb_host_transport_init(&ht, "http://127.0.0.1:9");
        fb_client_transport_t tr2;
        fb_host_transport_fill(&ht, &tr2);
        fb_client_init(&c, "http://127.0.0.1:9", &tr2, on_ev, NULL);
        CHECK(fb_client_restore_credentials(&c, "dev-x", "acc", "ref"),
              "restore credentials");
        CHECK(fb_client_voice_start(&c, "voc-abc") == FB_CLIENT_OK &&
                  strstr(ht.last_ws, "voice.start") &&
                  strstr(ht.last_ws, "voc-abc"),
              "voice.start frame built");
        int16_t pcm[4] = {0, 16384, -32768, 32767};
        CHECK(fb_client_voice_feed_audio(&c, pcm, 4) == FB_CLIENT_OK &&
                  strstr(ht.last_ws, "voice.audio") &&
                  strstr(ht.last_ws, "pcm_s16le"),
              "voice.audio frame built");
        CHECK(fb_client_voice_end(&c) == FB_CLIENT_OK &&
                  strstr(ht.last_ws, "voice.end"),
              "voice.end frame built");
        CHECK(fb_client_approval_decision_ws(&c, "apr-1", "approve") ==
                  FB_CLIENT_OK &&
                  strstr(ht.last_ws, "approval.decision"),
              "approval WS frame built");
        /* Inbound dispatch. */
        ev_count = 0;
        CHECK(fb_client_handle_ws_message(
                  &c, "{\"v\":1,\"type\":\"agent.state\",\"state\":\"listening\"}") ==
                  FB_CLIENT_OK &&
                  last_ev.kind == FB_CLIENT_EV_AGENT_STATE &&
                  last_ev.state == FB_STATE_LISTENING,
              "agent.state dispatched");
        CHECK(fb_client_handle_ws_message(
                  &c, "{\"v\":1,\"type\":\"agent.state\",\"state\":\"bogus\"}") ==
                  FB_CLIENT_ERR_PARSE &&
                  last_ev.kind == FB_CLIENT_EV_ERROR,
              "unknown agent state -> error event");
        CHECK(fb_client_handle_ws_message(
                  &c, "{\"v\":1,\"type\":\"voice.transcript\",\"text\":\"hello\"}") ==
                  FB_CLIENT_OK && last_ev.kind == FB_CLIENT_EV_TRANSCRIPT &&
                  strcmp(last_ev.text, "hello") == 0,
              "transcript dispatched");
        CHECK(fb_client_handle_ws_message(
                  &c, "{\"v\":1,\"type\":\"approval.request\",\"approval\":"
                      "{\"approval_id\":\"a1\",\"summary\":\"Run it?\",\"risk\":\"high\"}}") ==
                  FB_CLIENT_OK &&
                  last_ev.kind == FB_CLIENT_EV_APPROVAL_REQUEST &&
                  strcmp(last_ev.id, "a1") == 0 &&
                  strcmp(last_ev.risk, "high") == 0,
              "approval.request dispatched");
        CHECK(fb_client_handle_ws_message(&c, "not json") ==
                  FB_CLIENT_ERR_PARSE,
              "garbage WS -> parse error");
    }

    if (argc < 2) {
        printf("device_client: %d checks, %d failures (no base URL: offline only)\n",
               checks, failures);
        return failures ? 1 : 0;
    }
    const char *base = argv[1];
    fb_host_transport_t ht;
    fb_host_transport_init(&ht, base);
    fb_client_transport_t tr;
    fb_host_transport_fill(&ht, &tr);
    fb_test_creds_reset();
    fb_client_t c;
    fb_client_init(&c, base, &tr, on_ev, NULL);

    CHECK(fb_client_pair(&c, "000000", "FlowBot") ==
              FB_CLIENT_ERR_UNAUTHORIZED,
          "bad pairing code -> unauthorized");
    CHECK(!c.paired, "not paired after bad code");
    CHECK(fb_client_pair(&c, "246810", "FlowBot Test") == FB_CLIENT_OK,
          "pair with mock code");
    CHECK(c.paired && c.device_id[0] && c.access_token[0] &&
              c.refresh_token[0],
          "paired credentials stored");
    CHECK(fb_test_store_saves >= 1 &&
              strcmp(fb_test_store_device, c.device_id) == 0,
          "credentials persisted via store");

    CHECK(fb_client_post_capabilities(&c, 320, 240, 16, true, 16000, 1,
                                      "pcm_s16le") == FB_CLIENT_OK,
          "post capabilities");
    CHECK(fb_client_post_status(&c, "idle", 87, "0.1.0-test") == FB_CLIENT_OK,
          "post status");
    CHECK(fb_client_get_agent(&c) == FB_CLIENT_OK &&
              strcmp(c.agent_id, "flowbot-primary") == 0,
          "agent assignment fetched");
    /* Config defaults only exist after the device posts its snapshot
     * (mock behaviour): post via raw transport, then GET through client. */
    {
        char path[256], url[384], resp[512];
        snprintf(path, sizeof(path), "/api/v1/devices/%s/config", c.device_id);
        snprintf(url, sizeof(url), "%s%s", base, path);
        int st = 0; size_t rl = 0;
        bool ok = tr.http(tr.ctx, "POST", url, c.access_token,
                          "{\"name\":\"FlowBot Test\",\"voice\":\"default\","
                          "\"eye_color\":\"cyan\","
                          "\"agent_id\":\"flowbot-primary\"}",
                          &st, resp, sizeof(resp), &rl);
        CHECK(ok && st >= 200 && st < 300, "post config snapshot (setup)");
    }
    CHECK(fb_client_get_config(&c) == FB_CLIENT_OK &&
              strcmp(c.config_name, "FlowBot Test") == 0 &&
              strcmp(c.config_eye_color, "cyan") == 0,
          "config fetched");
    CHECK(fb_client_create_voice_session(&c, "en") == FB_CLIENT_OK &&
              strncmp(c.backend_session, "voc-", 4) == 0,
          "voice session created");

    /* Refresh rotation: old access token must die, new pair works. */
    char old_access[FB_CLIENT_TOKEN_MAX];
    snprintf(old_access, sizeof(old_access), "%s", c.access_token);
    CHECK(fb_client_refresh(&c) == FB_CLIENT_OK, "refresh rotates");
    CHECK(strcmp(c.access_token, old_access) != 0, "access token rotated");
    CHECK(fb_client_post_status(&c, "idle", -1, "0.1.0-test") == FB_CLIENT_OK,
          "status after refresh");

    /* Notification ack + approval decision via HTTP. Create a
     * notification+approval as the *server side* would need auth as
     * device... the mock allows device-authenticated creation, which
     * exercises the same endpoints the client later acks/decides. */
    {
        char path[256], url[384], resp[1024];
        snprintf(path, sizeof(path), "/api/v1/devices/%s/notifications",
                 c.device_id);
        /* direct HTTP via transport (client has no create-notification) */
        int st = 0; size_t rl = 0;
        snprintf(url, sizeof(url), "%s%s", base, path);
        bool ok = tr.http(tr.ctx, "POST", url, c.access_token,
                          "{\"title\":\"Hi\",\"body\":\"b\",\"priority\":\"normal\"}",
                          &st, resp, sizeof(resp), &rl);
        CHECK(ok && (st == 200 || st == 201), "create notification (setup)");
        char nid[96] = "";
        const char *p = strstr(resp, "\"notification_id\"");
        if (p) {
            p = strchr(p, ':');
            if (p) sscanf(p + 1, " \"%95[^\"]\"", nid);
        }
        /* fallback: client ack with a synthetic id must not crash */
        CHECK(fb_client_ack_notification(&c, nid[0] ? nid : "nope-any") ==
                  (nid[0] ? FB_CLIENT_OK : FB_CLIENT_ERR_HTTP),
              "notification ack path");
    }
    {
        char path[256], url[384], resp[1024];
        snprintf(path, sizeof(path), "/api/v1/devices/%s/approvals",
                 c.device_id);
        int st = 0; size_t rl = 0;
        snprintf(url, sizeof(url), "%s%s", base, path);
        bool ok = tr.http(tr.ctx, "POST", url, c.access_token,
                          "{\"action\":\"test\",\"summary\":\"ok?\",\"risk\":\"low\"}",
                          &st, resp, sizeof(resp), &rl);
        CHECK(ok && (st == 200 || st == 201), "create approval (setup)");
        char aid[96] = "";
        const char *p = strstr(resp, "\"approval_id\"");
        if (p) {
            p = strchr(p, ':');
            if (p) sscanf(p + 1, " \"%95[^\"]\"", aid);
        }
        if (aid[0]) {
            CHECK(fb_client_decide_approval_http(&c, aid, "approve") ==
                      FB_CLIENT_OK,
                  "approval decision via HTTP");
            CHECK(fb_client_decide_approval_http(&c, aid, "deny") ==
                      FB_CLIENT_OK,
                  "re-decide is idempotent no-op (never re-sent)");
        } else {
            CHECK(0, "approval_id parsed from create response");
        }
    }

    /* Revoke wipes local credentials + store, server rejects after. */
    CHECK(fb_client_revoke(&c) == FB_CLIENT_OK, "revoke ok");
    CHECK(!c.paired && c.access_token[0] == '\0' && fb_test_store_clears >= 1,
          "revoke wiped credentials");
    CHECK(fb_client_post_status(&c, "idle", -1, "x") == FB_CLIENT_ERR_INVALID,
          "no calls after revoke until re-pair");

    printf("device_client: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
