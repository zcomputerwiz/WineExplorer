#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""tree-differences.py ONE TWO: what differs in two folders of the same programs (test-wine-twice.sh, OS-154).

Names, kinds, modes and contents; for a PE or ELF file also the sections in which the bytes differ, with the first place of
each, so that it can be told where a difference comes from. Prints the files in groups of the same cause. Status 1: something differs."""

import os
import stat
import struct
import sys
from collections import defaultdict

SHOWN = 6   # files named in each group


def sections(data):
    """[(name, start, end)] of a PE or ELF file, else []."""
    found = []
    try:
        if data[:2] == b"MZ":
            pe = struct.unpack_from("<I", data, 0x3C)[0]
            if data[pe:pe + 4] != b"PE\0\0":
                return []
            count, symbols, symbol_count, optional = struct.unpack_from("<H4xIIH", data, pe + 6)
            strings = symbols + 18 * symbol_count
            table = pe + 24 + optional
            found.append(("headers", 0, table + 40 * count))
            for i in range(count):
                name, size, start = struct.unpack_from("<8s8xII", data, table + 40 * i)
                name = name.rstrip(b"\0").decode("latin-1")
                if name.startswith("/") and symbols:
                    at = strings + int(name[1:])
                    name = data[at:data.index(b"\0", at)].decode("latin-1")
                found.append((name, start, start + size))
            if symbols:
                found.append(("symbols", symbols, len(data)))
        elif data[:5] == b"\x7fELF\x02":
            table, = struct.unpack_from("<Q", data, 0x28)
            size, count, names = struct.unpack_from("<HHH", data, 0x3A)
            entries = [struct.unpack_from("<II16xQQ", data, table + size * i) for i in range(count)]
            base = entries[names][2]
            for name, kind, start, length in entries:
                if kind not in (0, 8):   # nothing, or nothing in the file
                    at = base + name
                    found.append((data[at:data.index(b"\0", at)].decode("latin-1"), start, start + length))
    except (struct.error, ValueError, IndexError):
        return []
    return found


def places(one, two):
    """{section: (offset in the section, bytes one, bytes two)} for the first difference in each."""
    result = {}
    parts_one, parts_two = sections(one), {name: (start, end) for name, start, end in sections(two)}
    for name, start, end in parts_one or [("file", 0, len(one))]:
        other = parts_two.get(name, (0, len(two)) if not parts_one else None)
        if other is None:
            result[name] = (0, b"", b"")
            continue
        a, b = one[start:end], two[other[0]:other[1]]
        if a == b:
            continue
        at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        result[name] = (at, a[max(at - 16, 0):at + 32], b[max(at - 16, 0):at + 32])
    for name in parts_two.keys() - {name for name, _, _ in parts_one}:
        result[name] = (0, b"", b"")
    return result or {"between the sections": (0, b"", b"")}


def tree(root):
    found = {}
    for folder, folders, files in os.walk(root):
        for name in folders + files:
            path = os.path.join(folder, name)
            found[os.path.relpath(path, root)] = os.lstat(path)
    return found


def main():
    one, two = sys.argv[1:3]
    trees = tree(one), tree(two)
    groups, examples, same = defaultdict(list), {}, 0
    for path in sorted(trees[0].keys() | trees[1].keys()):
        if path not in trees[0] or path not in trees[1]:
            groups["only in the " + ("first" if path in trees[0] else "second")].append(path)
            continue
        a, b = trees[0][path], trees[1][path]
        full = os.path.join(one, path), os.path.join(two, path)
        if stat.S_IFMT(a.st_mode) != stat.S_IFMT(b.st_mode):
            groups["another kind of file"].append(path)
        elif a.st_mode != b.st_mode and not stat.S_ISLNK(a.st_mode):
            groups[f"mode {stat.S_IMODE(a.st_mode):o} and {stat.S_IMODE(b.st_mode):o}"].append(path)
        if stat.S_ISLNK(a.st_mode) and stat.S_ISLNK(b.st_mode):
            if os.readlink(full[0]) != os.readlink(full[1]):
                groups["links to something else"].append(path)
        elif stat.S_ISREG(a.st_mode) and stat.S_ISREG(b.st_mode):
            data = []
            for name in full:
                with open(name, "rb") as file:
                    data.append(file.read())
            if data[0] == data[1]:
                same += 1
                continue
            where = places(*data)
            group = "contents, in " + ", ".join(sorted(where))
            groups[group].append(path)
            examples.setdefault(group, (path, where))
    for group, paths in sorted(groups.items(), key=lambda item: -len(item[1])):
        print(f"{len(paths)} differ: {group}: {', '.join(paths[:SHOWN])}{' ...' if len(paths) > SHOWN else ''}")
        if group in examples:
            path, where = examples[group]
            for name, (at, a, b) in sorted(where.items()):
                print(f"    {path}, {name} + {at:#x}:\n        {a!r}\n        {b!r}")
    print(f"{'FAIL' if groups else 'PASS'}: {same} files are the same, {sum(map(len, groups.values()))} differ")
    return 1 if groups else 0


sys.exit(main())
