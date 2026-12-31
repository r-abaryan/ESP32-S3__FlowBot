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

    def run(self, *lines, cut=False):
        """Starts the board, types the lines and switches it off. The answers.
        With cut, the board is killed while a "cut" save is in flight."""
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
                if cut and line == "cut":
                    said.get(timeout=20)  # "= saving"
                    time.sleep(0.02)
                    chip.kill(); chip.wait()
                    return []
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


def test_interrupted(board, _installed):
    if SECURED:
        board.run("open", "make", save("wifi", EARLIER))
    else:
        board.run("open", save("wifi", EARLIER))
    earlier = " ".join(EARLIER)
    check(board.run("open", "load wifi") == ["ready", earlier], "the earlier values are there before the cut")
    board.run("open", f"cut wifi {WIFI[0]} {WIFI[1]}", cut=True)
    got = board.run("open", "load wifi")
    check(got in (["ready", earlier], ["ready", " ".join(WIFI)]),
          f"after the cut one whole pair survives: {got}")
    # A plain replacement still works afterwards.
    check(board.run("open", save("wifi", WIFI), "load wifi") == ["ready", " ".join(WIFI)],
          "and a later save completes normally")


def test_clear(board, _installed):
    if SECURED:
        board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY))
    else:
        board.run("open", save("wifi", WIFI), save("flowsynt", KEY))
    slots = board.slots
    check(board.run("open", "clear", "load wifi", "load flowsynt") == ["ready", "yes", "nothing", "nothing"],
          "factory reset clears what was saved")
    check(board.slots == slots, "and touches no key slot")


def test_new_board(board, _installed):
    board.run("plain", save("wifi", EARLIER))
    check(readable(board.flash) == list(EARLIER), "an earlier program left its own, not encrypted")
    storage, slots = board.storage, board.slots
    if SECURED:
        check(board.run("open", save("wifi", WIFI), "load wifi", "open") == ["new", "no", "nothing", "new"],
              "a new secured board has no key and saves nothing")
    else:
        # The standard build saves plainly from the first start, and
        # makes nothing in the chip. What an earlier program left under
        # its own names is not ours to read.
        check(board.run("open", save("wifi", WIFI), "load wifi", "open") == ["ready", "yes", " ".join(WIFI), "ready"],
              "the standard board saves plainly, with no key")
    check(board.slots == slots, "starting it writes nothing there and uses no slot")

    if SECURED:
        check(board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY)) == ["new", "yes", "yes", "yes"],
              "with the key it saves")
        check(readable(board.flash) == [], "a copy of the flash shows none of it, nor what was there before")
        check(board.slots != slots, "the key is in the chip")
    else:
        check(board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY)) == ["ready", "no", "yes", "yes"],
              "the standard build refuses to make a key and saves plainly")
        check(board.slots == slots, "and no slot is touched")


def test_after_that(board, installed):
    if SECURED:
        board.run("open", "make", save("wifi", WIFI), save("flowsynt", KEY))
    else:
        board.run("open", save("wifi", WIFI), save("flowsynt", KEY))
    slots, saved = board.slots, board.storage
    both = [" ".join(WIFI), " ".join(KEY)]
    check(board.run("open", "load wifi", "load flowsynt") == ["ready", *both], "it is all there after a restart")
    if SECURED:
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
    if not SECURED:
        board.run("open", save("wifi", WIFI))
        header = struct.pack("<IIB", 0xFFFFFFFE, 0, 0xFD) + b"\xff" * 19
        page = (header + struct.pack("<I", zlib.crc32(header[4:], 0xFFFFFFFF))).ljust(SECTOR, b"\xff")
        board.put(page * ((STORAGE.stop - STORAGE.start) // SECTOR))
        got = board.run("open", "load wifi")
        check(got[0] in ("ready", "failed") and (got[0] == "failed" or got == ["ready", " ".join(WIFI)] or got == ["ready", "nothing"]),
              f"unreadable plain storage is never served as values: {got}")
        return
    board.run("open", "make", save("wifi", WIFI))
    header = struct.pack("<IIB", 0xFFFFFFFE, 0, 0xFD) + b"\xff" * 19
    page = (header + struct.pack("<I", zlib.crc32(header[4:], 0xFFFFFFFF))).ljust(SECTOR, b"\xff")
    board.put(page * ((STORAGE.stop - STORAGE.start) // SECTOR))
    storage, slots = board.storage, board.slots
    check(board.run("open", save("wifi", WIFI)) == ["failed", "no"], "storage it cannot read is not used")
    check(board.storage == storage and board.slots == slots, "nor erased")


SECURED = bool(os.environ.get("FB_STORAGE_SECURED"))


if __name__ == "__main__":
    build, QEMU = sys.argv[1:]
    fresh = program(build)
    tests = [test_interrupted, test_clear, test_new_board, test_after_that, test_unreadable]
    if SECURED:
        tests.append(test_taken_slot)
    for test in tests:
        began = time.monotonic()
        with tempfile.TemporaryDirectory() as folder:
            test(Board(folder, fresh), fresh)
        print(f"{test.__name__}: {time.monotonic() - began:.0f} s")
    sys.exit(finish("storage_on_chip"))
