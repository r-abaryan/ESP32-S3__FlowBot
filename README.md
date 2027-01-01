# FlowBot

A small touchscreen companion for your desk. It pairs with one of your FlowBots on [FlowSynt](https://flowsynt.com), and its face shows what that FlowBot is doing.

![Four faces of FlowBot, side by side](docs/images/faces.png)

*From left to right: ready, working, waiting for you, finished.*

## What it does

- **Shows the FlowBot's state at a glance**: ready, working, waiting for you, paused or stopped.
- **Connects by itself.** You pair it once with a short code. After a restart or a lost connection it comes back alone.
- **Tells you when a task ends.** "Finished" shows for a few seconds. "Partly finished" and "Failed" stay until you touch the screen or the FlowBot goes on.
- **Never decides for you.** When the FlowBot needs an approval, the device only says so. You approve in FlowSynt.
- **Listens when you ask it to.** Hold the microphone button, speak, and let go. Slide up to lock it, or left to cancel. The button only shows when "Voice requests" is on for the device in FlowSynt.

Answers read aloud come later.

## Where it stands

**The firmware is new on real boards.** On one, the setup on the screen, pairing with FlowSynt and the faces for working, waiting and finished all work. The setup with a phone has not been tried on a board yet. [STATUS.md](STATUS.md) says exactly what was checked and what was not.

You can already try it without a board: see [Try it on a computer](#try-it-on-a-computer).

## What you need

- **The board:** LCDWIKI ES3C28P, an ESP32-S3 with a 2.8-inch touchscreen, 16 MB of flash and 8 MB of PSRAM. The very similar ES3N28P has no touch.
- **A USB-C data cable.** Many cables only charge.
- **A 2.4 GHz Wi-Fi.** The ESP32-S3 has no 5 GHz.
- **A FlowSynt account** with a FlowBot. Each FlowBot can have one device.

## Set up the device

### 1. Install it

1. Download **`flowbot-install.bin`** from the newest [release](https://github.com/r-abaryan/ESP32-S3__FlowBot/releases).
2. Connect the board to your computer with a USB-C data cable.
3. Open [Espressif's ESP Tool](https://espressif.github.io/esptool-js/) in Chrome or Edge, and press **Connect**.
4. Choose the file, set the address to `0x0`, and press **Program**.
5. Unplug the board and plug it in again. A face appears.

This erases the program that came with the board. [The install guide](docs/INSTALL.md) shows how to keep a copy of it, how to install with a command, how to update later, and what to do if something does not work.

### 2. Pair it

The device needs two things from you: your Wi-Fi, which it joins to reach the internet, and a code from FlowSynt.

**Get the code:** in FlowSynt, open your FlowBot's **Connections** and press **Add device**. The code works once and for 15 minutes.

**On the device's screen:**

1. Tap your Wi-Fi in the list.
2. Type its password and tap the check button.
3. Type the code and tap the check button.

**Or with a phone**, which is easier for a long password, and the only way on boards with a very small screen:

1. Tap **Use a phone instead**, at the end of the list. The device opens a Wi-Fi of its own, only for the setup. Its screen shows the name and the password.
2. Join it with your phone and open `192.168.4.1`. Your phone may warn that there is no internet: stay connected.
3. Enter your own Wi-Fi and the code, then press **Connect**. The device closes its Wi-Fi and joins yours.

The screen shows how it goes. When it is done, you see your FlowBot's name.

### 3. Use it

| To do this | Do that |
|---|---|
| Change the Wi-Fi, or pair again | Hold the screen for five seconds |
| Erase everything it saved | Hold the screen for ten seconds |
| Remove the device | Press **Remove** in your FlowBot's Connections |

### If something goes wrong

| The screen says | What to do |
|---|---|
| That Wi-Fi name or password did not work. | Enter them again. Check that the Wi-Fi is 2.4 GHz |
| That code did not work. | Get a new code in FlowSynt and enter that one |
| Too many codes. | Wait 15 minutes, then get a new code |
| This device was removed. | Add it again in FlowSynt |
| Not saved. Set it up again after a restart. | It works until it loses power. If it says so again after you set it up again, erase the flash and install the firmware once more |
| This board cannot save safely | Restart it. If that does not help, something else is in the place where it saves: erase the flash and install the firmware once more |
| Connecting to Wi-Fi, and it stays there | Try a USB charger instead of a computer's port |

If the screen stays dark, or the board does not connect to your computer, see [the install guide](docs/INSTALL.md#if-it-does-not-work).

## Keep it safe

- **The board stays yours.** The firmware changes nothing in the chip for good. You can install any other program, or this one again, as often as you like.
- **What the board saves is not encrypted**: your Wi-Fi password and its key from FlowSynt. Whoever holds the board can copy them out of its flash. Encrypting them would use up a part of the chip for good, and we chose not to.
- **Before you give the board away**, remove it in FlowSynt and hold the screen for ten seconds. That erases everything it saved and starts the setup again.
- **If it is lost or stolen**, remove it in FlowSynt and change your Wi-Fi password.
- **The key can do little:** it shows the FlowBot's state. Once you remove the device in FlowSynt, the key is worthless.
- **The device only talks to FlowSynt over an encrypted connection** and checks who answers. Never turn that check off to get past an error. The 15-minute pairing code and the persistent device key are separate credentials.
- **Never commit Wi-Fi passwords, pairing codes or keys**, or put them in an issue.

## Try it on a computer

You need CMake 3.16 or newer, a C11 compiler, SDL2, OpenSSL's headers and Python 3.

```sh
cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Release
cmake --build build-verify -j
ctest --test-dir build-verify --output-on-failure
```

Without SDL2, add `-DFLOWBOT_BUILD_SIMULATOR=OFF`. `-DFLOWBOT_BUILD_TESTS=OFF` leaves out the tests.

### See the faces

```sh
./build-verify/flowbot_sim
```

Click the buttons, or use the keyboard: `1` to `7` for the faces, `Space` to talk (hold it), `D` for a demo, `Esc` or `Q` to stop.

To save the faces as pictures instead:

```sh
./build-verify/flowbot_sim --headless --out build/shots --width 320 --height 240
for f in build/shots/*.ppm; do python3 scripts/ppm2png.py "$f" "${f%.ppm}.png"; done
```

`--size 480` makes them square, and `--portrait` gives 240x320.

### Pair without a board

`flowbot_device` pairs and connects just as the board does, and writes down what the screen would show. It runs on Linux and macOS.

```sh
./build-verify/flowbot_device https://api.flowsynt.com --key-file device.key
```

Press **Add device** in FlowSynt. Then type the word `code`, a space and your code, and press Enter:

```
code XXXX-XXXX
```

`--key-file` keeps the key, so the next start needs no code. Treat that file like a password. Git ignores `*.key` files here.

To try it without FlowSynt, start the stand-in in another terminal and use `http://127.0.0.1:8765` as the address. Its code `WDJB-MJHT` works once.

```sh
python3 tools/mock_backend.py --port 8765
```

## Build the firmware

With ESP-IDF 5.3.2:

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```

It expects octal PSRAM, which this board should have. With another type it does not start. More about the code is in [firmware/README.md](firmware/README.md).

## How the code is organised

| Where | What |
|---|---|
| `src/`, `include/flowbot/` | The face, the pairing, the connection and the screen's texts. The board and the computer run the same code |
| `firmware/` | What only the board needs: display, touch, Wi-Fi, the setup page |
| `simulator/` | `flowbot_sim`, the faces in a window, and `flowbot_device`, a device without a screen |
| `tools/mock_backend.py` | A stand-in for FlowSynt |
| `schemas/` | The messages between the device and FlowSynt, with examples that both sides test |
| `tests/` | The tests |

The face's name, eye colour and eye size are in `fb_config_t` (`include/flowbot/face.h`).

## Read more

- **Using the board:** [install it](docs/INSTALL.md), [test it on a real board](docs/FIRST-BOOT-HARDWARE-VALIDATION.md), [full hardware checklist](docs/HARDWARE-BRINGUP.md), [the board's parts and pins](docs/BOARD.md)
- **How it works:** [architecture](docs/ARCHITECTURE.md), [messages](docs/API.md), [the character](docs/CHARACTER.md)
- **The project:** [status](STATUS.md), [roadmap](ROADMAP.md), [plan for FlowSynt](docs/INTEGRATION-ROADMAP.md), [review of 2026-12-27](docs/REVIEW-2026-12-27.md)
- **Changing the code:** [working rules](AGENTS.md)

## Licence

[MIT](LICENSE): use it, change it and build on it, also commercially, and keep the notice.

FlowBot stands on the work of others, above all Espressif's ESP-IDF, LVGL and Adafruit's ILI9341 library. [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) names them and their licences.
