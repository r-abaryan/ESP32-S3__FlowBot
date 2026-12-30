# First start on the board (ES3C28P)

Takes the firmware to its first start on the board, and through pairing with
FlowSynt. Tick a box only with evidence: a photo, a piece of the log, a
reading. The longer list is `docs/HARDWARE-BRINGUP.md`.

**Order:** do §2, the vendor's example, before flashing FlowBot. If that
cannot light the screen, the fault is in the board, the cable or the tools,
and nothing below means anything.

You need: the board, a USB-C **data** cable, a 2.4 GHz Wi-Fi (the ESP32-S3
has no 5 GHz), a phone or laptop, and for §6 a FlowSynt that offers "Add
device".

## 0. Before power

- [ ] Unit photographed (top/bottom silkscreen); SKU reads ES3C28P
      (touch), not ES3N28P. Markings recorded in `STATUS.md`.
- [ ] USB-C **data** cable (charge-only cables hide serial); known-good
      port. Bench notes file started; MAC recorded **outside** the repo.
- [ ] Artifact verified before flashing: unpack `firmware-esp32s3`,
      confirm `flash_args`, `flowbot_firmware.bin`,
      `bootloader/bootloader.bin`, `partition_table/partition-table.bin`,
      `ota_data_initial.bin`, `FLASHING.md` all present.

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

## 3. Flash the bundle from CI

All from inside the unpacked `flash-bundle/` directory (paths in
`flash_args` are relative to it):

```sh
pip install esptool
esptool.py --chip esp32s3 erase_flash            # first flash only
esptool.py --chip esp32s3 --baud 921600 write_flash @flash_args
```

Offsets (`firmware/partitions.csv`): bootloader `0x0`, partition table `0x8000`,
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

## 5. First start

A new board has no Wi-Fi and no key, so it opens its setup page at once.
Until someone sends that page it saves nothing and uses no key slot, so this
part can be repeated as often as needed.

The log says, in this order: the drivers' lines (`ILI9341V SPI init issued`,
`FT6336G chip id`), `portal: setup page open on FlowBot-XXXX` and
`flowbot: face: idle`.

- [ ] Those lines appear. Keep a copy of the whole log: ____
- [ ] The face is on the glass the right way up, blinks, and keeps moving: ____
      If not, these are the likely causes, all in `firmware/main`:
      upside down: `madctl` in `board_drivers.c` (its comment says how);
      like a photo negative: take out command `0x21` (inversion on); red and
      blue swapped: the `0x08` in `madctl`.
- [ ] Under it: "Join Wi-Fi FlowBot-XXXX", a password, "Then open
      192.168.4.1", and "Press Add device in FlowSynt to get a code."
      All of it readable: ____
- [ ] The password is on the screen and **not** in the log: ____
- [ ] `espefuse.py --chip esp32s3 summary`: `BLOCK_KEY5` is empty and its
      purpose is `USER`. Anything else: stop here and record it. ____

The log also has `NVS has not been initialized` from `phy_init`. That is
right on a new board: there is no storage yet.

## 6. Wi-Fi and pairing

**The first page that is sent makes the board's key, for good.** Go on only
when §2 to §5 are ticked: the screen, the touch and the memory work. Send the
page the first time with a made-up Wi-Fi, so that the key is proven before the
board gets a real password.

- [ ] Without the tick in "Let this board make its own key" the page is not
      sent: ____
- [ ] With it and a made-up Wi-Fi: after a few tries the page opens again,
      now without that box: ____
- [ ] `espefuse.py --chip esp32s3 summary`: `BLOCK_KEY5` has the purpose
      `HMAC_UP` and cannot be read. Slots 0 to 4 are still empty: ____

In FlowSynt: the FlowBot's settings, Connections, Device, "Add device". The
code works once and for 15 minutes.

- [ ] A phone joins the device's Wi-Fi and opens `192.168.4.1`. The phone
      may say that this Wi-Fi has no internet: stay on it. ____
- [ ] It hangs on "Connecting to Wi-Fi": use a USB charger, not a computer's
      port, before looking further (`docs/BOARD.md`): ____
- [ ] **A wrong Wi-Fi password first:** after a few tries the page opens
      again and the screen says "That Wi-Fi name or password did not work.": ____
- [ ] **A wrong code:** the page opens again and the screen says "That code
      did not work. Make a new one in FlowSynt.": ____
- [ ] The right ones: "Connecting to Wi-Fi", "Connecting to FlowSynt", then
      the FlowBot's state with its name under it. FlowSynt shows the device
      as connected. The device's own Wi-Fi is gone. ____
- [ ] Unplug it and plug it in: it comes back without a code: ____
- [ ] A copy of what it saved (`esptool.py --chip esp32s3 read_flash 0x9000
      0xa000 saved.bin`) contains neither the Wi-Fi's name nor its password.
      Delete the copy afterwards: ____
- [ ] Flash the bundle again without erasing: it comes back without a code: ____

## 7. Daily use

FlowSynt has a task for the button only from its next version on. Until then
the button always answers "This button has no task yet". Those parts are
marked (later).

- [ ] Give the FlowBot a task in FlowSynt: the screen says "Working", then
      "Ready": ____
- [ ] It says "Finished" at the end, until you touch the screen: ____
- [ ] Let it ask for an approval: "Waiting for you". Touching the screen
      approves nothing: ____
- [ ] A tap on the strip at the bottom says "This button has no task yet": ____
- [ ] (later) Write a task for it in FlowSynt and tap again: it runs once: ____
- [ ] (later) Tap again within 30 seconds of that start, once it is done: "Just
      started. Try again soon", and nothing runs: ____
- [ ] A tap elsewhere does nothing. Taps land where the finger is, in all
      four corners: ____
- [ ] Restart the router: "Connecting to Wi-Fi", then the state again, by
      itself. The face keeps moving meanwhile: ____
- [ ] Hold the screen for five seconds: the setup page opens. Leave it: after
      five minutes the device goes back to its Wi-Fi: ____
- [ ] Remove the device in FlowSynt: it says "This device was removed. Add
      it again in FlowSynt.": ____

## 8. Numbers to record

- [ ] Frames each second on the glass (target 30): ____
- [ ] Time to draw the whole screen: ____ ms. `a part of the screen was not
      drawn` never appears in the log: ____
- [ ] One hour connected: no restart, and the face as smooth as before: ____
- [ ] PSRAM found by the bootloader: ____ MB, type ____

## 9. Fail → record, don't thrash

For every failure above record: step number, exact log excerpt, whether
the vendor example (§2) passed, and whether a *config-only* change
(octal→quad, console, baud) explains it. Board-dependent fixes land as
their own commit with the evidence attached. Update `docs/BOARD.md` ticks and
`STATUS.md` "Verified" only from these records.

## Notes

- The setup password is random, new each time the page opens, shown only on the
  screen. The Wi-Fi's name comes from the board's public address and is no secret.
- What the board saves is encrypted, but another program on the same board could
  read it (`docs/ARCHITECTURE.md`). Erase the flash before giving the board away,
  and remove the device in FlowSynt.
- Never turn certificate checks off to get past an error. Record it.
