#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""No merge conflict markers are left in the repository's own text files.

A batch merge once left a "'>>>>>>> a3359dc1'" line at the end of docs/STOCK_CHANGES.md (batch 1247); nothing caught it.
This walks the project's own directories (not the Wine, wexcomp or vintner submodules) and fails on any line that
starts with a conflict marker followed by a space or the end of the line."""

import os
from pathlib import Path
import re
import unittest

ROOT = Path(os.path.dirname(os.path.realpath(__file__))).parent
DIRS = ("docs", "scripts", "installer", "tests", "tools", "programs", "dlls", "packaging")
TEXT = {".md", ".txt", ".sh", ".py", ".c", ".h", ".ps1", ".json", ".yml", ".yaml", ".in", ".conf", ".service",
        ".socket", ".target", ".rules", ".desktop", ".xml", ".idl", ".spec", ".rc", ".cs", ".xaml", ".toml"}
MARKER = re.compile(r"^(<{7}|>{7})( |$)")
SKIP_DIRS = {".git", "node_modules", "__pycache__"}


def find_markers(root=ROOT, dirs=DIRS):
    hits = []
    for d in dirs:
        base = root / d
        if not base.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = [n for n in dirnames if n not in SKIP_DIRS]
            for name in filenames:
                p = Path(dirpath, name)
                if p.suffix.lower() not in TEXT and name not in ("Makefile", "Dockerfile"):
                    continue
                try:
                    with open(p, encoding="utf-8", errors="replace") as f:
                        for n, line in enumerate(f, 1):
                            if MARKER.match(line):
                                hits.append(f"{p.relative_to(root)}:{n}: {line.rstrip()[:60]}")
                except OSError:
                    continue
    return hits


class ConflictMarkers(unittest.TestCase):
    def test_marker_pattern(self):
        self.assertTrue(MARKER.match(">>>>>>> a3359dc1"))
        self.assertTrue(MARKER.match("<<<<<<< HEAD"))
        self.assertTrue(MARKER.match(">>>>>>>\n"))
        self.assertFalse(MARKER.match(">>>>>>>> eight"))
        self.assertFalse(MARKER.match("  <<<<<<< indented"))
        self.assertFalse(MARKER.match("======="))

    def test_no_markers_in_the_project(self):
        hits = find_markers()
        self.assertEqual(hits, [], "conflict markers left by a merge:\n" + "\n".join(hits))


if __name__ == "__main__":
    unittest.main()
