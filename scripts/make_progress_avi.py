#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Draw the clips above the bar of the progress window (OS-214): a sheet that flies from one folder to another, and into the Recycle Bin.

  make_progress_avi.py [WINE]     writes filecopy.avi and filedelete.avi into WINE/dlls/shell32/resources (default: ../wine)

The drawing is ours; the folders, the sheet and the bin in it are Wine's icons of the same folder (LGPL-2.1-or-later). The Animate control
takes the colour of the first pixel for transparent, and plays 8 bit run-length encoded AVI files without sound."""
import math, os, struct, sys
from PIL import Image

WIDTH, HEIGHT, FRAMES, RATE = 272, 50, 24, 12
KEY = (255, 0, 255)


def icon(folder, name, size):
    # a size may be there in fewer colours too
    return Image.open(os.path.join(folder, name + ".ico")).ico.getimage((size, size), 32).convert("RGBA")


def draw(folder, target):
    source, sheet = icon(folder, "folder_open", 48), icon(folder, "document", 32)
    target = icon(folder, target, 48)
    left, right, frames = 12, WIDTH - 60, []
    for n in range(FRAMES):
        frame = Image.new("RGBA", (WIDTH, HEIGHT))
        frame.alpha_composite(source, (left, 1))
        frame.alpha_composite(target, (right, 1))
        for start in (0, .5):   # one sheet leaves when the other is half way
            at = (n / FRAMES + start) % 1
            size = round(32 * min(1, 6 * at, 6 * (1 - at)))   # it comes out of the folder and goes into the other
            if size < 6: continue
            x = left + 24 + (right - left) * at
            y = 30 - 14 * math.sin(math.pi * at)
            small = sheet.resize((size, size), Image.LANCZOS)
            frame.alpha_composite(small, (round(x - size / 2), max(0, round(y - size / 2))))
        frames.append(frame)
    return frames


def to_palette(frames):
    """Rows of indices from the bottom up, and the palette; index 0 is the transparent colour."""
    sheet = Image.new("RGB", (WIDTH, HEIGHT * len(frames)))
    for n, frame in enumerate(frames): sheet.paste(frame.convert("RGB"), (0, n * HEIGHT))
    small = sheet.quantize(255, dither=Image.Dither.NONE)
    colours = (small.getpalette() + [0] * 768)[:765]
    data = []
    for n, frame in enumerate(frames):
        pixels = small.crop((0, n * HEIGHT, WIDTH, (n + 1) * HEIGHT)).tobytes()
        alpha = frame.getchannel("A").tobytes()
        flat = bytes(p + 1 if a >= 128 else 0 for p, a in zip(pixels, alpha))
        data.append([flat[y * WIDTH:(y + 1) * WIDTH] for y in reversed(range(HEIGHT))])
    return data, list(KEY) + colours


def encode(rows):
    """Windows' RLE8: pairs of count and index, 0 and a count for pixels as they are."""
    out = bytearray()
    for row in rows:
        x = 0
        while x < len(row):
            run = 1
            while x + run < len(row) and run < 255 and row[x + run] == row[x]: run += 1
            if run > 2:
                out += bytes((run, row[x])); x += run
                continue
            end = x
            while end < len(row) and end - x < 254 and not (end + 2 < len(row) and row[end] == row[end + 1] == row[end + 2]): end += 1
            count = end - x
            if count < 3:
                for p in row[x:end]: out += bytes((1, p))
            else: out += bytes((0, count)) + row[x:end] + bytes(count & 1)
            x = end
        out += b"\0\0"
    return bytes(out + b"\0\1")


def chunk(name, data):
    return name + struct.pack("<I", len(data)) + data + bytes(len(data) & 1)


def avi(rows, palette):
    frames = [encode(r) for r in rows]
    largest = max(map(len, frames))
    main = struct.pack("<14I", 1000000 // RATE, largest * RATE, 0, 0x10, len(frames), 0, 1, largest, WIDTH, HEIGHT, 0, 0, 0, 0)
    stream = struct.pack("<4s4sIHHIIIIIIII4h", b"vids", b"mrle", 0, 0, 0, 0, 1, RATE, 0, len(frames), largest, 0xffffffff, 0, 0, 0, WIDTH, HEIGHT)
    header = struct.pack("<IiiHHIIiiII", 40, WIDTH, HEIGHT, 1, 8, 1, WIDTH * HEIGHT, 0, 0, 256, 0)
    header += b"".join(bytes((palette[i + 2], palette[i + 1], palette[i], 0)) for i in range(0, 768, 3))
    index, movie = b"", b"movi"
    for data in frames:
        index += struct.pack("<4sIII", b"00db", 0x10, len(movie), len(data))
        movie += chunk(b"00db", data)
    lists = b"hdrl" + chunk(b"avih", main) + chunk(b"LIST", b"strl" + chunk(b"strh", stream) + chunk(b"strf", header))
    return chunk(b"RIFF", b"AVI " + chunk(b"LIST", lists) + chunk(b"LIST", movie) + chunk(b"idx1", index))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    folder = os.path.join(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "wine"), "dlls", "shell32", "resources")
    for name, target in (("filecopy", "folder_open"), ("filedelete", "trash_full")):
        data = avi(*to_palette(draw(folder, target)))
        with open(os.path.join(folder, name + ".avi"), "wb") as f: f.write(data)
        print("%s.avi: %d bytes" % (name, len(data)))


if __name__ == "__main__":
    main()
