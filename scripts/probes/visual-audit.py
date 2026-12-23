#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Numbers and sheets from the pictures of visual-audit-probe.

  visual-audit.py frame DIR NAME...      edges, shadow, corner and caption of a NAME-w / NAME-b pair (probe.log gives the places)
  visual-audit.py sheet OUT.png SCALE X,Y,W,H LABEL=FILE...   crops of several pictures beside each other
  visual-audit.py film FILE.film [EVERY OUT.png [COLS SCALE]]  boxes of change per frame, and a sheet of the frames
Needs Pillow and numpy.
"""
import os
import re
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw


def load(path):
    for p in (path, path + '.bmp', path + '.png'):
        if os.path.isfile(p):
            return np.asarray(Image.open(p).convert('RGB')).astype(int)
    raise SystemExit(f'no picture {path}')


def windows(directory):
    found = {}
    for line in open(os.path.join(directory, 'probe.log'), errors='replace'):
        m = re.match(r'WIN (\S+) win=(\S+) client=(\S+) efb=(\w+):(\S+) btn=(\w+):(\S+) fg=(\d) dpi=(\d+)', line)
        if m:
            box = lambda s: tuple(int(v) for v in s.split(','))
            found[m[1]] = {'win': box(m[2]), 'client': box(m[3]), 'efb': box(m[5]), 'btn': box(m[7]), 'fg': m[8], 'dpi': int(m[9])}
    return found


def frame(directory, names):
    wins = windows(directory)
    for name in names:
        info = wins[name]
        w, b = load(os.path.join(directory, name + '-w')), load(os.path.join(directory, name + '-b'))
        alpha = 255 - (w - b).mean(axis=2)
        l, t, r, bt = info['win']
        if info['efb'][2] > info['efb'][0]:
            l, t, r, bt = info['efb']
        cx, cy = (l + r) // 2, (t + bt) // 2
        fmt = lambda v: ' '.join(str(int(round(x))) for x in v)
        print(f"== {name} win {info['win']} client {info['client']} visible {info['efb']} buttons {info['btn']} fg {info['fg']}")
        opaque = lambda line: next((i for i, a in enumerate(line) if a > 250), -1)
        # the first opaque pixel from outside, at the quarter points
        qy, qx = t + (bt - t) * 3 // 4, l + (r - l) // 4
        el, er = opaque(alpha[qy]), alpha.shape[1] - 1 - opaque(alpha[qy][::-1])
        et, eb = opaque(alpha[:, qx]), alpha.shape[0] - 1 - opaque(alpha[:, qx][::-1])
        print(f'  opaque box {el},{et},{er + 1},{eb + 1}')
        if el < 0 or et < 0:
            continue
        print(f'  shadow alpha outside, 1 px on: left {fmt(alpha[qy, max(el - 40, 0):el][::-1])}')
        print(f'                                right {fmt(alpha[qy, er + 1:er + 41])}')
        print(f'                                  top {fmt(alpha[max(et - 40, 0):et, qx][::-1])}')
        print(f'                               bottom {fmt(alpha[eb + 1:eb + 41, qx])}')
        print('  border colours inwards, over white: left', [tuple(map(int, p)) for p in w[qy, el:el + 3]], 'right', [tuple(map(int, p)) for p in w[qy, er - 2:er + 1][::-1]])
        print('                                       top', [tuple(map(int, p)) for p in w[et:et + 3, qx]], 'bottom', [tuple(map(int, p)) for p in w[eb - 2:eb + 1, qx][::-1]])
        print('  corner alpha (top left, 10 rows x 10):')
        for y in range(et, et + 10):
            print('   ', ' '.join(f'{int(a):3d}' for a in alpha[y, el:el + 10]))
        cap = w[et + 3:info['client'][1], (el + er) // 2 + 20]
        if len(cap):
            print('  caption column at the middle:', [tuple(map(int, p)) for p in cap[::max(1, len(cap) // 5)]])


def sheet(args):
    out, scale, crop, items = args[0], int(args[1]), args[2], args[3:]
    x, y, w, h = (int(v) for v in crop.split(','))
    pics = []
    for item in items:
        label, path = item.split('=', 1)
        im = Image.fromarray(load(path).astype('uint8'))
        cw, ch = w or im.width - x, h or im.height - y
        pics.append((label, im.crop((x, y, x + cw, y + ch)).resize((cw * scale, ch * scale), Image.NEAREST)))
    width = sum(p.width + 8 for _, p in pics)
    height = max(p.height for _, p in pics) + 18
    res = Image.new('RGB', (width, height), (255, 255, 0))
    draw, px = ImageDraw.Draw(res), 0
    for label, p in pics:
        draw.text((px + 2, 3), label, fill=(0, 0, 0))
        res.paste(p, (px, 18))
        px += p.width + 8
    res.save(out)
    print(out, res.size)


def film(args):
    data = open(args[0], 'rb').read()
    w, h, n = struct.unpack_from('<iii', data)
    times = struct.unpack_from(f'<{n}d', data, 12)
    pics = np.frombuffer(data, dtype=np.uint8, offset=12 + 8 * n, count=n * w * h * 4).reshape(n, h, w, 4)[..., 2::-1].astype(int)
    prev = None
    for i in range(n):
        diff = np.abs(pics[i] - pics[0]).max(axis=2) > 6
        ys, xs = np.nonzero(diff)
        step = 0 if prev is None else np.abs(pics[i] - prev).mean()
        box = (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1) if len(xs) else None
        if prev is None or step > 0.002:
            print(f'{i:3d} {times[i]:7.1f} ms change from first {tuple(int(v) for v in box) if box else None}, step {step:.3f}, mean {pics[i].mean():.2f}')
        prev = pics[i]
    if len(args) > 2:
        every, cols, scale = args[1], int(args[3]) if len(args) > 3 else 6, float(args[4]) if len(args) > 4 else 0.33
        picks = [int(v) for v in every.split(',')] if ',' in every else list(range(0, n, int(every)))
        tw, th = int(w * scale), int(h * scale)
        res = Image.new('RGB', (cols * (tw + 4), (len(picks) + cols - 1) // cols * (th + 14)), (255, 255, 0))
        draw = ImageDraw.Draw(res)
        for k, i in enumerate(p for p in picks if p < n):
            x, y = k % cols * (tw + 4), k // cols * (th + 14)
            res.paste(Image.fromarray(pics[i].astype('uint8')).resize((tw, th), Image.LANCZOS), (x, y + 12))
            draw.text((x + 2, y), f'{times[i]:.0f} ms', fill=(0, 0, 0))
        res.save(args[2])
        print(args[2], res.size)


if __name__ == '__main__':
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    if sys.argv[1] == 'frame':
        frame(sys.argv[2], sys.argv[3:])
    elif sys.argv[1] == 'sheet':
        sheet(sys.argv[2:])
    elif sys.argv[1] == 'film':
        film(sys.argv[2:])
