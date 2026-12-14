# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Check the compositor's output while dcomp's test_surface_layer holds its frames (G4B/E, check-wayland-dcomp-layers.sh).

The scene is a 300x300 window with a 64x64 magenta swap chain at (150, 0) and a 100x100 composition surface at (0, 150).
The surface is green, red, then blue, each held for a while. In some captured frame each colour must be a block of
exactly its size (tolerance 0, every pixel and no pixel of the colour next to it) with the magenta block exactly 150 px
to the right and 150 px above it. At the end a second surface, yellow, is held beside the blue one (with a XAML-like tree
of empty layers around them): a 100x100 yellow block exactly 150 px below the magenta one, with the blue one. Last, one surface in two windows
(test_surface_two_targets): a 64x64 cyan block and, 150 px left of it and 150 px below, a yellow surface block, and the same
yellow block under a magenta one, in the same frame. Usage: check-wayland-dcomp-layers.py FRAME_DIR   (binary PPM frames from grim -t ppm)
"""
import glob
import os
import sys

MAGENTA = (255, 0, 255)
SURFACE = {'green': (0, 255, 0), 'red': (255, 0, 0), 'blue': (0, 0, 255)}
YELLOW = (255, 255, 0)
CYAN = (0, 255, 255)


def read_ppm(path):
    with open(path, 'rb') as f:
        data = f.read()
    if data[:2] != b'P6':
        raise ValueError(path + ' is not a binary PPM')
    fields, pos = [], 2
    while len(fields) < 3:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b'#':
            while data[pos:pos + 1] != b'\n':
                pos += 1
            continue
        start = pos
        while not data[pos:pos + 1].isspace():
            pos += 1
        fields.append(int(data[start:pos]))
    pos += 1
    width, height, _ = fields
    return width, height, data[pos:]


def find_blocks(width, height, pix, colour, bw, bh):
    """The (x, y) of every block of exactly bw x bh pixels of colour (nothing of the colour directly around it)."""
    run = bytes(colour) * bw
    px = bytes(colour)
    row_len = width * 3
    found = []

    def is_colour(cx, cy):
        if not (0 <= cx < width and 0 <= cy < height):
            return False
        return pix[cy * row_len + cx * 3:cy * row_len + cx * 3 + 3] == px

    for y in range(height - bh + 1):
        row = pix[y * row_len:(y + 1) * row_len]
        x = row.find(run)
        while x >= 0:
            if x % 3 == 0:
                bx = x // 3
                if (all(pix[(y + j) * row_len + bx * 3:(y + j) * row_len + (bx + bw) * 3] == run for j in range(bh))
                        and not any(is_colour(bx - 1, y + j) or is_colour(bx + bw, y + j) for j in range(bh))
                        and not any(is_colour(bx + i, y - 1) or is_colour(bx + i, y + bh) for i in range(bw))):
                    found.append((bx, y))
            x = row.find(run, x + 1)
    return found


def find_block(width, height, pix, colour, bw, bh):
    """The (x, y) of the first block of exactly bw x bh pixels of colour, or None."""
    blocks = find_blocks(width, height, pix, colour, bw, bh)
    return blocks[0] if blocks else None


def main():
    frames = sorted(glob.glob(sys.argv[1] + '/*.ppm'), key=lambda p: int(p.rsplit('/', 1)[-1][:-4]))
    seen = {}
    for path in frames:
        width, height, pix = read_ppm(path)
        magenta = find_block(width, height, pix, MAGENTA, 64, 64)
        if not magenta:
            continue
        for name, colour in SURFACE.items():
            if name in seen:
                continue
            block = find_block(width, height, pix, colour, 100, 100)
            if block == (magenta[0] - 150, magenta[1] + 150):
                seen[name] = (path.rsplit('/', 1)[-1], block)
        if 'two' not in seen and 'blue' in seen:
            blue = find_block(width, height, pix, SURFACE['blue'], 100, 100)
            yellow = find_block(width, height, pix, YELLOW, 100, 100)
            if blue == (magenta[0] - 150, magenta[1] + 150) and yellow == (magenta[0], magenta[1] + 150):
                seen['two'] = (path.rsplit('/', 1)[-1], yellow)
        if 'twowin' not in seen:
            cyan = find_block(width, height, pix, CYAN, 64, 64)
            if cyan:
                # both windows show the same yellow surface: one under cyan and one under magenta
                yellows = find_blocks(width, height, pix, YELLOW, 100, 100)
                if (cyan[0] - 150, cyan[1] + 150) in yellows and (magenta[0] - 150, magenta[1] + 150) in yellows:
                    seen['twowin'] = (path.rsplit('/', 1)[-1], yellows)
        if len(seen) == len(SURFACE) + 2:
            break
    print('frames', len(frames), 'seen', seen)
    # WEX_CHECK_STAGES=slice1: a Wine head with G4B/E slice 1 only (one composition surface per scene, no second
    # surface, no surface in two windows) has no 'two' and 'twowin' stages
    stages = [] if os.environ.get('WEX_CHECK_STAGES') == 'slice1' else ['two', 'twowin']
    missing = [n for n in list(SURFACE) + stages if n not in seen]
    if missing:
        print('DCOMP_LAYERS_FAILED missing', ' '.join(missing))
        return 1
    print('DCOMP_LAYERS_PASSED')
    return 0


if __name__ == '__main__':
    sys.exit(main())
