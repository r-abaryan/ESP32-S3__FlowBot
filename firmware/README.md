# Firmware (ESP32-S3) — foundation skeleton

**Status: NOT build-verified with ESP-IDF and NOT run on hardware.**
This environment has no `idf.py`. Do not describe this as working firmware.

## Target board
ESP32-S3 dev board, 2.8in 240x320 portrait IPS touch, Wi-Fi/BT (arriving ~1 week from 2026-12-25). Controllers/pins/flash/PSRAM/audio: see `../docs/BOARD.md` — verify on arrival, never copy guesses into code.

## What exists
- `main/main.c`: boots, logs identity (`fb_config_t` defaults: name "FlowBot", eye RGB 64/196/255), runs the shared face engine (`../../src/face.c` etc., compiled unchanged) on a FreeRTOS task ticking ~16 ms from `esp_timer` with clamped `dt`, cycling states as a smoke test.
- `sdkconfig.defaults`: `esp32s3`, 16 MB flash, custom partition table.
- `partitions.csv`: dual OTA banks (2x4 MB) with rollback + storage, sized for 16 MB.
- `main/CMakeLists.txt`: registers the shared core sources; `REQUIRES log esp_timer`.

## Deliberately absent (board-dependent)
LVGL display/touch drivers and face view; Wi-Fi provisioning; HTTPS/WebSocket client; credential storage; mic/speaker (I2S); power management; OTA updater. Add them behind the interfaces in `../docs/ARCHITECTURE.md` after the BOARD.md checklist is complete.

## Build (once ESP-IDF is available, on a machine with the toolchain)
```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```
Credentials must never be committed (not in `sdkconfig.defaults`); provision Wi-Fi/tokens at runtime.
