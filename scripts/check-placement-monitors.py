#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""check-placement-monitors.py LOG...: the answers in logs of placement-monitors-probe.exe against the rule of Windows (B385):
a placement is in screen coordinates, less what is taken from the left and top of the monitor that the normal rectangle is on
(rcWork - rcMonitor); a tool window's is not changed. Setting one is the reverse, with the monitor of the rectangle as given.
The rule was measured on Windows 11 with two monitors (docs/WINDOWS_MONITOR_DPI.md, fourth series)."""
import re, sys

def rect(text): return tuple(int(v) for v in re.fullmatch(r"(-?\d+),(-?\d+)-(-?\d+),(-?\d+)", text).groups())
def overlap(a, b): return max(0, min(a[2], b[2]) - max(a[0], b[0])) * max(0, min(a[3], b[3]) - max(a[1], b[1]))

bad = 0
for log in sys.argv[1:]:
    lines = [l.rstrip("\r\n") for l in open(log, errors="replace")]
    monitors, count, fails = [], 0, []
    def offset(r):
        best = max(monitors, key=lambda m: overlap(m[0], r))
        return (best[1][0] - best[0][0], best[1][1] - best[0][1]) if overlap(best[0], r) else None
    def move(r, o, sign): return (r[0] + sign * o[0], r[1] + sign * o[1], r[2] + sign * o[0], r[3] + sign * o[1])
    def check(what, got, want):
        global bad
        count_up(); ok = got == want
        if not ok: bad = 1; fails.append(f"{what}: {got}, expected {want}")
    def count_up():
        global total
        total += 1
    total = 0
    if not lines or lines[-1] != "done": bad = 1; print(f"FAIL {log}: the log does not end"); continue
    shown = [(rect(m[1]), rect(m[2])) for l in lines if (m := re.match(r"monitor \d+: (\S+) work (\S+)", l))]
    for b in lines[0].split(" ", 1)[1].replace("-", ""):   # the bars it asked for are there, or the run says nothing
        mon, work = shown[b in "sS"]
        check(f"bar {b}: the work area {work} begins", (work[0] - mon[0]) if b in "ps" else (work[1] - mon[1]), 50 if b in "ps" else 40)
    for i, l in enumerate(lines):
        if m := re.match(r"monitor \d+: (\S+) work (\S+)", l): monitors.append((rect(m[1]), rect(m[2])))
        elif m := re.match(r"wrote monitor (\d+), (.*), at (-?\d+),(-?\d+) of it", l):
            mon = monitors[int(m[1])][0]; x, y = mon[0] + int(m[3]), mon[1] + int(m[4]); place = (x, y, x + 400, y + 300)
            tool = "tool" in m[2]; o = (0, 0) if tool else offset(place)
            p = re.match(r"  first: show \d+ flags \w+ normal (\S+) min (\S+) max (\S+), window (\S+)", lines[i + 1])
            check(f"{l}: the normal place", rect(p[1]), move(place, o, -1))
            if "minimized" in m[2]: check(f"{l}: the minimized place", p[2], f"{-32000 - o[0]},{-32000 - o[1]}")
            # a second window goes to the same monitor, unless the place as it is written is another one's
            written = move(place, o, -1)
            if tool or offset(written) == o:
                block = []
                for k in lines[i + 2:]:
                    if not k.startswith("  "): break
                    block.append(k)
                differs = [k.strip() for k in block if k.startswith("  differs")]
                check(f"{l}: a second window with it", differs, [])
                for k in block:   # a minimized window that comes back maximized does so on its own monitor (BINT-115)
                    if p := re.match(r"  read, restored once: .*, window (\S+)", k):
                        r = rect(p[1]); check(f"{l}: restored to maximized on", max(monitors, key=lambda m: overlap(m[0], r))[0], mon)
        elif m := re.match(r"without the bars, (monitor \d+): work (\S+), at the start (\S+)", l): check(f"the bars are gone, {m[1]}", m[2], m[3])
        elif m := re.match(r"set (.*): normal (\S+), show (\d+)", l):
            given = rect(m[2]); o = offset(given); p = re.match(r"  is: show \d+ flags \w+ normal (\S+) .*, window (\S+)", lines[i + 1])
            if o and m[3] == "1": check(l, rect(p[2]), move(given, o, 1))
    print(f"{'FAIL' if fails else 'PASS'} {log.split('/')[-1]}: {total} checks, {len(monitors)} monitors, {lines[0]}" +
          (", room by the program" if any("no room" in l for l in lines) else ""))
    for f in fails[:12]: print("   ", f)
sys.exit(bad)
