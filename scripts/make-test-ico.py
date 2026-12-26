#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Generate simple 32x32 32-bpp BGRA .ico files with distinct solid colors."""
import struct
import sys


def make_ico(path, r, g, b, border_r=0, border_g=0, border_b=0):
    w, h = 32, 32
    pixels = bytearray()
    for y in range(h):
        for x in range(w):
            if x < 2 or x >= w - 2 or y < 2 or y >= h - 2:
                pixels.extend((border_b, border_g, border_r, 255))
            elif (x + y) % 8 == 0:
                pixels.extend((min(255, b + 40), min(255, g + 40), min(255, r + 40), 255))
            else:
                pixels.extend((b, g, r, 255))
    # 1-bpp AND mask, rows padded to 4 bytes
    and_mask = bytes((w // 8) * h)
    # BITMAPINFOHEADER: biHeight is 2*h for XOR+AND in .ico
    bih = struct.pack("<IIIHHIIIIII", 40, w, h * 2, 1, 32, 0, len(pixels) + len(and_mask), 0, 0, 0, 0)
    img_data = bih + bytes(pixels) + and_mask
    # ICONDIR + ICONDIRENTRY
    header = struct.pack("<HHH", 0, 1, 1)
    entry = struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(img_data), 6 + 16)
    with open(path, "wb") as fp:
        fp.write(header + entry + img_data)


if __name__ == "__main__":
    if len(sys.argv) < 5:
        sys.exit(2)
    make_ico(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]))
