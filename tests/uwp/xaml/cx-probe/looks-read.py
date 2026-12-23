#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Reads a recording of looks-rec.c together with cx-probe's log of the looks session and prints numbers.

usage: looks-read.py RECORDING[.xz|.zip] LOG [PICTUREDIR]

For each opening and closing: the time from the call to the first and to the last changed picture, how many pictures
differ, and where. For the shadow: how far around the popup's own rectangle the settled picture differs from the one
before it opened, and by how much at most. For the acrylic patches: the mean colour, the spread over the stripes behind
(0: nothing of them shows) and the spread within a stripe (noise), active and inactive. Needs numpy; Pillow for pictures.
"""
import lzma
import re
import struct
import sys
import zipfile

import numpy as np


def pictures(path):
    if path.endswith('.zip'):
        data = zipfile.ZipFile(path).read('looks.bin')
    else:
        data = (lzma.open if path.endswith('.xz') else open)(path, 'rb').read()
    assert data[:8] == b'LOOKSREC'
    at, last = 8, None
    while at < len(data):
        t, x, y, w, h, n = struct.unpack_from('<d4iI', data, at)
        at += 28
        packed = np.frombuffer(data, '<u4', n, at)
        at += 4 * n
        px = np.zeros(w * h, '<u4') if last is None else last.copy()
        i = o = 0
        while o < n:
            equal, new = int(packed[o]), int(packed[o + 1])
            i += equal
            px[i:i + new] = packed[o + 2:o + 2 + new]
            i += new
            o += 2 + new
        last = px
        a = px.reshape(h, w)
        yield t, np.stack([(a >> 16) & 255, (a >> 8) & 255, a & 255], -1).astype(np.int16)


def box(mask):
    ys, xs = np.nonzero(mask)
    return (int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1) if len(xs) else None


log = [l.rstrip('\r\n') for l in open(sys.argv[2], encoding='utf-8-sig', errors='replace') if l.startswith('looks')]
shots = list(pictures(sys.argv[1]))
print(len(shots), 'pictures')
events = [(float(m.group(2)), m.group(1)) for m in (re.match(r'looks (.*) at ([\d.]+)$', l) for l in log) if m]
places = {}
for l in log:
    m = re.match(r'looks place (\S+) (?:(\S+) )?(-?[\d.]+),(-?[\d.]+) size ([\d.]+)x([\d.]+)(.*)$', l)
    if m:
        places.setdefault(m.group(1), []).append((m.group(2), *map(float, m.groups()[2:6]), m.group(7)))
print(next(l for l in log if 'animations' in l))

# the content's place in the picture: the first black stripe's top left, from the picture itself
first = shots[0][1]
ox, oy = 0, 0
b = re.search(r'bounds (-?\d+),(-?\d+) (\d+)x(\d+)', next(l for l in log if 'bounds' in l))
h, w = first.shape[:2]
stripes = (first[:, 40:80].min(axis=(1, 2)) > 250) & (first[:, 0:20].max(axis=(1, 2)) < 5)
for dx in range(0, 12):
    col = first[h // 2 + 220:h // 2 + 280 if h > 560 else h, dx]
    if len(col) and col.max() < 5 and first[h - 20, min(dx + 45, w - 1)].min() > 250:
        ox = dx
        break
grey = np.nonzero((np.abs(first[:, min(w - 60, ox + 900)] - 128).max(axis=1) <= 1))[0]
oy = int(grey[0]) if len(grey) else 0
print('content at', ox, oy, 'in a picture of', w, h)


def at(t):
    """the picture on the screen at time t"""
    r = shots[0][1]
    for s, p in shots:
        if s > t:
            break
        r = p
    return r


for i, (t, what) in enumerate(events):
    m = re.match(r'(\w+) (open|close)$', what)
    if not m:
        continue
    end = next(s for s, w2 in events[i + 1:] if re.match(r'\w+ (open|close|)$', w2) or w2 in ('inactive', 'exit'))
    changed = [(s, p) for s, p in shots if t <= s < end]
    before, after = at(t), at(end - 1)
    diff = np.abs(after - before).max(axis=2)
    where = box(diff > 0)
    line = '%-8s %-5s' % (m.group(1), m.group(2))
    if changed:
        line += ' first %4.0f ms, last %4.0f ms, %2d pictures' % (changed[0][0] - t, changed[-1][0] - t, len(changed))
    else:
        line += ' no change'
    if where:
        line += ', area %s' % (tuple(v - o for v, o in zip(where, (ox, oy, ox, oy))),)
    print(line)
    if m.group(2) == 'open' and where and m.group(1) in places:
        kind, x, y, pw, ph, more = places[m.group(1)][-1]   # the combo box itself has the same name, and comes first
        x0, y0, x1, y1 = (int(round(v)) for v in (x + ox, y + oy, x + ox + pw, y + oy + ph))
        out = diff.copy()
        out[max(y0, 0):y1, max(x0, 0):x1] = 0
        far = box(out > 0)
        print('           %s %.0fx%.0f at %.0f,%.0f%s; outside it: %s' % (
            kind, pw, ph, x, y, more, 'nothing' if not far else 'left %d, top %d, right %d, bottom %d px, at most %d of 255' % (
                max(0, x0 - far[0]), max(0, y0 - far[1]), max(0, far[2] - x1), max(0, far[3] - y1), int(out.max()))))
    if len(sys.argv) > 3:
        from PIL import Image
        Image.fromarray(after.astype(np.uint8)).save('%s/%02d-%s-%s.png' % (sys.argv[3], i, m.group(1), m.group(2)))

ready = next(t for t, w2 in events if w2 == 'ready')
away = [t for t, w2 in events if w2 == 'window deactivated']
for name, t in [('active', ready)] + [('inactive', away[-1] + 1500)] * bool(away):
    p = at(t)
    for patch in ('backdrop-half', 'backdrop-none', 'backdrop-full', 'host-half', 'system-element'):
        if patch not in places:
            continue
        _, x, y, pw, ph, _ = places[patch][0]
        a = p[int(y + oy) + 4:int(y + oy + ph) - 4, int(x + ox):int(x + ox + pw)]
        cols = a.mean(axis=0)
        inside = a[:, 10:30].astype(float)
        print('%-8s %-14s mean %s, across the stripes %d to %d, within one %d' % (
            name, patch, tuple(int(round(v)) for v in a.mean(axis=(0, 1))), int(cols.min()), int(cols.max()),
            int((inside.max(axis=(0, 1)) - inside.min(axis=(0, 1))).max())))
