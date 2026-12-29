# STATUS — PR #2 resume pass (GPT consultation, 2026-12-29)

Branch `flowbot/ca3634df/foundation`, PR #2 OPEN (not merged).
Local: host ctest 19/19 PASS (incl. new ws_reasm suite, 12 checks).
CI GREEN at 45486ce (runs 52529918727 push + 52529926095 PR, ALL 3 jobs):
build-test + sanitizers + firmware (ESP-IDF v5.3.2 esp32s3) PASS.
Failure chain this pass: ec487c7 duplicated transport block (removed,
80e6033) -> link DRAM overflow 254400 B (moved 96 KiB WS storage +
fb_app_t to PSRAM, d5db465) -> wifi_init BA_WIN #error (TRY_ALLOCATE_
WIFI_LWIP raised default to 16; pinned ESP_WIFI_RX_BA_WIN=6 + static
TX=8 per attached GPT analyser, 45486ce). Firmware artifact verified:
app bin (1.3 MiB) + bootloader + partition table + flash_args +
FLASHING.md + dependencies.lock (lvgl 8.3.11, websocket 1.9.0).
Zero-init via heap_caps_calloc; s_app initialized before tasks start.

## This pass (GPT resume instructions 1-8)
1. Portability sweep: PRIu32/PRId32 in src/app.c diag, src/device_client.c
   seq, simulator lifecycle, transport WSS-lost id; %u hits remaining
   are casts to unsigned int. -Werror/format retained (IDF default).
2. Dependencies pinned exactly: lvgl 8.3.11, esp_websocket_client 1.9.0
   in idf_component.yml; dependencies.lock committed (CI also copies
   it into the artifact). Dead Kconfig symbols removed
   (ESP_WEBSOCKET_CLIENT_ENABLE_WS_PROTOCOL, NVS_ENCRYPT warnings gone).
3. WS reassembly extracted to shared src/ws_reasm.c: transport
   payload_offset/payload_len AND protocol FIN/continuation both
   validated; gaps/overlaps/len-changes/truncation/orphans/interleaves
   rejected+counted. tests/test_ws_reasm.c (12 checks) covers both
   chunkings. Firmware ws_event feeds payload_offset/payload_len/fin.
4. Single-owner: net task no longer writes defer_reconnect/online or
   reads ws_connected directly — controller commands
   (FB_APP_CMD_DEFER_RECONNECT/ONLINE_SET/WS_CONNECTED) + poll-
   published snapshots. Diag task reads fb_app_diag_snapshot() only
   (line+prov+persist+ws copied under app lock). Touch/capture already
   snapshot-based.
5. NVS encryption honesty: CONFIG_NVS_ENCRYPTION needs
   SECURE_FLASH_ENC_ENABLED||SOC_HMAC_SUPPORTED (IDF 5.3.2) and is NOT
   enabled; no eFuse keys yet. fbcreds_cfg partition flag retained for
   the production provisioning milestone. NOT production-encrypted —
   see docs/HARDWARE-BRINGUP.md. Save-then-verify + honest false on
   failure; no plaintext fallback.
6. Provisioning: password from esp_fill_random (32-char alphabet,
   ~40 bits), SSID suffix is public-id only. Shown on device display
   (caption overlay), NO LONGER logged (masked hint only). 5-min
   window enforced in portal handlers (410 after expiry) + AP disable.
7. Approvals: LVGL caption label visibly shows exact summary + risk
   from the published snapshot in app_task; top-left approve /
   top-right deny deliberate gestures; idempotent decisions.
8. Local ESP32-S3 build: no Docker/IDF in this sandbox — the pinned
   espressif/idf:v5.3.2 CI container is the target build. CI now
   uploads a flash bundle (app+bootloader+partitions+flash_args+
   FLASHING.md) and the lockfile.

## NOT verified (unchanged honesty)
- Firmware compile verdict = CI run at this commit (pending).
- Nothing on physical hardware: LVGL flush/text, touch map, I2S/codec,
  TLS certs, FPS, portal display, NVS encryption — all await ES3C28P.
- Real FlowSynt API contract TBD (mock protocol v1 only).

## Earlier history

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
