# AGENTS.md — working rules for autonomous FlowBot development

## Mission in one line
Get the first version of the ESP32-S3 FlowSynt FlowBot running on the board: pair, connect, and show what the FlowBot is doing. `STATUS.md` says what works, `ROADMAP.md` what is next.

## Rules
- Start from the newest `main`. Read `STATUS.md`, `ROADMAP.md` and the files of your task before changing anything.
- One task, one branch, one pull request, small enough to review. Do not rewrite or rename what works.
- Find the cause of a failure before changing code. Never weaken or remove a test to make it pass.
- Everything in `src/` except the `lvgl_*` files stays hardware-independent (no LVGL/SDL/ESP-IDF/OS calls) and has a test on a computer. Decisions belong there; `firmware/main` only carries them out.
- The messages are agreed with FlowSynt, whose live service uses them. Do not add or change one without the owner.
- One contract: message/state names live in `include/flowbot/protocol.h`; endpoints in `docs/API.md`. Firmware, simulator, stand-in and FlowSynt must not drift: `schemas/examples-v1.json` is the same file in FlowSynt's own tests, so change it in both.
- Never guess board facts. Pins, controllers, codec, flash/PSRAM go in `docs/BOARD.md` only after verification on the physical board.
- Never commit or log secrets (Wi-Fi passwords, pairing codes, device keys). The device gets them on its setup page.
- Code, tables or pictures from elsewhere: check that the licence allows it, and name the author in `THIRD_PARTY_NOTICES.md` in the same change.
- Never claim untested functionality is verified. Say what was checked vs not checked (`STATUS.md`).
- Use mocks when hardware/API details are unavailable. Escalate only significant architecture/security/compatibility decisions.
- Animation must stay responsive independently of networking: face updates are `dt_ms`-based; transport delivers queued state changes only.
- Preserve FlowSynt permission/approval semantics: the device shows that a decision waits and never decides (docs/API.md).
- When a change makes `README.md`, `AGENTS.md`, `ROADMAP.md` or `STATUS.md` wrong, correct that part in the same pull request. No other documentation changes and no new report files.

## Board (chosen, not tested yet)
Provisional LCDWIKI ES3C28P (ESP32-S3 N16R8, 16MB/8MB, 320x240 landscape default, `--portrait` = native 240x320). Vendor pins/controllers in `include/flowbot/board_es3c28p.h` are documented-not-verified — confirm on the physical board (`docs/BOARD.md`) before trusting drivers.

## Verification commands
```sh
cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Release && cmake --build build-verify -j
ctest --test-dir build-verify --output-on-failure
./build-verify/flowbot_sim --headless --out build/shots --portrait
python3 tools/mock_backend.py --port 8765   # pairing code WDJB-MJHT, works once
```
Firmware (`firmware/`): `idf.py build` proves that it compiles. Do not call anything in it verified until it ran on the board.
