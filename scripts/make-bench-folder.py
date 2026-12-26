#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Populate a benchmark folder with 1800 .txt files and 200 .exe files with unique icons."""
import os
import sys


def main():
    if len(sys.argv) < 3:
        sys.exit(2)
    template_exe = sys.argv[1]
    out_dir = sys.argv[2]
    with open(template_exe, "rb") as fp:
        base_data = fp.read()

    # Locate the 32x32 BGRA pixel pattern (b=30, g=20, r=10, a=255) written by make-test-ico.py
    needle = bytes((30, 20, 10, 255)) * 4
    pos = base_data.find(needle)
    if pos < 0:
        sys.exit("could not locate icon pixels in template exe")

    for i in range(1800):
        with open(os.path.join(out_dir, f"doc_{i:04d}.txt"), "wb") as fp:
            fp.write(b"x\n")

    for i in range(200):
        buf = bytearray(base_data)
        r = (i * 17) & 255
        g = (i * 53 + 40) & 255
        b = (i * 97 + 80) & 255
        for p in range(4):
            buf[pos + p * 4] = b
            buf[pos + p * 4 + 1] = g
            buf[pos + p * 4 + 2] = r
            buf[pos + p * 4 + 3] = 255
        with open(os.path.join(out_dir, f"app_{i:03d}.exe"), "wb") as fp:
            fp.write(buf)


if __name__ == "__main__":
    main()
