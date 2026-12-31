#!/usr/bin/env python3
"""What the board saves (firmware/main/storage.c), on an emulated chip.

The emulator keeps the flash and the chip's key slots in two files, so each
test starts with a new board and can be cut off at any moment.

Needs ESP-IDF v5.3 and Espressif's QEMU (github.com/espressif/qemu). Run:
  cd tests/storage_on_chip && idf.py set-target esp32s3 && idf.py build
  python3 tests/test_storage_on_chip.py tests/storage_on_chip/build PATH/TO/qemu-system-xtensa
"""
import os
import queue
import random
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from concurrent.futures import ThreadPoolExecutor

from device_peer import check, finish

FLASH_BYTES = 16 * 1024 * 1024
STORAGE = slice(0x9000, 0x13000)  # nvs in firmware/partitions.csv
SECTOR = 4096
WIFI = ("HomeNetwork", "wifi-password-31415")
KEY = ("device-2718281828", "flowsynt-key-1618033988")
EARLIER = ("earlier-network-1414", "earlier-password-1732")
OLD_KEY = ("device-5772156649", "flowsynt-key-4142135623")


def program(build):
    """The flash as it is after installing the program."""
    flash = bytearray(b"\xff" * FLASH_BYTES)
    with open(os.path.join(build, "flash_args")) as args:
        for line in args:
            if line.startswith("0x"):
                offset, name = line.split()
                with open(os.path.join(build, name), "rb") as part:
                    data = part.read()
                flash[int(offset, 16):int(offset, 16) + len(data)] = data
    return bytes(flash)


class Board:
    def __init__(self, folder, installed):
        self.flash_file = os.path.join(folder, "flash.bin")
        self.slots_file = os.path.join(folder, "slots.bin")
        self.write(self.flash_file, installed)
        slots = bytearray(1024)
        slots[38] = 0x0C  # chip revision 0.3, as idf.py qemu has it
        self.write(self.slots_file, slots)

    @staticmethod
    def write(path, data):
        with open(path, "wb") as file:
            file.write(data)

    @staticmethod
    def read(path):
        with open(path, "rb") as file:
            return file.read()

    @property
    def flash(self):
        return self.read(self.flash_file)

    @property
    def storage(self):
        return self.flash[STORAGE]

    @property
    def slots(self):
        return self.read(self.slots_file)

    def put(self, storage):
        flash = bytearray(self.flash)
        flash[STORAGE] = storage
        self.write(self.flash_file, flash)

    def run(self, *lines, cut_after=None):
        """Starts the board, types the lines and switches it off. The answers.
        With cut_after, the power is cut that many seconds after the last."""
        chip = subprocess.Popen(
            [QEMU, "-M", "esp32s3", "-display", "none", "-monitor", "none", "-serial", "stdio",
             "-drive", f"file={self.flash_file},if=mtd,format=raw",
             "-drive", f"file={self.slots_file},if=none,format=raw,id=efuse",
             "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
             "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        said, log = queue.Queue(), []

        def listen():
            for line in chip.stdout:
                text = line.decode(errors="replace").strip()
                log.append(text)
                if text.startswith("= "):
                    said.put(text[2:])

        threading.Thread(target=listen, daemon=True).start()
        try:
            started = said.get(timeout=20)
            assert started == "started", started
            answers = []
            for line in lines:
                chip.stdin.write(line.encode() + b"\n")
                chip.stdin.flush()
                answers.append(said.get(timeout=20))
            if cut_after is not None:
                time.sleep(cut_after)
            return answers
        except queue.Empty:
            raise AssertionError(f"no answer; the chip's last words: {log[-8:]}") from None
        finally:
            # The emulator answers the chip before a write is in its file. A
            # chip's flash is written by then, so without a cut it may finish.
            if cut_after is None:
                chip.terminate()
            else:
                chip.kill()
            try:
                chip.wait(timeout=20)
            except subprocess.TimeoutExpired:
                chip.kill()
                raise


def save(name, values):
    return f"save {name} {values[0]} {values[1]}"


def shown(flash):
    return [value for value in WIFI + EARLIER + KEY + OLD_KEY if value.encode() in flash]


def test_saving(board, installed):
    check(board.run("open", "load wifi", save("wifi", WIFI), save("flowsynt", KEY)) == ["yes", "nothing", "yes", "yes"],
          "a new board saves")
    both = [" ".join(WIFI), " ".join(KEY)]
    found = board.run("open", "load wifi", "load flowsynt")
    check(found == ["yes", *both], f"it is all there after a restart: {found}")
    saved = board.storage
    board.write(board.flash_file, installed)
    board.put(saved)
    found = board.run("open", "load wifi", "load flowsynt")
    check(found == ["yes", *both], f"and after installing the program again: {found}")


def test_forgetting(board, _installed):
    """Paired, paired again, then removed: neither key may come back."""
    check(board.run("open", save("flowsynt", OLD_KEY), save("flowsynt", KEY), save("wifi", WIFI), "load flowsynt")
          == ["yes", "yes", "yes", "yes", " ".join(KEY)], "a new key takes the place of the old one")
    check(board.run("open", "forget flowsynt", "load flowsynt") == ["yes", "yes", "nothing"], "it can be forgotten")
    check(board.run("open", "load flowsynt", "load wifi") == ["yes", "nothing", " ".join(WIFI)],
          "after a restart no key is back, and the Wi-Fi is still there")
    check(board.run("open", "forget flowsynt") == ["yes", "yes"], "forgetting nothing is no failure")


def test_factory_reset(board, _installed):
    board.run("open", save("wifi", EARLIER), save("wifi", WIFI), save("flowsynt", KEY))
    check(shown(board.flash) != [], "a copy of the flash shows what is saved: it is not encrypted")
    check(board.run("open", "erase") == ["yes", "yes"], "it can be erased")
    check(shown(board.flash) == [], "then a copy of the flash shows none of it")
    check(board.run("open", "load wifi", "load flowsynt", save("wifi", WIFI), "load wifi")
          == ["yes", "nothing", "nothing", "yes", " ".join(WIFI)], "and the board can be set up again")


def test_power_cuts(board, _installed):
    pairs = [" ".join(EARLIER), " ".join(WIFI)]
    board.run("open", save("wifi", EARLIER))
    found, busy = [], True
    for _ in range(10):
        before = board.storage
        said = board.run("open", f"churn wifi {' '.join(WIFI)} {' '.join(EARLIER)}", cut_after=random.uniform(0, 0.5))
        busy = busy and said == ["yes", "saving"]
        busy = busy and board.storage != before
        found += board.run("open", "load wifi")[1:]
    check(all(pair in pairs for pair in found), f"each of 10 cuts leaves one whole pair: {found}")
    check(busy, "and each cut came while the board was saving")


def test_unreadable(board, _installed):
    """Every page from a later version of ESP-IDF's storage."""
    header = struct.pack("<IIB", 0xFFFFFFFE, 0, 0xFD) + b"\xff" * 19
    page = (header + struct.pack("<I", zlib.crc32(header[4:], 0xFFFFFFFF))).ljust(SECTOR, b"\xff")
    board.put(page * ((STORAGE.stop - STORAGE.start) // SECTOR))
    storage = board.storage
    check(board.run("open", save("wifi", WIFI), "load wifi") == ["no", "no", "nothing"], "storage it cannot read is not used")
    check(board.storage == storage, "nor erased")


def on_new_board(test, fresh):
    began = time.monotonic()
    with tempfile.TemporaryDirectory() as folder:
        board = Board(folder, fresh)
        slots = board.slots
        test(board, fresh)
        check(board.slots == slots, f"{test.__name__}: nothing in the chip's key slots has changed")
    print(f"{test.__name__}: {time.monotonic() - began:.0f} s")


if __name__ == "__main__":
    build, QEMU = sys.argv[1:]
    fresh = program(build)
    tests = 4 * [test_saving] + [test_forgetting, test_factory_reset, test_unreadable] + 4 * [test_power_cuts]
    with ThreadPoolExecutor(4) as pool:
        for running in [pool.submit(on_new_board, test, fresh) for test in tests]:
            running.result()
    sys.exit(finish("storage_on_chip"))
