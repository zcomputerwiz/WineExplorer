#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Unit tests for wex-repo.py, wex-update-apt helpers, and APT config files.

Pure Python tests only: require no root and no Linux-only tools so they run on
Windows with `python -B -m unittest scripts.test_updates_repo`.
"""

from __future__ import annotations

import datetime as dt
import gzip
import hashlib
import importlib.machinery
import importlib.util
import io
import lzma
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest


ROOT = Path(__file__).resolve().parent.parent
WEX_REPO_PATH = ROOT / "scripts" / "release" / "wex-repo.py"
WEX_UPDATE_APT_PATH = ROOT / "installer" / "update" / "wex-update-apt"
UPDATE_DIR = ROOT / "installer" / "update"
PACKAGE_KEYRING = ROOT / "installer" / "package-keyring.sh"
LAB_SCRIPT = ROOT / "scripts" / "lab" / "updates-u1.sh"

FPR_MAIN = "A" * 40
FPR_SIGN = "B" * 40
FPR_RESV = "C" * 40
FPR_EVIL = "D" * 40
THREE_FPRS = f"{FPR_MAIN},{FPR_SIGN},{FPR_RESV}"


def load_module(name: str, path: Path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    assert spec is not None
    mod = importlib.util.module_from_spec(spec)
    import sys
    sys.modules[name] = mod
    loader.exec_module(mod)
    return mod


wex_repo = load_module("wex_repo", WEX_REPO_PATH)
wex_update = load_module("wex_update_apt", WEX_UPDATE_APT_PATH)


def fake_sign(release_bytes: bytes, signer_fpr: str, _gnupghome: str | None) -> bytes:
    """Deterministic cleartext wrapper for unit tests (no gpg binary needed)."""
    header = (
        "-----BEGIN PGP SIGNED MESSAGE-----\n"
        "Hash: SHA256\n\n"
    ).encode("ascii")
    footer = (
        f"\n-----BEGIN PGP SIGNATURE-----\n"
        f"FAKE-SIG:{signer_fpr}\n"
        f"-----END PGP SIGNATURE-----\n"
    ).encode("ascii")
    return header + release_bytes + footer


def _ar_member(name: str, data: bytes) -> bytes:
    header = f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n".encode("ascii")
    pad = b"\n" if len(data) % 2 else b""
    return header + data + pad


def make_deb(
    path: Path,
    control_fields: dict[str, str],
    maintainer_scripts: dict[str, bytes] | None = None,
    payload: bytes = b"dummy",
) -> Path:
    """Build a minimal valid .deb (ar + control.tar.gz + data.tar.gz) in pure Python."""
    ctrl_lines = [f"{k}: {v}" for k, v in control_fields.items()]
    ctrl_bytes = ("\n".join(ctrl_lines) + "\n").encode("utf-8")

    ctrl_buf = io.BytesIO()
    with tarfile.open(fileobj=ctrl_buf, mode="w") as tf:
        ti = tarfile.TarInfo("./control")
        ti.size = len(ctrl_bytes)
        ti.mode = 0o644
        tf.addfile(ti, io.BytesIO(ctrl_bytes))
        for sname, sbytes in (maintainer_scripts or {}).items():
            si = tarfile.TarInfo(f"./{sname}")
            si.size = len(sbytes)
            si.mode = 0o755
            tf.addfile(si, io.BytesIO(sbytes))
    ctrl_gz = gzip.compress(ctrl_buf.getvalue(), mtime=0)

    data_buf = io.BytesIO()
    with tarfile.open(fileobj=data_buf, mode="w") as tf:
        ti = tarfile.TarInfo(f"./usr/share/doc/{control_fields['Package']}/marker")
        ti.size = len(payload)
        ti.mode = 0o644
        tf.addfile(ti, io.BytesIO(payload))
    data_gz = gzip.compress(data_buf.getvalue(), mtime=0)

    ar = (
        b"!<arch>\n"
        + _ar_member("debian-binary", b"2.0\n")
        + _ar_member("control.tar.gz", ctrl_gz)
        + _ar_member("data.tar.gz", data_gz)
    )
    path.write_bytes(ar)
    return path


def make_release_debs(work: Path, version: str, *, payload_tag: bytes = b"v1") -> list[Path]:
    return [
        make_deb(
            work / f"wineexplorer_{version}_amd64.deb",
            {
                "Package": "wineexplorer",
                "Source": "wineexplorer",
                "Version": version,
                "Architecture": "amd64",
                "Maintainer": "Test <test@example.invalid>",
                "Description": "WineExplorer test package",
            },
            maintainer_scripts={"postinst": b"#!/bin/sh\nexit 0\n"},
            payload=payload_tag + b"-wine",
        ),
        make_deb(
            work / f"wexcomp_{version}_amd64.deb",
            {
                "Package": "wexcomp",
                "Source": "wineexplorer",
                "Version": version,
                "Architecture": "amd64",
                "Maintainer": "Test <test@example.invalid>",
                "Description": "wexcomp test package",
            },
            payload=payload_tag + b"-comp",
        ),
        make_deb(
            work / f"wineexplorer-session_{version}_all.deb",
            {
                "Package": "wineexplorer-session",
                "Source": "wineexplorer",
                "Version": version,
                "Architecture": "all",
                "Maintainer": "Test <test@example.invalid>",
                "Depends": f"wineexplorer (= {version}), wexcomp (= {version})",
                "Replaces": "wineexplorer (<< 11.19-wineexplorer2)",
                "Description": "wineexplorer-session test package",
            },
            payload=payload_tag + b"-session",
        ),
    ]


class TestDpkgVersionCompare(unittest.TestCase):
    def test_ordering(self):
        cmp_ = wex_repo.dpkg_compare_versions
        cases = [
            ("1.0-1", "11.19-wineexplorer1"),
            ("1.0+wex20261222081200.2478c3d1ced0-1", "11.19-wineexplorer1"),
            ("0.8.3+gitabcdef012345-1", "11.19-wineexplorer1"),
            ("0.8.3+wex20261222081200.2478c3d1ced0-1", "11.19-wineexplorer1"),
            ("11.19-wineexplorer1", "11.19-wineexplorer2"),
            ("11.19-wineexplorer2", "11.19+wex20261222081200.2478c3d1ced0-1"),
            ("11.19+wex20261222081200.2478c3d1ced0-1", "11.19+wex20261222081200.2478c3d1ced0.dirty-1"),
            ("11.19+wex20261222081200.2478c3d1ced0.dirty-1", "11.19+wex20261222081201.000000000000-1"),
            ("1.0~rc1-1", "1.0-1"),
            ("1.0-1", "1:0.1-1"),
        ]
        for lo, hi in cases:
            with self.subTest(lo=lo, hi=hi):
                self.assertEqual(cmp_(lo, hi), -1)
                self.assertEqual(cmp_(hi, lo), 1)
                self.assertEqual(cmp_(lo, lo), 0)


class TestWexRepo(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="wex_repo_test_"))
        self.repo = self.tmp / "repo"
        self.debs = self.tmp / "debs"
        self.debs.mkdir()
        self.t0 = dt.datetime(2026, 12, 23, 12, 0, 0, tzinfo=dt.timezone.utc)
        wex_repo.cmd_init(self.repo, THREE_FPRS)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_init_rejects_bad_fingerprints(self):
        other = self.tmp / "other"
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_init(other, f"{FPR_MAIN},{FPR_SIGN}")
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_init(other, f"{FPR_MAIN},{FPR_MAIN},{FPR_RESV}")
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_init(other, "1234,5678,9abc")

    def test_add_layout_and_inrelease_fields(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        debs = make_release_debs(self.debs, v1)
        res = wex_repo.cmd_add(self.repo, debs, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        self.assertEqual(res["added"], ["wexcomp", "wineexplorer", "wineexplorer-session"])
        self.assertEqual([s["name"] for s in res["maintainer_scripts"]["wineexplorer"]], ["postinst"])

        inrel = (self.repo / "dists" / "testing" / "InRelease").read_text(encoding="utf-8")
        self.assertIn("Origin: WineExplorer", inrel)
        self.assertIn("Acquire-By-Hash: yes", inrel)
        self.assertIn(f"Signed-By: {FPR_MAIN}, {FPR_SIGN}, {FPR_RESV}", inrel)
        self.assertIn("SHA256:", inrel)
        self.assertNotIn("MD5Sum:", inrel)
        self.assertNotIn("SHA1:", inrel)
        self.assertNotIn("SHA512:", inrel)
        self.assertIn(f"FAKE-SIG:{FPR_SIGN}", inrel)

        # Valid-Until is 14 days ahead of Date.
        expected_vu = wex_repo.format_rfc2822_utc(self.t0 + dt.timedelta(days=14))
        self.assertIn(f"Valid-Until: {expected_vu}", inrel)

        bin_dir = self.repo / "dists" / "testing" / "main" / "binary-amd64"
        pkg_bytes = (bin_dir / "Packages").read_bytes()
        xz_bytes = (bin_dir / "Packages.xz").read_bytes()
        self.assertEqual(lzma.decompress(xz_bytes), pkg_bytes)
        self.assertEqual(
            [s["Package"] for s in wex_repo.parse_deb822_stanzas(pkg_bytes.decode("utf-8"))],
            ["wexcomp", "wineexplorer", "wineexplorer-session"],
        )
        self.assertEqual((bin_dir / "by-hash" / "SHA256" / hashlib.sha256(pkg_bytes).hexdigest()).read_bytes(), pkg_bytes)
        self.assertEqual((bin_dir / "by-hash" / "SHA256" / hashlib.sha256(xz_bytes).hexdigest()).read_bytes(), xz_bytes)

    def test_add_refuses_foreign_relations_and_names(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        for field in ("Provides", "Conflicts", "Breaks", "Replaces"):
            with self.subTest(field=field):
                bad = make_deb(
                    self.debs / f"bad_{field}.deb",
                    {
                        "Package": "wineexplorer",
                        "Source": "wineexplorer",
                        "Version": v1,
                        "Architecture": "amd64",
                        field: "libc6",
                        "Description": "bad relation",
                    },
                )
                with self.assertRaises(wex_repo.RepoError) as ctx:
                    wex_repo.cmd_add(self.repo, [bad], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
                self.assertIn(field, str(ctx.exception))

        foreign_pkg = make_deb(
            self.debs / "curl.deb",
            {
                "Package": "curl",
                "Source": "curl",
                "Version": "8.0-1",
                "Architecture": "amd64",
                "Description": "not ours",
            },
        )
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, [foreign_pkg], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

    def test_add_refuses_mismatched_source_versions_partial_and_downgrade(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        v2 = "11.19+wex20261223000002.222222222222-1"

        mixed_a = make_deb(
            self.debs / "m1.deb",
            {"Package": "wineexplorer", "Source": "wineexplorer", "Version": v1, "Architecture": "amd64", "Description": "a"},
        )
        mixed_b = make_deb(
            self.debs / "m2.deb",
            {"Package": "wexcomp", "Source": "wineexplorer", "Version": v2, "Architecture": "amd64", "Description": "b"},
        )
        with self.assertRaises(wex_repo.RepoError) as ctx:
            wex_repo.cmd_add(self.repo, [mixed_a, mixed_b], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        self.assertIn("mismatched versions", str(ctx.exception))

        debs_v1 = make_release_debs(self.debs, v1)
        wex_repo.cmd_add(self.repo, debs_v1, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

        # Same version refused.
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, debs_v1, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

        # Partial update (missing wexcomp) refused.
        debs_v2 = make_release_debs(self.debs, v2, payload_tag=b"v2")
        with self.assertRaises(wex_repo.RepoError) as ctx:
            wex_repo.cmd_add(self.repo, debs_v2[:1], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        self.assertIn("partial update", str(ctx.exception))

        # Existing pool file with different bytes refused.
        debs_v2_alt = make_release_debs(self.tmp / "alt" if (self.tmp / "alt").exists() else (lambda p: (p.mkdir(), p)[1])(self.tmp / "alt"), v2, payload_tag=b"v2-ALT")
        wex_repo.cmd_add(self.repo, debs_v2, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, debs_v2_alt, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

    def test_add_refuses_unknown_signer_and_changed_pool_file(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        debs = make_release_debs(self.debs, v1)
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, debs, signer_fpr=FPR_EVIL, now=self.t0, sign_func=fake_sign)

    def test_nothing_changes_when_signing_fails(self):
        v1, v2 = "11.19+wex20261223000001.111111111111-1", "11.19+wex20261223000002.222222222222-1"
        wex_repo.cmd_add(self.repo, make_release_debs(self.debs, v1), signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        dist = self.repo / "dists" / "testing"
        before = {p: p.read_bytes() for p in dist.rglob("*") if p.is_file()}

        def broken(*_args):
            raise wex_repo.RepoError("no key")

        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, make_release_debs(self.debs, v2, payload_tag=b"v2"), signer_fpr=FPR_SIGN, now=self.t0, sign_func=broken)
        self.assertEqual({p: p.read_bytes() for p in dist.rglob("*") if p.is_file()}, before)
        self.assertEqual(wex_repo.load_state(self.repo)["suites"]["testing"]["packages"]["wexcomp"]["Version"], v1)

    def test_promote_without_a_schedule_gives_it_to_nobody(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        debs = make_release_debs(self.debs, v1)
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_add(self.repo, debs, suite="stable", signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        wex_repo.cmd_add(self.repo, debs, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        wex_repo.cmd_promote(self.repo, "wineexplorer", v1, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        text = (self.repo / "dists" / "stable" / "main" / "binary-amd64" / "Packages").read_text(encoding="utf-8")
        self.assertEqual(text.count("Phased-Update-Percentage: 0"), 3)
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

    def test_promote_schedule_resign_tamper_and_stop(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        debs = make_release_debs(self.debs, v1)
        wex_repo.cmd_add(self.repo, debs, signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

        prom = wex_repo.cmd_promote(self.repo, "wineexplorer", v1, signer_fpr=FPR_SIGN, phasing=5, now=self.t0, sign_func=fake_sign)
        self.assertEqual(prom["promoted"], ["wexcomp", "wineexplorer", "wineexplorer-session"])

        # Same pool files used by testing and stable.
        st = wex_repo.load_state(self.repo)
        for pkg in ("wineexplorer", "wexcomp", "wineexplorer-session"):
            self.assertEqual(
                st["suites"]["testing"]["packages"][pkg]["Filename"],
                st["suites"]["stable"]["packages"][pkg]["Filename"],
            )
            self.assertEqual(
                st["suites"]["testing"]["packages"][pkg]["SHA256"],
                st["suites"]["stable"]["packages"][pkg]["SHA256"],
            )

        wex_repo.cmd_schedule(self.repo, "stable", "wineexplorer", v1, start=self.t0)

        r0 = wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)
        self.assertEqual(r0["percentages"]["wineexplorer"], 5)

        r1 = wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0 + dt.timedelta(days=1), sign_func=fake_sign)
        self.assertEqual(r1["percentages"]["wineexplorer"], 25)

        # Older resign Date refused.
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

        # Tampering with Phased-Update-Percentage on disk causes resign to refuse.
        pkg_index = self.repo / "dists" / "stable" / "main" / "binary-amd64" / "Packages"
        orig_text = pkg_index.read_text(encoding="utf-8")
        pkg_index.write_text(orig_text.replace("Phased-Update-Percentage: 25", "Phased-Update-Percentage: 100", 1), encoding="utf-8", newline="\n")
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0 + dt.timedelta(days=2), sign_func=fake_sign)
        pkg_index.write_text(orig_text, encoding="utf-8", newline="\n")

        # Tampering with Packages.xz causes resign to refuse.
        xz_index = self.repo / "dists" / "stable" / "main" / "binary-amd64" / "Packages.xz"
        orig_xz = xz_index.read_bytes()
        xz_index.write_bytes(lzma.compress(b"tampered"))
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0 + dt.timedelta(days=3), sign_func=fake_sign)
        xz_index.write_bytes(orig_xz)

        r3 = wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_SIGN, now=self.t0 + dt.timedelta(days=3), sign_func=fake_sign)
        self.assertEqual(r3["percentages"]["wineexplorer"], 100)

        # Stop forces 0 even after reaching 100.
        stopped = wex_repo.cmd_stop(
            self.repo, "stable", "wineexplorer", v1, signer_fpr=FPR_RESV, now=self.t0 + dt.timedelta(days=4), sign_func=fake_sign
        )
        self.assertEqual(stopped["percentage"], 0)
        self.assertTrue(stopped["stopped"])
        r_after = wex_repo.cmd_resign(self.repo, "stable", signer_fpr=FPR_MAIN, now=self.t0 + dt.timedelta(days=5), sign_func=fake_sign)
        self.assertEqual(r_after["percentages"]["wineexplorer"], 0)

        status = wex_repo.cmd_status(self.repo)
        self.assertIsNone(status["suites"]["stable"]["error"])
        self.assertTrue(status["suites"]["stable"]["approvals"]["wineexplorer"]["stopped"])
        # a stopped version goes out again only when that is said
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_schedule(self.repo, "stable", "wineexplorer", v1, start=self.t0)
        wex_repo.cmd_schedule(self.repo, "stable", "wineexplorer", v1, start=self.t0, after_stop=True)

    def make_vintner(self, version: str) -> list[Path]:
        return [
            make_deb(self.debs / f"{name}_{version}_amd64.deb",
                     {"Package": name, "Source": "vintner (0.0.0)", "Version": version, "Architecture": "amd64", "Maintainer": "Test <test@example.invalid>",
                      **({"Conflicts": "grub-pc, shim-signed, systemd-boot"} if name == "vintner-platform" else {}), "Description": name})
            for name in ("vintner-core", "vintner-platform")
        ]

    def two_sources(self) -> str:
        """wineexplorer in stable since t0, vintner since a day later, both with the usual steps."""
        v1 = "11.19+wex20261223000001.111111111111-1"
        day = dt.timedelta(days=1)
        common = {"signer_fpr": FPR_SIGN, "sign_func": fake_sign}
        wex_repo.cmd_add(self.repo, make_release_debs(self.debs, v1), now=self.t0, **common)
        wex_repo.cmd_promote(self.repo, "wineexplorer", v1, now=self.t0, **common)
        wex_repo.cmd_schedule(self.repo, "stable", "wineexplorer", v1, start=self.t0)
        wex_repo.cmd_add(self.repo, self.make_vintner("2.0-1"), now=self.t0 + day, **common)
        wex_repo.cmd_promote(self.repo, "vintner", "2.0-1", now=self.t0 + day, **common)
        with self.assertRaises(wex_repo.RepoError):  # not approved yet: nothing is signed
            wex_repo.cmd_resign(self.repo, "stable", now=self.t0 + day, **common)
        wex_repo.cmd_schedule(self.repo, "stable", "vintner", "2.0-1", start=self.t0 + day)
        return v1

    def test_each_source_has_its_own_schedule_and_stop(self):
        v1 = self.two_sources()
        common = {"signer_fpr": FPR_SIGN, "sign_func": fake_sign}
        at = lambda days: self.t0 + dt.timedelta(days=days)
        self.assertEqual(wex_repo.cmd_resign(self.repo, "stable", now=at(1), **common)["percentages"], {"wineexplorer": 25, "vintner": 5})
        self.assertEqual(wex_repo.cmd_resign(self.repo, "stable", now=at(3), **common)["percentages"], {"wineexplorer": 100, "vintner": 25})
        wex_repo.cmd_stop(self.repo, "stable", "vintner", "2.0-1", now=at(3), **common)
        text = (self.repo / "dists" / "stable" / "main" / "binary-amd64" / "Packages").read_text(encoding="utf-8")
        self.assertEqual((text.count("Percentage: 0" + chr(10)), text.count("Percentage: 100" + chr(10))), (2, 3))
        self.assertEqual(wex_repo.cmd_resign(self.repo, "stable", now=at(9), **common)["percentages"], {"wineexplorer": 100, "vintner": 0})
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_stop(self.repo, "stable", "wineexplorer", v1 + "x", now=at(9), **common)

    def test_only_vintner_may_conflict_with_boot_loaders(self):
        for n, extra in enumerate(({"Package": "vintner-core", "Conflicts": "grub-pc"}, {"Package": "vintner-platform", "Provides": "grub-pc"},
                                   {"Package": "vintner-platform", "Conflicts": "libc6"})):
            with self.subTest(extra=extra):
                deb = make_deb(self.debs / f"v{n}.deb", {"Source": "vintner", "Version": "2.0-1", "Architecture": "amd64", "Description": "x", **extra})
                with self.assertRaises(wex_repo.RepoError):
                    wex_repo.cmd_add(self.repo, [deb], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)

    def test_each_index_is_newer_than_the_last(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        ahead = wex_repo.parse_iso_utc(None) + dt.timedelta(hours=1)
        common = {"signer_fpr": FPR_SIGN, "sign_func": fake_sign}
        wex_repo.cmd_add(self.repo, make_release_debs(self.debs, v1), now=ahead, **common)
        stopped = wex_repo.cmd_stop(self.repo, "testing", "wineexplorer", v1, **common)
        self.assertEqual(wex_repo.parse_iso_utc(stopped["release"]["date"]), ahead + dt.timedelta(seconds=1))
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_stop(self.repo, "testing", "wineexplorer", v1, now=ahead, **common)

    def test_stop_without_an_approval_can_be_signed_again(self):
        v1 = "11.19+wex20261223000001.111111111111-1"
        common = {"signer_fpr": FPR_SIGN, "sign_func": fake_sign}
        wex_repo.cmd_add(self.repo, make_release_debs(self.debs, v1), now=self.t0, **common)
        wex_repo.cmd_stop(self.repo, "testing", "wineexplorer", v1, now=self.t0, **common)
        later = self.t0 + dt.timedelta(days=30)
        self.assertEqual(wex_repo.cmd_resign(self.repo, "testing", now=later, **common)["percentages"], {"wineexplorer": 0})

    def test_rebuild_after_an_interrupted_run(self):
        self.two_sources()
        common = {"signer_fpr": FPR_SIGN, "sign_func": fake_sign}
        at = lambda days: self.t0 + dt.timedelta(days=days)
        wex_repo.cmd_resign(self.repo, "stable", now=at(1), **common)
        state = wex_repo.repo_state_path(self.repo)
        before = state.read_bytes()
        wex_repo.cmd_resign(self.repo, "stable", now=at(3), **common)
        state.write_bytes(before)  # as if the run had ended before saving
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", now=at(4), **common)
        self.assertEqual(wex_repo.cmd_resign(self.repo, "stable", now=at(4), rebuild=True, **common)["percentages"], {"wineexplorer": 100, "vintner": 100})
        self.assertEqual(wex_repo.cmd_resign(self.repo, "stable", now=at(5), **common)["percentages"], {"wineexplorer": 100, "vintner": 100})
        # but never with a package that is not the approved one
        deb = next((self.repo / "pool").rglob("wexcomp_*.deb"))
        deb.write_bytes(deb.read_bytes() + b"x")
        with self.assertRaises(wex_repo.RepoError):
            wex_repo.cmd_resign(self.repo, "stable", now=at(6), rebuild=True, **common)

    @unittest.skipIf(wex_repo.fcntl is None, "no fcntl on this system")
    def test_commands_wait_for_each_other(self):
        import threading
        done = []
        with wex_repo.repo_lock(self.repo):
            t = threading.Thread(target=lambda: done.append(wex_repo.cmd_status(self.repo)))
            t.start()
            t.join(0.5)
            self.assertEqual(done, [])
        t.join(10)
        self.assertEqual(len(done), 1)

    def test_control_fields_are_taken_only_as_we_spell_them(self):
        good = {"Package": "wineexplorer", "Source": "wineexplorer", "Version": "11.19+wex1-1", "Architecture": "amd64", "Description": "x"}
        for n, extra in enumerate(({"provides": "libc6"}, {"PROVIDES": "libc6"}, {"Essential": "yes"}, {"Filename": "pool/x"}, {"X-Other": "1"}, {"package": "libc6"})):
            with self.subTest(extra=extra):
                deb = make_deb(self.debs / f"f{n}.deb", {**good, **extra})
                with self.assertRaises(wex_repo.RepoError):
                    wex_repo.cmd_add(self.repo, [deb], signer_fpr=FPR_SIGN, now=self.t0, sign_func=fake_sign)


class TestUpdateAptHelpers(unittest.TestCase):
    def test_validate_repo_url(self):
        self.assertEqual(wex_update.validate_repo_url("https://updates.invalid"), "https://updates.invalid/")
        self.assertEqual(wex_update.validate_repo_url("http://127.0.0.1:8080/repo"), "http://127.0.0.1:8080/repo/")
        for bad in (
            "http://updates.invalid/",
            "file:///tmp/repo",
            "https://user:pass@updates.invalid/",
            "https://updates.invalid/?x=1",
            "https://updates.invalid/#frag",
            "https://updates.invalid/ bad",
        ):
            with self.subTest(bad=bad):
                with self.assertRaises(wex_update.UpdateError):
                    wex_update.validate_repo_url(bad)

    def test_is_valid_debian_uri(self):
        for good in (
            "http://deb.debian.org/debian",
            "https://deb.debian.org/debian/",
            "https://security.debian.org/debian-security",
            "http://security.debian.org/",
            "http://mirror.example:8080/pub/linux/debian/",
        ):
            with self.subTest(good=good):
                self.assertTrue(wex_update.is_valid_debian_uri(good))
        for bad in (
            "http://other.example/ubuntu",
            "http://mirror.example/debian/../other",
            "http://user:word@mirror.example/debian",
            "file:///debian",
            "https://mirror.example/debian?x=1",
        ):
            with self.subTest(bad=bad):
                self.assertFalse(wex_update.is_valid_debian_uri(bad))
        # an entry that names Debian's keyring may have any path, but no other scheme and no password
        self.assertTrue(wex_update.is_valid_debian_uri("http://mirror.example/trixie", names_keyring=True))
        for bad in ("file:///debian", "http://user:word@mirror.example/debian"):
            with self.subTest(bad=bad):
                self.assertFalse(wex_update.is_valid_debian_uri(bad, names_keyring=True))

    def test_only_ours_are_updated(self):
        out = "\n".join([
            "Inst libc6 [2.41-1] (2.41-2 Debian:13/stable [amd64])",
            "Inst wineexplorer [11.19+a-1] (11.19+b-1 WineExplorer:stable [amd64]) []",
            "Inst wineexplorer-session [11.19+a-1] (11.19+b-1 WineExplorer:stable [all])",
            "Conf libc6 (2.41-2 Debian:13/stable [amd64])",
        ])
        self.assertEqual(wex_update.parse_simulation(out)[0], ("libc6", "2.41-1", "2.41-2"))
        saved = wex_update.installed_version, wex_update.simulate

        def plan(upgrade, install):
            def simulate(args):
                res = upgrade if args[0] == "upgrade" else install
                if isinstance(res, Exception):
                    raise res
                return res
            wex_update.simulate = simulate
            return wex_update.make_plan({})

        libc = [("libc6", "2.41-1", "2.41-2")]
        newer = [("wineexplorer-session", "11.19+a-1", "11.19+b-1")]
        try:
            wex_update.installed_version = lambda pkg: "11.19+a-1"
            due = plan(wex_update.parse_simulation(out), newer)
            self.assertEqual((due.state, due.action), ("due", ("install", "--no-remove", "wineexplorer-session")))
            self.assertEqual(plan(libc, []), wex_update.Plan("none"))
            self.assertEqual(plan(libc, newer), wex_update.Plan("later"))
            held = plan(libc, wex_update.UpdateError("unmet dependencies"))
            self.assertEqual((held.state, held.action, held.reason), ("held-back", (), "unmet dependencies"))
            # at 0 % APT still names it to one computer in a hundred
            wex_update.simulate = lambda args: newer
            self.assertEqual(wex_update.make_plan({}, {("wineexplorer-session", "11.19+b-1")}), wex_update.Plan("later"))
        finally:
            wex_update.installed_version, wex_update.simulate = saved

    def test_refused_in_simulated_action_returns_none(self):
        """S2: when the simulated action contains any refused version, make_plan() returns none."""
        saved = wex_update.installed_version, wex_update.simulate, wex_update.load_refused_versions
        try:
            wex_update.installed_version = lambda pkg: "11.19+a-1"
            # Only wineexplorer is refused, while upgrade still lists wineexplorer-session as due.
            wex_update.load_refused_versions = lambda: {"wineexplorer": {"11.19+b-1"}}

            def simulate(args):
                if args[0] == "upgrade":
                    return [("wineexplorer-session", "11.19+a-1", "11.19+b-1")]
                return [
                    ("wineexplorer", "11.19+a-1", "11.19+b-1"),
                    ("wexcomp", "11.19+a-1", "11.19+b-1"),
                    ("wineexplorer-session", "11.19+a-1", "11.19+b-1"),
                ]

            wex_update.simulate = simulate
            self.assertEqual(wex_update.make_plan({}), wex_update.Plan("none"))
        finally:
            wex_update.installed_version, wex_update.simulate, wex_update.load_refused_versions = saved

    def test_iter_packages(self):
        h = "b" * 64
        text = (f"Package: a\nVersion: 1:2-3\nArchitecture: amd64\nDescription: x\n Package: not a field\nSize: 5\nSHA256: {h}\n\n"
                f"Package: broken\nVersion: 1\n\nPackage: b\nVersion: 2\nArchitecture: all\nSize: 6\nSHA256: {h}\n").encode()
        want = {"a_1%3a2-3_amd64.deb": (5, h, "a", "1:2-3"), "b_2_all.deb": (6, h, "b", "2")}
        with tempfile.TemporaryDirectory() as tmp:
            for name, data in (("Packages", text), ("Packages.xz", lzma.compress(text)), ("Packages.gz", gzip.compress(text))):
                path = Path(tmp) / name
                path.write_bytes(data)
                out = {}
                wex_update.collect_packages(wex_update.iter_packages(path), out)
                self.assertEqual(out, want, name)

    def test_parse_proxy_dump_filters_strictly(self):
        dump = "\n".join([
            'Acquire::http::Proxy "http://127.0.0.1:3142";',
            'Acquire::https::Proxy::deb.debian.org "DIRECT";',
            'APT::Get::AllowUnauthenticated "true";',
            'DPkg::Pre-Invoke { "id"; };',
            'Acquire::http::Proxy "http://evil"; rm -rf /; #";',
            'Acquire::http::Proxy::evil "ftp://bad";',
        ])
        self.assertEqual(
            wex_update.parse_proxy_dump(dump),
            [
                "-o", "Acquire::http::Proxy=http://127.0.0.1:3142",
                "-o", "Acquire::https::Proxy::deb.debian.org=DIRECT",
            ],
        )

    def test_parse_sha256_section(self):
        h = "a" * 64
        parsed = wex_update.parse_sha256_section(f" {h} 42 main/binary-amd64/Packages\n")
        self.assertEqual(parsed, {"main/binary-amd64/Packages": (42, h)})
        for bad in (
            f" {h} 42 ../evil",
            f" {h} 42 /etc/passwd",
            " short 42 main/binary-amd64/Packages",
        ):
            with self.subTest(bad=bad):
                with self.assertRaises(wex_update.UpdateError):
                    wex_update.parse_sha256_section(bad)

    def test_config_files_and_no_key_material(self):
        apt_conf = (UPDATE_DIR / "apt.conf").read_text(encoding="utf-8")
        self.assertIn("apt.conf(5) order of reading", apt_conf)
        for key in (
            "Dir::Etc::Parts",
            "Dir::Etc::main",
            'Dir::Etc::machine-id "/etc/machine-id";',
            'Dir::Bin::ischroot "/bin/false";',      # or the phasing is ignored in the service's sandbox
            "Dir::Etc::SourceList",
            "Dir::Etc::SourceParts",
            "Dir::Etc::Preferences",
            "Dir::Etc::PreferencesParts",
            "Dir::State::lists",
            "Dir::Cache",
            "Dir::State::status",
            "Dir::State::extended_states",
            "DPkg::Lock::Timeout",
            'APT::Get::AllowUnauthenticated "false";',
            'Acquire::AllowInsecureRepositories "false";',
            'Acquire::AllowDowngradeToInsecureRepositories "false";',
            "--force-confdef",
            "--force-confold",
        ):
            self.assertIn(key, apt_conf)

        prefs_self = (UPDATE_DIR / "preferences-self").read_text(encoding="utf-8")
        self.assertIn("Pin: release o=WineExplorer", prefs_self)
        self.assertIn("Pin-Priority: -1", prefs_self)
        self.assertIn("Pin-Priority: 500", prefs_self)

        prefs_sys = (UPDATE_DIR / "preferences-system").read_text(encoding="utf-8")
        self.assertIn("Pin: release a=now", prefs_sys)
        self.assertIn("Pin-Priority: 100", prefs_sys)
        self.assertIn("Pin-Priority: -1", prefs_sys)

        source_conf = (UPDATE_DIR / "source.conf").read_text(encoding="utf-8")
        self.assertIn("url = https://updates.invalid/", source_conf)
        self.assertIn("suite = stable", source_conf)

        # No key material in any file introduced by U1.
        for path in (
            WEX_REPO_PATH,
            WEX_UPDATE_APT_PATH,
            PACKAGE_KEYRING,
            LAB_SCRIPT,
            UPDATE_DIR / "apt.conf",
            UPDATE_DIR / "preferences-self",
            UPDATE_DIR / "preferences-system",
            UPDATE_DIR / "source.conf",
        ):
            text = path.read_text(encoding="utf-8")
            self.assertNotIn("-----BEGIN PGP PRIVATE KEY BLOCK-----", text, str(path))
            self.assertNotIn("-----BEGIN PGP PUBLIC KEY BLOCK-----", text, str(path))

    def test_shell_scripts_syntax(self):
        bash = shutil.which("bash")
        if os.name == "nt":
            for cand in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe"):
                if Path(cand).is_file():
                    bash = cand
                    break
        if not bash:
            self.skipTest("bash not found")
        for script in (PACKAGE_KEYRING, LAB_SCRIPT):
            with self.subTest(script=script.name):
                res = subprocess.run([bash, "-n", str(script)], capture_output=True, text=True, check=False)
                self.assertEqual(res.returncode, 0, res.stderr)


import os  # noqa: E402

if __name__ == "__main__":
    unittest.main()
