#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""check-material-defaults.py WEXHOST_H WEX_WINDOW_C COMPOSE_C: the compositors' own default tints equal the shared table.

The shell resolves a material's default tint (wex_material_default_tint in src/include/wexhost.h) and sends it with the
tint flag, so neither compositor reaches its own default from the shell. They keep one for a client that sets effects
without the flag (wex-window-v1.xml, set_effects); this check keeps those values equal to the table so that the two
paths cannot drift apart. It reads the source text, not a running compositor:
  wexcomp  src/protocols/wex-window.c   compute_backdrop_color, the branch without the tint flag
  X11      src/dlls/wexhost/compose.c   paint_mica and the Acrylic tint of the blur painter
Mica and Acrylic: light and dark colour exactly, alpha within one step of 255. Blur and gradient: no tint (alpha 0).

Exit status: 0 equal, 1 a default differs, 2 a usage or read error, 3 not applicable (the table is not in WEXHOST_H, or
the compositor source has no such default code; a tree from before the shared table).
"""
import re
import sys

TOL = 1.5 / 255.0   # an alpha written as 0.50 against 0x80 (50.2 %), 0.70 against 0xb3 (70.2 %)


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError as e:
        print("error: %s" % e)
        sys.exit(2)


def table(header):
    out = {}
    for kind in ("MICA", "ACRYLIC"):
        m = re.search(r"case\s+WEX_EFFECT_%s:\s*\*tint\s*=\s*dark\s*\?\s*(0x[0-9a-fA-F]{8})\s*:\s*(0x[0-9a-fA-F]{8})" % kind,
                      header)
        if not m:
            return None
        out[kind] = {"dark": int(m.group(1), 16), "light": int(m.group(2), 16)}
    return out


def argb(value):
    return (value >> 24) / 255.0, (value >> 16) & 255, (value >> 8) & 255, value & 255


def check_wexcomp(source, tbl):
    problems = []
    m = re.search(r"compute_backdrop_color\([^)]*\)\s*\{(.*?)\n\}", source, re.S)
    if not m or "EFFECT_FLAGS_TINT" not in m.group(1):
        return None
    body = m.group(1)
    for kind in ("MICA", "ACRYLIC"):
        c = re.search(r"BACKDROP_%s:\s*if \(dark\) \{\s*r = g = b = (0x[0-9A-Fa-f]+) / 255\.0f;\s*a = ([0-9.]+)f;\s*\} else \{"
                      r"\s*r = g = b = (0x[0-9A-Fa-f]+) / 255\.0f;\s*a = ([0-9.]+)f;" % kind, body)
        if not c:
            problems.append("wexcomp: no default for %s found in compute_backdrop_color" % kind)
            continue
        for tone, rgb, alpha in (("dark", c.group(1), c.group(2)), ("light", c.group(3), c.group(4))):
            ta, tr, tg, tb = argb(tbl[kind][tone])
            if int(rgb, 16) != tr or not tr == tg == tb or abs(float(alpha) - ta) > TOL:
                problems.append("wexcomp: %s %s default is %s at %s, the table has %02x%02x%02x at %.3f"
                                % (kind.lower(), tone, rgb, alpha, tr, tg, tb, ta))
    d = re.search(r"BACKDROP_BLUR:\s*(?:case\s+\w+:\s*)*default:(.*?)break;", body, re.S)
    if d is None:
        d = re.search(r"BACKDROP_BLUR:(.*?)break;", body, re.S)
    if d is None or not re.search(r"\ba\s*=\s*0(\.0+)?f?;", d.group(1)) or re.search(r"\ba\s*=\s*[1-9]|\ba\s*=\s*0\.[0-9]*[1-9]", d.group(1)):
        problems.append("wexcomp: blur and gradient without the tint flag must have no tint (a = 0), the table has none")
    return problems


def check_compose(source, tbl):
    problems = []
    m = re.search(r"static void paint_mica\(.*?\n\}", source, re.S)
    a = re.search(r"else if \(acrylic\)\s*\{(.*?)\}", source, re.S)
    if not m or not a or "wex_material_default_tint" not in source:
        return None
    mica = m.group(0)
    for tone, gray_expr in (("dark", "0x20"), ("light", "0xf3")):
        want = argb(tbl["MICA"][tone])
        gray = re.search(r"WEX_BACKDROP_DARK \? (0x[0-9a-f]+) : (0x[0-9a-f]+)", mica)
        alpha = re.search(r"alpha = w->backdrop & WEX_BACKDROP_DARK \? (0x[0-9a-f]+) : (0x[0-9a-f]+)", mica)
        if not gray or not alpha:
            problems.append("X11: paint_mica defaults not found")
            break
        got_gray = int(gray.group(1 if tone == "dark" else 2), 16)
        got_alpha = int(alpha.group(1 if tone == "dark" else 2), 16) / 255.0
        if got_gray != want[1] or not want[1] == want[2] == want[3] or abs(got_alpha - want[0]) > TOL:
            problems.append("X11: mica %s default is %02x at %.3f, the table has %02x at %.3f"
                            % (tone, got_gray, got_alpha, want[1], want[0]))
    body = a.group(1)
    gray = re.search(r"WEX_BACKDROP_DARK \? (0x[0-9a-f]+) : (0x[0-9a-f]+)", body)
    alpha = re.search(r"tint\.alpha = (0x[0-9a-f]+);", body)
    if not gray or not alpha:
        problems.append("X11: the Acrylic default not found")
    else:
        for tone, idx in (("dark", 1), ("light", 2)):
            want = argb(tbl["ACRYLIC"][tone])
            got_alpha = int(alpha.group(1), 16) / 65535.0
            if int(gray.group(idx), 16) != want[1] or abs(got_alpha - want[0]) > TOL:
                problems.append("X11: acrylic %s default is %s at %.3f, the table has %02x at %.3f"
                                % (tone, gray.group(idx), got_alpha, want[1], want[0]))
    return problems


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    tbl = table(read(argv[1]))
    if tbl is None:
        print("n/a: no wex_material_default_tint table in %s" % argv[1])
        return 3
    results = [("wexcomp " + argv[2], check_wexcomp(read(argv[2]), tbl)),
               ("X11 " + argv[3], check_compose(read(argv[3]), tbl))]
    rc = 0
    na = 0
    for name, problems in results:
        if problems is None:
            print("n/a: %s has no default tint code of the shared-table kind" % name)
            na += 1
        elif problems:
            rc = 1
            print("FAIL %s" % name)
            for p in problems:
                print("  " + p)
        else:
            print("PASS %s: the fallback defaults equal the table" % name)
    return 3 if na == len(results) and not rc else rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
