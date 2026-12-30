# Status

What works, how it was checked, and what was not. Compiling is not a check on a board.

## Checked by running it, on a computer

| What | How |
|---|---|
| Pairing and the connection (docs/API.md), as the board does them | `flowbot_device` against `tools/mock_backend.py`: wrong and repeated codes, the key kept over a restart, a lost connection, removal while connected and while off, pairing again, every message in `schemas/examples-v1.json` |
| Encryption on a computer | The same program over TLS: an unknown certificate and one of another address are refused |
| The device's decisions: client, Wi-Fi, screen, touch | C tests of the shared code that the firmware also compiles |
| Face, painter, LVGL view, SDL simulator, voice core | C tests and screenshots, as before |
| All of the above with ASan and UBSan | The `sanitizers` job in CI |
| Pairing with the real FlowSynt | `flowbot_device`, 2026-12-30: paired with a code, then showed the FlowBot working and ready |
| Encrypting what the board saves (`firmware/main/storage.c`) | On an emulated ESP32-S3, not in CI (`tests/test_storage_on_chip.py`): a new board writes nothing until it may make its key; the saved values survive a restart and new firmware, and are not in a copy of the flash; the same key after erasing everything; a taken slot and unreadable storage stop it |

## Checked by compiling only

The firmware, with ESP-IDF v5.3.2 for esp32s3. The app is 1,297,888 bytes: 69% of its 4 MiB slot is free. Internal memory in use before it starts: 167,239 of 341,760 bytes.

## Not checked

- **Nothing has run on a board**: not the display, touch, Wi-Fi, the setup page, making and saving the keys, or the firmware's own TLS. Start with `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.
- With the real FlowSynt: "Waiting for you", coming back after a restart, and Remove.
- The board's memory type. `sdkconfig.defaults` expects 8 MB of octal PSRAM; with another type the firmware does not start.

## Known limits

- Someone who holds the board can install a program of their own that reads what it saved. Only Secure Boot with flash encryption prevents that. The device's key can only show the FlowBot's state and press its button, and removing the device in FlowSynt ends it. The Wi-Fi password is the greater loss.
- A power cut while the board makes its key can leave the slot unusable. The device then says that it cannot save safely.
- No updates over the air. The flash has room for two versions; nothing downloads one yet.
- Voice is not in protocol v1. The voice core and the audio drivers stay in the repository; the firmware does not record or play.
- The battery's level is not sent, because its reading is not calibrated.
