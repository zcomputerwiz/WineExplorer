#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""sheet.py OUT.png: the drafts of the Start mark at the sizes and on the colours they are needed for. Needs rsvg-convert and Pillow."""

import io
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
SIZES = (16, 24, 32, 36, 48, 96)
GROUNDS = (("light bar", "#eeeeee"), ("dark bar", "#1c1c1c"), ("Welcome screen", "#5a7edc"), ("Turn Off dialog", "#0034a6"))
DRAFTS = ("glass", "grapes", "boat")
WIDTH, HEIGHT, LEFT, TOP = 350, 126, 70, 24


def mark(name, size):
    data = subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size), str(HERE / f"{name}.svg")], check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(data)).convert("RGBA")


sheet = Image.new("RGB", (LEFT + WIDTH * len(GROUNDS), TOP + HEIGHT * len(DRAFTS)), "#ffffff")
draw = ImageDraw.Draw(sheet)
for column, (title, colour) in enumerate(GROUNDS):
    draw.text((LEFT + column * WIDTH + 8, 6), f"{title} {colour}", fill="#000000")
    for row, name in enumerate(DRAFTS):
        x, y = LEFT + column * WIDTH, TOP + row * HEIGHT
        draw.rectangle((x, y, x + WIDTH - 1, y + HEIGHT - 1), fill=colour)
        draw.text((8, y + HEIGHT // 2 - 6), f"{row + 1} {name}", fill="#000000")
        x += 14
        for size in SIZES:
            picture = mark(name, size)
            sheet.paste(picture, (x, y + (HEIGHT - size) // 2), picture)
            x += size + 14
sheet.save(sys.argv[1])
