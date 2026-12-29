/* Bounded WebSocket message reassembly — hardware-independent.
 *
 * Two layerings must both be honoured (GPT review of PR #2):
 *  1. Transport chunking (esp_websocket_client 1.9 WEBSOCKET_EVENT_DATA):
 *     one logical fragment may be delivered across several events.
 *     Each event carries payload_offset (absolute offset of this chunk
 *     in the logical message), payload_len (total logical length) and
 *     fin. Chunks are placed BY OFFSET, never appended blindly; gaps,
 *     overlaps with different bytes, offset/len disagreements and
 *     truncated finals are rejected and counted.
 *  2. Protocol fragmentation (RFC 6455): a text/binary frame with
 *     fin=0 is followed by continuation frames (opcode 0x0); the first
 *     continuation chunk must have payload_offset continuing the
 *     previous chunk, and only the frame with fin=1 completes it.
 *
 * This module is shared by the firmware transport and host tests. The
 * sink (fb_client_handle_ws_message) runs only on a validated complete
 * message.
 */
#ifndef FLOWBOT_WS_REASM_H
#define FLOWBOT_WS_REASM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FB_WS_REASM_MAX 98304 /* 96 KiB bounded message */
#define FB_WS_REASM_ERROR_MAX 24

typedef void (*fb_ws_complete_fn)(void *ctx, int opcode, const char *data,
                                  size_t len);

typedef struct {
    char *buf;             /* caller-owned storage (PSRAM on device) */
    size_t buf_cap;
    size_t len;            /* bytes reassembled so far (== expected_len when validated so far) */
    size_t expected_len;   /* payload_len of the current logical message; 0 = unknown */
    size_t expected_at_ms; /* deadline bookkeeping left to caller */
    int opcode;            /* 0x1 text / 0x2 binary of the opening frame */
    bool in_progress;
    bool have_expected;    /* payload_len seen and consistent */
    bool protocol_fin;     /* last protocol frame had fin (informational until complete) */
    uint32_t rx_overflow;   /* messages dropped for size */
    uint32_t rx_fragments;  /* chunks accepted into reassembly */
    uint32_t rx_incomplete; /* interleaved/gapped/orphaned messages rejected */
    uint32_t rx_completed;  /* validated complete messages delivered */
    char last_error[FB_WS_REASM_ERROR_MAX];
} fb_ws_reasm_t;

/* Bind caller-owned storage (size FB_WS_REASM_MAX). Returns false if
 * storage is NULL/too small; feed() then rejects everything safely. */
bool fb_ws_reasm_init(fb_ws_reasm_t *r, char *storage, size_t cap);
void fb_ws_reasm_init_null(fb_ws_reasm_t *r);
void fb_ws_reasm_reset(fb_ws_reasm_t *r);
/* Feed one transport chunk.
 * opcode: wire opcode (0x1/0x2 opening, 0x0 continuation, other=control)
 * data/len: this chunk's bytes (len == data_len of the event)
 * payload_offset: absolute offset in logical message (SIZE_MAX = unknown
 *   transport; then sequential append is used and offset checks skipped)
 * payload_len: total logical length (SIZE_MAX = unknown; then the
 *   declared length is learned from offset+len/final chunk)
 * fin: protocol FIN of this frame.
 * cb (may be NULL): invoked once per validated complete message. */
void fb_ws_reasm_feed(fb_ws_reasm_t *r, int opcode, const uint8_t *data,
                      size_t len, size_t payload_offset, size_t payload_len,
                      int fin, fb_ws_complete_fn cb, void *ctx);
#ifdef __cplusplus
}
#endif
#endif
