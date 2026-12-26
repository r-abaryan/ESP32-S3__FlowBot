#!/usr/bin/env python3
"""Minimal PPM (P6/P3) -> PNG converter using only the stdlib.

Used to turn headless simulator stills into viewable PNGs for review.
Usage: ppm2png.py in.ppm out.png
"""
import struct
import sys
import zlib


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # Tokenise header (magic, w, h, maxval), tolerating # comments.
    tokens, i = [], 0
    while len(tokens) < 4:
        while i < len(data) and chr(data[i]) in " \t\r\n":
            i += 1
        if i < len(data) and data[i] == 0x23:  # '#'
            while i < len(data) and data[i] != 0x0A:
                i += 1
            continue
        j = i
        while j < len(data) and chr(data[j]) not in " \t\r\n":
            j += 1
        tokens.append(data[i:j].decode("ascii"))
        i = j
    i += 1  # single whitespace after maxval
    magic, w, h, maxval = tokens[0], int(tokens[1]), int(tokens[2]), int(tokens[3])
    if magic == "P6":
        raw = data[i:i + w * h * 3]
        if len(raw) < w * h * 3:
            raise ValueError("truncated P6 payload")
        return w, h, raw
    if magic == "P3":
        vals = [int(t) for t in data[i:].split()]
        if len(vals) < w * h * 3:
            raise ValueError("truncated P3 payload")
        return w, h, bytes(vals[:w * h * 3])
    raise ValueError(f"unsupported magic {magic!r}")


def chunk(kind, payload):
    c = struct.pack(">I", len(payload)) + kind + payload
    return c + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)


def write_png(path, w, h, rgb):
    stride = w * 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)  # filter: none
        raw.extend(rgb[y * stride:(y + 1) * stride])
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: ppm2png.py in.ppm out.png")
    w, h, rgb = read_ppm(sys.argv[1])
    write_png(sys.argv[2], w, h, rgb)
    print(f"{sys.argv[1]} -> {sys.argv[2]} ({w}x{h})")
