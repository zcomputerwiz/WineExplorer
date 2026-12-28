#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for commit-derived wineexplorer and wineexplorer-session package versions."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(os.path.dirname(os.path.realpath(__file__))).parent
PACKAGE_WINE = ROOT / "installer" / "package-wine.sh"
BUILD_ISO = ROOT / "installer" / "build-iso.sh"
BUILD_TEST_ISO = ROOT / "installer" / "tests" / "build-test-iso.sh"

# What the packages of the last shipped batch depend on (batch 1273). An installed machine without a network cannot get anything
# else: dpkg leaves the package unpacked, as in batch 1269's check. A name may leave these lists, none may join them. What is new
# goes into Recommends and the image's package list, and the scripts manage without it.
SESSION_DEPENDS = (
    "wineexplorer, wexcomp, acl, logrotate, libcap2-bin, libpam0g, libpam-runtime, libsodium23, locales, lightdm, lightdm-gtk-greeter, "
    "accountsservice, xterm, xorg, xserver-xorg-video-all, xserver-xorg-input-all, x11-xserver-utils, "
    "x11-utils, xdotool, libfdisk1, libblkid1, ncurses-bin, desktop-base, python3, python3-dbus, "
    "python3-gi, vulkan-tools, winetricks, cabextract, zenity, pkexec, xvfb, xauth"
)
WINE_DEPENDS = (
    "libc6, libasound2t64, libavcodec61, libavformat61, libcapi20-3t64, libcups2t64, libdbus-1-3, "
    "libfontconfig1, libfreetype6, libgdk-pixbuf-2.0-0, libgettextpo0, libgl1, libglu1-mesa, "
    "libgnutls30t64, libgphoto2-6t64, libgstreamer-plugins-base1.0-0, libkrb5-3, libldap2, libncursesw6, "
    "libopenal1, libosmesa6, libpcap0.8t64, libpcsclite1, libpulse0, librsvg2-common, libsdl2-2.0-0, "
    "libssl3t64, libudev1, libunwind8, libusb-1.0-0, libv4l-0t64, libvulkan1, libwayland-client0, "
    "libx11-6, libxcomposite1, libxcursor1, libxdamage1, libxext6, libxfixes3, libxi6, libxinerama1, "
    "libxkbfile1, libxkbregistry0, libxml2, libxmu6, libxrandr2, libxrender1, libxslt1.1, libxt6t64, "
    "libxtst6, libxxf86dga1, libxxf86vm1, zlib1g, fontconfig, fonts-dejavu-core, fonts-liberation, "
    "fonts-liberation-sans-narrow, fonts-crosextra-carlito, fonts-crosextra-caladea, fonts-noto-core, "
    "fonts-noto-cjk, fonts-noto-color-emoji, fonts-comic-neue, fonts-cascadia-code, fonts-texgyre, "
    "fonts-ipafont-gothic, fonts-ipafont-mincho, fonts-unfonts-core"
)


def find_bash():
    if os.name == "nt":
        for candidate in (
            r"C:\Program Files\Git\bin\bash.exe",
            r"C:\Program Files\Git\usr\bin\bash.exe",
        ):
            if os.path.isfile(candidate):
                return candidate
    bash = shutil.which("bash")
    if bash:
        return bash
    raise unittest.SkipTest("bash not found")


BASH = None


def setUpModule():
    global BASH
    BASH = find_bash()


def run_print_versions(script, env=None, cwd=None, what="--print-versions"):
    full_env = os.environ.copy()
    full_env.pop("SOURCE_DATE_EPOCH", None)
    if env is not None:
        full_env.update(env)
    return subprocess.run(
        [BASH, str(script), what],
        capture_output=True, text=True, env=full_env, cwd=cwd, check=False,
    )


def parse_versions(stdout):
    parsed = {}
    for line in stdout.strip().splitlines():
        key, value = line.split("=", 1)
        parsed[key] = value
    return parsed


def copy_package_script(dest_root):
    installer_dir = Path(dest_root) / "installer"
    installer_dir.mkdir(parents=True, exist_ok=True)
    target = installer_dir / "package-wine.sh"
    shutil.copy2(PACKAGE_WINE, target)
    os.chmod(target, 0o755)
    return target


def git_run(repo, *args, env=None):
    full_env = os.environ.copy()
    full_env.update({
        "GIT_AUTHOR_NAME": "Test User",
        "GIT_AUTHOR_EMAIL": "test@example.invalid",
        "GIT_COMMITTER_NAME": "Test User",
        "GIT_COMMITTER_EMAIL": "test@example.invalid",
        "GIT_AUTHOR_DATE": "2026-12-22T02:12:00-06:00",
        "GIT_COMMITTER_DATE": "2026-12-22T02:12:00-06:00",
    })
    if env:
        full_env.update(env)
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True, text=True, env=full_env, check=False,
    )
    if result.returncode != 0:
        raise AssertionError(f"git {' '.join(args)} failed: {result.stderr}")
    return result.stdout.strip()


class TestPackageVersions(unittest.TestCase):
    def test_env_override_and_reproducibility(self):
        suffix = "wex20261222081200.2478c3d1ced0"
        with tempfile.TemporaryDirectory() as tmp:
            script = copy_package_script(tmp)
            first = run_print_versions(script, env={"WEX_PACKAGE_VERSION_SUFFIX": suffix})
            second = run_print_versions(script, env={"WEX_PACKAGE_VERSION_SUFFIX": suffix})
        self.assertEqual(first.returncode, 0, first.stderr)
        self.assertEqual(second.returncode, 0, second.stderr)
        self.assertEqual(first.stdout, second.stdout)
        self.assertEqual(first.stderr, "")
        self.assertEqual(parse_versions(first.stdout), {
            "wineexplorer": f"11.19+{suffix}-1",
            "wineexplorer-session": f"1.0+{suffix}-1",
        })

    def test_invalid_env_override_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            script = copy_package_script(tmp)
            for bad in ("bad/suffix", "-1", "wex bad", "wex:1", "wex_1"):
                with self.subTest(bad=bad):
                    result = run_print_versions(script, env={"WEX_PACKAGE_VERSION_SUFFIX": bad})
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("Invalid WEX_PACKAGE_VERSION_SUFFIX", result.stderr)

    def test_git_checkout_clean_dirty_and_env_precedence(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "repo"
            repo.mkdir()
            script = copy_package_script(repo)
            tracked = repo / "tracked.txt"
            tracked.write_text("one\n", encoding="utf-8")
            git_run(repo, "init", "-q")
            git_run(repo, "add", "installer/package-wine.sh", "tracked.txt")
            git_run(repo, "commit", "-q", "-m", "initial")
            commit = git_run(repo, "rev-parse", "HEAD")
            # 2026-12-22T02:12:00-06:00 == 2026-12-22T08:12:00Z
            expected_suffix = f"wex20261222081200.{commit[:12]}"

            clean_env = {"WEX_PACKAGE_VERSION_SUFFIX": ""}
            first = run_print_versions(script, env=clean_env)
            second = run_print_versions(script, env=clean_env)
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(first.stdout, second.stdout)
            self.assertEqual(first.stderr, "")
            self.assertEqual(parse_versions(first.stdout), {
                "wineexplorer": f"11.19+{expected_suffix}-1",
                "wineexplorer-session": f"1.0+{expected_suffix}-1",
            })

            # Untracked files do not mark the checkout dirty.
            (repo / "untracked.txt").write_text("ignored\n", encoding="utf-8")
            untracked = run_print_versions(script, env=clean_env)
            self.assertEqual(untracked.returncode, 0, untracked.stderr)
            self.assertEqual(parse_versions(untracked.stdout), {
                "wineexplorer": f"11.19+{expected_suffix}-1",
                "wineexplorer-session": f"1.0+{expected_suffix}-1",
            })

            # Unstaged tracked change adds .dirty.
            tracked.write_text("two\n", encoding="utf-8")
            dirty = run_print_versions(script, env=clean_env)
            self.assertEqual(dirty.returncode, 0, dirty.stderr)
            self.assertEqual(parse_versions(dirty.stdout), {
                "wineexplorer": f"11.19+{expected_suffix}.dirty-1",
                "wineexplorer-session": f"1.0+{expected_suffix}.dirty-1",
            })

            # Staged tracked change also adds .dirty.
            git_run(repo, "add", "tracked.txt")
            staged = run_print_versions(script, env=clean_env)
            self.assertEqual(staged.returncode, 0, staged.stderr)
            self.assertEqual(parse_versions(staged.stdout), {
                "wineexplorer": f"11.19+{expected_suffix}.dirty-1",
                "wineexplorer-session": f"1.0+{expected_suffix}.dirty-1",
            })

            # Explicit variable overrides even a dirty checkout.
            override = run_print_versions(script, env={"WEX_PACKAGE_VERSION_SUFFIX": "wex20261223000000.abcdef012345"})
            self.assertEqual(override.returncode, 0, override.stderr)
            self.assertEqual(parse_versions(override.stdout), {
                "wineexplorer": "11.19+wex20261223000000.abcdef012345-1",
                "wineexplorer-session": "1.0+wex20261223000000.abcdef012345-1",
            })

    def test_packages_have_the_commits_time(self):
        """OS-154: SOURCE_DATE_EPOCH is the commit's, so the same commit gives the same packages. The check that builds
        them twice is installer/tests/test-packages-twice.sh."""
        def source_date(script, **env):
            result = run_print_versions(script, env=env, what="--print-source-date")
            self.assertEqual(result.returncode, 0, result.stderr)
            return result.stdout.strip()

        commit_time = "1797927120"   # 2026-12-22T08:12:00Z
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "repo"
            repo.mkdir()
            script = copy_package_script(repo)
            (repo / "tracked.txt").write_text("one\n", encoding="utf-8")
            git_run(repo, "init", "-q")
            git_run(repo, "add", "installer/package-wine.sh", "tracked.txt")
            git_run(repo, "commit", "-q", "-m", "initial")
            clean = {"WEX_PACKAGE_VERSION_SUFFIX": ""}
            self.assertEqual(source_date(script, **clean), commit_time)
            self.assertEqual(source_date(script, TZ="Pacific/Auckland", **clean), commit_time)
            # an exported commit: from its suffix
            self.assertEqual(source_date(script, WEX_PACKAGE_VERSION_SUFFIX="wex20261222081200.2478c3d1ced0"), commit_time)
            # the caller's own is taken
            self.assertEqual(source_date(script, SOURCE_DATE_EPOCH="1000000000", **clean), "1000000000")
            # with changes the packages differ, and need times that differ: an update looks at them
            self.assertEqual(source_date(script, WEX_PACKAGE_VERSION_SUFFIX="wex20261222081200.2478c3d1ced0.dirty"), "none")
            (repo / "tracked.txt").write_text("two\n", encoding="utf-8")
            self.assertEqual(source_date(script, **clean), "none")
        for name in ("package-wine.sh", "package-wexcomp.sh"):
            lines = (ROOT / "installer" / name).read_text(encoding="utf-8").splitlines()
            self.assertIn("umask 022", lines, name)
            self.assertTrue(any("export" in line and "SOURCE_DATE_EPOCH" in line for line in lines), name)

    def test_wine_is_built_with_its_commits_time(self):
        """OS-154: the linkers write SOURCE_DATE_EPOCH into each DLL. Wine's build and the packages' "make install" get the same."""
        helper = ROOT / "scripts" / "lib" / "wine-source-date.sh"
        with tempfile.TemporaryDirectory() as tmp:
            wine, build = Path(tmp) / "wine", Path(tmp) / "build" / "wow64"
            wine.mkdir()
            build.mkdir(parents=True)

            def date():
                result = subprocess.run([BASH, str(helper), str(build)], capture_output=True, text=True, check=False)
                return result.returncode, result.stdout.strip()

            self.assertEqual(date(), (1, ""))            # nothing configured
            (build / "Makefile").write_text("CC = gcc\nsrcdir = ../../wine\n", encoding="utf-8")
            self.assertEqual(date(), (1, ""))            # sources without git
            (wine / "configure").write_text("one\n", encoding="utf-8")
            git_run(wine, "init", "-q")
            git_run(wine, "add", "configure")
            git_run(wine, "commit", "-q", "-m", "initial")
            self.assertEqual(date(), (0, "1797927120"))
        for user in ("scripts/lab/wex-make.sh", "installer/package-wine.sh"):
            self.assertIn("lib/wine-source-date.sh", (ROOT / user).read_text(encoding="utf-8"), user)

    def test_wine_is_configured_without_the_folders_name(self):
        """OS-154: the compilers write the same folder into Wine's files, whatever the folders of the build and the sources are."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve() / "checkout"
            for name in ("installer", "wine"):
                (root / name).mkdir(parents=True)
            script = root / "installer" / "configure-wine.sh"
            script.write_bytes((ROOT / "installer" / "configure-wine.sh").read_bytes())
            configure = root / "wine" / "configure"
            configure.write_bytes(b'#!/bin/sh\npwd -P\necho "$0"\nfor arg; do echo "$arg"; done\n')
            configure.chmod(0o755)
            env = {key: value for key, value in os.environ.items() if key not in ("CFLAGS", "CXXFLAGS", "CROSSCFLAGS")}

            def run(*args, **more):
                return subprocess.run([BASH, str(script), *args], capture_output=True, text=True, check=False, env={**env, **more})

            for folder, source, args in ((None, "../../wine", ()), ("out/of/here", "../../../wine", ("--disable-tests",))):
                result = run(*([str(root / folder)] if folder else []), *args, CXXFLAGS="-O1")
                self.assertEqual(result.returncode, 0, result.stderr)
                build, *command = result.stdout.splitlines()
                self.assertTrue(build.endswith("/checkout/" + (folder or "build/wow64")), build)
                maps = (f"-ffile-prefix-map={build}=/usr/src/wineexplorer/build/wow64 "
                        f"-ffile-prefix-map={source}=/usr/src/wineexplorer/wine")
                # as arguments: "config.status --recheck" keeps those, and forgets CROSSCFLAGS from the environment
                self.assertEqual(command, [f"{source}/configure", "--enable-archs=i386,x86_64", "--prefix=/usr/local",
                                           f"CFLAGS=-g -O2 {maps}", f"CXXFLAGS=-O1 {maps}", f"CROSSCFLAGS=-g -O2 {maps}", *args])
            self.assertNotEqual(run(str(root / "a folder")).returncode, 0)      # a space would end the flag
            makefile = root / "build" / "wow64" / "Makefile"
            build = run().stdout.splitlines()[0]
            new = f"-g -O2 -ffile-prefix-map={build}=/usr/src/wineexplorer/build/wow64"
            for flags, status in (((new, new, new), 0), ((new, "-g -O2", new), 1), ((new, new, "-g -O2"), 1)):
                lines = zip(("CFLAGS", "i386_CFLAGS", "x86_64_CFLAGS"), flags)
                makefile.write_text("".join(f"{name} = {value}\n" for name, value in lines), encoding="utf-8")
                self.assertEqual(run().returncode, status, flags)      # make would keep what is compiled with other flags

    def test_git_worktree_dot_git_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            main = Path(tmp) / "main"
            wt = Path(tmp) / "wt"
            main.mkdir()
            copy_package_script(main)
            git_run(main, "init", "-q")
            git_run(main, "add", "installer/package-wine.sh")
            git_run(main, "commit", "-q", "-m", "initial")
            commit = git_run(main, "rev-parse", "HEAD")
            git_run(main, "worktree", "add", "-q", "--detach", str(wt), commit)
            self.assertTrue((wt / ".git").is_file())
            result = run_print_versions(wt / "installer" / "package-wine.sh", env={"WEX_PACKAGE_VERSION_SUFFIX": ""})
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(parse_versions(result.stdout), {
                "wineexplorer": f"11.19+wex20261222081200.{commit[:12]}-1",
                "wineexplorer-session": f"1.0+wex20261222081200.{commit[:12]}-1",
            })

    def test_no_git_checkout_falls_back_with_warning(self):
        with tempfile.TemporaryDirectory() as tmp:
            # Plain directory outside any git repo.
            plain = Path(tmp) / "plain"
            script = copy_package_script(plain)
            result = run_print_versions(script, env={"WEX_PACKAGE_VERSION_SUFFIX": ""})
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("WARNING:", result.stderr)
            self.assertEqual(parse_versions(result.stdout), {
                "wineexplorer": "11.19-wineexplorer1",
                "wineexplorer-session": "1.0-1",
            })

            # Directory nested inside an enclosing git repo without its own .git.
            outer = Path(tmp) / "outer"
            outer.mkdir()
            git_run(outer, "init", "-q")
            (outer / "dummy.txt").write_text("x\n", encoding="utf-8")
            git_run(outer, "add", "dummy.txt")
            git_run(outer, "commit", "-q", "-m", "outer")
            nested_script = copy_package_script(outer / "export")
            nested = run_print_versions(nested_script, env={"WEX_PACKAGE_VERSION_SUFFIX": ""})
            self.assertEqual(nested.returncode, 0, nested.stderr)
            self.assertIn("WARNING:", nested.stderr)
            self.assertEqual(parse_versions(nested.stdout), {
                "wineexplorer": "11.19-wineexplorer1",
                "wineexplorer-session": "1.0-1",
            })

    def test_missing_git_binary_falls_back_with_warning(self):
        dirname_bin = shutil.which("dirname")
        if os.name == "nt":
            # Git Bash prepends /usr/bin on Windows, which holds git alongside dirname.
            git_dir = Path(BASH).parent.parent / "usr" / "bin"
            if (git_dir / "dirname.exe").is_file():
                dirname_bin = str(git_dir / "dirname.exe")
        if not dirname_bin:
            self.skipTest("dirname not found; cannot build minimal PATH without git")
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "repo"
            repo.mkdir()
            script = copy_package_script(repo)
            git_run(repo, "init", "-q")
            git_run(repo, "add", "installer/package-wine.sh")
            git_run(repo, "commit", "-q", "-m", "initial")

            fake_bin = Path(tmp) / "bin"
            fake_bin.mkdir()
            link_path = fake_bin / Path(dirname_bin).name
            try:
                os.symlink(dirname_bin, link_path)
            except OSError:
                shutil.copy2(dirname_bin, link_path)
            if os.name == "nt":
                # On Windows Git Bash, copy nothing else and disable git via a failing shim?
                # No: if git is in /usr/bin and Git Bash finds it anyway, skip this subtest.
                check_git = subprocess.run(
                    [BASH, "-c", "command -v git"],
                    capture_output=True, text=True,
                    env={"PATH": str(fake_bin)}, check=False,
                )
                if check_git.returncode == 0:
                    self.skipTest("Git Bash still exposes git on PATH; run on Linux to test missing git")

            result = subprocess.run(
                [BASH, str(script), "--print-versions"],
                capture_output=True, text=True,
                env={"PATH": str(fake_bin), "WEX_PACKAGE_VERSION_SUFFIX": ""},
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("WARNING:", result.stderr)
            self.assertEqual(parse_versions(result.stdout), {
                "wineexplorer": "11.19-wineexplorer1",
                "wineexplorer-session": "1.0-1",
            })

    def test_release_file(self):
        suffix = "wex20261222081200.2478c3d1ced0"

        def release(script, **env):
            full_env = {**os.environ, "WEX_PACKAGE_VERSION_SUFFIX": suffix, "WEX_BUILD_NUMBER": "", **env}
            return subprocess.run([BASH, str(script), "--print-release"], capture_output=True, text=True, env=full_env, check=False)

        with tempfile.TemporaryDirectory() as tmp:
            script = copy_package_script(tmp)
            first = release(script, WEX_BUILD_NUMBER="1276")
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(first.stdout, 'NAME="WineExplorer"\nVERSION="1.0"\nSTAGE="Preview"\nBUILD="1276"\n'
                                           f'PACKAGE_VERSION="1.0+{suffix}-1"\n')
            self.assertEqual(first.stdout, release(script, WEX_BUILD_NUMBER="1276").stdout)
            self.assertNotIn("BUILD=", release(script).stdout)
            for bad in ("12a", "-1", "1 2", "1276\n", "123456789", "$(id)"):
                with self.subTest(bad=bad):
                    result = release(script, WEX_BUILD_NUMBER=bad)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("Invalid WEX_BUILD_NUMBER", result.stderr)
                    self.assertEqual(result.stdout, "")
            sourced = subprocess.run([BASH, "-c", 'eval "$1"; echo "$NAME|$VERSION|$STAGE|$BUILD|$PACKAGE_VERSION"', "x", first.stdout],
                                     capture_output=True, text=True, check=False)
            self.assertEqual(sourced.stdout, f"WineExplorer|1.0|Preview|1276|1.0+{suffix}-1\n")
        pkg = PACKAGE_WINE.read_text(encoding="utf-8")
        self.assertIn('print_release > "$STAGE_SESSION/usr/lib/wineexplorer/release"', pkg)
        self.assertIn('WEX_BUILD_NUMBER="${WEX_BUILD_NUMBER:-}"', BUILD_ISO.read_text(encoding="utf-8"))
        self.assertIn('WEX_BUILD_NUMBER="${WEX_BUILD_NUMBER:-}"', BUILD_TEST_ISO.read_text(encoding="utf-8"))

    def test_scripts_syntax_and_wiring(self):
        for path in (PACKAGE_WINE, BUILD_ISO, BUILD_TEST_ISO):
            with self.subTest(script=path.name):
                res = subprocess.run([BASH, "-n", str(path)], capture_output=True, text=True, check=False)
                self.assertEqual(res.returncode, 0, res.stderr)

        pkg = PACKAGE_WINE.read_text(encoding="utf-8")
        iso = BUILD_ISO.read_text(encoding="utf-8")
        test_iso = BUILD_TEST_ISO.read_text(encoding="utf-8")

        self.assertIn("Version: $WINE_VERSION", pkg)
        self.assertIn("Version: $SESSION_VERSION", pkg)
        self.assertIn("wineexplorer_${WINE_VERSION}_amd64.deb", pkg)
        self.assertIn("wineexplorer-session_${SESSION_VERSION}_all.deb", pkg)
        self.assertIn("Replaces: wineexplorer (<< 11.19-wineexplorer2)", pkg)
        self.assertIsNone(re.search(r"^Version:\s*(11\.19-wineexplorer1|1\.0-1)\s*$", pkg, re.M))
        self.assertNotIn('wineexplorer_11.19-wineexplorer1_amd64.deb', pkg)
        self.assertNotIn('wineexplorer-session_1.0-1_all.deb', pkg)
        self.assertIn('WEX_PACKAGE_VERSION_SUFFIX="${WEX_PACKAGE_VERSION_SUFFIX:-}"', iso)
        self.assertIn('WEX_PACKAGE_VERSION_SUFFIX="wex${WEX_COMMIT_TIME}.${WEX_REV:0:12}"', test_iso)
        self.assertIn('WEX_PACKAGE_VERSION_SUFFIX="$WEX_PACKAGE_VERSION_SUFFIX"', test_iso)
        self.assertIn('rev-parse "$REV^{commit}"', test_iso)

    def test_dpkg_compare_versions(self):
        dpkg = shutil.which("dpkg")
        if not dpkg:
            self.skipTest("dpkg not installed; skipping dpkg --compare-versions checks")
        checks = [
            ("11.19-wineexplorer1", "lt", "11.19+wex20261222081200.2478c3d1ced0-1"),
            ("11.19-wineexplorer2", "lt", "11.19+wex20261222081200.2478c3d1ced0-1"),
            ("11.19-wineexplorer1", "lt", "11.19-wineexplorer2"),
            ("1.0-1", "lt", "1.0+wex20261222081200.2478c3d1ced0-1"),
            ("11.19+wex20261222081200.2478c3d1ced0-1", "lt", "11.19+wex20261222081200.2478c3d1ced0.dirty-1"),
            ("11.19+wex20261222081200.2478c3d1ced0.dirty-1", "lt", "11.19+wex20261222081201.000000000000-1"),
            ("1.0+wex20261222081200.2478c3d1ced0-1", "lt", "1.0+wex20261222081201.000000000000-1"),
        ]
        for left, op, right in checks:
            with self.subTest(left=left, op=op, right=right):
                res = subprocess.run([dpkg, "--compare-versions", left, op, right], check=False)
                self.assertEqual(res.returncode, 0, f"expected {left} {op} {right}")

    def test_no_new_dependencies(self):
        text = PACKAGE_WINE.read_text(encoding="utf-8")
        session = re.findall(r"\nDepends: (wineexplorer, wexcomp[^\n]*)", text)
        wine = re.findall(r'\nWINE_DEPS="([^"]*)"', text)
        self.assertEqual((len(session), len(wine)), (1, 2))
        for now, shipped in ((session[0], SESSION_DEPENDS), (", ".join(wine), WINE_DEPENDS)):
            def names(value):
                return {name.strip() for name in value.split(",") if name.strip() not in ("", "$WINE_DEPS")}
            self.assertEqual(names(now) - names(shipped), set(), "new dependencies: an update without a network would fail")


if __name__ == "__main__":
    unittest.main()
