# FlowSynt FlowBot

An expressive touchscreen AI companion based on ESP32-S3, connected securely to the FlowSynt platform as an external service. Development starts hardware-independently: one shared face engine drives both the desktop virtual FlowBot and the device firmware, so animation work is never thrown away when hardware arrives.

**Status (2026-12-29, PR #2 frozen baseline `b9a93f2`):** virtual FlowBot + mock backend + **CI-compiled ESP-IDF firmware with a verified flash bundle** (all 3 CI jobs green). Feature development is frozen pending final review and physical hardware validation. NOT yet run on hardware or against the real FlowSynt service; production credential encryption (eFuse provisioning) outstanding. See `STATUS.md` and `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.

## Target board

Provisional LCDWIKI ES3C28P: ESP32-S3 N16R8, 16 MB flash / 8 MB PSRAM, 2.8-inch capacitive touch, mic/speaker. Vendor-documented ILI9341V/FT6336G + GPIO table live in `include/flowbot/board_es3c28p.h` as **documented-not-verified**; glass is portrait-native 240x320, firmware/simulator default to 320x240 landscape. See `docs/BOARD.md`.

## Repository layout

| Path | What |
|---|---|
| `include/flowbot/face.h` | Face/animation core contract (`fb_state_t`, `fb_config_t`, `fb_face_params_t`) |
| `src/face.c` | Shared expression engine — hardware-independent, no LVGL/SDL/ESP-IDF calls |
| `include/flowbot/render.h`, `src/render.c` | Software RGB888 framebuffer renderer (simulator/screenshots). On device the same params drive an LVGL view. |
| `include/flowbot/protocol.h`, `src/protocol.c` | Wire protocol v1: message-type names + state-name parsing |
| `simulator/main.c` | Desktop virtual FlowBot (SDL2), interactive + headless stills |
| `simulator/sdl_adapter.h`, `simulator/sdl_adapter.c` | Shared-presentation SDL adapter: RGB565 shared painter -> RGB888 stills / SDL texture (desktop twin of the LVGL device view); `--renderer shared|legacy`, `--perf`, `--frames N` smoke mode |
| `tools/mock_backend.py` | Mock FlowSynt service (HTTP + WebSocket), protocol v1 |
| `firmware/` | ESP32-S3 ESP-IDF app reusing `src/*.c` unchanged: LVGL view, provisioning portal, HTTPS/WSS transport, NVS credentials, provisional ES3C28P drivers (compile-only). 16 MB flash, dual-OTA partitions, CI flash bundle. |
| `tests/` | C face-core tests + Python mock-backend integration test; `test_sdl_adapter.c` + `test_screenshots.py` pin the SDL adapter and its screenshot stills |
| `docs/API.md` | Versioned FlowBot <-> FlowSynt contract (proposed, not assumed) |
| `docs/ARCHITECTURE.md` | Architecture, interfaces, security, open decisions |
| `docs/BOARD.md` | Confirmed board profile + arrival checklist |
| `scripts/ppm2png.py` | Convert headless PPM stills to PNG (stdlib only) |

## Expressive states

`idle`, `listening`, `thinking`, `speaking`, `approval`, `success`, `error` — with blinking, gaze wander, head tilt, brow/mouth changes, and smooth transitions. Updates are `dt_ms`-based (frame-rate independent), so animation stays responsive regardless of networking. `speaking` mouth is driven by `audio_level` 0..1, with a built-in cadence when no audio is present.

Identity is configurable in `fb_config_t`: `name`, eye colour (`eye_r/g/b`), `eye_size`, `eye_spacing`, `blink_enabled`. Defaults: name `FlowBot`, eye colour RGB(64,196,255).

## Build & test (host)

Requirements: CMake ≥3.16, a C11 compiler, SDL2 (simulator), Python 3 (mock backend/tests).

```sh
cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Release
cmake --build build-verify -j
ctest --test-dir build-verify --output-on-failure
```

Options: `-DFLOWBOT_BUILD_SIMULATOR=ON|OFF`, `-DFLOWBOT_BUILD_TESTS=ON|OFF`.

### Virtual FlowBot

```sh
# Interactive (mouse + keyboard)
./build-verify/flowbot_sim

# Headless stills, square (default 480px) or exact board portrait 240x320
./build-verify/flowbot_sim --headless --out build/shots --size 480
./build-verify/flowbot_sim --headless --out build/shots --portrait
for f in build/shots/*.ppm; do python3 scripts/ppm2png.py "$f" "${f%.ppm}.png"; done
```

Interactive controls: click state buttons / `HOLD TO TALK` / `AUTO DEMO` / `QUIT`; keyboard `Space` = push-to-talk (hold), `1`-`7` = states, `D` = auto demo, `Esc`/`Q` = quit.

`--size`, `--portrait`, `--width`/`--height`, and `--out` apply to headless stills only; interactive mode uses a fixed 480x640 window and rejects those flags with a usage error.

### Mock backend

```sh
python3 tools/mock_backend.py --port 8765          # default 22 pairing codes; override with FLOWBOT_MOCK_PAIRING_CODES=123456,...
curl http://127.0.0.1:8765/health
```

Implements the full v1 contract in `docs/API.md`: pairing, token refresh, device status, assigned-agent status, voice sessions + mock transcribe, tasks, notifications, approvals (409 on re-decide), and WebSocket push. Errors are always `{"error":{"code":"...","message":"..."}}`.

## Firmware (ESP32-S3)

Application firmware (not a demo loop): LVGL display/touch face view, Wi-Fi provisioning captive portal, secure device pairing, NVS credential persistence, HTTPS/WSS device client with reconnect, mic capture + speaker playback tasks, hardware diagnostics. Built in CI with the pinned ESP-IDF v5.3.2 container (target esp32s3); the resulting flash bundle is verified in `STATUS.md`. **Compiling in CI is not hardware verification** — provisional ES3C28P drivers (ILI9341V/FT6336G/ES8311) have never run on the physical board, and production credential encryption awaits eFuse provisioning. First-boot procedure: `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.

Never commit credentials. Wi-Fi/tokens are provisioned at runtime (secure storage), never in `sdkconfig.defaults`.

## Docs

`AGENTS.md` (working rules) · `ROADMAP.md` · `STATUS.md` (what is/isn't verified) · `docs/API.md` · `docs/ARCHITECTURE.md` · `docs/BOARD.md` · `docs/CHARACTER.md` · `docs/REVIEW-2026-12-27.md` (requirements matrix + risks) · `docs/HARDWARE-BRINGUP.md` · `docs/FIRST-BOOT-HARDWARE-VALIDATION.md` · `docs/INTEGRATION-ROADMAP.md`
