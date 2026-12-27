# Firmware (ESP32-S3) — foundation skeleton

**Status: compiled in CI (pinned ESP-IDF v5.3.2, esp32s3), NOT run on hardware.**
CI job `firmware` builds this tree and uploads `.bin/.elf/flash_args`; a green compile is not a device verification. Do not describe this as working firmware on the board.

## Target board
Provisional LCDWIKI ES3C28P (ESP32-S3 N16R8, 16MB flash/8MB PSRAM, 320x240 landscape default). Vendor-documented ILI9341V/FT6336G/ES8311(+SC8002B amp, per vendor schematic) + GPIO table: `../include/flowbot/board_es3c28p.h` / `../docs/BOARD.md` — documented-not-verified until the physical unit confirms them (`../docs/HARDWARE-BRINGUP.md`).

## What exists
- `main/main.c`: boots, logs identity (`fb_config_t` defaults: name "FlowBot", eye RGB 64/196/255), runs the shared face engine (`../../src/face.c` etc., compiled unchanged) on a FreeRTOS task ticking ~16 ms from `esp_timer` with clamped `dt`, cycling states as a smoke test.
- `sdkconfig.defaults`: `esp32s3`, 16 MB flash, custom partition table.
- `partitions.csv`: dual OTA banks (2x4 MB) with rollback + storage, sized for 16 MB.
- `main/CMakeLists.txt`: registers the shared core sources (face/render/protocol/voice/hal_mock); `REQUIRES log esp_timer`.
- HAL seams (`../include/flowbot/hal.h`) + mock drivers exist and are host-tested; real ES3C28P drivers are the next step behind the same structs.
- `../src/lvgl_view.c` is the guarded LVGL view (`FB_HAVE_LVGL`); not enabled in firmware yet.

## Deliberately absent (board-dependent)
LVGL display/touch drivers and face view; Wi-Fi provisioning; HTTPS/WebSocket client; credential storage; mic/speaker (I2S); power management; OTA updater. Add them behind the interfaces in `../docs/ARCHITECTURE.md` after the BOARD.md checklist is complete.

## Build (CI: pinned `espressif/idf:v5.3.2` container; locally with any ESP-IDF v5.3.x)
```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```
Credentials must never be committed (not in `sdkconfig.defaults`); provision Wi-Fi/tokens at runtime.
