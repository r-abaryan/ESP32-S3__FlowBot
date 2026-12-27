# Target board profile — LCDWIKI ES3C28P (provisional)

Owner direction (2026-12-26): use the LCDWIKI ES3C28P board profile.
Everything below is **vendor-documented** (read from
https://www.lcdwiki.com/2.8inch_ESP32-S3_Display on 2026-12-27) and is
recorded in `include/flowbot/board_es3c28p.h`. **Documented ≠ physically
verified**: no unit has run this firmware yet. Pins/controllers must be
confirmed on the physical board before drivers trust them.

## Vendor-documented specifications

- SoC: ESP32-S3 (N16R8), dual-core LX7 @ 240 MHz max.
- Memory: 16 MB external SPI flash, 8 MB internal OPI PSRAM.
- Display: 2.8" IPS TFT, **ILI9341V**, 4-line SPI, native **240×320**
  portrait, RGB565 typical (65K colours), white LED backlight.
- Touch: capacitive, **FT6336G** over I2C, native 240×320.
- Audio: microphone + external speaker support ("supports xiaozhi AI
  voice chat"). **Codec part number is not stated in the vendor
  parameters table** — unverified. I2S pins below suggest an I2S codec.
- USB-C (power/programming), microSD slot, RGB indicator LED, expand
  pins GPIO 2/3/14/21, 3.7 V Li-poly battery + charging circuit (5 V
  in, 500 mA max charge current), battery ADC on GPIO9.
- SKU: ES3C28P = touch version used here.

## Vendor-documented pin table (ESP32 Pin Parameters)

| Function | GPIO | Notes (vendor) |
|---|---|---|
| LCD CS | IO10 | low active |
| LCD DC | IO46 | high=data, low=command |
| LCD SCLK | IO12 | SPI clock |
| LCD MOSI | IO11 | SPI write data |
| LCD MISO | IO13 | SPI read data |
| LCD BL | IO45 | high = backlight on |
| Touch SDA | IO16 | I2C data (shared bus) |
| Touch SCL | IO15 | I2C clock |
| Touch RST | IO18 | low reset |
| Touch INT | IO17 | low on touch event |
| RGB LED | IO42 | single-line RGB |
| microSD | CLK38 CMD40 D0 39 D1 41 D2 48 D3 47 | SDIO 4-bit |
| Audio amp enable | IO1 | low = enabled |
| I2S MCLK / BCLK / DOUT / WS / DIN | IO4 / IO5 / IO8 / IO7 / IO6 | codec interface |
| Battery ADC | IO9 | voltage sense input |
| Keys | IO0 BOOT, EN reset | download mode |

Orientation: the glass is portrait-native (240×320). Firmware/simulator
default to **320×240 landscape** by rotating in the driver (ILI9341
MADCTL) — `--portrait` keeps the native orientation.

## Verify on arrival (do not guess beyond vendor docs)

- [ ] Physical unit matches ES3C28P/N16R8 (flash/PSRAM probing, silkscreen)
- [ ] Vendor example (display+touch+audio) runs unmodified; record its
      ESP-IDF/LVGL versions vs our pinned v5.3.2 CI build
- [ ] Rotated landscape coordinates for touch (FT6336G mapping vs MADCTL)
- [ ] Audio codec part number + I2S format/sample rates; mic/speaker levels
- [ ] Battery ADC divider ratio; charge behaviour on USB-C
- [ ] Backlight PWM vs on/off on IO45; RGB LED protocol on IO42
- [ ] microSD width actually wired (not needed for v1)

## Frame budget

320×240 RGB565 = 153,600 bytes/full frame. Device path: LVGL partial
flush from PSRAM-backed buffers, DMA SPI; dirty-region only. Target
30 FPS stable, 60 where the panel/link allows. The desktop RGB888
renderer is for logic/screenshots, not the shipping UI.
