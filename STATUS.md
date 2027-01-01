# Status

> **Short version:** the device pairs, connects to FlowSynt, and shows what the
> FlowBot is doing on its face. This was seen working on the real board on
> 31 December 2026. Compiling is not a check on a board, so below is kept
> separate: what was run on a computer, what was seen on the board, and what
> is still to try.

## What works today

- **Setup on the device itself** — choose the Wi-Fi and type the pairing code
  on the touchscreen (boards with a very small screen use the phone page).
- **One secure connection to FlowSynt** — the device trades the code for its
  own key, keeps the connection up, and reconnects on its own after a drop.
- **The face shows the state at a glance** — working, waiting, finished and
  error are distinct, and the animation stays smooth while the network works.
- **Saving is power-cut safe** — a new Wi-Fi password or key replaces the old
  one whole or not at all; a factory reset erases everything.
- **Nothing permanent is done to the chip** — no eFuse is ever programmed, and
  every build is checked to make sure none of those functions slipped in.

## How it was checked

### On a computer — by running it

| What | How |
|---|---|
| Pairing and the connection (`docs/API.md`), exactly as the board does them | `flowbot_device` against `tools/mock_backend.py`: wrong and repeated codes, the key kept over a restart, a lost connection, removal while connected and while off, pairing again, and every message in `schemas/examples-v1.json` |
| Secure connection | The same program over TLS: an unknown certificate, and one for another address, are refused |
| The device's decisions — client, Wi-Fi, screen, touch | C tests of the shared code the firmware also compiles |
| Face, painter, LVGL view and the desktop simulator | C tests and screenshot checks |
| A hello that is never answered, answered for another device, or cannot be sent | C tests, plus the stand-in that stays silent — each case reconnects with growing waits |
| A new Wi-Fi that is refused | C tests: the screen says so, and the Wi-Fi that worked is joined again |
| Everything above, with memory-error checks | ASan/UBSan in the `sanitizers` CI job |
| What the board saves (`firmware/main/storage.c`) | On an emulated ESP32-S3 in CI: survives a restart and new firmware, a forgotten key does not come back, forty random power cuts during saving each leave one whole pair, and a factory reset leaves nothing in a copy of the flash |

### On the board — ES3C28P, 31 December 2026 and 1 January 2027

From its log:

- Starts cleanly: 8 MB octal PSRAM found, touch and audio chips answer.
- The face shows and moves smoothly, at about 19 pictures a second.
- It finds the Wi-Fi networks in reach.
- The microphone records at the right speed and pitch, for up to 60 s, and is
  off otherwise. Checked with a test tone. It was too quiet for a voice 30 cm
  away and is four times as loud now, without distortion there. Not yet tried
  with a voice right beside it.
- The microphone button, pressed by a test program: a tap, letting go, sliding
  left to cancel, sliding up to lock it, and then sending and cancelling.
  Holding it, or the screen while it is locked, opens no setup.
- Sending a recording to a test server on a computer in the same Wi-Fi,
  with a made-up key: complete, with its age, and the right words for each
  answer tried, for a broken connection, for no connection, and for no answer
  within 125 s. An early answer stops the sending. The face keeps moving
  meanwhile. When the server answers early and closes at once, that answer
  can be lost; the screen then says to look in FlowSynt.
- Speaking with the real FlowSynt: the button appears without a restart when
  the owner switches it on. Short recordings start the FlowBot, and silence gets
  "I heard nothing". 60 s went through on weak Wi-Fi (-80 dBm) in 34 s, without
  a restart, with at least 70 KB free inside the chip. With the Wi-Fi cut in the
  middle of sending, the device came back by itself and the next recording was taken.
  A message typed in FlowSynt during a recording of 22 s kept that recording from
  starting. Switched off and on again in FlowSynt, the device hears it without a restart.
- Sending is faster now: 9 s of sound took 33 s on a slow laptop hotspot, and then
  5 to 11 s. On such a network it can still stall.

Seen by the owner, with the real FlowSynt:

- Set up entirely on its own screen: touch, Wi-Fi, pairing code, pairing
  over TLS.
- Connects well and keeps the working, waiting and finished faces clear.

### By compiling only

- The firmware builds with ESP-IDF v5.3.2 for ESP32-S3. That includes the
  setup page, reachable only through the board's own Wi-Fi (no other network
  is on while it is open, and the page checks the address too), and the
  handling for when an event does not fit in the queue.

## Still to try on the board

A short list — see `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`:

- ⬜ Restart the device and confirm it rejoins Wi-Fi and FlowSynt by itself.
- ⬜ A wrong Wi-Fi password and a wrong pairing code, then recovery.
- ⬜ Factory reset, and confirming nothing is left behind.
- ⬜ Removing the device at FlowSynt while it is on and while it is off.
- ⬜ The phone setup page (for boards with a very small screen).

## Known limits

- **Credentials are stored unencrypted for now** — the Wi-Fi password and the
  device key can be read from a copy of the flash by whoever holds the board.
  This is a deliberate choice for now: nothing in the chip is changed for
  good. The key can show the FlowBot's state and, once speaking is on, speak to
  it; removing the device in FlowSynt ends both. The Wi-Fi password is the greater loss.
- A replaced key or password can stay readable in the flash for a while;
  a factory reset erases it all.
- The on-screen Wi-Fi list only shows names made of English letters, digits
  and signs — use the phone page for any other.
- No updates over the air yet. The flash has room for two versions; nothing
  downloads one yet.
- The battery level is not sent, because its reading is not calibrated yet.
