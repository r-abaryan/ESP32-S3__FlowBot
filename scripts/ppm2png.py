#!/usr/bin/env python3
"""Minimal PPM (P6/P3) -> PNG converter using only the stdlib.

Used to turn headless simulator stills into viewable PNGs for review.
Usage: ppm2png.py in.ppm out.png [--transparent]
With --transparent the (state-tinted) page background becomes
transparent: alpha is keyed on distance from the corner background
colour, so only the face glyphs remain visible when composited.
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


def rgba_from_rgb(w, h, rgb):
    # Background reference: average of the four corners (all sit on the
    # page background; glyphs never reach the corners).
    def px(x, y):
        i = (y * w + x) * 3
        return rgb[i], rgb[i + 1], rgb[i + 2]
    corners = [px(0, 0), px(w - 1, 0), px(0, h - 1), px(w - 1, h - 1)]
    br = sum(c[0] for c in corners) // 4
    bgc = sum(c[1] for c in corners) // 4
    bb = sum(c[2] for c in corners) // 4
    out = bytearray(w * h * 4)
    for n in range(w * h):
        r, g, b = rgb[n * 3], rgb[n * 3 + 1], rgb[n * 3 + 2]
        d = abs(r - br) + abs(g - bgc) + abs(b - bb)
        # Fully transparent at the background colour, fully opaque once
        # the pixel is clearly glyph (dim anti-aliased edges feather).
        a = 0 if d <= 24 else (255 if d >= 120 else (d - 24) * 255 // 96)
        out[n * 4:n * 4 + 4] = bytes((r, g, b, a))
    return bytes(out)


def write_png(path, w, h, rgb, transparent=False):
    if transparent:
        rgba = rgba_from_rgb(w, h, rgb)
        stride = w * 4
        raw = bytearray()
        for y in range(h):
            raw.append(0)
            raw.extend(rgba[y * stride:(y + 1) * stride])
        color_type = 6  # RGBA
    else:
        stride = w * 3
        raw = bytearray()
        for y in range(h):
            raw.append(0)  # filter: none
            raw.extend(rgb[y * stride:(y + 1) * stride])
        color_type = 2  # RGB
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, color_type, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


if __name__ == "__main__":
    transparent = "--transparent" in sys.argv[3:]
    args = [a for a in sys.argv[1:] if a != "--transparent"]
    if len(args) != 2:
        sys.exit("usage: ppm2png.py in.ppm out.png [--transparent]")
    w, h, rgb = read_ppm(args[0])
    write_png(args[1], w, h, rgb, transparent)
    print(f"{sys.argv[1]} -> {sys.argv[2]} ({w}x{h})")
