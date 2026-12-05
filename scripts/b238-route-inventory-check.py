#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""B238 WO-0a: check that every line of scripts/b238-route-inventory.sh's output has a disposition.

    b238-route-inventory-check.py [--strict] docs/PROTECTED_PROCESSES_INVENTORY.md INVENTORY_OUTPUT

The dispositions are the rows of the table under "## Dispositions" in the document:

    | Section | Key (glob) | Detail (glob, empty = any) | Disposition |

A line "INV <section> <key> | <detail>" is explained by the first row whose section is equal and whose key and detail
globs match (fnmatch, case-sensitive). A disposition that starts with "FINDING" counts as explained but is listed
separately. Exits 1 if any line is unexplained or the output has no DONE marker.

--strict (the release mode, WO-9's enabling gate): any FINDING fails too.
"""
import fnmatch
import re
import sys


def rows(doc):
    out = []
    active = False
    for line in open(doc, encoding="utf-8"):
        if line.startswith("## "):
            active = line.strip() == "## Dispositions"
            continue
        if not active or not line.startswith("|"):
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) < 4 or cells[0] in ("Section", "") or set(cells[0]) <= set("-: "):
            continue
        sec, key, detail, disp = cells[0], cells[1], cells[2], cells[3]
        unq = lambda s: s[1:-1] if len(s) >= 2 and s[0] == s[-1] == "`" else s
        out.append((unq(sec), unq(key), unq(detail) or "*", disp))
    return out


def main():
    args = sys.argv[1:]
    strict = "--strict" in args
    args = [a for a in args if a != "--strict"]
    if len(args) != 2:
        sys.exit(__doc__)
    table = rows(args[0])
    text = open(args[1], encoding="utf-8", errors="replace").read()
    unexplained, findings, n = [], [], 0
    for line in text.splitlines():
        m = re.match(r"^INV (\S+) (\S+) \| ?(.*)$", line)
        if not m:
            continue
        n += 1
        sec, key, detail = m.groups()
        hit = next((r for r in table if r[0] == sec and fnmatch.fnmatchcase(key, r[1])
                    and fnmatch.fnmatchcase(detail, r[2])), None)
        if hit is None:
            unexplained.append(line)
        elif hit[3].startswith("FINDING"):
            findings.append(line + "  ->  " + hit[3])
    print(f"lines {n}, dispositions {len(table)}, unexplained {len(unexplained)}, findings {len(findings)}")
    for f in findings:
        print("FINDING:", f)
    for u in unexplained:
        print("UNEXPLAINED:", u)
    if "B238-INVENTORY-DONE" not in text:
        print("no B238-INVENTORY-DONE marker: the inventory did not finish")
        return 1
    if strict and findings:
        print(f"strict: {len(findings)} findings fail the release gate")
        return 1
    return 1 if unexplained else 0


if __name__ == "__main__":
    sys.exit(main())
