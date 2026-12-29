#include "flowbot/ws_reasm.h"
#include <string.h>

static void set_err(fb_ws_reasm_t *r, const char *e) {
    size_t n = strlen(e);
    if (n >= sizeof(r->last_error)) n = sizeof(r->last_error) - 1;
    memcpy(r->last_error, e, n);
    r->last_error[n] = '\0';
}
static void fail_msg(fb_ws_reasm_t *r) {
    r->rx_incomplete++;
    r->len = 0; r->expected_len = 0; r->have_expected = false;
    r->in_progress = false; r->protocol_fin = false;
}

void fb_ws_reasm_init_null(fb_ws_reasm_t *r) { if (r) memset(r, 0, sizeof(*r)); }
bool fb_ws_reasm_init(fb_ws_reasm_t *r, char *storage, size_t cap) {
    if (!r) return false;
    memset(r, 0, sizeof(*r));
    if (!storage || cap < FB_WS_REASM_MAX) return false;
    r->buf = storage; r->buf_cap = cap;
    return true;
}
void fb_ws_reasm_reset(fb_ws_reasm_t *r) {
    if (!r) return;
    r->len = 0; r->expected_len = 0; r->have_expected = false;
    r->in_progress = false; r->protocol_fin = false; r->opcode = 0;
}

void fb_ws_reasm_feed(fb_ws_reasm_t *r, int opcode, const uint8_t *data,
                      size_t len, size_t poff, size_t plen, int fin,
                      fb_ws_complete_fn cb, void *ctx) {
    if (!r || !r->buf) return;
    const bool off_known = poff != SIZE_MAX;
    const bool plen_known = plen != SIZE_MAX;
    if (off_known && plen_known && poff > plen) { set_err(r, "offset>len"); fail_msg(r); return; }
    if (plen_known && plen > FB_WS_REASM_MAX) {
        set_err(r, "payload_len-too-large"); r->rx_overflow++; fail_msg(r); return;
    }
    if (opcode == 0x1 || opcode == 0x2) {
        if (r->in_progress) { set_err(r, "interleaved"); fail_msg(r); }
        if (r->buf && r->buf_cap) memset(r->buf, 0, r->buf_cap);
        r->opcode = opcode; r->len = 0; r->in_progress = true;
        r->have_expected = plen_known; r->expected_len = plen_known ? plen : 0;
        r->protocol_fin = fin != 0;
    } else if (opcode == 0x0) {
        if (!r->in_progress) { set_err(r, "orphan-continuation"); r->rx_incomplete++; return; }
        r->protocol_fin = fin != 0;
    } else {
        return; /* control frames: library handles ping/pong/close */
    }
    if (len > 0 && !data) { set_err(r, "null-data"); fail_msg(r); return; }
    size_t off = off_known ? poff : r->len;
    if (off != r->len) {
        /* Transport chunks must arrive contiguously. A gap or overlap
         * is a framing error, never silently appended. */
        set_err(r, off > r->len ? "gap" : "overlap"); fail_msg(r); return;
    }
    if (plen_known) {
        if (r->have_expected && r->expected_len != plen) {
            set_err(r, "payload_len-changed"); fail_msg(r); return;
        }
        r->have_expected = true; r->expected_len = plen;
        if (off + len > plen) { set_err(r, "chunk-exceeds-payload_len"); fail_msg(r); return; }
    }
    if (off + len > FB_WS_REASM_MAX) {
        set_err(r, "too-large"); r->rx_overflow++; fail_msg(r); return;
    }
    if (len) memcpy(r->buf + off, data, len);
    r->len = off + len;
    r->rx_fragments++;
    if (!r->have_expected && !fin) return;      /* length unknown yet */
    if (r->have_expected && r->len != r->expected_len) return; /* more transport chunks coming */
    if (!fin) return;                            /* protocol continuation follows */
    /* Complete: length validated against payload_len when known. */
    if (r->have_expected && r->len != r->expected_len) {
        set_err(r, "truncated"); fail_msg(r); return;
    }
    r->buf[r->len < r->buf_cap ? r->len : r->buf_cap - 1] = '\0';
    int op = r->opcode;
    char *msg = r->buf; size_t mlen = r->len;
    r->rx_completed++;
    /* Reset BEFORE the callback so a re-entrant feed cannot corrupt state. */
    r->len = 0; r->expected_len = 0; r->have_expected = false;
    r->in_progress = false; r->protocol_fin = false;
    if (cb) cb(ctx, op, msg, mlen);
}
