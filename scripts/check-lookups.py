#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Names that src/ looks up with GetProcAddress and that nothing exports.

A call through GetProcAddress builds without its other half: when one part of a change is merged and the other stays on its branch, no compiler
says so (batch 1275: the shell asked winspool.drv for __wine_cups_sync_printers, which was on a branch that had not been merged).

  check-lookups.py [WINE]    WINE is Wine's source tree (default: wine/ beside src/); exit status 1 when a name is missing

Only our own names count (__wine_*, *Wex*, wex*): others may be Windows functions that a program looks for on purpose."""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOOKUP = re.compile(r'GetProcAddress(?:ForCaller)?\s*\(\s*[^;]*?"(\w+)"', re.S)
OURS = re.compile(r'^__wine_|[Ww]ex|^wine_')
# made by winebuild in every 16-bit module, in no .spec file
BUILT = {'__wine_spec_dos_header', '__wine_spec_main_module'}
SPEC = re.compile(r'^\s*(?:@|\d+)\s+(?:stdcall|cdecl|varargs|extern|stub|thiscall|fastcall)\b(.*)$', re.M)


def exports(tree):
    names = set()
    for spec in tree.rglob('*.spec'):
        for rest in SPEC.findall(spec.read_text(encoding='utf-8', errors='replace')):
            words = [w for w in rest.split() if not w.startswith('-')]
            if words:
                names.add(re.match(r'[\w?@$]*', words[0]).group(0))
    return names


def main():
    wine = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'wine'
    if not (wine / 'dlls').is_dir():
        raise SystemExit(f'no Wine source tree in {wine}')
    known = exports(ROOT / 'src') | exports(wine / 'dlls') | BUILT
    missing, looked = [], set()
    for tree in (ROOT / 'src', wine / 'dlls', wine / 'programs'):
        for source in sorted(tree.rglob('*.[ch]')):
            if 'tests' in source.parts:
                continue
            text = source.read_text(encoding='utf-8', errors='replace')
            if 'GetProcAddress' not in text:
                continue
            for m in LOOKUP.finditer(text):
                if not OURS.search(m.group(1)):
                    continue
                looked.add(m.group(1))
                if m.group(1) not in known:
                    missing.append(f'{source}:{text.count(chr(10), 0, m.start(1)) + 1}: {m.group(1)}')
    for line in missing:
        print(line)
    print(f'{len(looked)} names of ours looked up, {len(missing)} lookups without an export')
    return 1 if missing or not looked else 0


if __name__ == '__main__':
    sys.exit(main())
