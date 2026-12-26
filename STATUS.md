# STATUS.md

Last updated: 2026-12-26

## Board target

Confirmed by owner: ESP32-S3 development board with 2.8-inch 240x320 portrait IPS touch display, Wi-Fi/BT. Board arriving in ~1 week from 2026-12-25.

Known profile and unresolved verification items are recorded in `docs/BOARD.md`. Display/touch controllers, GPIO pins, audio codec, flash/PSRAM details, and power hardware are **not guessed**; they must be verified on arrival.

## Verified in this workspace/session

- Clean host build succeeded in `build-refine/` using CMake Release with `-Wall -Wextra -Wpedantic` (build exit 0).
- CTest passed 2/2:
  - `face_core` (44 checks, 0 failures — incl. NULL/negative-state/NaN-audio guards)
  - `mock_backend` (incl. malformed `Content-Length` / non-object JSON -> structured 400 `bad_json`)
- Headless portrait rendering succeeded at the target board resolution: 8 frames at 240x320, producing `approval.ppm`, `error.ppm`, `idle.ppm`, `idle_blink.ppm`, `listening.ppm`, `speaking.ppm`, `success.ppm`, and `thinking.ppm`.
- `scripts/ppm2png.py` successfully converted `build-refine/shots-portrait/idle.ppm` to a 240x320 PNG. The script is per-file (`in.ppm out.png`); README and CI were corrected accordingly.
- Foundation documentation exists: `README.md`, `AGENTS.md`, `ROADMAP.md`, `STATUS.md`, `docs/API.md`, `docs/ARCHITECTURE.md`, `docs/BOARD.md`, and `firmware/README.md`.
- CI workflow exists at `.github/workflows/ci.yml` (push + pull_request, `contents: read` only, artifact upload via `actions/upload-artifact@v7`).

## Existing implementation reviewed

The workspace contains the shared hardware-independent face/render/protocol core, SDL2 desktop simulator, Python mock FlowSynt backend, face-core tests, mock-backend integration tests, and an ESP32-S3 firmware skeleton with 16 MB flash / dual-OTA partition defaults.

## Not verified / not claimed

- ESP-IDF firmware build: **not verified** (`idf.py` absent in this environment).
- Physical board run: **not verified** (board not yet arrived).
- Display/touch/audio drivers and GPIO assignments: **not implemented or verified**.
- LVGL device rendering: **not implemented or verified**.
- Real FlowSynt service integration: **not verified**; only the mock backend implements proposed protocol v1.
- GitHub Actions run: **pending remote CI for the foundation branch** — the workflow is at `.github/workflows/ci.yml`; a clean local build/test pass was run on 2026-12-26 before pushing (see the branch commits/builds on GitHub for the remote result).
- Interactive SDL simulator behaviour was compiled, but this final verification used headless rendering and automated tests.

## Immediate next steps when hardware arrives

1. Complete every item in `docs/BOARD.md` from the physical board/vendor docs.
2. Get the vendor display/touch example running unmodified.
3. Pin compatible ESP-IDF and LVGL versions.
4. Implement display, touch, audio, and power behind the interfaces described in `docs/ARCHITECTURE.md`.
5. Verify the shared face engine on the 240x320 panel at target frame rate.
6. Connect the device transport to the mock backend first, then adapt to the real FlowSynt API once endpoints/auth/audio format are confirmed.

## Known polish item

Make `idle` vs `listening` more obviously distinct at a glance beyond the background tint.
