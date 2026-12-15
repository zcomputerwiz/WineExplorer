# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# island-probe-cases.py RUNDIR z|owned: the checker of island-probe-cases.sh, on the frames (z0..z3.ppm) the runner
# grabbed. z: the colour at the islands' centre after each step against the Win32 order in /tmp/ibz.log. owned: the
# owner's box from its editor area and the magenta popups' places against the offsets the probe logged.
import sys, re
# usage: b22an.py <rundir> z|owned
R = sys.argv[1]
mode = sys.argv[2] if len(sys.argv) > 2 else 'z'

def load(n):
    d = open('%s/z%d.ppm' % (R, n), 'rb').read()
    head = d.split(b'\n', 3)
    w, h = map(int, head[1].split())
    return w, h, head[3]

def at(px, w, x, y):
    i = (y * w + x) * 3
    return px[i], px[i + 1], px[i + 2]

if mode == 'z':
    names = {(255, 0, 0): 'red', (0, 255, 0): 'green', (0, 0, 255): 'blue', (255, 255, 0): 'yellow', (0, 255, 255): 'cyan'}
    col = {'a': 'red', 'b': 'green', 'c': 'blue', 'd': 'yellow', 'e': 'cyan'}
    exp = []
    for line in open('/tmp/ibz.log'):
        if line.startswith('z-order:'):
            exp.append(next(col[m] for m in re.findall(r'\b([a-eo])\(', line) if m in col))
    w, h, px = load(0)
    xs = []; ys = []
    for y in range(0, h, 2):
        for x in range(0, w, 2):
            if at(px, w, x, y) in names:
                xs.append(x); ys.append(y)
    if not xs:
        print("no island in frame 0"); sys.exit()
    cx = (min(xs) + max(xs)) // 2; cy = (min(ys) + max(ys)) // 2
    res = []
    for n in range(4):
        w, h, px = load(n)
        res.append(names.get(at(px, w, cx, cy), str(at(px, w, cx, cy))))
    print("top after steps 0..3:", res, "Win32 z-order says", exp, "PASS" if res == exp else "FAIL")
    sys.exit()

# owned: the owner's outer box from its editor area (light grey, 0xf9 at 100%, about 0xf5 at 150%), then each popup
w, h, px = load(0)
bg = at(px, w, 3, 3)
magenta = (255, 0, 255)
def mag(p): return p[0] >= 235 and p[1] <= 25 and p[2] >= 235
def editor(p): return p[0] == p[1] == p[2] and 240 <= p[0] <= 252
colc = {}; rowc = {}; rows = {}
for y in range(h):
    base = y * w * 3
    for x in range(w):
        p = (px[base + 3 * x], px[base + 3 * x + 1], px[base + 3 * x + 2])
        if mag(p): rows.setdefault(y, []).append(x)
        elif editor(p):
            colc[x] = colc.get(x, 0) + 1; rowc[y] = rowc.get(y, 0) + 1
def run(v):
    v = sorted(v); out = [v[0]]
    for t in v[1:]:
        if t - out[-1] > 3: break
        out.append(t)
    return out
cx = [x for x in colc if colc[x] > 300]; cy = [y for y in rowc if rowc[y] > 600]
if cx: cx = run(cx)
if cy: cy = run(cy)
if not cx or not cy:
    print("no owner editor found"); sys.exit()
fx0, fx1, fy0, fy1 = min(cx), max(cx), min(cy), max(cy)
xm = (fx0 + fx1) // 2; ym = (fy0 + fy1) // 2
# scan out from the editor to the desktop colour, along its middle row and column
x = fx0
while x > 0 and at(px, w, x - 1, ym) != bg: x -= 1
ox0 = x
x = fx1
while x < w - 1 and at(px, w, x + 1, ym) != bg: x += 1
ox1 = x
y = fy0
while y > 0 and at(px, w, xm, y - 1) != bg: y -= 1
oy0 = y
y = fy1
while y < h - 1 and at(px, w, xm, y + 1) != bg: y += 1
oy1 = y
ys = sorted(rows)
bands = []
for y in ys:
    if bands and y - bands[-1][-1] <= 3: bands[-1].append(y)
    else: bands.append([y])
comps = []
for b in bands:
    xs = sorted(set(x for y in b for x in rows[y]))
    cl = [[xs[0]]]
    for x in xs[1:]:
        if x - cl[-1][-1] <= 3: cl[-1].append(x)
        else: cl.append([x])
    for c in cl: comps.append((c[0], b[0], c[-1], b[-1]))
comps.sort(key=lambda c: (c[1], c[0]))
print("frame %dx%d editor %d,%d-%d,%d owner outer box %d,%d-%d,%d (%dx%d)" % (w, h, fx0, fy0, fx1, fy1, ox0, oy0, ox1, oy1, ox1 - ox0 + 1, oy1 - oy0 + 1))
owned = []; flush = []
for line in open('/tmp/ibz.log'):
    m = re.match(r'owned (\d+) (-?\d+) (-?\d+)', line)
    if m: owned.append(tuple(map(int, m.groups())))
    m = re.match(r'flush (\w+) (-?\d+) (-?\d+) (\d+) (\d+)', line)
    if m: flush.append(m.groups())
six = [c for c in comps if ox0 <= c[0] <= ox0 + 200][:6]
if owned:
    print("owned popups found", len(six), "of", len(owned))
    res = []
    for (k, dx, dy), c in zip(owned, six):
        ex = (c[0] - ox0) - dx; ey = (c[1] - oy0) - dy
        res.append((ex, ey))
        print("  k=%d wine offset (%d,%d) observed (%d,%d) error (%+d,%+d) physical px" % (k, dx, dy, c[0] - ox0, c[1] - oy0, ex, ey))
    if res:
        mx = sorted(r[0] for r in res); my = sorted(r[1] for r in res)
        print("OWNED spread of the errors: x %d..%d, y %d..%d physical px (a 1 px logical shift at 150%% is 1.5; the owner's own origin cancels in the spread)" % (mx[0], mx[-1], my[0], my[-1]))
if flush and comps:
    right = max(comps, key=lambda c: c[0]); bottom = max(comps, key=lambda c: c[1])
    print("FLUSH owner size %s wine, observed %dx%d; right popup left x=%d, owner right edge x=%d (gap %+d px); bottom popup top y=%d, owner bottom edge y=%d (gap %+d px)" % (
          flush[0][3:5], ox1 - ox0 + 1, oy1 - oy0 + 1, right[0], ox1 + 1, right[0] - (ox1 + 1), bottom[1], oy1 + 1, bottom[1] - (oy1 + 1)))
