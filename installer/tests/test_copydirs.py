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
    if (argc == 2) return set_aside_old_system(argv[1]) ? 0 : 1;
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


class OldSystemTests(DirectoryCopyTests):
    """Setup over an old WineExplorer without formatting (OS-146)."""
    test_empty_service_home_ownership_and_modes = test_traversal_is_rejected = None

    @staticmethod
    def write(path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def old_system(self, root, name):
        """an installed WineExplorer, as setup-machine-root.sh leaves it: the template's files are links into the machine root"""
        machine = root / "var/lib/wineexplorer/machine"
        self.write(machine / "system.reg", name)
        self.write(machine / "drive_c/windows/system32/kernel32.dll", name)
        self.write(root / "etc/wineexplorer/setup/stage-gui-done", "")
        self.write(root / "etc/wineexplorer/sysrun.conf", name)
        template = root / "etc/skel/.wine"
        (template / "drive_c").mkdir(parents=True)
        (template / "system.reg").symlink_to("/var/lib/wineexplorer/machine/system.reg")
        (template / "drive_c/windows").symlink_to("/var/lib/wineexplorer/machine/drive_c/windows")
        wants = root / "etc/systemd/system/multi-user.target.wants"
        wants.mkdir(parents=True, exist_ok=True)
        (wants / "wex-session0.service").symlink_to("/lib/systemd/system/wex-session0.service")
        self.write(root / "etc/systemd/system/wex-session0.service.d/machine-root.conf", name)

    def test_old_system_is_set_aside(self):
        with tempfile.TemporaryDirectory(prefix="wex-old-") as directory:
            root = Path(directory)
            self.old_system(root, "first")
            self.write(root / "home/anna/letter.txt", "mine")
            self.write(root / "etc/skel/.bashrc", "bash")
            wants = root / "etc/systemd/system/multi-user.target.wants"
            (wants / "cron.service").symlink_to("/lib/systemd/system/cron.service")
            subprocess.run([str(self.program), directory], check=True)
            for path in ("var/lib/wineexplorer", "etc/wineexplorer", "etc/skel/.wine", "etc/systemd/system/wex-session0.service.d"):
                self.assertFalse(os.path.lexists(root / path), path)
            self.assertEqual(os.listdir(wants), ["cron.service"])
            self.assertEqual((root / "home/anna/letter.txt").read_text(), "mine")
            self.assertEqual((root / "etc/skel/.bashrc").read_text(), "bash")
            old = root / "var/lib/wineexplorer.old"
            self.assertEqual(stat.S_IMODE(old.stat().st_mode), 0o700)
            self.assertEqual((old / "data/machine/system.reg").read_text(), "first")
            self.assertEqual((old / "settings/sysrun.conf").read_text(), "first")
            self.assertTrue((old / "template/system.reg").is_symlink())
            # once more, with a second one
            self.old_system(root, "second")
            subprocess.run([str(self.program), directory], check=True)
            self.assertEqual((old / "data/machine/system.reg").read_text(), "first")
            self.assertEqual((root / "var/lib/wineexplorer.old.2/data/machine/system.reg").read_text(), "second")

    def test_another_linux_is_left_alone(self):
        with tempfile.TemporaryDirectory(prefix="wex-other-") as directory:
            root = Path(directory)
            self.write(root / "etc/skel/.bashrc", "bash")
            self.write(root / "var/lib/dpkg/status", "")
            before = sorted(str(p) for p in root.rglob("*"))
            subprocess.run([str(self.program), directory], check=True)
            self.assertEqual(sorted(str(p) for p in root.rglob("*")), before)

    def test_what_cannot_be_moved_is_said(self):
        with tempfile.TemporaryDirectory(prefix="wex-full-") as directory:
            root = Path(directory)
            self.old_system(root, "first")
            self.write(root / "var/lib/x", "")
            shutil.rmtree(root / "etc/skel/.wine")
            shutil.move(root / "var/lib", root / "lib")
            self.write(root / "var/lib", "no folder")
            result = subprocess.run([str(self.program), directory])
            self.assertEqual(result.returncode, 1)
            self.assertTrue((root / "etc/wineexplorer/sysrun.conf").exists())


class MountTests(unittest.TestCase):
    """screens.c with stand-ins for system() and the screen: Setup copies nothing before both partitions are mounted."""

    @unittest.skipUnless(shutil.which("pkg-config") and subprocess.run(["pkg-config", "--exists", "ncursesw", "fdisk", "blkid"]).returncode == 0,
                         "requires the libraries of text Setup")
    def test_partitions_that_cannot_be_mounted(self):
        source = Path(__file__).resolve().parents[1] / "textsetup"
        with tempfile.TemporaryDirectory(prefix="wex-mount-") as directory:
            program = Path(directory) / "mount-test"
            flags = subprocess.run(["pkg-config", "--cflags", "--libs", "ncursesw", "fdisk", "blkid"], capture_output=True, text=True, check=True)
            subprocess.run(["gcc", "-std=gnu11", "-D_GNU_SOURCE", "-I", str(source),
                            str(Path(__file__).resolve().parent / "test_textsetup_mount.c"), str(source / "ui.c"), str(source / "copydirs.c"),
                            str(source / "secureboot.c"), "-o", str(program), *flags.stdout.split()], check=True)
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
