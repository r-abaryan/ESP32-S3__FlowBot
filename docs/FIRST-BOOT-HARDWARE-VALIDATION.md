# Test the firmware on a real board (ES3C28P)

This is the checklist for whoever tests a new version on the board. **To install and use FlowBot, you only need [INSTALL.md](INSTALL.md).**

Go from top to bottom. Tick a box only when you have seen it yourself, and keep the proof: a photo, a piece of the log, a number. When something is wrong, stop there and go to [§9](#9-when-something-is-wrong).

You need the board, a USB-C **data** cable, a 2.4 GHz Wi-Fi, a phone, a computer with Python, and a FlowBot in FlowSynt.

## 0. Look, and keep a copy

Work in a private folder **outside this repository**: these files contain the board's own numbers and all of its flash. Nothing in this part changes the board.

- [ ] A photo of both sides. The back says ES3C28P. (The ES3N28P has no touch.)
- [ ] The tools are installed: `python -m pip install esptool esp-idf-monitor`
- [ ] The board's port is known: `python -m serial.tools.list_ports`. It is called PORT below.
- [ ] Nothing in the chip is locked: Secure Boot and flash encryption are disabled, and all six keys are `USER/EMPTY`. **Anything else: stop.**

  ```sh
  python -m esptool --port PORT get-security-info
  ```
- [ ] The flash is copied **twice**, and both files have the same SHA-256. INSTALL.md shows [how to copy it](INSTALL.md#keep-the-boards-first-program). Keep one copy on another drive.

"No serial data received"? Unplug the board, hold **BOOT**, plug it in and let go. You may have to do that before each command.

To see which program is in the copy, save this as `identify.py` and run `python identify.py first-program.bin`:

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

The maker's self-test shows as `arduino-lib-builder`.

## 1. The board's parts

- [ ] `python -m esptool --port PORT flash-id`: ESP32-S3, **16 MB** flash, **8 MB** embedded PSRAM: ____

## 2. The maker's program works

Plug the board in **without** holding BOOT. If its own program cannot show a picture, the fault is not in FlowBot.

- [ ] The screen is bright and its colours look right: ____
- [ ] It reacts to touch, in all four corners: ____

## 3. Install FlowBot

- [ ] As in [INSTALL.md](INSTALL.md), with `flowbot-install.bin`. A version that is not released yet: open its run on the Actions page and download `firmware-esp32s3`. The files are in `flash-bundle`.
- [ ] It ends with `Hash of data verified`: ____

## 4. Read the log

```sh
python -m esp_idf_monitor --port PORT --save-log
```

- [ ] Text appears. If there is none, press RESET once, then try another cable: ____
- [ ] It does not start again and again. If it does, look for `PSRAM`: the firmware expects the 8 MB to be of the octal kind. With another kind, change `CONFIG_SPIRAM_MODE_OCT` in `firmware/sdkconfig.defaults`: ____

## 5. First start

A new board has no Wi-Fi saved, so it opens its setup page at once. This
part can be repeated as often as needed.

The log says, in this order: the drivers' lines (`ILI9341V SPI init issued`,
`FT6336G chip id`), `portal: setup page open on FlowBot-XXXX` and
`flowbot: face: idle`. On a board that is set up on its screen,
`net: N Wi-Fi in reach` takes the place of the `portal` line.

- [ ] Those lines appear. Keep a copy of the whole log: ____
- [ ] The face is on the glass the right way up, blinks, and keeps moving: ____
      If not, these are the likely causes, all in `firmware/main`:
      upside down: `madctl` in `board_drivers.c` (its comment says how);
      like a photo negative: take out command `0x21` (inversion on); red and
      blue swapped: the `0x08` in `madctl`.
- [ ] The setup lists the Wi-Fi in reach, and a tap chooses the row under the
      finger, at the top, the bottom and both sides: ____
- [ ] "Use a phone instead" shows "With a phone, join FlowBot-XXXX", a
      password and "Then open 192.168.4.1", all of it readable: ____
- [ ] The password is on the screen and **not** in the log: ____

## 6. Wi-Fi and pairing

In FlowSynt: the FlowBot's settings, Connections, Device, "Add device".
The code works once and for 15 minutes. The 15-minute pairing code and
the device's persistent key are two different credentials.

- [ ] On the screen: choose the Wi-Fi, type its password and the code. The
      right letters appear, and it connects: ____
- [ ] A phone joins the device's Wi-Fi and opens `192.168.4.1`. The phone
      may say that this Wi-Fi has no internet: stay on it. The page
      refuses the same address reached through your home network: ____
- [ ] It hangs on "Connecting to Wi-Fi": use a USB charger, not a computer's
      port, before looking further (`docs/BOARD.md`): ____
- [ ] **A wrong Wi-Fi password first:** after a few tries the setup opens
      again and the screen says "That Wi-Fi name or password did not work."
      (the error face). The Wi-Fi that worked before is joined again: ____
- [ ] **A wrong code:** the setup opens again and the screen says "That code
      did not work. Make a new one in FlowSynt." (the error face): ____
- [ ] The right Wi-Fi and code: "Connecting to Wi-Fi", "Connecting to
      FlowSynt", then the FlowBot's state with its name under it.
      FlowSynt shows the device as connected. The device's own Wi-Fi
      is gone. ____
- [ ] Unplug it and plug it in: it comes back without a code: ____
- [ ] Install `flowbot-update.bin` as in INSTALL.md: it comes back without a
      code: ____
- [ ] **Factory reset:** hold the screen for ten seconds. The board
      restarts into the setup. A copy of the flash from `0x9000`, 0xa000
      bytes, shows neither the Wi-Fi's name nor its password. Delete the
      copy: ____

## 7. Daily use

- [ ] Give the FlowBot a task in FlowSynt: the screen says "Working", then
      "Ready": ____
- [ ] It says "Finished" at the end, and "Ready" again after eight seconds: ____
- [ ] Let it ask for an approval: "Waiting for you". Touching the screen
      approves nothing: ____
- [ ] A tap does nothing but clear a notice. Taps land where the finger is, in all
      four corners: ____
- [ ] Restart the router: "Connecting to Wi-Fi", then the state again, by
      itself. The face keeps moving meanwhile: ____
- [ ] Hold the screen for five seconds: the setup opens. Leave it: after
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

## 9. When something is wrong

For every failure above record: step number, exact log excerpt, whether
the maker's program (§2) worked, and whether a *config-only* change
(octal→quad, console, baud) explains it. Board-dependent fixes land as
their own commit with the evidence attached. Update `docs/BOARD.md` ticks and
`STATUS.md` "Verified" only from these records.

## Notes

- The setup password is random, new each time the page opens, shown only on the
  screen. The Wi-Fi's name comes from the board's public address and is no secret.
- What the board saves is **not encrypted**: a copy of its flash shows it.
  Hold the screen for ten seconds before giving the board away, and remove
  the device in FlowSynt.
- Never turn certificate checks off to get past an error. Record it.
