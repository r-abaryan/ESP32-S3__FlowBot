#!/usr/bin/env python3
"""What the board saves (firmware/main/storage.c), on an emulated chip.

A real chip's key slot can be tried once. The emulator keeps the flash and the
slots in two files, so each check starts with a new board.

Needs ESP-IDF v5.3 and Espressif's QEMU (github.com/espressif/qemu). Run:
  cd tests/storage_on_chip && idf.py set-target esp32s3 && idf.py build
  python3 tests/test_storage_on_chip.py tests/storage_on_chip/build PATH/TO/qemu-system-xtensa
"""
import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

from device_peer import check, finish

FLASH_BYTES = 16 * 1024 * 1024
STORAGE = slice(0x9000, 0x13000)  # nvs in firmware/partitions.csv
SECTOR = 4096
WIFI = ("HomeNetwork", "wifi-password-31415")
KEY = ("device-2718281828", "flowsynt-key-1618033988")
EARLIER = ("earlier-network-1414", "earlier-password-1732")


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

    def run(self, *lines):
        """Starts the board, types the lines and switches it off. The answers."""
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
            return answers
        except queue.Empty:
            print("\n".join(log[-30:]))
            raise
        finally:
            chip.kill()
            chip.wait()


def save(name, values):
    return f"save {name} {values[0]} {values[1]}"


def readable(flash):
    return [value for value in WIFI + KEY + EARLIER if value.encode() in flash]


def test_new_board(board, _installed):
    board.run("plain", save("wifi", EARLIER))
    check(readable(board.flash) == list(EARLIER), "an earlier program left its own, not encrypted")
    storage, slots = board.storage, board.slots
    check(board.run("open", save("wifi", WIFI), "load wifi", "open") == ["new", "no", "nothing", "new"],
          "a new board has no key and saves nothing")
    check(board.storage == storage and board.slots == slots, "starting it writes nothing there and uses no slot")

    check(board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY)) == ["new", "yes", "yes", "yes"],
          "with the key it saves")
    check(readable(board.flash) == [], "a copy of the flash shows none of it, nor what was there before")
    check(board.slots != slots, "the key is in the chip")


def test_after_that(board, installed):
    board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY))
    slots, saved = board.slots, board.storage
    both = [" ".join(WIFI), " ".join(KEY)]
    check(board.run("open", "load wifi", "load flowsynt") == ["ready", *both], "it is all there after a restart")
    check(board.run("open", "make", "load wifi") == ["ready", "no", both[0]], "a second key is refused and clears nothing")

    board.write(board.flash_file, installed)
    board.put(saved)
    check(board.run("open", "load wifi", "load flowsynt") == ["ready", *both], "and after installing the program again")
    check(board.run("open", "forget flowsynt", "load flowsynt", "load wifi") == ["ready", "yes", "nothing", both[0]],
          "the key from FlowSynt can be forgotten alone")

    board.write(board.flash_file, installed)
    check(board.run("open", "load wifi", save("wifi", WIFI), "load wifi") == ["ready", "nothing", "yes", both[0]],
          "after erasing everything it saves again")
    check(board.slots == slots, "all of that with the one key it made")


def test_taken_slot(board, _installed):
    check(board.run("take") == ["yes"], "another program takes the slot")
    storage, slots = board.storage, board.slots
    check(board.run("open", "make", save("wifi", WIFI)) == ["failed", "no", "no"], "then nothing can be saved")
    check(board.storage == storage and board.slots == slots, "and nothing is written, in no other slot either")


def test_unreadable(board, _installed):
    """Every page from a later version of ESP-IDF's storage."""
    board.run("open", "make", save("wifi", WIFI))
    header = struct.pack("<IIB", 0xFFFFFFFE, 0, 0xFD) + b"\xff" * 19
    page = (header + struct.pack("<I", zlib.crc32(header[4:], 0xFFFFFFFF))).ljust(SECTOR, b"\xff")
    board.put(page * ((STORAGE.stop - STORAGE.start) // SECTOR))
    storage, slots = board.storage, board.slots
    check(board.run("open", save("wifi", WIFI)) == ["failed", "no"], "storage it cannot read is not used")
    check(board.storage == storage and board.slots == slots, "nor erased")


if __name__ == "__main__":
    build, QEMU = sys.argv[1:]
    fresh = program(build)
    for test in (test_new_board, test_after_that, test_taken_slot, test_unreadable):
        began = time.monotonic()
        with tempfile.TemporaryDirectory() as folder:
            test(Board(folder, fresh), fresh)
        print(f"{test.__name__}: {time.monotonic() - began:.0f} s")
    sys.exit(finish("storage_on_chip"))
