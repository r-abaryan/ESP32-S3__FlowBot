# STATUS.md

Last updated: 2026-12-27

## Board target

Provisional **LCDWIKI ES3C28P** (owner direction 2026-12-26): ESP32-S3
N16R8, 16 MB flash, 8 MB PSRAM, 2.8" capacitive touch, native 240x320
portrait glass used as **320x240 landscape**, integrated mic/speaker.
Vendor-documented controllers/pins (ILI9341V SPI, FT6336G I2C, full GPIO
table) are recorded in `include/flowbot/board_es3c28p.h` / `docs/BOARD.md`
as **documented, not physically verified**. No hardware has run this code.

## Verified (checked, with how)

- Host C core: `face_core` 78 checks, `voice_core` 29 checks, `hal_mock`
  32 checks — all pass (rebuilt + run in this session with a portable
  compiler; prior CMake/CTest runs on 2026-12-26/27 also passed).
- Mock backend: `mock_backend` + `protocol_contract` suites pass,
  including: Bearer-only WebSocket (`?token=` → 401), refresh-token
  rotation/single-use, device revocation, capabilities/config round-trips,
  and schemas/protocol-v1.schema.json validation of live payloads.
- Simulator: default 320x240 landscape (interactive 640x480 @2x),
  `--scale 1..4`, `--portrait`/`--landscape`, headless stills for all 7
  states. Landscape stills visually inspected 2026-12-27: eyes+mouth
  glyphs only, per-state colours/glyphs read correctly.
- CI (`.github/workflows/ci.yml`): host build+`ctest` (5 suites) +
  headless-still artifacts; ASan/UBSan host job; **pinned ESP-IDF
  v5.3.2 esp32s3 firmware compile job** (`espressif/idf:v5.3.2` container)
  uploading `.bin/.elf/flash_args`. Remote run result is on the branch's
  Actions tab — compiling in CI is not hardware verification.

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

## Next steps

1. Vendor example unmodified on physical ES3C28P; confirm pin table,
   codec part, ESP-IDF/LVGL versions; tick BOARD.md checklist.
2. Real HAL drivers (ILI9341V SPI + FT6336G I2C + I2S audio) behind
   `include/flowbot/hal.h`; enable `FB_HAVE_LVGL` in firmware.
3. Transport client (HTTPS/WSS, Bearer header, refresh, backoff) against
   the mock, then adapt to the real FlowSynt contract when approved.
4. On-device timing: partial RGB565 flush, DMA, 30 FPS target.
