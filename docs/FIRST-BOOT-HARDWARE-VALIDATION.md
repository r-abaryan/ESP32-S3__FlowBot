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

## DO THIS FIRST — read-only: preserve what is on the board now

The board arrives with the maker's program already in it. Nothing in
this section erases, writes or burns anything. Do not flash FlowBot,
and do not use the maker's `flash_download_tool`, until these steps
are done and a backup exists. **No eFuse programming is authorised.**

Work in a private folder **outside this repository** (the outputs hold
the board's unique IDs and, at the end, a full flash copy). Remove the
MAC address, any serial number and your Wi-Fi name/password before
sending any output anywhere.

One step at a time; stop and record it if anything unexpected appears.

1. Photograph both sides. The back silkscreen should read
   ES3C28P / "ESP32-S3 240x320 Capacitive Touch" (ES3N28P has no
   touch). Leave battery, speaker and SD card unplugged.
2. Install the tools in a virtual environment:
   `python -m pip install "esptool==5.7.0" esp-idf-monitor`
3. Hold **BOOT**, plug in a USB-C **data** cable, release BOOT. The
   installed program does not start; the screen may stay dark.
   (This board has no USB-UART bridge chip: USB-Serial-JTAG only,
   Windows 10+. UART0 is on the 4P socket.)
4. Find the port: `python -m serial.tools.list_ports -v` — call it PORT.
5. Security first (expect: Secure Boot disabled,
   `SPI_BOOT_CRYPT_CNT = Disable`, the download-disable fuses False,
   all six key purposes `USER`). **Anything else, or "Secure Download
   Mode": stop.**

   ```
   python -m esptool --chip esp32s3 --port PORT --after no-reset get-security-info
   python -m espefuse --chip esp32s3 --port PORT summary SECURE_BOOT_EN SPI_BOOT_CRYPT_CNT DIS_DOWNLOAD_MODE ENABLE_SECURITY_DOWNLOAD DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE KEY_PURPOSE_0 KEY_PURPOSE_1 KEY_PURPOSE_2 KEY_PURPOSE_3 KEY_PURPOSE_4 KEY_PURPOSE_5
   python -m espefuse --chip esp32s3 --port PORT summary --file efuse-private.txt
   ```
6. Chip and flash (expect ESP32-S3, 8 MB embedded PSRAM, 16 MB flash;
   **not 16 MB: stop**):

   ```
   python -m esptool --chip esp32s3 --port PORT --after no-reset flash-id
   ```
7. Back up twice and compare SHA-256 (both 16777216 bytes, identical
   hashes; otherwise change cable/port and read again). Keep the hash
   beside the backup and a second copy on another drive. Never upload
   the backup — it can contain Wi-Fi details.

   ```
   python -m esptool --chip esp32s3 --port PORT --after no-reset read-flash 0x0 0x1000000 backup-1.bin
   python -m esptool --chip esp32s3 --port PORT --after no-reset read-flash 0x0 0x1000000 backup-2.bin
   python -c "import hashlib; [print(len(d), hashlib.sha256(d).hexdigest(), f) for f in ('backup-1.bin','backup-2.bin') for d in [open(f,'rb').read()]]"
   ```
   Restoring later (not now) would write the whole backup back at
   `0x0`; it cannot undo eFuse changes. If step 5 showed flash
   encryption on, the backup is encrypted — stop and say so.
8. Identify the installed program (reads only the file). Save as
   `identify.py` beside the backup:

   ```python
   import struct, sys
   d = open(sys.argv[1], "rb").read()
   text = lambda at, n: d[at:at + n].split(b"\0")[0].decode("latin1")
   print("size", hex(len(d)), "first byte", hex(d[0]))
   at = 0x8000
   while d[at:at + 2] == b"\xaa\x50":
       kind, sub, start, size = struct.unpack("<BBII", d[at + 2:at + 12])
       print(text(at + 12, 16), kind, hex(sub), hex(start), hex(size))
       app = start + 32
       if kind == 0 and d[app:app + 4] == b"\x32\x54\xcd\xab":
           print("   app", text(app + 48, 32), text(app + 16, 32), "built", text(app + 96, 16),
                 text(app + 80, 16), "IDF", text(app + 112, 32), "id", d[app + 144:app + 152].hex())
       at += 32
   ```

   ```
   python identify.py backup-1.bin
   ```
   The maker's Quick Start package holds prebuilt demos to compare
   with: `xiaozhi` 1.7.6 / 2.0.2 (a voice assistant), and five LVGL
   demos showing as `arduino-lib-builder`. A matching `id` is strong
   evidence yours is one of those builds.
9. Only after the backup: start log of the installed program
   (restarts the board; 30 s, then Ctrl+]; press RESET once if silent):

   ```
   python -m esp_idf_monitor --port PORT --save-log
   ```
   Photograph the screen. Do not enter Wi-Fi details into the
   installed program. If it stays silent, it may log to the UART socket.

Record: step 5 output (minus `efuse-private.txt`), steps 6/8 output,
whether both hashes matched, the start log and the photos.

## 0. Before power

- [ ] Unit photographed (top/bottom silkscreen); SKU reads ES3C28P
      (touch), not ES3N28P. Markings recorded in `STATUS.md`.
- [ ] USB-C **data** cable (charge-only cables hide serial); known-good
      port. Bench notes file started; MAC recorded **outside** the repo.
- [ ] Artifact verified before flashing: unpack `firmware-standard` (or `firmware-secured`, see below),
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

A new board has no Wi-Fi saved, so it opens its setup page at once. This
part can be repeated as often as needed. Which build you flashed decides
what may be saved: **standard** saves plainly and can never make a chip
key; **secured** saves nothing until its key exists (below).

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
      purpose is `USER` (both builds, before any setup page is sent).
      Anything else: stop here and record it. ____

The log also has `NVS has not been initialized` from `phy_init`. That is
right on a new board: there is no storage yet.

## 6. Wi-Fi and pairing

Which bundle you flashed decides this section. **Standard**
(`firmware-standard`, the default): credentials are plain NVS, readable
from a flash copy — that is expected and disclosed. It never programs
an eFuse, so there is no key step. **Secured** (`firmware-secured`):
saving needs the chip's key, made once in slot 5, irreversibly, only
after the ticked box on the page **and** a deliberate 3-second hold of
the screen within 30 seconds. Nothing is burned before that hold, or
if it never comes. Do not programme an eFuse on this board without the
owner's explicit say-so.

In FlowSynt: the FlowBot's settings, Connections, Device, "Add device".
The code works once and for 15 minutes. The 15-minute pairing code and
the device's persistent key are two different credentials.

- [ ] A phone joins the device's Wi-Fi and opens `192.168.4.1`. The phone
      may say that this Wi-Fi has no internet: stay on it. The page
      refuses the same address reached through your home network: ____
- [ ] It hangs on "Connecting to Wi-Fi": use a USB charger, not a computer's
      port, before looking further (`docs/BOARD.md`): ____
- [ ] **A wrong Wi-Fi password first:** after a few tries the page opens
      again and the screen says "That Wi-Fi name or password did not work."
      (the error face). The Wi-Fi that worked before is joined again: ____
- [ ] **A wrong code:** the page opens again and the screen says "That code
      did not work. Make a new one in FlowSynt." (the error face): ____
- [ ] **Secured only — no tick:** the page is not sent, nothing is saved,
      no slot is used: ____
- [ ] **Secured only — ticked, no hold:** the screen asks for the hold for
      30 seconds, then gives up; nothing is burned, nothing is saved,
      the page is still there to try again: ____
- [ ] **Secured only — ticked and held:** the key is made in slot 5 only.
      `espefuse.py --chip esp32s3 summary`: `BLOCK_KEY5` purpose
      `HMAC_UP`, unreadable; slots 0 to 4 still empty: ____
- [ ] The right Wi-Fi and code: "Connecting to Wi-Fi", "Connecting to
      FlowSynt", then the FlowBot's state with its name under it.
      FlowSynt shows the device as connected. The device's own Wi-Fi
      is gone. ____
- [ ] Unplug it and plug it in: it comes back without a code: ____
- [ ] A copy of what it saved reads back at `0x9000`: standard — the
      Wi-Fi name/password are there (expected, disclosed); secured —
      neither the name nor the password appears. Delete the copy: ____
- [ ] Flash the bundle again without erasing: it comes back without a
      code, and (secured) still with the same key: ____
- [ ] **Factory reset:** hold the screen for ten seconds. The board
      restarts into the setup page with nothing saved (the key slot in
      a secured board is untouched; it simply holds nothing): ____

## 7. Daily use

- [ ] Give the FlowBot a task in FlowSynt: the screen says "Working", then
      "Ready": ____
- [ ] It says "Finished" at the end, until you touch the screen: ____
- [ ] Let it ask for an approval: "Waiting for you". Touching the screen
      approves nothing: ____
- [ ] A tap does nothing but clear a notice. Taps land where the finger is, in all
      four corners: ____
- [ ] Restart the router: "Connecting to Wi-Fi", then the state again, by
      itself. The face keeps moving meanwhile: ____
- [ ] Hold the screen for five seconds: the setup page opens. Leave it: after
      five minutes the device goes back to its Wi-Fi: ____
- [ ] Hold the screen for ten seconds: factory reset (see §6): ____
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
- Standard build: what the board saves is **unencrypted** and can be read
  out of a flash copy by anyone with the board. Secured build: encrypted,
  but another program on the same board could still read it
  (`docs/ARCHITECTURE.md`). Either way: factory-reset or erase the flash
  before giving the board away, and remove the device in FlowSynt.
- Never turn certificate checks off to get past an error. Record it.
