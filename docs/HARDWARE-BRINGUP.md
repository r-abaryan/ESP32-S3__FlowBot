# Hardware bring-up checklist — LCDWIKI ES3C28P (provisional)

Purpose: turn every **[D]** documented assumption in `BOARD.md` /
`include/flowbot/board_es3c28p.h` into a **[V]** physical measurement,
in an order that never trusts our own drivers before the vendor's.
Tick boxes only with evidence pasted into `STATUS.md` (photo, log
excerpt, or reading). **Do not enable a driver against an unticked box.**

## 0. Kit & safety

- [ ] ES3C28P unit + USB-C data cable (charge-only cables hide serial)
- [ ] 3.7V Li-poly pack (if testing battery path) + speaker per vendor
      spec (1.5W/8Ω or 2W/4Ω class) — observe polarity (+/− marked)
- [ ] Bench notes file: unit markings photographed (top/bottom/silkscreen)
- [ ] Program with USB-C; UART0 log capture ready (IO43 TX / IO44 RX,
      or the 1.25mm 4P UART socket with a USB-serial adapter)

## 1. Identity (before any flash of our code)

- [ ] Silkscreen/SKU reads ES3C28P (touch), **not** ES3N28P
- [ ] `idf.py` (pin recorded: ____) `esptool` chip_id reports
      ESP32-S3 with flash size ____ MB (expect 16) / PSRAM ____ MB
      (expect 8 OPI) — compare `FB_BOARD_FLASH_MB/PSRAM_MB` (16/8)
- [ ] MAC printed `[ ] ____` and stored outside the repo (never commit)

## 2. Vendor example first (unmodified)

- [ ] Vendor Quick-Start zip (lcdwiki page) built **unmodified**;
      record: ESP-IDF version ____, LVGL version ____, Arduino/IDF ____
- [ ] Display example: solid colours, orientation, backlight on IO45
- [ ] Touch example: corners/edges register in native 240×320;
      record I2C address probed (expect FT6336G 0x38) ____
- [ ] Audio example (xiaozhi path): mic in + speaker out audible;
      **codec I2C probe result** (expect ES8311, addr 0x18/0x19 strap)
      ____; amp enable GPIO1 low = on confirmed ____
- [ ] Battery: USB-C charge LED/current behaviour noted; GPIO9 ADC
      raw counts vs pack voltage measured with multimeter:
      divider ratio = ____ (do not reuse a guessed 2:1)

## 3. Pin-table confirmation (one signal at a time)

Tick per `board_es3c28p.h` (all **[D]** until here):

- [ ] LCD SPI: CS10 DC46 SCLK12 MOSI11 MISO13 BL45 — vendor example
      drives panel; our driver must reuse or explain every delta
- [ ] Touch I2C: SDA16 SCL15 shared with codec (AU_SDA/AU_SCL) —
      bus coexistence + pull-ups confirmed in a combined read
- [ ] Touch RST18 (low) / INT17 (low-active) behaviour observed
- [ ] I2S: MCLK4 BCLK5 DOUT8 WS7 DIN6 — sample rates the ES8311
      accepts in this wiring: ____ (voice target 16kHz mono PCM16)
- [ ] microSD 4-bit (38/40/39/41/48/47) — only if needed for v1
- [ ] RGB LED IO42: protocol identified (schematic: WS2812-class
      `XL-5050RGBC-WS2812B`) ____; brightness/power sane ____
- [ ] Expand pins 2/3/14/21 and BOOT IO0 / EN as documented

## 4. Orientation & input mapping

- [ ] Landscape 320×240: MADCTL rotation chosen ____; touch axes
      mapped so taps land under glyphs at all 4 corners + centre
- [ ] Simulator `--portrait` (240×320 native) vs landscape stills
      compared on glass; speaking wave-bar legibility judged ____

## 5. First FlowBot firmware (incremental, each step flashes alone)

1. [ ] Skeleton boots/logs identity (current `firmware/`), serial log
       captured — proves toolchain + partitions on this unit
2. [ ] HAL display driver (ILI9341V SPI): solid frame + partial-flush
       timing measured (full 153,600B frame ____ ms; target ≥30 FPS)
3. [ ] LVGL view enabled (`FB_HAVE_LVGL`, pinned LVGL ____): face
       glyphs on glass, blink + all 7 states stepped by log command
4. [ ] Touch HAL (FT6336G): PTT button hit-test on glass for 60 s
       without I2C errors; INT polling vs poll interval decided
5. [ ] Audio HAL (ES8311+SC8002B): loopback beep, mic level metering,
       16kHz mono PCM16 end-to-end (voice machine counters advance)
6. [ ] Power HAL: battery % vs multimeter at ≥3 voltages; USB/charging
       flags correct; low-battery face dimming (if implemented)

## 6. Network & security bring-up (mock first)

- [ ] Wi-Fi join with runtime-provisioned credentials (never committed);
      NTP/TLS time source chosen ____
- [ ] HTTPS + `wss://` to **mock** with Bearer header; pairing →
      refresh rotation → revoke flow from device; revoke kills live WS
- [ ] TLS verification ON with correct CA; cert-expiry behaviour logged
- [ ] Reconnect/backoff: kill mock mid-voice-turn, restore, device
      recovers without reboot; airplane-mode soak 10 min
- [ ] Credentials survive reboot via NVS (encrypted partition decision
      ____); `sdkconfig.defaults` still contains no secrets (audit)

## 7. Reliability sign-off

- [ ] Watchdogs on face/net tasks (panic = logged restart reason)
- [ ] OTA: dual-bank update via mock endpoint + deliberate bad-image
      rollback to previous bank proven on this unit
- [ ] 1-hour idle soak: no heap leak trend, no task starvation
      (face tick jitter ____ ms max)
- [ ] Frame rate recorded: ____ FPS sustained (claim only this number)

## 8. Exit criteria → update docs

- [ ] `BOARD.md` ticks moved from "Verify on arrival" to dated evidence
- [ ] `FB_BOARD_AUDIO_CODEC_VERIFIED` → 1 only if §2 probe passed
- [ ] `STATUS.md` "Verified" gains hardware entries with how-checked;
      `REVIEW-2026-12-27.md` risks 1–3 closed or re-scoped
