#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Measure presented desktop icon cells from X11, independently of Explorer."""

import os
import pathlib
import sys
import time

from PIL import Image, ImageChops, ImageGrab


COUNT = 60
# Fresh default profile: Documents, Computer, Network, Recycle Bin and IE.
NAMESPACE_ICONS = 5
CELL = 81


def fixture(directory):
    for i in range(COUNT):
        (directory / f"Sample{i:02}.txt").write_text(f"Desktop test file {i}\n")
    cool(directory)


def cool(directory):
    for path in directory.glob("Sample*.txt"):
        with path.open("rb") as stream:
            os.fsync(stream.fileno())
            os.posix_fadvise(stream.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)


def cells(image):
    # Compare both icon AND label pixels. A swap also changes the cell
    # signature, even when both files have the same generic icon.
    bottom = (image.height - 44) // CELL * CELL
    right = (image.width // CELL - 1) * CELL
    background = Image.new("RGB", (right, bottom), image.getpixel((image.width - 1, 0)))
    content = ImageChops.difference(image.crop((0, 0, right, bottom)), background)
    return {(x, y): cell.tobytes()
            for y in range(0, bottom, CELL)
            for x in range(0, right, CELL)
            if (cell := content.crop((x, y, x + CELL, y + CELL))).getbbox()}


def watch(run):
    reference = None
    previous = None
    start = None
    drops = moves = 0
    counts = set()
    (run / "observer-ready").touch()
    deadline = time.monotonic() + 40
    while time.monotonic() < deadline:
        before = time.monotonic_ns()
        image = ImageGrab.grab(xdisplay=os.environ["DISPLAY"])
        frame = cells(image)
        after = time.monotonic_ns()
        if start is None and (run / "launch-ns").exists():
            start = int((run / "launch-ns").read_text())
        if start is not None and before >= start:
            if reference is None and len(frame) == COUNT + NAMESPACE_ICONS:
                reference = frame
                print(f"logon: all {COUNT} icons at {(after-start)/1e6:.1f} ms "
                      f"(preceding frame {(previous-start)/1e6 if previous else -1:.1f} ms; "
                      f"earlier cell counts {sorted(counts)})", flush=True)
                (run / "icons-ready").touch()
            elif reference is not None:
                drops += len(frame) < len(reference)
                moves += len(frame) >= len(reference) and frame != reference
                if (run / "visual-done").exists():
                    print(f"refresh: {drops} frames missing icons; {moves} frames with different icon cells")
                    return 1 if drops or moves else 0
            else:
                counts.add(len(frame))
        previous = after
        time.sleep(0.01)
    image.save(run / "visual-timeout.png")
    print(f"FAIL visual timeout, saw {len(frame)} of {COUNT + NAMESPACE_ICONS} icon cells", flush=True)
    return 1


if __name__ == "__main__":
    path = pathlib.Path(sys.argv[2])
    if sys.argv[1] == "fixture":
        fixture(path)
    elif sys.argv[1] == "cool":
        cool(path)
    elif sys.argv[1] == "watch":
        sys.exit(watch(path))
    elif sys.argv[1] == "shot":
        ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(path)
    elif sys.argv[1] == "stamp":
        pending = path.with_suffix(".pending")
        pending.write_text(str(time.monotonic_ns()))
        pending.rename(path)
