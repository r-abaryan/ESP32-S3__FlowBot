# STATUS — GPT-sol PR#2 review response (2026-12-29, local + pending CI)

Addresses all 8 P0 + 8 P1 findings from the GPT-sol review of 94cc380
(posted on PR #2). Verified locally: host ctest 18/18 (SDL build incl.
screenshots + lifecycle_e2e), app_controller 48 checks, form_decode suite.
CI (build-test + sanitizers + firmware compile) pending this push.

## P0 fixes
1. HTTP transport: method mapped to esp_http_client_method_t enum;
   explicit open/write/fetch_headers/read lifecycle (never perform+read);
   bounded collection with overflow detection.
2. Networking never blocks the controller: fb_app_poll only ENQUEUES
   fb_netreq_t items; a dedicated worker (firmware net task / host
   fb_app_net_worker_step) executes transport and posts results back.
3. Single-owner restored: playback completion, network results, capture,
   and link state all enter via FB_APP_CMD_* queues applied in poll;
   display/touch read only the published snapshot (snap_* fields).
4. Playback completion requires explicit session-scoped
   voice.response_complete (EOS) AND a drained, actually-written pool;
   starvation counts underruns, never completes. Mock sends EOS.
5. Upload honesty: worker-confirmed sends only advance counters;
   failures count upload_failed_frames, fail the turn visibly, and are
   retried boundedly; per-frame seq on voice.audio.
6. WS receive reassembles fragments (opcode/offset/fin) into a bounded
   96 KiB buffer before parsing; oversized/interleaved dropped+counted.
7. Approval: deliberate gesture zones only (top-left approve / top-right
   deny against the published snapshot+summary). Ordinary touch never
   authorizes. Decisions bind to the exact approval ID, idempotent.
8. Provisioning: unique per-device WPA2 AP (FlowBot-XXXX + derived
   password), 5-minute window, AP actually disabled on stop
   (WIFI_MODE_STA/NULL), never open.

## P1 fixes
9. NVS: dedicated encrypted fbcreds_cfg partition via
   nvs_open_from_partition; save-then-verify checks ALL THREE fields;
   erase/commit failures propagate (logged + false upward where the
   callback contract allows).
10. WS sync: send mutex acquisition checked, partial sends looped,
    lifecycle serialised, disable_auto_reconnect=true (controller owns
    reconnect with device-seeded backoff).
11. Display: DMA-capable INTERNAL flush buffer; blocking SPI transmit
    completes before lv_disp_flush_ready; failures counted; display
    task gated on successful init (headless otherwise, logged).
12. PTT edges: every press resolves its region; release is must-deliver
    with bounded retry re-post until accepted.
13. Capture/playback origin-session tags on every buffer; stale chunks
    rejected post-cancel/interrupt; in-flight slots never reused.
14. Capture streams continuously during recording (not only at release);
    30 s communicated recording limit; playback overflow/underrun
    metrics recorded, overflow drops counted (never silent truncation
    of the response contract — excess is counted + surfaced).
15. Form decode: shared bounded standards-compliant decoder
    (src/form_decode.c, exact keys, %XX validation, overflow rejected);
    full-body collection loop in the portal handler.
16. Production transport rejects http:// (FB_ALLOW_INSECURE_TRANSPORT
    build flag for mock/dev only); Authorization header length checked,
    credentials never silently truncated.

## Regression coverage added
- test_app.c rewritten (48 checks): worker discipline, EOS gating,
  delayed chunks, failed upload, stale origins, snapshot, queue-routed
  completion, interrupt.
- test_form_decode.c: special-character passwords round-trip; malformed
  escapes and overflow rejected.
- simulator --lifecycle: real upload via worker + EOS completion
  (6400 samples to HAL mock, PASS).

## NOT verified (unchanged honesty)
- ESP-IDF firmware compile of the rewritten transport/main/portal is
  CI's verdict (pending). Nothing has run on hardware: LVGL flush,
  touch map, I2S/codec, TLS certs, FPS all await the physical ES3C28P.
- Real FlowSynt API contract TBD (mock protocol v1 only).


- Voice: snapshot-under-lock event flush (no post-unlock mutation), preallocated
  PCM pool (640-sample slots, no per-frame malloc), retired-ID ring (64) +
  monotonic watermark (no reuse of ANY retired id), completion requires real
  playback. test_voice 78 checks.
- JSON: src/json_min.c bounded strict parser (dup keys, trailing garbage,
  no silent truncation) replaces substring parsing in device_client.
  Session validation on all voice-scoped inbound (enforce_sessions set by
  app bind), response_audio base64 PCM decode, approval idempotency
  (never re-sent), persist-failure counting + save-verify NVS store,
  device-seeded reconnect backoff. test_json_client 30 checks.
- App controller (src/app.c): single-owner fb_app_poll, bounded command
  queue + lock hooks, capture staging ring, playback pool with SPSC claim;
  SPEAKING face only while samples actually written; buffered != played;
  deferred offline upload; heartbeat/reconnect gated by net+provisioning.
  test_app 31 checks.
- Simulator `--lifecycle`: full turn vs live mock incl. real 6400-sample
  response_audio -> HAL mock writes (lifecycle_e2e PASS locally).
- Firmware main.c rewritten: LVGL view+touch, capture/playback tasks,
  provisioning FSM + SoftAP captive portal (provisioning_portal.c),
  production HTTPS/WSS transport (transport.c, cert verification on),
  NVS fbcreds (encrypted nvs_keys partition) + wifi namespace, diag task,
  factory reset. COMPILE-ONLY until CI confirms; never run on hardware.
- Local: ctest 17/17 PASS (simulator ON). ASan/UBSan via CI sanitizers job
  (new suites added there; Alpine sandbox cannot link ASan).
- NOT verified: ESP32-S3 firmware compile in CI (pending this push),
  any on-device run (LVGL flush, touch map, I2S/codec, FPS, TLS certs).

# STATUS.md

Last updated: 2026-12-28 (PR #2 follow-up review corrections + device client/provisioning)


## PR #2 follow-up corrections (2026-12-28 review, in response to owner findings)

- SDL presentation no longer suppresses errors: `SDL_UpdateTexture` /
  `SDL_RenderCopy` failures fail the frame (counted in `failed`, never
  `presented`); simulator exits nonzero on rendering error. Interactive
  smoke fails on genuine errors, skips only on demonstrably unavailable
  dummy video driver.
- Persistent reusable buffers: presenter allocates its RGBA staging
  buffer once (no per-frame malloc/free); texture is
  `SDL_PIXELFORMAT_RGBA32` (asserted in tests via `SDL_QueryTexture`).
- Screenshot parity now gates the background too (pixels outside the
  legacy reference foreground): background MAE + worst-pixel delta.
- Voice priority-zero: feed copies PCM (safe caller-buffer reuse),
  pop transfers ownership (`fb_voice_frame_dispose`), strict nonzero
  session ids on async APIs, retired ids never reused, auto-id space
  exhausts at UINT32_MAX (no wrap), bounded frames (<=16000 samples,
  64 frames / 48000 queued samples), optional lock hooks with events
  delivered after unlock, session-scoped cancel/interrupt.
- `scripts/ppm2png.py --transparent` removes the page/head background
  from PNG stills (alpha-keyed on corner background); CI artifacts use
  it. SDL adapter test now runs in the ASan/UBSan sanitizers job.
- LVGL: view test now renders real pixels through LVGL refresh and
  byte-compares against the shared painter (32 checks, host LVGL
  8.3.11). Firmware compiles the LVGL view (component 8.3.11).

## Device client / provisioning / drivers (same pass, host-verified)

- `src/device_client.c`: protocol-v1 client over pluggable transport
  (ESP-IDF HTTPS/WSS and POSIX HTTP share it): pairing, refresh
  rotation (401 -> one refresh + retry), revoke wiping credentials,
  capabilities/config/agent assignment/status, voice sessions +
  base64 PCM over WS, approvals (HTTP+WS), notification ack, inbound
  WS dispatch to typed events, reconnect backoff. Credential store is
  a platform callback (NVS on device, test store on host).
- E2E vs live mock: `device_client_e2e` (C binary via host transport,
  36 checks) + simulator `--connect` scripted turn. ctest 14/14 local.
- `src/provisioning.c`: Wi-Fi provisioning FSM (AP portal -> STA ->
  pairing -> online, attempt exhaustion, factory reset) — 22 checks.
- Firmware `board_drivers.c`: provisional ILI9341V SPI, FT6336G I2C,
  ES8311 probe + I2S std, battery ADC behind `hal.h`.
  **Compile-only: never run on hardware; pins/controllers per vendor
  docs, must be verified per docs/HARDWARE-BRINGUP.md.** Firmware
  `main.c` does not yet wire LVGL view/provisioning/client tasks.

## Board target

Provisional **LCDWIKI ES3C28P** (owner direction 2026-12-26): ESP32-S3
N16R8, 16 MB flash, 8 MB PSRAM, 2.8" capacitive touch, native 240x320
portrait glass used as **320x240 landscape**, integrated mic/speaker.
Vendor-documented controllers/pins (ILI9341V SPI, FT6336G I2C, ES8311 codec
+ SC8002B amp per vendor schematic) are recorded in
`include/flowbot/board_es3c28p.h` / `docs/BOARD.md` as **documented, not
physically verified**. No hardware has run this code.

## Verified (checked, with how)

- Host C core: `face_core` 78, `voice_core` 29, `hal_mock` 32,
  `protocol_core` 63 (new), `edge_cases` 84 (new) checks — ctest 8/8
  pass in a clean local rebuild (2026-12-27 review); UBSan clean
  locally, ASan via CI sanitizers job (musl sandbox cannot link ASan).
- Mock backend: `mock_backend` + `protocol_contract` + `fault_injection`
  (77 checks, new) suites pass, including: Bearer-only WebSocket
  (`?token=` → 401), refresh rotation invalidating prior access tokens,
  revocation closing the live WebSocket, strict body validation,
  structured errors for all methods, WS masking/fragmentation/size caps,
  and schemas/protocol-v1.schema.json validation of live payloads.
- Simulator: default 320x240 landscape (interactive 640x480 @2x),
  `--scale 1..4`, `--portrait`/`--landscape`, headless stills for all 7
  states + blink. All stills re-rendered and visually inspected
  2026-12-27 (montage): eyes+mouth only, per-state colours/glyphs read
  correctly; portrait/square modes + bad-arg exit codes checked.
- Shared-presentation SDL adapter (`simulator/sdl_adapter.{h,c}`,
  extracted from `simulator/main.c`'s in-progress work; `main.c` now
  delegates to it): default `--renderer shared` drives the same RGB565
  painter as the LVGL device view, `--renderer legacy` keeps the RGB888
  reference, `--perf` reports dirty pixels, `--frames N` smoke-exits the
  interactive loop. Screenshot tests: `sdl_adapter` C suite (151 checks:
  parity MAE 2.58/255, dirty accounting, stills at 320x240/240x320,
  SDL dummy-driver texture path) + `screenshots` Python E2E (135 checks:
  stills in 3 sizes, shared-vs-legacy parity, determinism, CLI guards).
  Local ctest 12/12 pass; UBSan clean locally, ASan via CI. Interactive
  window itself only smoke-tested headlessly (`--frames`, dummy driver);
  no physical display run.
- CI (`.github/workflows/ci.yml`): host build+`ctest` (now 8 suites) +
  headless-still artifacts; ASan/UBSan host job (now also protocol/edge/
  fault suites); **pinned ESP-IDF v5.3.2 esp32s3 firmware compile job**
  (`espressif/idf:v5.3.2` container) uploading `.bin/.elf/flash_args`.
  Run 52178379254 passed all 3 jobs at `483cac7`; this review's commits
  supersede it — read the new run as the verdict. Compiling in CI is
  not hardware verification.
- Board docs re-verified against the live vendor page (2026-12-27):
  pin table matches exactly; schematic PDF identifies U5=ES8311 codec
  + U6=SC8002B amp (documented-not-verified, `board_es3c28p.h`).

## Implemented but NOT verified on hardware

- ESP-IDF firmware (`firmware/`): shared core now includes voice + HAL
  mock. Real display/touch/audio/power drivers, LVGL flush path, Wi-Fi,
  TLS/WSS client, credential storage, OTA updater: not implemented yet.
- `src/lvgl_view.c`: guarded (`FB_HAVE_LVGL`) LVGL view drawing the same
  `fb_face_params_t` glyphs to RGB565. Not compiled in host CI (no LVGL
  there) and not run on device; firmware does not define FB_HAVE_LVGL yet.
- Real FlowSynt service: only the mock implements proposed protocol v1.
  `schemas/protocol-v1.schema.json` is our proposal, not FlowSynt's API.

## Not verified / not claimed

Physical ES3C28P run, panel/touch orientation mapping, audio codec/
levels, battery ADC scaling, frame rate on device, TLS cert handling,
and any real FlowSynt endpoint/auth/audio format.

## Next steps (sequenced plan: docs/INTEGRATION-ROADMAP.md)

1. Vendor example unmodified on physical ES3C28P; confirm pin table,
   codec probe (ES8311?), ESP-IDF/LVGL versions — follow
   `docs/HARDWARE-BRINGUP.md` §1–§3 before trusting our drivers.
2. Real HAL drivers (ILI9341V SPI + FT6336G I2C + ES8311 I2S) behind
   `include/flowbot/hal.h`; enable `FB_HAVE_LVGL`; measure FPS on glass.
3. Transport client (HTTPS/WSS, Bearer header, refresh, backoff) against
   the mock, then adapt to the real FlowSynt contract when approved.
4. On-device timing: partial RGB565 flush, DMA, 30 FPS target (measured).
