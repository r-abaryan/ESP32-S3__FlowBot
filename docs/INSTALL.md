# Install FlowBot on the board

For the **LCDWIKI ES3C28P**. It takes about ten minutes, and you need no experience.

You need the board, a **USB-C data cable** (many cables only charge) and a computer.

Nothing here changes the board for good. You can put its first program back, or install any other, whenever you like.

## 1. Get the file

Open the [releases](https://github.com/r-abaryan/ESP32-S3__FlowBot/releases) and download from the newest one:

| File | For |
|---|---|
| `flowbot-install.bin` | The first time |
| `flowbot-update.bin` | A newer version later. Your Wi-Fi and pairing stay |

## 2. Install it

Choose one of the two ways. **Installing erases the program that is on the board.** To keep a copy of it, [do that first](#keep-the-boards-first-program).

### In the browser: nothing to install

Use Chrome or Edge on a computer. Safari and Firefox cannot do this.

1. Connect the board to the computer.
2. Open [Espressif's ESP Tool](https://espressif.github.io/esptool-js/). Espressif makes the board's chip.
3. Press **Connect** and choose the device named *USB JTAG/serial debug unit*.
4. At **Flash Address**, type `0x0`. **Check this: the page may suggest another number.**
5. At **File**, choose `flowbot-install.bin`.
6. Press **Program** and wait until it has finished.
7. Unplug the board and plug it in again.

### With a command

You need [Python](https://www.python.org/downloads/). On macOS and Linux, type `python3` instead of `python`. Open a terminal in the folder with the file:

```sh
python -m pip install esptool
python -m esptool --chip esp32s3 write-flash 0x0 flowbot-install.bin
```

Then unplug the board and plug it in again.

## 3. Set it up

The screen lists the Wi-Fi it finds. Go on with [Pair it](../README.md#2-pair-it).

## Update it later

Do the same with **`flowbot-update.bin`** and the address **`0x20000`**:

```sh
python -m esptool --chip esp32s3 write-flash 0x20000 flowbot-update.bin
```

With `flowbot-install.bin` at `0x0` you start again from nothing, without your Wi-Fi and pairing.

## If it does not work

| What happens | What to do |
|---|---|
| The computer does not see the board | Try another cable first, then another USB port |
| "No serial data received", or it cannot connect | Unplug the board. Hold its **BOOT** button, plug it in, then let go. Try again. The screen stays dark meanwhile: that is right |
| The port is busy | Close other programs that use it, such as a serial monitor or the browser page |
| It stops halfway | Nothing is broken. Try another cable or port, and start again |
| The screen stays dark afterwards | Unplug the board and plug it in **without** holding BOOT |
| It is still dark | Install it again and check the address: `0x0` for `flowbot-install.bin` |

## Keep the board's first program

The board comes with the maker's own test program. To be able to put it back, copy it **before** you install FlowBot:

```sh
python -m pip install esptool
python -m esptool --chip esp32s3 read-flash 0x0 0x1000000 first-program.bin
```

It takes about two minutes. The file must be exactly 16,777,216 bytes. Keep it to yourself: a copy of a board that was in use can contain a Wi-Fi password.

To put it back:

```sh
python -m esptool --chip esp32s3 write-flash 0x0 first-program.bin
```
