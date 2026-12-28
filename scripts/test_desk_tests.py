#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""scripts/lab/desk-tests.sh with stand-ins for the tests: which ones it runs, how many at a time, and what it says of one that fails,
that lacks a tool, that says nothing, or that is not there. And the real map: every rule names a declared test."""
import os
import pathlib
import re
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = ROOT / "scripts/lab/desk-tests.sh"
MAP = """# a comment
@always   10 batch always.sh
@drawn    30 files drawn.sh MODE="a b" SESSION=x11
@other    20 files ../other.sh
@rare      5 full  always.sh BITS=32
src/draw.c     image,desk:drawn
src/rare.c     desk:rare,desk:always
src/*          image,desk:other
wine:dlls/x/*  desk:drawn
"""
OK = "echo PASS row one\necho PASS all\n"


@unittest.skipUnless(os.name == "posix" and os.geteuid() == 0, "needs root for a network namespace")
class DeskTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix="wex-desk-test-")
        self.addCleanup(self.dir.cleanup)
        self.src = pathlib.Path(self.dir.name) / "src"
        (self.src / "scripts/lab").mkdir(parents=True)
        (self.src / "scripts/wexbuild-root").mkdir()
        self.runs = 0
        self.write("scripts/lab/test-map.txt", MAP)
        self.write("scripts/build_msstyles.py", "import sys\nopen(sys.argv[2], 'w').write('x')\n")
        for name in ("wexbuild-root/always.sh", "wexbuild-root/drawn.sh", "other.sh"):
            self.write("scripts/" + name, OK)

    def write(self, name, text):
        (self.src / name).write_text(text)

    def run_desk(self, when="files", changed=None, **env):
        self.runs += 1
        self.out = pathlib.Path(self.dir.name) / f"out{self.runs}"
        args = ["bash", str(SCRIPT), str(self.src), "/nonexistent", str(self.out), when]
        if changed is not None:
            path = pathlib.Path(self.dir.name) / "changed"
            path.write_text("".join(p + "\n" for p in changed))
            args.append(str(path))
        r = subprocess.run(args, capture_output=True, text=True, timeout=60, env={**os.environ, **env})
        self.text = r.stdout + r.stderr
        self.ran = set(re.findall(r"^PASS (\S+)", self.text, re.M))
        self.last = self.text.splitlines()[-1]
        return r.returncode

    def test_choice(self):
        for when, changed, want in (
                ("files", [], {"always"}),
                ("files", ["docs/a.md"], {"always"}),
                ("files", ["src/draw.c"], {"always", "drawn"}),        # the first rule decides, not src/* as well
                ("files", ["src/b.c", "wine:dlls/x/y.c"], {"always", "drawn", "other"}),
                ("files", ["src/rare.c"], {"always", "rare"}),          # a rule may call for one of "full"
                ("files", None, {"always", "drawn", "other"}),          # what changed is not known
                ("full", ["docs/a.md"], {"always", "drawn", "other", "rare"})):
            with self.subTest(when=when, changed=changed):
                self.assertEqual(self.run_desk(when, changed), 0, self.text)
                self.assertEqual(self.ran, want)
                self.assertTrue(self.last.startswith(f"DESK PASS: {len(want)} passed,"), self.last)

    def test_surroundings(self):
        self.write("scripts/wexbuild-root/drawn.sh",
                   'echo "$MODE|$SESSION|$W|${DISPLAY-none}|$(ls /sys/class/net | wc -l)|$(cat "$LUNA/Luna.msstyles")" >"$OUT.seen"\n' + OK)
        self.write("scripts/wexbuild-root/always.sh", "")
        self.run_desk("files", ["src/draw.c"], DISPLAY=":7")
        seen = (self.out / "drawn.seen").read_text().split("|")
        self.assertEqual(seen[:4] + seen[5:], ["a b", "x11", "/nonexistent", "none", "x\n"])

    def test_three_at_a_time(self):
        count = pathlib.Path(self.dir.name) / "count"
        count.mkdir()
        body = f'touch {count}/$$; ls {count} | wc -l >>{self.dir.name}/most; sleep 0.4; rm {count}/$$\n' + OK
        self.write("scripts/wexbuild-root/always.sh", body)
        self.write("scripts/lab/test-map.txt", "".join(f"@t{i} {i} batch always.sh\n" for i in range(8)))
        self.assertEqual(self.run_desk(), 0, self.text)
        self.assertEqual(max(map(int, (pathlib.Path(self.dir.name) / "most").read_text().split())), 3)

    def test_failures(self):
        for what, body in (("a row", "echo FAIL a row: 1, expected 2\necho PASS all\n"), ("the status", OK + "exit 1\n"),
                           ("no word", "exit 0\n"), ("refused", "echo refusing to run: W is not set\nexit 2\n"),
                           ("a tool, but status 0", "echo refusing to run: not installed: xdotool\nexit 0\n")):
            with self.subTest(what):
                self.write("scripts/wexbuild-root/always.sh", body)
                self.assertEqual(self.run_desk("files", ["src/draw.c"]), 1, self.text)
                self.assertIn("\nFAIL always: ", self.text)
                self.assertTrue(self.last.startswith("DESK FAILED: 1 (always), 1 passed,"), self.last)

    def test_missing_tool(self):
        for line, tools in (("refusing to run: not installed: xdotool pactl", "not installed: xdotool pactl"),
                            ("refusing to run: python3-dbus or python3-gi is missing", "python3-dbus or python3-gi is missing")):
            self.write("scripts/wexbuild-root/always.sh", f"echo '{line}'\nexit 2\n")
            self.assertEqual(self.run_desk("files", ["src/draw.c"]), 0, self.text)
            self.assertIn(f"\nSKIP always: {tools}\n", self.text)
            self.assertIn("1 passed, 1 SKIPPED (always)", self.last)

    def test_not_in_the_tree(self):
        (self.src / "scripts/other.sh").unlink()
        self.assertEqual(self.run_desk("files", ["docs/a.md"]), 1)   # it would not run today
        self.assertIn("FAIL other: scripts/wexbuild-root/../other.sh is not in the tree", self.text)
        self.assertEqual(self.ran, {"always"})

    def test_a_broken_map(self):
        self.write("scripts/lab/test-map.txt", MAP + "src2/* desk:nobody\n@short 3 batch\n")
        self.assertEqual(self.run_desk("files", []), 1)
        self.assertIn("FAIL nobody: a rule of the map names it", self.text)
        self.assertIn("FAIL short: its line in the map", self.text)

    def test_no_luna(self):
        self.write("scripts/build_msstyles.py", "raise SystemExit('no rsvg-convert')\n")
        self.assertEqual(self.run_desk("files", []), 1)
        self.assertIn("FAIL luna: the style does not build", self.text)


class RealMap(unittest.TestCase):
    def test_names(self):
        declared, named = set(), set()
        for line in (ROOT / "scripts/lab/test-map.txt").read_text().splitlines():
            if line.startswith("@"):
                name, sec, when, script = line[1:].split()[:4]
                self.assertRegex(line, r"^@[a-z0-9-]+ +\d+ +(batch|files|full) +\S+\.sh")
                self.assertNotIn(name, declared)
                declared.add(name)
            elif not line.startswith("#"):
                named.update(re.findall(r"desk:([^,\s]+)", line))
        self.assertEqual(named - declared, set())


if __name__ == "__main__":
    unittest.main()
