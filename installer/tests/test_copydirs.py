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
                        str(source / "liveuser.c"), str(source / "previous.c"), str(source / "secureboot.c"), str(source / "setuplog.c"), "-o", str(cls.program), *flags.stdout.split()], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def test_partitions_that_cannot_be_mounted(self):
        result = subprocess.run([str(self.program)], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def stage(self, root, choice):
        script = 'mount --bind /usr "$0/usr" && chroot "$0" /copy-test copy "$1"'
        result = subprocess.run(["unshare", "--mount", "--propagation", "private", "sh", "-c", script, str(root), str(choice)],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(hasattr(os, "geteuid") and os.geteuid() == 0 and shutil.which("unshare"), "requires root and unshare")
    def test_the_whole_copy_stage(self):
        """In a root of its own: onto an empty partition, over an old system, and again after a cut in the copy. The new system is the same
        each time, and nothing of the layout comes into an old home."""
        with tempfile.TemporaryDirectory(prefix="wex-copystage-") as directory:
            root = Path(directory)
            target = root / "target"

            def write(path, text, uid=0):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text)
                os.chown(root / path, uid, uid)

            def tree(folder):
                found = {}
                for path in sorted(folder.rglob("*")):
                    st = path.lstat()
                    found[str(path.relative_to(folder))] = (st.st_uid, st.st_gid, st.st_mode, os.readlink(path) if path.is_symlink() else
                                                            path.read_text() if path.is_file() else "")
                return found

            homes = ("administrator", "fresh")   # the live system, which is copied
            for name in homes:
                write(f"home/{name}/.bashrc", "new", 1000)
                write(f"home/{name}/Templates/letter", "new", 1000)
                for folder in (root / "home" / name, root / "home" / name / "Templates"):
                    os.chown(folder, 1000, 1000)
                    folder.chmod(0o700)
            write("etc/issue", "new")
            write("etc/tool", "new")
            (root / "etc/tool").chmod(0o4755)
            write("var/spool/empty/file", "x")
            write("setup/layout.inf", '[WinntDirectories]\n1 = "/"\n2 = "/etc"\n3 = "/home"\n4 = "/usr"\n5 = "/var/spool/empty"\n' +
                  "".join(f'{n}0 = "/home/{name}"\n{n}1 = "/home/{name}/Templates"\n' for n, name in enumerate(homes, 1)) +
                  "[SourceDisksFiles]\netc/issue = 1,,3,,,,,1,,1,issue\netc/tool = 1,,3,,,,,1,,1,tool\n" +
                  "".join(f"home/{name}/{file} = 1,,3,,,,,2,,1,x\n" for name in homes for file in (".bashrc", "Templates/letter")) +
                  '[Links]\nbin = "usr/bin"\nvar/lib/absolute = "/etc/issue"\n' +
                  "".join(f'home/{name}/link = "new"\nhome/{name}/more/link = "new"\n' for name in homes))
            shutil.copy(self.program, root / "copy-test")
            for name in ("bin", "sbin", "lib", "lib64"):
                (root / name).symlink_to("usr/" + name)
            (root / "usr").mkdir()
            (root / "run").mkdir()

            target.mkdir()
            self.stage(root, 0)
            fresh = tree(target)
            self.assertEqual(sorted(os.listdir(target)), ["bin", "boot", "etc", "home", "usr", "var"])
            self.assertEqual(fresh["etc/tool"], (0, 0, stat.S_IFREG | 0o4755, "new"))
            self.assertEqual(fresh["home/administrator/Templates/letter"][0], 1000)
            self.assertEqual(fresh["var/lib/absolute"][3], "/etc/issue")
            self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o755)
            self.assertFalse([name for name, entry in fresh.items() if "new-system" in name + entry[3]])
            shutil.rmtree(target)

            write("target/etc/issue", "old")
            write("target/etc/cron.d/old", "old")
            write("target/home/administrator/.bashrc", "changed", 1003)
            (target / "home/administrator/link").symlink_to("old")
            os.chown(target / "home/administrator", 1003, 1003)
            write("target/new-system.part/etc/half", "half")   # a copy before this one was cut
            (target / "new-system.part/home").symlink_to("../home")
            self.stage(root, 2)
            now = tree(target)
            old_home = {name: entry for name, entry in now.items() if name.startswith("home/administrator")}
            self.assertEqual(old_home["home/administrator"][:3], (0, 0, stat.S_IFDIR | 0o700))
            self.assertEqual(old_home["home/administrator/.bashrc"], (1003, 1003, stat.S_IFREG | 0o644, "changed"))
            self.assertEqual(old_home["home/administrator/link"][3], "old")
            self.assertEqual(len(old_home), 3)
            self.assertEqual((target / "previous-system/etc/issue").read_text(), "old")
            self.assertEqual(sorted(os.listdir(target / "previous-system")), ["etc"])
            self.assertFalse((target / "previous-system.2").exists())
            self.assertEqual((target / "home/.previous-owners").read_text(), "1003:1003 administrator\n")

            def new(entries):
                return {name: entry for name, entry in entries.items()
                        if not name.startswith(("home/administrator", "home/.previous-owners", "previous-system"))}
            self.assertEqual(new(now), new(fresh))


if __name__ == "__main__":
    unittest.main()
