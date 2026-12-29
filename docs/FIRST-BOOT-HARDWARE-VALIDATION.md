# First-boot hardware validation checklist — ES3C28P (PR #2 baseline)

**Baseline under test:** firmware artifact `firmware-esp32s3` from CI run
52530969308 (PR #2 @ `b9a93f2`), ESP-IDF v5.3.2, target `esp32s3`,
`FB_FIRMWARE_VERSION` `0.2.0-dev`, default backend
`https://flowsynt.invalid` (placeholder — pairing against the real
FlowSynt service is not part of this checklist).

Purpose: take the **frozen flash bundle** to a first successful boot on the
physical LCDWIKI ES3C28P and record evidence in `STATUS.md`. Tick a box
only with evidence (photo, log excerpt, reading). This checklist is
deliberately first-boot scoped; the full bring-up sequence remains in
`docs/HARDWARE-BRINGUP.md` — do not skip its §1–§2 identity/vendor-example
checks before trusting FlowBot's own drivers.

**Ordering rule:** complete §A (vendor path) before flashing FlowBot. If
the vendor example cannot light the panel, the problem is the unit/cable/
toolchain — not FlowBot — and no FlowBot result below is meaningful.

## 0. Before power

- [ ] Unit photographed (top/bottom silkscreen); SKU reads ES3C28P
      (touch), not ES3N28P. Markings recorded in `STATUS.md`.
- [ ] USB-C **data** cable (charge-only cables hide serial); known-good
      port. Bench notes file started; MAC recorded **outside** the repo.
- [ ] Artifact verified before flashing: unpack `firmware-esp32s3`,
      confirm `flash_args`, `flowbot_firmware.bin`,
      `bootloader/bootloader.bin`, `partition_table/partition-table.bin`,
      `ota_data_initial.bin`, `FLASHING.md` all present (layout in
      `STATUS.md` §Flash bundle).

## 1. Identity (unmodified hardware facts)

- [ ] `esptool --chip esp32s3 chip_id` (or `idf.py` monitor banner):
      chip ESP32-S3, flash **16 MB**, PSRAM **8 MB OPI** recorded: ____
- [ ] **Heads-up, expected failure mode:** `sdkconfig.defaults` sets
      `CONFIG_SPIRAM_MODE_OCT=y`. If the fitted module is quad-mode,
      PSRAM init fails in the bootloader stage and the app never runs
      (no serial output past boot). That is a *configuration* finding,
      not a code crash: record it, switch to `CONFIG_SPIRAM_MODE_QUAD=y`,
      rebuild, and note the change. Do not flash repeatedly hoping.

## 2. Vendor example first (unmodified)

Follow `docs/HARDWARE-BRINGUP.md` §2 verbatim: vendor Quick-Start example
built unmodified; record IDF/LVGL versions, display colours/orientation,
backlight IO45, touch corners at native 240×320 (I2C probe expect
FT6336G `0x38`), audio codec probe (expect ES8311), amp enable GPIO1.
- [ ] Vendor display example looks correct on this unit: ____
- [ ] Vendor touch example registers at all corners: ____
- [ ] Vendor audio path audible (if in example): ____

## 3. Flash the frozen bundle

All from inside the unpacked `flash-bundle/` directory (paths in
`flash_args` are bundle-relative — this was fixed in `b9a93f2`):

```sh
pip install esptool
esptool.py --chip esp32s3 erase_flash            # first flash only
esptool.py --chip esp32s3 --baud 921600 write_flash @flash_args
```

Offsets (verified against the shipped partition-table binary; see
`STATUS.md`): bootloader `0x0`, partition table `0x8000`,
`ota_data_initial.bin` `0x14000`, app `0x20000` (`ota_0`, 4 MiB slot).

- [ ] Flash completes with `Hash of data verified` for every segment
- [ ] Re-run `write_flash @flash_args` a second time (idempotent; catches
      marginal USB/serial): ____

## 4. Serial console

- [ ] Console: `sdkconfig.defaults` sets no console override, so IDF
      5.3.2 defaults apply (USB-Serial-JTAG on this target). Capture at
      115200 baud or `idf.py monitor`. Record which console answered: ____
- [ ] If **no** output at all: check USB cable/port and USB-Serial-JTAG
      vs the 1.25 mm 4P UART socket (IO43 TX / IO44 RX) before declaring
      a boot failure. A silent unit with a charge-only cable is the
      most common false negative.

## 5. First boot — no credentials (factory path)

Expected, in order (from `app_main` in `firmware/main/main.c`):

1. Bootloader + partition-table load; PSRAM init (failure here = §1
   octal/quad finding, app never starts).
2. `fb_board_init_es3c28p()` initialises display/touch/audio drivers.
3. `s_app` (`fb_app_t`, PSRAM `heap_caps_calloc`) + transport/client/
   app init — single-owner lock bound before any task exists.
4. `fbcreds` load fails (empty) → `creds=0`; `wifi` NVS empty →
   `wifi=0`; provisioning FSM takes `BOOT_NO_CREDS`.
5. LVGL init: PSRAM RGB565 backing store + **internal DMA** flush
   staging; failure logs `display NOT ready: app task runs headless`.
6. Boot summary logged verbatim:
   `FlowBot app booting: board disp=<0|1> touch=<0|1> audio=<0|1>
   creds=0 wifi=0 backend=https://flowsynt.invalid fw=0.2.0-dev
   (UNVERIFIED on HW)`
7. Tasks created (end of `app_main`): `app` (8192, core 1), `touch`
   (4096, core 1), `capture` (6144, core 0), `playback` (6144, core 0),
   `net` (8192, core 0), `diag` (4096, core 0); then
   `app_main returning; scheduler owns tasks`.
8. Diag line every 5 s: `diag: st=… cap=… up=… pb_w=… played=… fail=…
   stale=… drop=… hb=… rec=… prov=… net=… diag=…` (snapshot-based).

Checklist:

- [ ] Serial shows steps 1–7 in order; paste the boot block into
      `STATUS.md` (redact MAC if it ever appears)
- [ ] `disp=1 touch=1 audio=1` recorded as observed: disp=__ touch=__ audio=__
- [ ] Face visible on glass at 320×240 landscape; backlight sane: ____
- [ ] Provisioning AP appears: SSID `FlowBot-XXXX` (suffix = last bytes
      of the public MAC — acceptable, §6); password **shown on the
      device display only**. Confirm the password is *not* in the
      serial log (masked hint only): ____
- [ ] Join the AP from a phone/laptop and load the portal page; submit
      the home Wi-Fi + pairing code. Passwords containing spaces, `&`,
      `%`, `+` must survive form decoding (host-tested; verify once on
      device): ____
- [ ] After success the AP is actually off (SSID gone — not just the
      HTTP server stopped) and the device falls to STA join: ____
- [ ] **Wrong-password case:** submit a bad home-Wi-Fi password once —
      FSM retries/exhausts visibly on screen/serial, no hang, no
      credential wipe of a previously-good config: ____
- [ ] **Expiry case:** leave the AP idle >5 min (or reboot and wait):
      portal returns 410/closed after the window; device has not
      silently kept the AP open: ____
- [ ] Reboot **with** credentials: boot block now shows `creds=1 wifi=1`
      and the device joins STA directly (no AP): ____



- [ ] All 7 states reachable via touch buttons / auto-demo; transitions
      smooth; blink alive; no frozen frame when the network is stalled
- [ ] Push-to-talk: press-and-hold bottom strip → `listening`; release
      outside the strip still ends recording (release-retry path);
      rapid tap/release cycles do not wedge the voice machine: ____
- [ ] Approval: with a (mock) approval pending, the exact summary +
      risk text is readable on screen; **top-left approve / top-right
      deny only** — taps elsewhere, including the PTT strip, must not
      decide anything; a second decision on the same ID is a no-op: ____
- [ ] Touch mapping corners: tap targets land where the glyphs are at
      all 4 corners + centre at 320×240: ____

## 6. Audio (loopback-level check on device)

- [ ] Mic captures: `cap=`/`up=` counters in the diag line advance
      while holding PTT with audio present and stay flat in silence
- [ ] Speaker plays a backend/mock tone or TTS chunk back; `pb_w=`
      advances only for samples actually written; speaking face tracks
      real playback, and barge-in (new PTT during playback) interrupts
      cleanly with no stuck `speaking`: ____
- [ ] Constants to record from this unit: sample rate the codec accepts
      in this wiring ____ (target 16 kHz mono PCM16); mic gain setting
      that gives sane levels ____; speaker volume/clarity notes ____

## 7. Network lifecycle (mock backend first)

- [ ] Pairing → `creds=1` persisting across reboot (token set survives);
      refresh rotation: force a 401 (restart mock / expire token) —
      exactly one refresh + retry, no credential wipe: ____
- [ ] Kill/restart the mock mid-voice-turn: heartbeat/reconnect counters
      (`hb=`, `rec=`) advance, face stays responsive, device recovers
      without reboot: ____
- [ ] Revoke from the mock: live WS closes, credentials cleared, device
      returns to provisioning on next boot: ____
- [ ] TLS on (`wss://` + CA bundle): a wrong-CA or self-signed mock
      endpoint is **rejected** (log line recorded) — verification must
      not be silently downgraded: ____

## 8. Memory & performance measurements to record

No heap telemetry is printed by the current build beyond the diag line
above — memory numbers in `STATUS.md` are *static/link-time* figures
plus these on-device observations. Record:

- [ ] `idf.py monitor` boot banner heap figures (if printed) / reset
      reason line: ____
- [ ] Sustained FPS on glass (time 100 face ticks or use LVGL period):
      ____ FPS (target ≥30 at `LV_DISP_DEF_REFR_PERIOD 33`)
- [ ] Flush timing: full-frame flush ms ____ ; partial-flush behaviour
      under animation ____ (`s_flush_failures` must stay 0)
- [ ] 10-min idle soak: diag counters stable, no monotonic heap/stack
      growth visible in logs, no watchdog resets: ____
- [ ] PSRAM actually probed at 8 MB (banner) — if 2 MB/quad found,
      record and re-check `STATUS.md` memory headroom section: ____

## 9. Fail → record, don't thrash

For every failure above record: step number, exact log excerpt, whether
the vendor example (§2) passed, and whether a *config-only* change
(octal→quad, console, baud) explains it. Board-dependent fixes land as
a follow-up commit on this branch with the evidence attached — never by
editing the frozen bundle silently. Update `docs/BOARD.md` ticks and
`STATUS.md` "Verified" only from these records.

## Security notes for this checklist

- The provisioning password is RNG-generated (32-char alphabet, ~40 bits
  entropy), shown on the display, never logged; the SSID suffix derives
  from the public MAC and is not a secret. The 5-minute window and AP
  disable are enforced in firmware.
- `fbcreds_cfg` is a dedicated partition flagged `encrypted`, but
  **production credential encryption is outstanding**: NVS encryption
  needs flash-encryption/HMAC eFuse keys that are not yet provisioned
  per unit (see `docs/ARCHITECTURE.md`). Do not describe stored
  credentials as production-encrypted until that milestone is verified
  on hardware.
- TLS verification stays on; the default backend URL
  `https://flowsynt.invalid` is a placeholder that will fail DNS/TLS —
  that failure is expected and must be handled by backoff, not by
  disabling verification.
