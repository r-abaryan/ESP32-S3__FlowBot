# Firmware (ESP32-S3)

**Compiled with ESP-IDF v5.3.2. Never run on a board.** What was and was not checked: `../STATUS.md`. Install it: `../docs/INSTALL.md`. Test it on a board: `../docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.

## Target board
Provisional LCDWIKI ES3C28P (ESP32-S3 N16R8, 16MB flash/8MB PSRAM, 320x240 landscape default). Vendor-documented ILI9341V/FT6336G/ES8311(+SC8002B amp, per vendor schematic) + GPIO table: `../include/flowbot/board_es3c28p.h` / `../docs/BOARD.md` — documented-not-verified until the physical unit confirms them (`../docs/HARDWARE-BRINGUP.md`).

## What is in it
- `main/main.c`: the display's task. It owns the app, the face, LVGL and the touch screen.
- `main/net.c`: the network's task. It owns Wi-Fi, pairing, the key and the connection. The two tasks only send each other events, so the face keeps moving whatever the network does.
- `main/portal.c`: the device's own Wi-Fi and its setup page.
- `main/storage.c`: keeps the Wi-Fi password and the key, in plain NVS. Nothing in the firmware can program an eFuse; CI checks the app for it.
- `main/transport.c`: HTTPS and the WebSocket. It refuses an address that is not encrypted.
- `main/board_drivers.c`: ES3C28P drivers, written from the vendor's documents.
- `partitions.csv`: room for two versions of the app. What the board saves is in `nvs`.
- The rest is `../src`, the same code that the tests and `flowbot_device` run.

The address is `FB_BACKEND_URL` in `net.c`. To try the stand-in on your own network, build with `FB_ALLOW_INSECURE_TRANSPORT=1` as well, and never keep that build.

## Build (CI: pinned `espressif/idf:v5.3.2` container; locally with any ESP-IDF v5.3.x)
```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```
Delete an old `sdkconfig`: it may still turn NVS encryption on.

After a change to `main/storage.c`, `partitions.csv` or the NVS settings, run `../tests/test_storage_on_chip.py`, as CI does. It uses an emulated chip, so it can cut the power in the middle of a save.

Never commit Wi-Fi passwords, codes or keys.
