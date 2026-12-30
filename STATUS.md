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

## Checked by compiling only

The firmware, with ESP-IDF v5.3.2 for esp32s3. The app is 1,286,000 bytes: 69% of its 4 MiB slot is free. Internal memory in use before it starts: 166,583 of 341,760 bytes.

## Not checked

- **Nothing has run on a board**: not the display, touch, Wi-Fi, the setup page, saving the key, or the firmware's own encryption. Start with `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.
- **Nothing has been paired with the real FlowSynt.** On 2026-12-30 `flowbot_device` reached `https://api.flowsynt.com`, the firmware's address too, and showed its refusal of a wrong code and of an unknown key.
- The board's memory type. `sdkconfig.defaults` expects 8 MB of octal PSRAM; with another type the firmware does not start.

## Known limits

- The device's key and the Wi-Fi password are not encrypted in flash. That needs keys burnt into each board (ESP-IDF's flash encryption). The key can only show the FlowBot's state and press its button, and removing the device in FlowSynt ends it.
- No updates over the air. The flash has room for two versions; nothing downloads one yet.
- Voice is not in protocol v1. The voice core and the audio drivers stay in the repository; the firmware does not record or play.
- The battery's level is not sent, because its reading is not calibrated.
