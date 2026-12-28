# STATUS.md

Last updated: 2026-12-28 (shared-presentation SDL adapter + screenshot tests)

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
