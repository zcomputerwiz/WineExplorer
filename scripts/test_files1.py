#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests of scripts/wex-files1.py: the operations and what they must not follow (no bus; as root also the owners)."""

import importlib.util
import os
import shutil
import tempfile
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
_spec = importlib.util.spec_from_file_location("wex_files1", os.path.join(HERE, "wex-files1.py"))
files1 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(files1)
ROOT = os.geteuid() == 0
CALLER = 12345 if ROOT else os.geteuid()


class Files1(unittest.TestCase):
    def setUp(self):
        self.top = os.path.realpath(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.top)
        for d in ("home/folder/sub", "opt", "secret"):
            os.makedirs(self.p(d))
        self.write("home/a.txt", "a")
        self.write("home/folder/sub/b.txt", "b")
        self.write("secret/key", "key", 0o600)
        if ROOT:
            for d, _, names in os.walk(self.p("home")):
                for n in [d] + [os.path.join(d, n) for n in names]:
                    os.chown(n, CALLER, CALLER)

    def p(self, name):
        return os.path.join(self.top, name)

    def write(self, name, text, mode=0o640):
        with open(self.p(name), "w", encoding="utf-8") as f:
            f.write(text)
        os.chmod(self.p(name), mode)

    def read(self, name):
        with open(self.p(name), encoding="utf-8") as f:
            return f.read()

    def run1(self, verb, sources, target="", replace=False):
        files1.run(verb, [self.p(s) for s in sources], self.p(target) if target else "", replace, CALLER)

    def test_copy(self):
        os.chmod(self.p("home/a.txt"), 0o4750)
        self.run1("copy", ["home/a.txt", "home/folder"], "opt")
        self.assertEqual((self.read("opt/a.txt"), self.read("opt/folder/sub/b.txt")), ("a", "b"))
        st, src = os.stat(self.p("opt/a.txt")), os.stat(self.p("home/a.txt"))
        self.assertEqual(st.st_mtime_ns, src.st_mtime_ns)
        self.assertEqual(st.st_mode & 0o7777, 0o755 if ROOT else 0o750)   # no setuid; readable in root's folder
        self.assertEqual(st.st_uid, os.geteuid())
        self.assertEqual(sorted(os.listdir(self.p("opt"))), ["a.txt", "folder"])
        self.run1("copy", ["home/a.txt"], "opt/other.txt")
        self.assertEqual(self.read("opt/other.txt"), "a")

    def test_secret_stays_secret(self):
        self.run1("copy", ["secret/key"], "opt")
        self.assertEqual(os.stat(self.p("opt/key")).st_mode & 0o777, 0o600)

    def test_replace_keeps_owner_and_rights(self):
        self.write("opt/a.txt", "old", 0o604)
        with self.assertRaises(files1.Failed):
            self.run1("copy", ["home/a.txt"], "opt")
        self.assertEqual(self.read("opt/a.txt"), "old")
        self.run1("copy", ["home/a.txt"], "opt", True)
        self.assertEqual((self.read("opt/a.txt"), os.stat(self.p("opt/a.txt")).st_mode & 0o777), ("a", 0o604))

    def test_links_are_not_followed(self):
        os.symlink(self.p("secret/key"), self.p("home/folder/link"))
        os.symlink(self.p("secret"), self.p("home/folder/dirlink"))
        os.symlink(self.p("secret/key"), self.p("opt/a.txt"))
        self.run1("copy", ["home/folder", "home/a.txt"], "opt", True)
        self.assertTrue(os.path.islink(self.p("opt/folder/link")) and os.path.islink(self.p("opt/folder/dirlink")))
        self.assertFalse(os.path.islink(self.p("opt/a.txt")))
        self.assertEqual(self.read("secret/key"), "key")
        # a folder that has become a link after the question
        with self.assertRaises(OSError):
            files1.open_folder(self.p("home/folder/dirlink"))
        # a target in which a link waits under the folder's name
        os.symlink(self.p("secret"), self.p("opt/sub"))
        with self.assertRaises(files1.Failed):
            self.run1("copy", ["home/folder/sub"], "opt", True)
        self.assertEqual(os.listdir(self.p("secret")), ["key"])
        self.run1("delete", ["home/folder"])
        self.assertEqual(self.read("secret/key"), "key")

    def test_move_delete_rename(self):
        self.run1("move", ["home/folder"], "opt")
        self.assertFalse(os.path.exists(self.p("home/folder")))
        self.assertEqual(os.stat(self.p("opt/folder/sub/b.txt")).st_uid, os.geteuid())
        self.run1("rename", ["opt/folder"], "opt/renamed")
        self.write("opt/x", "x")
        with self.assertRaises(files1.Failed):
            self.run1("rename", ["opt/x"], "opt/renamed")
        self.run1("delete", ["opt/renamed", "opt/x"])
        self.assertEqual(os.listdir(self.p("opt")), [])

    def test_refused(self):
        for verb, sources, target in (("copy", ["a"], "/opt"), ("copy", ["/a/../b"], "/opt"), ("copy", ["/"], "/opt"), ("copy", [], "/opt"),
                                      ("copy", ["/a"], ""), ("rename", ["/a/b"], "/c/b"), ("rename", ["/a", "/b"], "/c"), ("chmod", ["/a"], "")):
            with self.assertRaises(files1.Refused, msg=(verb, sources, target)):
                files1.check(verb, sources, target)
        files1.check("copy", ["/a"], "/")
        for sources, target in ((["home/folder"], "home/folder/sub"), (["home/a.txt"], "home"), (["home/none"], "opt"), (["home/a.txt"], "none/none")):
            with self.assertRaises(files1.Failed, msg=(sources, target)):
                self.run1("copy", sources, target)
        with self.assertRaises(files1.Failed):
            files1.run("delete", ["/proc"], "", False, CALLER)

    def test_question(self):
        os.symlink(self.p("secret"), self.p("home/nice"))
        q = files1.question("copy", [self.p("home/a\nb$(where)")], self.p("home/nice"))
        self.assertEqual((q["what"], q["where"]), ("a?b$(where)", self.p("secret")))


if __name__ == "__main__":
    unittest.main()
