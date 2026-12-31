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
| Two firmware builds (`firmware/main/storage.c`), standard and secured | On an emulated ESP32-S3, in CI (`tests/test_storage_on_chip.py`, the `storage-qemu` job, both builds): standard saves plainly, makes no key and touches no eFuse slot (proved against the slots file); secured writes nothing until its key may be made — after the page's box **and** a 3-second hold of the screen within 30 seconds — then saves encrypted, surviving restart and new firmware, absent from a flash copy; a taken slot (secured) or unreadable storage stops it; a save cut by a power cut mid-write keeps one whole pair of values; factory reset clears the saved values in both, touching no slot. QEMU is an emulated chip: it does not prove a real chip's key read protection |
| A hello that is never answered, answered for another device, or that cannot be sent | C tests of the shared client, and `flowbot_device` against a stand-in that stays silent: each ends the connection and reconnects with the usual waits |
| A new Wi-Fi that is refused | C tests of the shared provisioning: the Wi-Fi that worked is joined again, behind a page that says why |

## Checked by compiling only

The firmware, with ESP-IDF v5.3.2 for esp32s3, built two ways in CI: `firmware-standard` (plain NVS; the job fails if the app contains any eFuse-programming symbol) and `firmware-secured` (HMAC-backed encrypted NVS). The setup page is reachable only through the board's own Wi-Fi (AP-only while open, plus an address check), and in the secured build making the chip's key needs the ticked box **and** a 3-second hold of the screen within 30 seconds. All compiled and emulator-tested, not run on a board.

## Not checked

- **Nothing has run on a board**: not the display, touch, Wi-Fi, the setup page, making and saving the keys, or the firmware's own TLS. Start with `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.
- With the real FlowSynt: "Waiting for you", coming back after a restart, and Remove.
- The board's memory type. `sdkconfig.defaults` expects 8 MB of octal PSRAM; with another type the firmware does not start.

## Known limits

- **Standard build (default): Wi-Fi and device credentials are unencrypted at rest** and can be extracted from the flash by anyone with physical access. That is the disclosed trade for no irreversible hardware change; use factory reset (hold ten seconds) before giving a board away. Secured build: someone who holds the board can still install a program of their own that reads what it saved. Only Secure Boot with flash encryption prevents that, and is a separate, later decision. Either way the device's key can only show the FlowBot's state, and removing the device in FlowSynt ends it. The Wi-Fi password is the greater loss.
- A power cut while the (secured) board makes its key can leave the slot unusable. The device then says that it cannot save safely. The firmware never automatically uses another slot; if that happens, stop and decide by hand — anything saved under the broken key is unreadable either way. Production eFuse/security provisioning (key read protection on real silicon, Secure Boot, flash encryption) is **not** verified and remains a separate milestone.
- There is no button any more: FlowSynt has removed it, and the device only shows the state and notices. Voice comes separately, later.
- No updates over the air. The flash has room for two versions; nothing downloads one yet.
- Voice is not in protocol v1. The voice core and the audio drivers stay in the repository; the firmware does not record or play.
- The battery's level is not sent, because its reading is not calibrated.
