# Roadmap

## 1. Repository foundation — done (local)
- [x] Modular structure: shared core (`include/`, `src/`), simulator, mock backend, firmware skeleton, tests
- [x] `README.md`, `AGENTS.md`, `ROADMAP.md`, `STATUS.md`, `docs/API.md`, `docs/ARCHITECTURE.md`, `docs/BOARD.md`
- [x] GitHub Actions CI (host build + tests + headless renders) — `.github/workflows/ci.yml`
- [ ] Push to GitHub repo once connected/confirmed; enable CI on the remote

## 2. Virtual FlowBot — done (host-verified), polish next
- [x] Expressive eyes/blinking/gaze/tilt/brow/mouth; states idle, listening, thinking, speaking, approval, success, error
- [x] Smooth `dt_ms` transitions; rectangle-style; responsive independent of networking
- [x] Simulated touchscreen: mouse state buttons, HOLD TO TALK, AUTO DEMO; keyboard Space/1-7/D/Esc
- [x] Headless stills (`--headless`, `--portrait` = 240x320 board resolution) + PPM→PNG
- [ ] Polish: make idle vs listening more distinct at a glance (planned look pass)
- [x] LVGL view mapping `fb_face_params_t` (`src/lvgl_view.c` lifetime-safe over the shared painter, LVGL 8.3.11 pinned; host-tested, device run pending hardware)
- [x] Shared-presentation SDL adapter + screenshot tests (`simulator/sdl_adapter.{h,c}`, `sdl_adapter` 151 + `screenshots` 135 checks; shared painter is now the simulator default, legacy kept as parity reference)

## 3. FlowSynt integration — mock done, real service pending
- [x] Protocol v1 contract (`docs/API.md`, `protocol.h`, `schemas/protocol-v1.schema.json`) + mock backend: pairing, refresh (rotation invalidates prior access tokens), revoke (closes live WS), status, agent, capabilities/config, voice sessions/transcribe, tasks, notifications, approvals (409 on re-decide), WebSocket push; strict validation + fault-injection suite (2026-12-27 review)
- [ ] Real FlowSynt base URL/auth/audio format with platform team (API.md open items)
- [ ] Device HTTPS/WSS client + token refresh/reconnect (after board verification)

## 4. Voice & touchscreen — simulated now, hardware next
- [x] Push-to-talk simulation (hold button/Space → listening), speaking mouth from audio level + built-in cadence
- [ ] Mic/speaker streaming, buffering, playback interruption (barge-in) — needs board audio facts
- [ ] Wake-word evaluation (push-to-talk assumed for first hardware slice)
- [ ] Touch UI: settings, pairing flow, approval Approve/Deny

## 5. Security & reliability — designed, implement on hardware pass
- [ ] Credential storage (NVS/secure), TLS verification, token rotation
- [ ] Watchdogs (face/net tasks), reconnect backoff
- [ ] OTA dual-bank + rollback (partitions already defined; updater not yet implemented)

## 6. Hardware readiness — board arriving ~2026-12-25 + ~1 week
- [x] ES3C28P vendor-documented profile recorded (`docs/BOARD.md`, `board_es3c28p.h`); simulator defaults 320x240 landscape, `--portrait` = native 240x320; vendor page re-verified + schematic codec (ES8311/U5, SC8002B/U6) recorded 2026-12-27 (`docs/REVIEW-2026-12-27.md`, `docs/HARDWARE-BRINGUP.md`)
- [ ] On arrival: follow `docs/HARDWARE-BRINGUP.md` §1–§3; run vendor display/touch/audio example unmodified
- [x] `fb_display`/`fb_touch`/`fb_audio`/`fb_power` interfaces + mock drivers (`hal.h`/`hal_mock.c`); ESP-IDF pinned v5.3.2 in CI. Real drivers + LVGL pin pending physical board
- [ ] First on-device face at 30-60 FPS; then voice path end-to-end against mock, then real FlowSynt
