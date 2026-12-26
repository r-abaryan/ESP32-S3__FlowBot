# Target board profile

Confirmed 2026-12-25 by owner; board arrives in ~1 week. Everything here
is the known profile plus explicit "verify on arrival" items — no pins,
controllers, or part numbers are guessed.

## Known

- ESP32-S3 development board
- 2.8-inch IPS touch display, **240x320 portrait** (simulator `--portrait` renders exactly this resolution)
- Wi-Fi + Bluetooth (on-chip ESP32-S3)
- Marketed for Arduino / LVGL GUI use (vendor listing: "ESP32-S3 Development Board with 2.8 Inch IPS Touch Display … Support WiFi BT")

## Verify on arrival (do not guess)

Record each item here + in `firmware/README.md` when the board is in hand:

- [ ] Exact board name/revision, vendor docs/example project link
- [ ] Flash size (env only for Arduino; firmware assumes 16 MB — confirm) and PSRAM size
- [ ] Display controller (e.g. ST7789?) and interface (SPI/RGB?), resolution/orientation, rotation
- [ ] Touch controller (e.g. CST820/FT6236?) and bus (I2C/SPI?), address, interrupt/reset pins
- [ ] All GPIO assignments: display CS/DC/RST/BL, touch RST/INT, I2C SDA/SCL
- [ ] Audio: mic + speaker presence, codec/amplifier (e.g. ES8311/MAX98357?), I2S pins
- [ ] Power: USB-C? battery connector/charger IC? charge on USB?
- [ ] Buttons/LEDs/boot strap pins to avoid
- [ ] Vendor example that lights the display/touch — get it running unmodified first
- [ ] ESP-IDF + LVGL versions used by vendor example vs. versions we pin

## Decisions this unblocks

- ESP-IDF version + LVGL version (vendor examples usually pin these)
- Display/touch driver components vs. hand-written behind `fb_display`/`fb_touch` interfaces (`docs/ARCHITECTURE.md`)
- Whether partial-framebuffer + PSRAM layout suits 240x320 at 30–60 FPS
- Audio path: codec driver, sample rate, Opus vs PCM for real streaming

## Frame budget note

240x320 RGB565 = 153,600 bytes per full frame. Prefer LVGL partial/
double buffering in PSRAM + flush-only-dirty on the real panel; the
desktop software renderer is for logic/screenshots, not the shipping UI.
