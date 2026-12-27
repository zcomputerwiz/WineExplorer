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
import time
import unittest

HERE = Path(__file__).resolve().parent
TEXTSETUP = HERE.parent / "textsetup"
ROOT = HERE.parents[1]
DRIVER = r"""
#include "previous.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static int until;
static void cut(const char *what) { if (!until--) { printf("%s\n", what); fflush(stdout); _exit(9); } }
static void measured(const char *what) { printf("measured %s\n", what); }
int main(int argc, char **argv)
{
    uint64_t have, need;
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "aside")) {
        if (argc > 3) { until = atoi(argv[3]); previous_system_step = cut; }
        return !put_previous_system_aside(argv[2]);
    }
    if (!strcmp(argv[1], "unpart")) return !remove_new_system_part(argv[2]);
    if (!strcmp(argv[1], "start")) return !start_new_system(argv[2]);
    if (!strcmp(argv[1], "publish")) {
        if (argc > 3) { until = atoi(argv[3]); previous_system_step = cut; }
        return !publish_new_system(argv[2]);
    }
    if (!strcmp(argv[1], "list") || !strcmp(argv[1], "delete")) {
        PreviousSystem systems[8], wanted = { 0 };
        size_t count = list_previous_systems(argv[2], systems, 0, 8), i;
        struct stat st;
        char from[512], to[512];

        for (i = 0; i < count; ++i) {
            if (!strcmp(argv[1], "list")) printf("%s %llu %lld\n", systems[i].name, (unsigned long long)systems[i].mb, (long long)systems[i].made);
            else if (!strcmp(systems[i].name, argv[3])) wanted = systems[i];
        }
        if (!strcmp(argv[1], "list")) return 0;
        snprintf(from, sizeof(from), "%s/%s", argv[2], argv[3]);
        if (!wanted.name[0] && !stat(from, &st)) wanted.inode = st.st_ino;   /* none of the list: no reason but its name */
        snprintf(wanted.name, sizeof(wanted.name), "%s", argv[3]);
        if (argc > 4) {   /* another folder has the name now */
            snprintf(to, sizeof(to), "%s/moved", argv[2]);
            if (rename(from, to)) return 7;
            snprintf(to, sizeof(to), "%s/%s", argv[2], argv[4]);
            if (rename(to, from)) return 7;
        }
        i = delete_previous_system(argv[2], &wanted);
        if (argc > 4) return i == DELETE_OTHER_FOLDER ? 5 : 6;
        if (i != DELETE_DONE) return 1;
        /* the list again */
        previous_system_step = measured;
        count = list_previous_systems(argv[2], systems, count, 8);
        for (i = 0; i < count; ++i) printf("%s %llu\n", systems[i].name, (unsigned long long)systems[i].mb);
        return 0;
    }
    if (!strcmp(argv[1], "finish")) return !finish_copy(argv[2]);
    if (!strcmp(argv[1], "swap")) return !remove_old_swapfile(argv[2]);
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
                        str(TEXTSETUP / "previous.c"), "-o", str(cls.program)], check=True)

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

    def test_a_second_old_system(self):
        self.old_system()
        self.homes()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.old_system("second")
        os.chown(self.root / "home/bob", 1005, 1005)   # a new account has had it
        (self.root / "previous-system").chmod(0o755)
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.check_aside("previous-system.2", "second")
        self.assertEqual(stat.S_IMODE((self.root / "previous-system").stat().st_mode), 0o700)
        self.assertEqual((self.root / "previous-system/usr/bin/tool").read_text(), "old")
        self.assertEqual(sorted((self.root / "home/.previous-owners").read_text().splitlines()), ["1001:1001 anna", "1005:1005 bob"])

    # the copy of the new system: what screen_copy does around these functions is in test_copydirs.py

    NEW = {"etc/passwd": "new", "usr/bin/tool": "new", "var/lib/x": "new", "home/administrator/.bashrc": "new", "home/fresh/.bashrc": "new"}

    def copy_new(self):
        self.assertEqual(self.run_driver("start").returncode, 0)
        part = self.root / "new-system.part"
        self.assertEqual((part.stat().st_uid, stat.S_IMODE(part.stat().st_mode)), (0, 0o700))
        for path, text in self.NEW.items():
            write(part / path, text, 1000 if path.startswith("home") else 0)
        for name in ("administrator", "fresh"):
            os.chown(part / "home" / name, 1000, 1000)
        for name in ("bin", "lib"):
            (part / name).symlink_to("usr/" + name)

    def setup_again(self):
        for step in ("unpart", "aside"):
            self.assertEqual(self.run_driver(step).returncode, 0, step)
        self.copy_new()
        self.assertEqual(self.run_driver("publish").returncode, 0)

    def check_new(self, folders):
        """the new system is there, the old homes are as they were, and there are at most so many folders of old systems"""
        self.assertEqual({name for name in os.listdir(self.root) if not name.startswith("previous-system")},
                         {"etc", "usr", "var", "home", "bin", "lib"})
        for path in ("etc/passwd", "usr/bin/tool", "var/lib/x", "home/fresh/.bashrc"):
            self.assertEqual((self.root / path).read_text(), "new")
        home = self.root / "home"
        for name, uid in (("anna", 1001), ("bob", 1000), ("administrator", 1003)):
            self.assertEqual(os.listdir(home / name), ["letter.txt"])
            self.assertEqual((home / name / "letter.txt").read_text(), name)
            self.assertEqual(((home / name).stat().st_uid, (home / name / "letter.txt").stat().st_uid), (0, uid))
        owners = (home / ".previous-owners").read_text().splitlines()
        self.assertLessEqual({"1000:1000 bob", "1001:1001 anna", "1003:1003 administrator"}, set(owners))
        previous = sorted(name for name in os.listdir(self.root) if name.startswith("previous-system"))
        self.assertIn(previous, [["previous-system"], ["previous-system", "previous-system.2"]][:folders])
        self.assertEqual((self.root / "previous-system/usr/bin/tool").read_text(), "old")
        self.assertFalse([name for name in tree(self.root) if "new-system.part" in name])

    def old_with_homes(self):
        for path in self.root.iterdir():
            shutil.rmtree(path) if path.is_dir() and not path.is_symlink() else path.unlink()
        self.old_system()
        self.homes()
        write(self.root / "home/administrator/letter.txt", "administrator", 1003)   # the image has this one, too
        os.chown(self.root / "home/administrator", 1003, 1003)

    def test_a_cut_before_each_rename_of_the_new_system(self):
        steps = []
        for number in range(100):
            self.old_with_homes()
            self.assertEqual(self.run_driver("aside").returncode, 0)
            self.copy_new()
            result = self.run_driver("publish", number)
            if result.returncode == 0:
                break
            self.assertEqual(result.returncode, 9, result.stderr)
            steps.append(result.stdout.strip())
            self.setup_again()
            self.check_new(2)
        self.check_new(1)
        self.assertEqual((self.root / "home/fresh").stat().st_uid, 1000)
        self.assertEqual(sorted(steps[:4]), ["bin", "etc", "lib", "var"])
        self.assertEqual((steps[4], sorted(steps[5:7]), steps[7:]), ("home", ["administrator", "fresh"], ["usr", "the rest"]))

    def test_a_cut_in_the_copy(self):
        for half in (0, 1, 3):
            self.old_with_homes()
            self.assertEqual(self.run_driver("aside").returncode, 0)
            self.copy_new()
            for path in list(self.NEW)[half:]:
                (self.root / "new-system.part" / path).unlink()
            self.setup_again()
            self.check_new(1)   # it has left nothing

    def test_the_new_system_goes_over_nothing(self):
        self.copy_new()
        write(self.root / "etc/passwd", "old")
        self.assertEqual(self.run_driver("publish").returncode, 1)
        self.assertEqual((self.root / "etc/passwd").read_text(), "old")

    def traps(self, folder):
        """links to the homes and other file systems in a folder that is to be removed: a shell line that mounts them, and what must stay"""
        stays = self.root / "elsewhere"
        for name in ("tmpfs", "bound", "file"):
            write(folder / name / "x", "x")
        write(stays / "precious", "precious\n")
        (folder / "home").symlink_to("../home")
        (folder / "letter").symlink_to("../home/anna/letter.txt")
        os.link(self.root / "home/anna/letter.txt", folder / "second-name")
        os.mkfifo(folder / "fifo")
        return (f'set -e; mount --bind "{stays}" "{folder}/bound"; mount --bind "{stays}/precious" "{folder}/file/x"; '
                f'mount -t tmpfs tmpfs "{folder}/tmpfs"; echo precious >"{folder}/tmpfs/precious"; set +e; ')

    def in_a_namespace(self, script):
        return subprocess.run(["unshare", "--mount", "--propagation", "private", "bash", "-c", script, str(self.program), str(self.root)],
                              capture_output=True, text=True)

    @unittest.skipUnless(shutil.which("unshare"), "requires unshare")
    def test_what_a_removal_does_not_enter(self):
        for folder, remove in (("new-system.part", '"$0" unpart "$1"'), ("previous-system.2", '"$0" delete "$1" previous-system.2')):
            self.old_with_homes()
            before = tree(self.root / "home")
            mounts = self.traps(self.root / folder)
            result = self.in_a_namespace(f'{mounts} {remove}; echo $?; cat "$1/{folder}/tmpfs/precious" "$1/{folder}/file/x"; ls "$1/{folder}"')
            self.assertEqual(result.stdout.split(), ["1", "precious", "precious", "bound", "file", "tmpfs"], result.stderr)
            self.assertEqual((self.root / "elsewhere/precious").read_text(), "precious\n")
            self.assertEqual(tree(self.root / "home"), before)
            if folder == "new-system.part":   # Setup goes on: it moves with the old system
                self.assertEqual(self.in_a_namespace(mounts.replace("set +e; ", "") + '"$0" aside "$1"').returncode, 0)
                self.assertTrue((self.root / "previous-system" / folder).is_dir())
            else:   # nothing is mounted there now
                self.assertEqual(self.run_driver("delete", folder).returncode, 0)
                self.assertFalse((self.root / folder).exists())
            self.assertEqual({name for name in tree(self.root / "home") if "letter" in name}, {name for name in before if "letter" in name})

    def test_a_removal_of_a_link_a_file_and_a_deep_folder(self):
        write(self.root / "home/anna/letter.txt", "anna", 1001)
        part = self.root / "new-system.part"
        part.symlink_to("home")
        self.assertEqual(self.run_driver("unpart").returncode, 0)
        self.assertFalse(os.path.lexists(part))
        self.assertEqual((self.root / "home/anna/letter.txt").read_text(), "anna")
        part.write_text("x")
        self.assertEqual(self.run_driver("unpart").returncode, 0)
        self.assertEqual(self.run_driver("unpart").returncode, 0)   # there is none
        write(part / "deep-1/x", "x")
        fd = os.open(part, os.O_RDONLY)
        for _ in range(3000):   # longer than a path can be, and more than a process may open
            os.mkdir("folder", dir_fd=fd)
            below = os.open("folder", os.O_RDONLY, dir_fd=fd)
            os.close(fd)
            fd = below
        os.close(fd)
        self.assertEqual(self.run_driver("unpart").returncode, 0)
        self.assertEqual(os.listdir(self.root), ["home"])

    def test_a_folder_that_is_another_one_now(self):
        """the list was made before the journal was read"""
        for name in ("previous-system", "previous-system.2", "previous-system.3"):
            write(self.root / name / "srv/letter", name)
        self.assertEqual(self.run_driver("delete", "previous-system.2", "previous-system.3").returncode, 5)
        self.assertEqual((self.root / "previous-system.2/srv/letter").read_text(), "previous-system.3")
        self.assertEqual((self.root / "moved/srv/letter").read_text(), "previous-system.2")
        self.assertEqual(self.run_driver("delete", "previous-system.2").returncode, 0)
        self.assertEqual(sorted(os.listdir(self.root)), ["moved", "previous-system"])

    def test_the_folders_that_can_be_deleted(self):
        before = int(time.time())
        for name in ("previous-system", "previous-system.3", "previous-system.12", "previous-system.part", "previous-systems", "new-system.part"):
            write(self.root / name / "srv/film", "x" * (3 << 20))
        write(self.root / "previous-system.2", "no folder")
        (self.root / "previous-system.4").symlink_to("previous-system")
        write(self.root / "home/anna/letter.txt", "anna", 1001)
        (self.root / "previous-system/srv/twice").write_text("y" * (2 << 20))
        os.link(self.root / "previous-system/srv/twice", self.root / "twice")   # its removal gives no room
        os.sync()
        lines = [line.split() for line in self.run_driver("list").stdout.splitlines()]
        self.assertEqual([line[:2] for line in lines], [["previous-system", "3"], ["previous-system.3", "3"], ["previous-system.12", "3"]])
        self.assertTrue(all(before - 2 <= int(line[2]) <= time.time() for line in lines), lines)
        for name in ("previous-system.part", "previous-system.2", "previous-system.4", "previous-system.", "previous-systems", "home", "..",
                     "previous-system/srv", "previous-system.99"):
            self.assertEqual(self.run_driver("delete", name).returncode, 1, name)
        result = self.run_driver("delete", "previous-system.3")
        self.assertEqual((result.returncode, result.stdout), (0, "previous-system 3\nprevious-system.12 3\n"))   # none is measured again
        self.assertEqual(sorted(os.listdir(self.root)), sorted(["previous-system", "previous-system.12", "previous-system.part", "previous-systems",
                         "new-system.part", "previous-system.2", "previous-system.4", "home", "twice"]))
        self.assertEqual((self.root / "previous-system/srv/film").stat().st_size, 3 << 20)

    def test_nothing_there(self):
        for name in ("lost+found", "home"):
            (self.root / name).mkdir()
        self.assertEqual(self.run_driver("aside").returncode, 0)
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ["home", "lost+found"])
        self.assertEqual(list((self.root / "home").iterdir()), [])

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
        write(self.root / "new-system.part/usr/bin/a", "a" * (400 << 20))
        os.sync()
        have_then, need = map(int, self.run_driver("room", layout).stdout.split())
        self.assertAlmostEqual(have_then, have, delta=200)
        self.assertEqual(need, 8960 + 2)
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

    def test_the_folder_of_a_domain(self):
        out = self.shell(r"""
            mkdir -p /home/CORP/anna /home/CORP/.x; cd /home/CORP; cp /bin/true anna/rootshell; chmod 6755 anna/rootshell; cp /bin/true .x/capable
            setcap cap_setuid+ep .x/capable; mknod anna/disk b 7 99; chown 20001:20001 anna anna/disk; chmod 666 anna/disk; ln -s /bin/true anna/link
            echo x >anna/letter; chown 20001:20001 anna/letter; chmod 755 .; before=$(stat -c %a /bin/true); cd /
            "$H" --clean CORP 2>/dev/null && echo "an open folder was taken"; stat -c '%a' /home/CORP/anna/rootshell
            aside; [ -e /home/.previous-owners ] && echo "it is in the list"
            "$H" --clean CORP; "$H" --clean none; cd /home/CORP
            stat -c '%u %a %n' . anna anna/rootshell anna/disk anna/letter; getcap .x/capable; [ "$(stat -c %a /bin/true)" = "$before" ]
        """)
        self.assertEqual(out.splitlines(), ["6755", "0 700 .", "20001 755 anna", "0 755 anna/rootshell", "0 600 anna/disk", "20001 644 anna/letter"])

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
