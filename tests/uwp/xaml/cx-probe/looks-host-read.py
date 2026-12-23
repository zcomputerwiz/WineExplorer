#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Numbers from the pictures of looks-host.c: each acrylic patch's mean colour, spread across the stripes and noise.

usage: looks-host-read.py RECORDING LOG [PICTUREDIR]

The content's place in the picture comes from the patches' surroundings: the grey area's left edge is at x 320 of the
content, its top at y 0. Needs numpy; Pillow for the pictures.
"""
import re
import struct
import sys

import numpy as np

data = open(sys.argv[1], 'rb').read()
assert data[:8] == b'LOOKSHST'
places = {}
for l in open(sys.argv[2], encoding='utf-8-sig', errors='replace'):
    m = re.match(r'looks place (\S+) (-?[\d.]+),(-?[\d.]+) size ([\d.]+)x([\d.]+)\s*$', l)
    if m:
        places[m.group(1)] = tuple(map(float, m.groups()[1:]))
at = 8
while at < len(data):
    name, w, h = struct.unpack_from('<16sii', data, at)
    name = name.rstrip(b'\0').decode()
    at += 24
    a = np.frombuffer(data, '<u4', w * h, at).reshape(h, w)
    at += 4 * w * h
    p = np.stack([(a >> 16) & 255, (a >> 8) & 255, a & 255], -1).astype(np.int16)
    grey = np.abs(p - 128).max(axis=2) <= 1
    ox = int(np.nonzero(grey[h - 60])[0][0]) - 320
    oy = int(np.nonzero(grey[:, w - 60])[0][0])
    print('%s: content at %d,%d in %dx%d' % (name, ox, oy, w, h))
    if len(sys.argv) > 3:
        from PIL import Image
        Image.fromarray(p.astype(np.uint8)).save('%s/%s.png' % (sys.argv[3], name.replace(' ', '-')))
    for patch in ('backdrop-half', 'backdrop-none', 'backdrop-full', 'host-half', 'system-element'):
        x, y, pw, ph = (int(v) for v in places[patch])
        b = p[y + oy + 20:y + oy + ph - 20, x + ox:x + ox + pw]
        cols = b.mean(axis=0)
        noise = (b[:, 60:180] - cols[60:180]).std(axis=(0, 1))
        print('  %-14s mean %s, columns 60 to 180: %s to %s, noise sigma %s' % (
            patch, tuple(int(round(v)) for v in b[:, 60:180].mean(axis=(0, 1))), tuple(int(round(v)) for v in cols[60:180].min(axis=0)),
            tuple(int(round(v)) for v in cols[60:180].max(axis=0)), ' '.join('%.1f' % v for v in noise)))
