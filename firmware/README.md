# Firmware (ESP32-S3) — application (PR #2 baseline `b9a93f2`)

**Status: compiled in CI (pinned ESP-IDF v5.3.2, esp32s3), NOT run on hardware.**
CI job `firmware` builds this tree and uploads a verified flash bundle (`firmware-esp32s3` artifact: app + bootloader + partition table + `flash_args` + `FLASHING.md` + `dependencies.lock`). A green compile is not a device verification. Do not describe this as working firmware on the board. First-boot procedure: `../docs/FIRST-BOOT-HARDWARE-VALIDATION.md`; memory/headroom figures: `../STATUS.md`.

## Target board
Provisional LCDWIKI ES3C28P (ESP32-S3 N16R8, 16MB flash/8MB PSRAM, 320x240 landscape default). Vendor-documented ILI9341V/FT6336G/ES8311(+SC8002B amp, per vendor schematic) + GPIO table: `../include/flowbot/board_es3c28p.h` / `../docs/BOARD.md` — documented-not-verified until the physical unit confirms them (`../docs/HARDWARE-BRINGUP.md`).

## What exists
- `main/main.c`: real application path — boots into the single-owner `fb_app_t` controller (PSRAM-resident) with LVGL display/touch tasks, mic capture + playback tasks, network worker task, provisioning portal, and a 5 s snapshot-based diag log. Default backend `https://flowsynt.invalid` is a placeholder until the real FlowSynt contract lands.
- `sdkconfig.defaults`: `esp32s3`, 16 MB flash, custom partition table.
- `partitions.csv`: dual OTA banks (2x4 MB) with rollback + storage, sized for 16 MB.
- `main/CMakeLists.txt`: registers the shared core sources; LVGL 8.3.11 component pinned via `main/idf_component.yml` (+ committed `dependencies.lock` in the artifact).
- HAL seams (`../include/flowbot/hal.h`) + mock drivers are host-tested; provisional ES3C28P drivers (`main/board_drivers.c`: ILI9341V SPI, FT6336G I2C, ES8311 probe + I2S, battery ADC) compile in CI but have **never run on hardware**.
- `../src/lvgl_view.c` (`FB_HAVE_LVGL`) is enabled and compiled into this firmware.

## Deliberately outstanding
Production credential encryption (eFuse/flash-encryption provisioning for the `fbcreds_cfg` partition — partition flagged encrypted, encryption not yet provisioned); OTA updater proof on device; all on-hardware verification (see `../docs/FIRST-BOOT-HARDWARE-VALIDATION.md`).

## Build (CI: pinned `espressif/idf:v5.3.2` container; locally with any ESP-IDF v5.3.x)
```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```
Credentials must never be committed (not in `sdkconfig.defaults`); provision Wi-Fi/tokens at runtime.
