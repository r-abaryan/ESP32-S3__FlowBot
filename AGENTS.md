# AGENTS.md — working rules for autonomous FlowBot development

## Mission in one line
Build the ESP32-S3 FlowSynt FlowBot incrementally: hardware-independent core first, virtual FlowBot + mock FlowSynt backend now, real drivers when the board is verified.

## Rules
- Inspect the repo before changing anything; work incrementally with meaningful, reviewable changes.
- Keep `src/face.c`, `src/render.c`, `src/protocol.c` hardware-independent (no LVGL/SDL/ESP-IDF/OS calls). Platform code adapts; core never does.
- One contract: message/state names live in `include/flowbot/protocol.h`; endpoints in `docs/API.md`. Firmware, simulator, and backend must not drift.
- Never guess board facts. Pins, controllers, codec, flash/PSRAM go in `docs/BOARD.md` only after verification on the physical board.
- Never commit secrets (Wi-Fi credentials, pairing codes as real credentials, tokens). Provision at runtime via secure storage.
- Never claim untested functionality is verified. Say what was checked vs not checked (`STATUS.md`).
- Use mocks when hardware/API details are unavailable. Escalate only significant architecture/security/compatibility decisions.
- Animation must stay responsive independently of networking: face updates are `dt_ms`-based; transport delivers queued state changes only.
- Preserve FlowSynt permission/approval semantics: the device presents and returns decisions; FlowSynt stays authoritative.
- Maintain `README.md`, `AGENTS.md`, `ROADMAP.md`, `STATUS.md` with every meaningful change.

## Board (confirmed 2026-12-25, arriving ~1 week)
Provisional LCDWIKI ES3C28P (ESP32-S3 N16R8, 16MB/8MB, 320x240 landscape default, `--portrait` = native 240x320). Vendor pins/controllers in `include/flowbot/board_es3c28p.h` are documented-not-verified — confirm on the physical board (`docs/BOARD.md`) before trusting drivers.

## Verification commands
```sh
cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Release && cmake --build build-verify -j
ctest --test-dir build-verify --output-on-failure
./build-verify/flowbot_sim --headless --out build/shots --portrait
python3 tools/mock_backend.py --port 8765   # mock pairing code default 246810
```
Firmware (`firmware/`) is an ESP-IDF skeleton: do not mark it verified until `idf.py build` succeeds and it runs on hardware.
