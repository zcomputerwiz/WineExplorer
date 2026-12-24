#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for scripts/compare_package_relations.py."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SCRIPT = Path(os.path.dirname(os.path.realpath(__file__))) / "compare_package_relations.py"


def make_package(folder, name, version="1", arch="amd64", pre="", depends="", recommends="", nested=False):
    if nested:
        destination = Path(folder) / "subdir"
    else:
        destination = Path(folder)
    destination.mkdir(parents=True, exist_ok=True)
    staging = Path(folder) / ("stage-" + name)
    staging.mkdir(parents=True, exist_ok=True)
    control_dir = staging / "DEBIAN"
    control_dir.mkdir()
    lines = [
        "Package: %s" % name,
        "Version: %s" % version,
        "Architecture: %s" % arch,
        "Maintainer: Test <test@example.invalid>",
    ]
    if pre:
        lines.append("Pre-Depends: %s" % pre)
    if depends:
        lines.append("Depends: %s" % depends)
    if recommends:
        lines.append("Recommends: %s" % recommends)
    lines.extend(["Description: test package", " test"])
    (control_dir / "control").write_text("\n".join(lines) + "\n", encoding="utf-8")
    output = destination / ("%s_%s_%s.deb" % (name, version, arch))
    result = subprocess.run(
        ["dpkg-deb", "--build", "--root-owner-group", str(staging), str(output)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
    )
    if result.returncode != 0:
        raise unittest.SkipTest("dpkg-deb build failed: " + result.stderr)
    shutil.rmtree(staging)
    return output


class ComparePackageRelationsTest(unittest.TestCase):
    def run_compare(self, old, new, *extra):
        return subprocess.run(
            ["python3", str(SCRIPT), str(old), str(new), *extra],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
        )

    def test_added_removed_changed_and_alternatives(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "app", depends="base (>= 1), alpha | beta:any")
            make_package(new, "app", depends="base ( >= 2 ), beta:any | alpha")
            make_package(old, "old-only", arch="all")
            make_package(new, "new-only", arch="all")

            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn("Changed Depends: base (>= 1) -> base (>= 2)", result.stdout)
            self.assertIn("outside package", result.stdout)
            self.assertIn("Added package: new-only:all", result.stdout)
            self.assertIn("Removed package: old-only:all", result.stdout)

    def test_recommend_and_same_relation_order_no_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "app", recommends="b | a", depends="x")
            make_package(new, "app", recommends="a | b")

            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn("Removed Depends: x", result.stdout)
            self.assertNotIn("Recommends", result.stdout)

    def test_new_own_package_and_alternative_available(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "app")
            make_package(new, "app", pre="wexcomp")
            make_package(new, "wexcomp")

            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn("Added Pre-Depends: wexcomp", result.stdout)
            self.assertNotIn("outside package", result.stdout)

    def test_already_required_in_old_other_package(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "app")
            make_package(old, "other", depends="missing")
            make_package(new, "app", depends="missing")

            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn("already required", result.stdout)
            self.assertIn("other:amd64", result.stdout)

    def test_duplicate_versions_is_error_and_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "dup", version="1")
            make_package(old, "dup", version="2")
            make_package(new, "app")

            text = self.run_compare(old, new)
            self.assertEqual(text.returncode, 2)
            self.assertIn("two versions", text.stdout)
            json_result = self.run_compare(old, new, "--json")
            self.assertEqual(json_result.returncode, 2)
            data = json.loads(json_result.stdout)
            self.assertEqual(data["exit_code"], 2)
            self.assertIn("two versions", data["errors"][0])

    def test_wrong_call_side_without_packages_and_recursive_search(self):
        wrong = subprocess.run(
            ["python3", str(SCRIPT)],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
        )
        self.assertEqual(wrong.returncode, 2)

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            empty = root / "empty"
            packages = root / "packages"
            empty.mkdir()
            packages.mkdir()
            make_package(packages, "app", nested=True)
            result = self.run_compare(empty, packages)
            self.assertEqual(result.returncode, 2)
            self.assertIn("side without packages", result.stdout)

    def test_recursive_search_and_unreadable_package(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old = root / "old"
            new = root / "new"
            old.mkdir()
            new.mkdir()
            make_package(old, "app", nested=True)
            make_package(new, "app", nested=True)
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)

            bad = new / "subdir" / "bad.deb"
            bad.write_text("not a package", encoding="utf-8")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 2)
            self.assertIn("unreadable package", result.stdout)


if __name__ == "__main__":
    unittest.main()
