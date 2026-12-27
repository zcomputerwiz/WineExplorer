#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise native directory copying, including an empty service-account home."""
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest


class DirectoryCopyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="wex-copydirs-")
        directory = Path(cls.build.name)
        driver = directory / "driver.c"
        driver.write_text("""
#include "copydirs.h"
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    FILE *file = fopen(argv[1], "r");
    if (!file) return 2;
    int result = copy_layout_directories(file, argv[2], argv[3]) ? 0 : 1;
    fclose(file);
    return result;
}
""")
        source = Path(__file__).resolve().parents[1] / "textsetup"
        cls.program = directory / "copydirs-test"
        subprocess.run(["gcc", "-Wall", "-Wextra", "-Werror", "-I", str(source),
                        str(driver), str(source / "copydirs.c"), "-o", str(cls.program)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def test_empty_service_home_ownership_and_modes(self):
        with tempfile.TemporaryDirectory(prefix="wex-copydirs-root-") as directory:
            root = Path(directory)
            source, target = root / "source", root / "target"
            home = source / "var/lib/lightdm"
            home.mkdir(parents=True)
            target.mkdir()
            (source / "var").chmod(0o751)
            home.chmod(0o2750)
            if os.geteuid() == 0:
                os.chown(home, 213, 214)
                home.chmod(0o2750)
            layout = root / "layout.inf"
            layout.write_text('[WinntDirectories]\n1 = "/"\n2 = "/var"\n'
                              '3 = "/var/lib"\n4 = "/var/lib/lightdm"\n[SourceDisksFiles]\n')
            subprocess.run([str(self.program), str(layout), str(source), str(target)], check=True)
            for path in ("var", "var/lib", "var/lib/lightdm"):
                original, copied = (source / path).stat(), (target / path).stat()
                self.assertEqual((copied.st_uid, copied.st_gid, stat.S_IMODE(copied.st_mode)),
                                 (original.st_uid, original.st_gid, stat.S_IMODE(original.st_mode)))
            self.assertEqual(list((target / "var/lib/lightdm").iterdir()), [])

    def test_traversal_is_rejected(self):
        with tempfile.TemporaryDirectory(prefix="wex-copydirs-invalid-") as directory:
            root = Path(directory)
            layout = root / "layout.inf"
            layout.write_text('[WinntDirectories]\n1 = "/../outside"\n')
            result = subprocess.run([str(self.program), str(layout), str(root), str(root / "target")])
            self.assertEqual(result.returncode, 1)
            self.assertFalse((root / "outside").exists())


class MountTests(unittest.TestCase):
    """screens.c with stand-ins for system() and the screen: Setup copies nothing before both partitions are mounted."""

    @classmethod
    def setUpClass(cls):
        if not shutil.which("pkg-config") or subprocess.run(["pkg-config", "--exists", "ncursesw", "fdisk", "blkid"]).returncode:
            raise unittest.SkipTest("requires the libraries of text Setup")
        source = Path(__file__).resolve().parents[1] / "textsetup"
        cls.build = tempfile.TemporaryDirectory(prefix="wex-mount-")
        cls.program = Path(cls.build.name) / "mount-test"
        flags = subprocess.run(["pkg-config", "--cflags", "--libs", "ncursesw", "fdisk", "blkid"], capture_output=True, text=True, check=True)
        subprocess.run(["gcc", "-std=gnu11", "-D_GNU_SOURCE", "-I", str(source),
                        str(Path(__file__).resolve().parent / "test_textsetup_mount.c"), str(source / "ui.c"), str(source / "copydirs.c"),
                        str(source / "previous.c"), str(source / "secureboot.c"), "-o", str(cls.program), *flags.stdout.split()], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def test_partitions_that_cannot_be_mounted(self):
        result = subprocess.run([str(self.program)], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(hasattr(os, "geteuid") and os.geteuid() == 0 and shutil.which("unshare"), "requires root and unshare")
    def test_files_and_links_below_an_old_home(self):
        """The whole copy stage in a root of its own: what the layout has below an old home is not copied, all the rest is."""
        with tempfile.TemporaryDirectory(prefix="wex-copystage-") as directory:
            root = Path(directory)

            def write(path, text, uid=0):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text)
                os.chown(root / path, uid, uid)

            for name in ("administrator", "fresh"):   # the live system, which is copied
                write(f"home/{name}/.bashrc", "new", 1000)
                write(f"home/{name}/Templates/letter", "new", 1000)
                for folder in (root / "home" / name, root / "home" / name / "Templates"):
                    os.chown(folder, 1000, 1000)
                    folder.chmod(0o700)
            write("etc/issue", "new")
            write("target/etc/issue", "old")          # the old one
            write("target/home/administrator/.bashrc", "changed", 1003)
            (root / "target/home/administrator/link").symlink_to("old")
            os.chown(root / "target/home/administrator", 1003, 1003)
            write("setup/layout.inf", '[WinntDirectories]\n1 = "/etc"\n2 = "/home"\n'
                  '3 = "/home/administrator"\n4 = "/home/administrator/Templates"\n5 = "/home/fresh"\n6 = "/home/fresh/Templates"\n'
                  "[SourceDisksFiles]\netc/issue = 1,,3,,,,,1,,1,issue\n" +
                  "".join(f"home/{name}/{file} = 1,,3,,,,,2,,1,x\n" for name in ("administrator", "fresh")
                          for file in (".bashrc", "Templates/letter")) +
                  '[Links]\nbin = "usr/bin"\nhome/administrator/link = "new"\nhome/administrator/more/link = "new"\nhome/fresh/link = "new"\n')
            shutil.copy(self.program, root / "copy-test")
            for name in ("bin", "sbin", "lib", "lib64"):
                (root / name).symlink_to("usr/" + name)
            (root / "usr").mkdir()
            script = 'mount --bind /usr "$0/usr" && chroot "$0" /copy-test copy'
            target = root / "target"
            for run in ("the first", "after a cut"):   # nothing has taken the mark away: the second one goes on with the copy
                result = subprocess.run(["unshare", "--mount", "--propagation", "private", "sh", "-c", script, str(root)],
                                        capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, run + result.stdout + result.stderr)
                old = target / "home/administrator"
                self.assertEqual((old.stat().st_uid, stat.S_IMODE(old.stat().st_mode)), (0, 0o700), run)
                self.assertEqual(sorted(p.name for p in old.iterdir()), [".bashrc", "link"], run)
                self.assertEqual((old / ".bashrc").read_text(), "changed", run)
                self.assertEqual(os.readlink(old / "link"), "old", run)
                fresh = target / "home/fresh"
                self.assertEqual((fresh.stat().st_uid, (fresh / ".bashrc").stat().st_uid), (1000, 1000), run)
                self.assertEqual((fresh / "Templates/letter").read_text(), "new", run)
                self.assertEqual(os.readlink(fresh / "link"), "new", run)
                self.assertEqual(os.readlink(target / "bin"), "usr/bin", run)
                self.assertEqual((target / "etc/issue").read_text(), "new", run)
                self.assertEqual((target / "previous-system/etc/issue").read_text(), "old", run)
                self.assertFalse((target / "previous-system.2").exists(), run)


if __name__ == "__main__":
    unittest.main()
