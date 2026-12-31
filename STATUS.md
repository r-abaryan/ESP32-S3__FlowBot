# Status

What works, how it was checked, and what was not. Compiling is not a check on a board.

## Checked by running it, on a computer

| What | How |
|---|---|
| Pairing and the connection (docs/API.md), as the board does them | `flowbot_device` against `tools/mock_backend.py`: wrong and repeated codes, the key kept over a restart, a lost connection, removal while connected and while off, pairing again, every message in `schemas/examples-v1.json` (the button's messages are gone: the stand-in refuses them as unknown types) |
| Encryption on a computer | The same program over TLS: an unknown certificate and one of another address are refused |
| The device's decisions: client, Wi-Fi, screen, touch | C tests of the shared code that the firmware also compiles |
| Face, painter, LVGL view, SDL simulator, voice core | C tests and screenshots, as before |
| All of the above with ASan and UBSan | The `sanitizers` job in CI |
| Pairing with the real FlowSynt | `flowbot_device`, 2026-12-30: paired with a code, then showed the FlowBot working and ready |
| What the board saves (`firmware/main/storage.c`) | On an emulated ESP32-S3, in CI (`tests/test_storage_on_chip.py`): it survives a restart and new firmware; a key that was forgotten does not come back; forty power cuts at random moments of saving each leave one whole pair; a factory reset leaves nothing in a copy of the flash; storage that it cannot read is neither used nor erased; the chip's key slots never change |
| A hello that is never answered, answered for another device, or that cannot be sent | C tests of the shared client, and `flowbot_device` against a stand-in that stays silent: each ends the connection and reconnects with the usual waits |
| A new Wi-Fi that is refused | C tests of the shared provisioning: the screen says so, and the Wi-Fi that worked is joined again when the page closes |

## Checked by compiling only

The firmware, with ESP-IDF v5.3.2 for esp32s3. That includes the setup page, which is reachable only through the board's own Wi-Fi (no other is on while it is open, and it checks the address too), and what happens when an event does not fit in the queue. CI also checks that the app contains no function that programs an eFuse.

## Not checked

- **Nothing has run on a board**: not the display, touch, Wi-Fi, the setup page, or the firmware's own TLS. Start with `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.
- With the real FlowSynt: "Waiting for you", coming back after a restart, and Remove.
- The board's memory type. `sdkconfig.defaults` expects 8 MB of octal PSRAM; with another type the firmware does not start.

## Known limits

- **The Wi-Fi password and the device's key are not encrypted on the board.** Whoever holds it can copy them out of the flash. The owner chose this, because a key in the chip would change it for good. The key can only show the FlowBot's state, and removing the device in FlowSynt ends it. The Wi-Fi password is the greater loss.
- A key or a password that was replaced can stay readable in the flash for a while. A factory reset erases all of it.
- There is no button any more: FlowSynt has removed it, and the device only shows the state and notices. Voice comes separately, later.
- No updates over the air. The flash has room for two versions; nothing downloads one yet.
- Voice is not in protocol v1. The voice core and the audio drivers stay in the repository; the firmware does not record or play.
- The battery's level is not sent, because its reading is not calibrated.
