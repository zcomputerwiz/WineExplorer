#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Setup over an old system that is left intact (OS-146): installer/textsetup/previous.c and scripts/wex-home-handover.py.

Needs root (owners are given and changed) and gcc; "previous" folders are made in a temporary folder, and useradd runs in a mount
namespace of its own with copies of /etc and /home. Not covered: a whole installation, and an old /home on a partition of its own."""
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
TEXTSETUP = HERE.parent / "textsetup"
ROOT = HERE.parents[1]
DRIVER = r"""
#include "previous.h"
#include "copydirs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int until;
static void cut(const char *what) { if (!until--) { printf("%s\n", what); fflush(stdout); _exit(9); } }
int main(int argc, char **argv)
{
    uint64_t have, need;
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "aside")) {
        if (argc > 3) { until = atoi(argv[3]); previous_system_step = cut; }
        return !put_previous_system_aside(argv[2]);
    }
    if (!strcmp(argv[1], "mark")) return !mark_unfinished_copy(argv[2]);
    if (!strcmp(argv[1], "finish")) return !finish_copy(argv[2]);
    if (!strcmp(argv[1], "swap")) return !remove_old_swapfile(argv[2]);
    if (!strcmp(argv[1], "oldhome")) return !is_old_home(argv[2], argv[3]);
    if (!strcmp(argv[1], "folders")) return !copy_layout_directories(fopen(argv[3], "r"), argv[4], argv[2]);
    if (strcmp(argv[1], "room") || !room_beside_previous_system(argv[2], argv[3], &have, &need)) return 1;
    printf("%llu %llu\n", (unsigned long long)have, (unsigned long long)need);
    return 0;
}
"""


def write(path, text, uid=0, gid=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    os.chown(path, uid, uid if gid is None else gid)


def tree(root):
    """every name with its owner, mode and contents (the folder root itself apart)"""
    found = {}
    for path in sorted(root.rglob("*")):
        st = path.lstat()
        found[str(path.relative_to(root))] = (st.st_uid, st.st_gid, st.st_mode,
                                              os.readlink(path) if path.is_symlink() else path.read_text() if path.is_file() else "")
    return found


@unittest.skipUnless(hasattr(os, "geteuid") and os.geteuid() == 0, "requires root")
class PreviousSystemTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="wex-previous-build-")
        cls.program = Path(cls.build.name) / "driver"
        source = Path(cls.build.name) / "driver.c"
        source.write_text(DRIVER)
        subprocess.run(["gcc", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-D_GNU_SOURCE", "-I", str(TEXTSETUP), str(source),
                        str(TEXTSETUP / "previous.c"), str(TEXTSETUP / "copydirs.c"), "-o", str(cls.program)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="wex-previous-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def run_driver(self, *args):
        return subprocess.run([str(self.program), args[0], str(self.root), *map(str, args[1:])], capture_output=True, text=True)

    def old_system(self, word="old"):
        root = self.root
        write(root / "etc/cron.d/backup", word)
        write(root / "etc/sudoers.d/anna", "anna ALL=(ALL) ALL")
        write(root / "etc/systemd/system/miner.service", word)
        write(root / "etc/passwd", "anna:x:1001:1001::/home/anna:/bin/sh\n")
        write(root / "usr/bin/tool", word)
        write(root / "var/lib/wineexplorer/machine/system.reg", word)
        write(root / "root/notes", word)
        write(root / "boot/vmlinuz-6", word)
        for name in ("bin", "sbin", "lib", "lib64"):
            (root / name).symlink_to("usr/" + name)
        (root / "vmlinuz").symlink_to("boot/vmlinuz-6")

    def homes(self):
        for name, uid in (("anna", 1001), ("bob", 1000)):
            home = self.root / "home" / name
            write(home / "letter.txt", name, uid)
            os.chown(home, uid, uid)
            home.chmod(0o755)
        write(self.root / "srv/www/index.html", "srv", 33)
        write(self.root / "data/film", "data", 1001)
        write(self.root / "home/readme", "no folder", 1001)
        (self.root / "home/readme").chmod(0o4755)
        (self.root / "home/elsewhere").symlink_to("../data")
        write(self.root / "home/shared/tool", "root's", 0)
        (self.root / "home/shared").chmod(0o755)
        os.chown(self.root / "home", 1001, 1001)
        (self.root / "home").chmod(0o777)

    def check_aside(self, folder="previous-system", word="old"):
        old = self.root / folder
        self.assertEqual(stat.S_IMODE(old.stat().st_mode), 0o700)
        self.assertEqual(old.stat().st_uid, 0)
        for path in ("etc/cron.d/backup", "etc/systemd/system/miner.service", "usr/bin/tool", "root/notes", "boot/vmlinuz-6",
                     "var/lib/wineexplorer/machine/system.reg"):
            self.assertEqual((old / path).read_text(), word)
        self.assertTrue((old / "etc/sudoers.d/anna").exists())
        self.assertEqual(os.readlink(old / "bin"), "usr/bin")
        for name in ("etc", "usr", "var", "root", "boot", "bin", "sbin", "lib", "lib64", "vmlinuz", "previous-system.part"):
            self.assertFalse(os.path.lexists(self.root / name), name)

    def check_homes(self):
        home = self.root / "home"
        self.assertEqual(sorted((home / ".previous-owners").read_text().splitlines()), ["1000:1000 bob", "1001:1001 anna"])
        self.assertEqual(stat.S_IMODE((home / ".previous-owners").stat().st_mode), 0o600)
        for name, uid in (("anna", 1001), ("bob", 1000)):
            st = (home / name).stat()
            self.assertEqual((st.st_uid, st.st_gid, stat.S_IMODE(st.st_mode)), (0, 0, 0o700))
            self.assertEqual((home / name / "letter.txt").stat().st_uid, uid)
        st = home.stat()
        self.assertEqual((st.st_uid, stat.S_IMODE(st.st_mode)), (0, 0o755))
        st = (home / "readme").stat()
        self.assertEqual((st.st_uid, stat.S_IMODE(st.st_mode), (home / "readme").read_text()), (0, 0o600, "no folder"))
        self.assertEqual(stat.S_IMODE((home / "shared").stat().st_mode), 0o700)
        self.assertFalse(os.path.lexists(home / "elsewhere"))
        old = self.root / "previous-system"
        self.assertEqual((old / "srv/www/index.html").stat().st_uid, 33)
        self.assertEqual((old / "data/film").stat().st_uid, 1001)
        self.assertEqual(os.readlink(old / "home/elsewhere"), "../data")

    def test_the_old_system_is_moved_and_the_homes_are_closed(self):
        self.old_system()
        self.homes()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.check_aside()
        self.check_homes()
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ["home", "previous-system"])

    def test_a_cut_before_each_step_and_a_second_run(self):
        steps = []
        for number in range(100):
            for path in self.root.iterdir():
                shutil.rmtree(path) if path.is_dir() and not path.is_symlink() else path.unlink()
            self.old_system()
            self.homes()
            before = {name: entry[3] for name, entry in tree(self.root).items() if entry[3]}
            result = self.run_driver("aside", number)
            if result.returncode == 0:
                break
            self.assertEqual(result.returncode, 9, result.stderr)
            steps.append(result.stdout.strip())
            # nothing is lost meanwhile
            now = {name.replace("previous-system.part/", "").replace("previous-system/", ""): entry[3]
                   for name, entry in tree(self.root).items()}
            self.assertEqual({name: now.get(name) for name in before}, before, steps[-1])
            self.assertEqual(self.run_driver("aside").returncode, 0, steps[-1])
            self.check_aside()
            self.check_homes()
        self.assertEqual(steps[0], ".previous-owners")
        self.assertEqual(sorted(steps[1:5]), ["anna", "bob", "readme", "shared"])
        self.assertEqual(steps[5], "previous-system.part")
        self.assertEqual(sorted(steps[6:-2]), sorted("bin boot data etc lib lib64 root sbin srv usr var vmlinuz".split()))
        self.assertEqual(steps[-2:], ["elsewhere", "previous-system"])

    def test_a_copy_that_was_interrupted_is_no_old_system(self):
        self.old_system()
        self.homes()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(self.run_driver("mark").returncode, 0)
        write(self.root / "usr/bin/new", "half")
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertTrue((self.root / "usr/bin/new").exists())
        self.assertFalse((self.root / "previous-system.2").exists())
        self.assertEqual((self.root / "previous-system/usr/bin/tool").read_text(), "old")
        self.check_homes()
        # the finished one is an old system for the next Setup
        self.assertEqual(self.run_driver("finish").returncode, 0)
        shutil.rmtree(self.root / "usr")
        self.old_system("second")
        os.chown(self.root / "home/bob", 1005, 1005)   # a new account has had it
        (self.root / "previous-system").chmod(0o755)
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.check_aside("previous-system.2", "second")
        self.assertEqual(stat.S_IMODE((self.root / "previous-system").stat().st_mode), 0o700)
        self.assertEqual((self.root / "previous-system/usr/bin/tool").read_text(), "old")
        self.assertEqual(sorted((self.root / "home/.previous-owners").read_text().splitlines()), ["1001:1001 anna", "1005:1005 bob"])

    def test_nothing_there(self):
        for name in ("lost+found", "home"):
            (self.root / name).mkdir()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ["home", "lost+found"])
        self.assertEqual(list((self.root / "home").iterdir()), [])

    def test_a_cut_right_after_the_mark(self):
        self.old_system()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(self.run_driver("mark").returncode, 0)
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), [".wineexplorer-setup-copying", "previous-system"])
        self.assertEqual(self.run_driver("finish").returncode, 0)
        self.assertEqual([p.name for p in self.root.iterdir()], ["previous-system"])

    def test_the_layout_has_a_home_that_is_there(self):
        """the image brings /home/administrator, and so did the old system"""
        self.old_system()
        for name, uid in (("administrator", 1003), ("root-owned", 0)):
            write(self.root / "home" / name / ".bashrc", "changed", uid)
            os.chown(self.root / "home" / name, uid, uid)
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.run_driver("mark")
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            for name in ("administrator", "administrator/Templates", "fresh"):
                (source / "home" / name).mkdir(parents=True)
                os.chown(source / "home" / name, 1000, 1000)
                (source / "home" / name).chmod(0o700)
            layout = source / "layout.inf"
            layout.write_text('[WinntDirectories]\n1 = "/home"\n2 = "/home/administrator"\n3 = "/home/administrator/Templates"\n'
                              '4 = "/home/fresh"\n')
            for _ in range(2):   # the second time after a cut: Setup's own folder is no old one
                self.assertEqual(self.run_driver("folders", layout, source).returncode, 0)
                self.assertEqual(self.run_driver("aside").returncode, 0)
        home = self.root / "home"
        self.assertEqual((home / "administrator").stat().st_uid, 0)
        self.assertEqual([p.name for p in (home / "administrator").iterdir()], [".bashrc"])
        self.assertEqual((home / "fresh").stat().st_uid, 1000)
        self.assertEqual((home / ".previous-owners").read_text(), "1003:1003 administrator\n")
        for path, old in (("home/administrator/.bashrc", True), ("/home/administrator", True), ("home/root-owned/x", True),
                          ("home/fresh/.bashrc", False), ("home/new/.bashrc", False), ("home", False), ("usr/bin/tool", False)):
            self.assertEqual(self.run_driver("oldhome", path).returncode == 0, old, path)

    def test_links_are_not_followed(self):
        self.old_system()
        outside = self.root / "data/outside"
        write(outside / "file", "x", 1001)
        os.chown(outside, 1001, 1001)
        (self.root / "home").mkdir()
        (self.root / "home/link").symlink_to("../data/outside")
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual((self.root / "previous-system/data/outside").stat().st_uid, 1001)

    def test_a_home_that_is_a_link_goes_with_the_old_system(self):
        self.old_system()
        write(self.root / "data/home/anna/letter", "x", 1001)
        (self.root / "home").symlink_to("data/home")
        (self.root / "tmp").symlink_to("var/tmp")
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(os.readlink(self.root / "previous-system/home"), "data/home")
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ["previous-system"])
        self.assertEqual((self.root / "previous-system/data/home/anna/letter").read_text(), "x")

    @unittest.skipUnless(shutil.which("mkfs.ext4"), "requires mkfs.ext4")
    def test_a_disk_that_is_full(self):
        image, base = self.root / "disk", self.root
        image.write_bytes(b"")
        os.truncate(image, 16 << 20)
        subprocess.run(["mkfs.ext4", "-q", "-m", "0", str(image)], check=True)
        self.root = base / "mounted"
        self.root.mkdir()
        if subprocess.run(["mount", "-o", "loop", str(image), str(self.root)], capture_output=True).returncode:
            self.skipTest("no loop devices")
        self.addCleanup(subprocess.run, ["umount", str(self.root)], check=True)
        self.old_system()
        self.homes()
        before = {name: entry[3] for name, entry in tree(self.root).items() if entry[3]}
        with open(self.root / "data/fill", "wb", buffering=0) as fill:
            try:
                while fill.write(b"x" * 1024):
                    pass
            except OSError:
                pass
        layout = base / "layout.inf"
        layout.write_text("[SourceDisksFiles]\nusr/bin/a = 1,,3000000,,,,,2,,1,a\n")
        have, need = map(int, self.run_driver("room", layout).stdout.split())
        self.assertEqual(have, 0)
        self.assertGreater(need, 8960)
        # (Setup does not begin then. Should the room end all the same: it is said, and nothing is lost)
        self.assertEqual(self.run_driver("aside").returncode, 1)
        now = {name.replace("previous-system.part/", ""): entry[3] for name, entry in tree(self.root).items()
               if not name.endswith("data/fill")}
        self.assertEqual({name: now.get(name) for name in before}, before)
        for folder in ("", "previous-system.part"):
            if (self.root / folder / "data/fill").exists():
                (self.root / folder / "data/fill").unlink()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.check_aside()
        self.check_homes()

    def test_what_cannot_be_moved_is_said(self):
        self.old_system()
        write(self.root / "previous-system.part", "no folder")
        self.assertEqual(self.run_driver("aside").returncode, 1)
        self.assertTrue((self.root / "etc/passwd").exists())

    def test_room(self):
        layout = self.root / "layout.inf"
        layout.write_text('[WinntDirectories]\n1 = "/"\n[SourceDisksFiles]\nusr/bin/a = 1,,3000000,,,,,2,,1,a\n'
                          'usr/bin/b = 1,,1,,,,,2,,1,b\n[Links]\nbin = usr/bin\n')
        have, need = map(int, self.run_driver("room", layout).stdout.split())
        sv = os.statvfs(self.root)
        self.assertAlmostEqual(have, sv.f_bavail * sv.f_frsize >> 20, delta=200)
        self.assertEqual(need, 8960 + 2)
        # what an interrupted copy wrote already
        self.run_driver("mark")
        write(self.root / "usr/bin/a", "a" * 3000000)
        os.sync()
        self.assertEqual(self.run_driver("room", layout).stdout.split()[1], "8960")
        self.assertEqual(self.run_driver("room", self.root / "none").returncode, 1)

    def test_a_swap_file_goes_and_nothing_else(self):
        write(self.root / "swapfile", "a letter")
        self.assertEqual(self.run_driver("swap").returncode, 0)
        self.assertTrue((self.root / "swapfile").exists())
        self.assertEqual(self.run_driver("aside").returncode, 0)   # Setup's own does not go over it
        self.assertEqual((self.root / "previous-system/swapfile").read_text(), "a letter")
        page = os.sysconf("SC_PAGESIZE")
        (self.root / "swapfile").write_bytes(b"\0" * (page - 10) + b"SWAPSPACE2")
        self.assertEqual(self.run_driver("swap").returncode, 0)
        self.assertFalse((self.root / "swapfile").exists())


HANDOVER = r"""
set -e
cp -a /etc "$T/etc"; mkdir -p "$T/home"; mount --bind "$T/etc" /etc; mount --bind "$T/home" /home
mount -t tmpfs tmpfs /run; mkdir -p "$T/tools" /etc/shadow-maint/useradd-post.d
cp "$R/scripts/wex-home-handover.py" "$T/tools/wex-home-handover"; chmod 755 "$T/tools/wex-home-handover"
sed "s#/usr/local/sbin/#$T/tools/#" "$R/installer/useradd-post-home" >/etc/shadow-maint/useradd-post.d/50-wineexplorer-home
chmod 755 /etc/shadow-maint/useradd-post.d/50-wineexplorer-home
H="$T/tools/wex-home-handover"
home() { mkdir -p "/home/$1/.wine/drive_c" "/home/$1/Documents"; echo "$1" >"/home/$1/Documents/letter"; echo old >"/home/$1/.wine/system.reg"
         ln -s /etc/passwd "/home/$1/link"; echo x >"/home/$1/theirs"; chown -hR "$2:$2" "/home/$1"; chown 65500:65500 "/home/$1/theirs"; }
say() { stat -c '%u %n' "$@"; }
# only the homes: this folder has the tools of the test, too
aside() { mkdir "$T/disk" "$T/disk/home"; mount --bind "$T/home" "$T/disk/home"; "$D" aside "$T/disk"; }
"""


@unittest.skipUnless(hasattr(os, "geteuid") and os.geteuid() == 0 and shutil.which("useradd") and shutil.which("unshare"),
                     "requires root, useradd and unshare")
class HandoverTests(PreviousSystemTests):
    """with the real useradd; the numbers 50001 and 50002 are free on a computer"""
    for name in [n for n in dir(PreviousSystemTests) if n.startswith("test_")]:
        locals()[name] = None
    del name

    def shell(self, script):
        env = {"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "T": str(self.root), "R": str(ROOT), "D": str(self.program), "LC_ALL": "C.UTF-8"}
        result = subprocess.run(["unshare", "--mount", "--propagation", "private", "bash", "-c", HANDOVER + script],
                                env=env, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def test_two_homes_whose_numbers_are_exchanged(self):
        out = self.shell(r"""
            home anna 50001; home bob 50002; ln "$T/home/anna/Documents/letter" "$T/other-name"
            echo x >/home/anna/one; chown 50001:50001 /home/anna/one; ln /home/anna/one /home/anna/Documents/two
            aside                    # ($T/home is /home)
            useradd -m -u 50001 bob 2>/dev/null; say /home/bob /home/bob/Documents/letter /home/anna /home/anna/link /home/bob/theirs
            useradd -m -u 50002 anna 2>/dev/null; say /home/anna /home/anna/link /home/anna/Documents /home/anna/Documents/letter /home/anna/theirs /home/anna/one /home/anna/Documents/two
            stat -c '%a %n' /home/anna; stat -c '%u' /etc/passwd
            cat /home/anna/.wine.backup-*/prefix/system.reg; [ ! -e /home/anna/.wine ]; say /home/anna/.wine.backup-*/prefix | cut -d' ' -f1
            [ -e /home/.previous-owners ] || echo "no list"
        """)
        self.assertEqual(out.splitlines(), [
            "50001 /home/bob", "50001 /home/bob/Documents/letter", "0 /home/anna", "50001 /home/anna/link", "65500 /home/bob/theirs",
            "50002 /home/anna", "50002 /home/anna/link", "50002 /home/anna/Documents",
            "50001 /home/anna/Documents/letter",   # it has a second name elsewhere
            "65500 /home/anna/theirs", "50002 /home/anna/one", "50002 /home/anna/Documents/two",
            "700 /home/anna", "0", "old", "50002", "no list"])

    def test_a_name_that_is_new_and_a_home_that_waits(self):
        out = self.shell(r"""
            home anna 50001; aside
            useradd -m -u 50001 carl; say /home/carl /home/anna; cat /home/.previous-owners
        """)
        self.assertEqual(out.splitlines(), ["50001 /home/carl", "0 /home/anna", "50001:50001 anna"])

    def test_interrupted_and_finished_by_another_number(self):
        out = self.shell(r"""
            home anna 50001; aside; rm /etc/shadow-maint/useradd-post.d/50-wineexplorer-home
            useradd -m -u 50005 anna 2>/dev/null
            printf '50001:50001,50005:50005 anna\n' >/home/.previous-owners; chown 50005:50005 /home/anna/Documents   # cut in the middle
            "$H" --take-back anna; userdel -f anna; useradd -m -u 50007 anna 2>/dev/null; "$H" --pending
            say /home/anna /home/anna/Documents /home/anna/Documents/letter
            # and back again, as when the first start is interrupted: the folder waits for its name
            "$H" --take-back anna; userdel -f anna; say /home/anna; cat /home/.previous-owners
        """)
        self.assertEqual(out.splitlines()[-5:], ["50007 /home/anna", "50007 /home/anna/Documents", "50007 /home/anna/Documents/letter",
                                                 "0 /home/anna", "50007:50007 anna"])

    # What somebody could try with the old files, a name or the moment (the numbers: 50001 the old anna, 50002 the new one)

    def test_nothing_in_the_folder_gives_more_rights_than_its_owner_has(self):
        out = self.shell(r"""
            home anna 50001; cd /home/anna; cp /bin/true rootshell; chmod 6755 rootshell; cp /bin/true others; chown 50002 others; chmod 4755 others
            cp /bin/true capable; setcap cap_setuid+ep capable; mknod disk b 7 99; chown 50001 disk; chmod 666 disk
            cp /bin/true twice; chmod 4755 twice; ln twice again; cp /bin/true plain; chmod 2750 Documents; cd /
            aside; useradd -m -u 50002 anna 2>/dev/null; cd /home/anna
            stat -c '%u %a %n' . rootshell others disk twice plain Documents; getcap capable
        """)
        self.assertEqual(out.splitlines(), ["50002 700 .", "0 755 rootshell", "50002 755 others", "0 600 disk", "0 755 twice",
                                            "0 755 plain", "50002 2750 Documents"])

    def test_accounts_made_at_the_same_moment(self):
        out = self.shell(r"""
            names=$(echo u{1..12}); n=50100; for u in $names; do home $u $((n++)); done; aside
            n=50111; for u in $names; do useradd -M -u $((n--)) $u; done   # (-M: the hook runs for it, too)
            for i in 1 2 3 4 5; do
                for u in $names; do "$H" --take-back $u; done
                for u in $names; do "$H" $u >/dev/null & done; wait
                echo "$(stat -c %U /home/u* | sort -u | wc -l) $(ls -A /home | grep -c previous)"
            done
        """)
        self.assertEqual(out.splitlines(), ["12 0"] * 5)

    def test_a_file_that_cannot_be_changed_and_a_very_deep_folder(self):
        out = self.shell(r"""
            home anna 50001; chattr +i /home/anna/Documents/letter
            python3 -c "
import os
os.chdir('/home/anna')
for i in range(3000): os.mkdir('d'); os.chdir('d')
open('end', 'w').close(); os.chown('end', 50001, 50001)"
            aside; useradd -m -u 50002 anna 2>/dev/null
            say /home/anna /home/anna/Documents /home/anna/Documents/letter
            find /home/anna -name end -printf '%U end\n'; chattr -i /home/anna/Documents/letter; rm -rf /home/anna/d
        """)
        self.assertEqual(out.splitlines(), ["50002 /home/anna", "50002 /home/anna/Documents", "50001 /home/anna/Documents/letter",
                                            "50002 end"])

    def test_names_and_folders_that_are_not_the_accounts_own(self):
        out = self.shell(r"""
            home anna 50001; home root 50003; aside
            useradd -M -u 50002 -d /home/anna mallory; say /home/anna           # another name with that folder
            useradd -M -u 50004 -d /srv/anna anna; say /home/anna               # that name with another folder
            "$H" root; say /home/root; "$H" ../etc 2>/dev/null || true; "$H" "" || true; "$H" --pending; say /home/anna /etc
            mv /home/anna /home/moved; ln -s /etc /home/anna; usermod -d /home/anna anna; "$H" anna; say /home/anna/passwd /etc
        """)
        self.assertEqual(out.splitlines(), ["0 /home/anna", "0 /home/anna", "0 /home/root", "0 /home/anna", "0 /etc",
                                            "0 /home/anna/passwd", "0 /etc"])

    def test_the_administrators_old_home(self):
        out = self.shell(r"""
            home admin50 50001; echo changed >/home/admin50/.bashrc; chown 50001:50001 /home/admin50/.bashrc; aside
            echo 'admin50:x:50009:50009::/home/admin50:/bin/bash' >>/etc/passwd     # from the image: no useradd runs for it
            "$H" --pending >/dev/null; say /home/admin50 /home/admin50/.bashrc; cat /home/admin50/.bashrc; [ ! -e /home/admin50/.wine ]
            cat /home/admin50/.wine.backup-*/prefix/system.reg; ls -A /home
        """)
        self.assertEqual(out.splitlines(), ["50009 /home/admin50", "50009 /home/admin50/.bashrc", "changed", "old", "admin50"])

    def test_a_list_that_is_not_roots_counts_for_nothing(self):
        out = self.shell(r"""
            home anna 50001; aside; chown 50001 /home/.previous-owners
            useradd -m -u 50002 anna 2>/dev/null; say /home/anna /home/anna/Documents
        """)
        self.assertEqual(out.splitlines(), ["0 /home/anna", "50001 /home/anna/Documents"])


if __name__ == "__main__":
    unittest.main()
