#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for scripts/compare_package_relations.py."""

import json
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SCRIPT = Path(os.path.dirname(os.path.realpath(__file__))) / "compare_package_relations.py"


def make_package(folder, name, version="1", arch="amd64", pre="", depends="", recommends="", provides="", nested=False):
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
    if provides:
        lines.append("Provides: %s" % provides)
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
            self.assertIn("Removed Depends: base (>= 1)", result.stdout)
            self.assertIn("Added Depends: base (>= 2)", result.stdout)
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

    def test_unrestricted_requirements_and_weaker_alternatives(self):
        cases = [
            ("foo", "foo (>= 2)", 1),
            ("foo (>= 1)", "foo (<= 5)", 1),
            ("foo", "foo | bar", 0),
            ("foo", "foo | bar", 0),
            ("foo | bar", "foo", 1),
        ]
        for old_relation, new_relation, code in cases:
            with self.subTest(old=old_relation, new=new_relation):
                with tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    old, new = root / "old", root / "new"
                    old.mkdir(); new.mkdir()
                    make_package(old, "app", depends=old_relation if old_relation != "1" else "")
                    make_package(new, "app", depends=new_relation)
                    result = self.run_compare(old, new)
                    self.assertEqual(result.returncode, code, result.stdout)

    def test_implies_table_and_brute_force(self):
        spec = importlib.util.spec_from_file_location("relations", SCRIPT)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        alt = lambda op="", version="": module.parse_alternative(
            "foo" if not op else "foo (%s %s)" % (op, version))
        table = [
            ("", "", "", "", True),
            ("=", "1", "=", "1", True),
            ("=", "1", ">=", "1", True),
            ("=", "1", ">=", "2", False),
            (">=", "1", ">=", "1", True),
            (">=", "2", ">=", "1", True),
            (">=", "2", ">>", "1", True),
            (">>", "1", ">=", "1", True),
            (">>", "1", ">>", "2", False),
            ("<=", "2", "<=", "3", True),
            ("<=", "2", "<<", "3", True),
            ("<<", "2", "<=", "3", True),
            ("<<", "2", "<<", "3", True),
        ]
        versions = ["1~rc1", "1", "1-1", "1-2", "2", "2:1"]
        for gop, gv, hop, hv, expected in table:
            g = alt(gop, gv)
            new = alt(hop, hv)
            actual = module.alternative_implies(g, new)
            self.assertEqual(actual, expected, (gop, gv, hop, hv))
            brute = all(
                not module.version_satisfies(g, version) or
                module.version_satisfies(new, version)
                for version in versions
            )
            self.assertEqual(actual, brute, ("brute", gop, gv, hop, hv, brute))

    def test_provides_and_versioned_own_packages(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, new = root / "old", root / "new"
            old.mkdir(); new.mkdir()
            make_package(old, "app")
            make_package(new, "app", depends="virtual")
            make_package(new, "provider", provides="virtual")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)

            shutil.rmtree(new)
            new.mkdir()
            shutil.rmtree(old)
            old.mkdir()
            make_package(old, "app", version="2")
            make_package(new, "app", version="3", depends="virtual (>= 2)")
            make_package(new, "provider", provides="virtual (= 2)")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)

            shutil.rmtree(new)
            new.mkdir()
            make_package(new, "app", version="3", depends="own (>= 2)")
            make_package(new, "own", version="1")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn("new package version", result.stdout)

    def test_recommend_and_field_strength(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, new = root / "old", root / "new"
            old.mkdir(); new.mkdir()
            make_package(old, "app", recommends="foo")
            make_package(new, "app", depends="foo")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 1, result.stdout)
            shutil.rmtree(old); shutil.rmtree(new)
            old.mkdir(); new.mkdir()
            make_package(old, "app", depends="foo")
            make_package(new, "app", pre="foo")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 0, result.stdout)

    def test_recommend_does_not_count_as_already_required(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, new = root / "old", root / "new"
            old.mkdir(); new.mkdir()
            make_package(old, "app")
            make_package(old, "other", recommends="missing")
            make_package(new, "app", depends="missing")
            result = self.run_compare(old, new)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertNotIn("already required", result.stdout)

    def test_missing_dpkg_is_error_and_restricted_relation_is_unreadable(self):
        dpkg_deb = shutil.which("dpkg-deb")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, new = root / "old", root / "new"
            old.mkdir(); new.mkdir()
            make_package(old, "app")
            make_package(new, "app")
            bin_dir = root / "bin"
            bin_dir.mkdir()
            if dpkg_deb:
                os.symlink(dpkg_deb, bin_dir / "dpkg-deb")
            python = shutil.which("python3")
            if python:
                os.symlink(python, bin_dir / "python3")
            env = os.environ.copy()
            env["PATH"] = str(bin_dir)
            result = subprocess.run(
                ["python3", str(SCRIPT), str(old), str(new)],
                capture_output=True, text=True, env=env, check=False,
            )
            self.assertEqual(result.returncode, 2)
            self.assertIn("dpkg", result.stdout.lower())

        spec = importlib.util.spec_from_file_location("relations", SCRIPT)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with self.assertRaises(module.PackageError):
            module.parse_field("foo [amd64]")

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
