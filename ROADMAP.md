# Roadmap

## 1. Repository foundation — done (local)
- [x] Modular structure: shared core (`include/`, `src/`), simulator, mock backend, firmware app, tests
- [x] `README.md`, `AGENTS.md`, `ROADMAP.md`, `STATUS.md`, `docs/API.md`, `docs/ARCHITECTURE.md`, `docs/BOARD.md`
- [x] GitHub Actions CI (host build + tests + headless renders) — `.github/workflows/ci.yml`

## 2. Virtual FlowBot — done (host-verified), polish next
- [x] Expressive eyes/blinking/gaze/tilt/brow/mouth; states idle, listening, thinking, speaking, approval, success, error
- [x] Smooth `dt_ms` transitions; rectangle-style; responsive independent of networking
- [x] Simulated touchscreen: mouse state buttons, HOLD TO TALK, AUTO DEMO; keyboard Space/1-7/D/Esc
- [x] Headless stills (`--headless`, `--portrait` = 240x320 board resolution) + PPM→PNG
- [ ] Polish: make idle vs listening more distinct at a glance (planned look pass)
- [x] LVGL view mapping `fb_face_params_t` (`src/lvgl_view.c` lifetime-safe over the shared painter, LVGL 8.3.11 pinned; host-tested, device run pending hardware)
- [x] Shared-presentation SDL adapter + screenshot tests (`simulator/sdl_adapter.{h,c}`, `sdl_adapter` 151 + `screenshots` 135 checks; shared painter is now the simulator default, legacy kept as parity reference)

## 3. FlowSynt: pair and connect
- [x] The messages, agreed with FlowSynt (`docs/API.md`, `schemas/`), and a stand-in for it
- [x] Pairing, the connection, the state on the face and notices, tested on a computer with `flowbot_device`
- [x] The same in the firmware: compiled only
- [x] `flowbot_device` with the real FlowSynt
- [x] The board with the real FlowSynt
- [x] FlowSynt sends notices (the button was dropped by FlowSynt and removed here)

## 4. Voice — in work
- [x] Push-to-talk simulation (hold button/Space → listening), speaking mouth from audio level + built-in cadence
- [x] Voice core: buffering, playback and interruption, tested on a computer. The firmware does not use it yet
- [x] Microphone and its button on the board: hold to speak, let go to send, slide left to cancel, slide up to go on without the finger. Hidden until FlowSynt says that speaking is on
- [x] Sending the recording, and what the screen says about each answer (`docs/API.md`)
- [ ] Voice with the real FlowSynt, once it is released there
- [x] Voice in the protocol: the audio format and how a turn starts
- [ ] The voice messages in `schemas/`, from FlowSynt's own file

## 5. Security & reliability
- [x] One key per device, sent only over TLS, forgotten when the owner removes the device
- [x] Decided: what the board saves is not encrypted, and nothing in the chip is changed for good. That rules out NVS encryption with a key in the chip, Secure Boot and flash encryption
- [x] Saving survives a power cut, and a factory reset erases everything, tested on an emulated chip in CI
- [x] Trying again with growing, partly random waits
- [ ] Updates over the air (the flash has room for two versions)

## 6. Hardware readiness — board pending arrival (see FIRST-BOOT checklist)
- [x] ES3C28P vendor-documented profile recorded (`docs/BOARD.md`, `board_es3c28p.h`); simulator defaults 320x240 landscape, `--portrait` = native 240x320; vendor page re-verified + schematic codec (ES8311/U5, SC8002B/U6) recorded 2026-12-27 (`docs/REVIEW-2026-12-27.md`, `docs/HARDWARE-BRINGUP.md`)
- [ ] On arrival: follow `docs/HARDWARE-BRINGUP.md` §1–§3; run vendor display/touch/audio example unmodified
- [x] `fb_display`/`fb_touch`/`fb_audio`/`fb_power` interfaces + mock drivers (`hal.h`/`hal_mock.c`); ESP-IDF v5.3.2 + LVGL 8.3.11 pinned in CI with verified flash bundle. Provisional real drivers compiled — **on-device verification pending physical board** (see `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`)
- [x] First face on the board, at about 19 pictures a second
- [x] Wi-Fi and code typed on the screen; boards with a very small screen use a phone (`FB_BOARD_SETUP_ON_SCREEN`)
- [x] Pairing the board with the real FlowSynt
- [ ] More boards, each with its own `board_*.h`
- [ ] The phone's page lists the Wi-Fi in reach and opens by itself
- [ ] A web page with one Install button
