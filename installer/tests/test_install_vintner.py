#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Setup over an old WineExplorer: which start-up files install-vintner.sh takes off the boot storage partition, and which loader.conf
it replaces on the EFI system partition (B437).

The functions of the script run on folders; blkid is a stand-in that knows two partitions. No root."""
import os
import pathlib
import re
import subprocess
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parent.parent / "textsetup" / "install-vintner.sh"
OURS = "65894d58-53be-46c2-a03e-5a9c31d81489"
OTHER = "11111111-2222-3333-4444-555555555555"
GONE = "99999999-8888-7777-6666-555555555555"
OLD_FILES = ["EFI/Linux/vintner-recovery-a+3-0.efi", "EFI/Linux/vintner-recovery-b.efi", "EFI/vintner/vintner-os-1.efi", "grub/grub.cfg",
             "grub/grubenv", "loader/entries/vintner-os-1+3-0.conf", "loader/entries/vintner_variant-os-1-advanced.conf",
             "vintner/bios/os-1/vmlinuz", "vintner/bios/recovery-a/initrd.img", "vintner/state/recovery-keymap"]
FOREIGN = ["EFI/Linux/other-6.1.efi", "loader/entries/other.conf", "loader/loader.conf", "somebody/file.txt"]


def function(name):
    return re.search(r"^%s\(\) \{.*?^\}$" % name, SCRIPT.read_text(encoding="utf-8"), re.M | re.S).group(0)


@unittest.skipUnless(os.name == "posix", "runs a shell script")
class ClearOldInstallation(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.top = pathlib.Path(self.dir.name)
        self.storage = self.top / "storage"
        for name in OLD_FILES + FOREIGN:
            path = self.storage / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(name)
        tools = self.top / "bin"
        tools.mkdir()
        # a computer with the partitions OURS and OTHER
        (tools / "blkid").write_text('#!/bin/sh\ncase "$2" in PARTUUID=%s) echo /dev/vda4 ;; PARTUUID=%s) echo /dev/vda5 ;; *) exit 2 ;; esac\n'
                                     % (OURS, OTHER))
        (tools / "blkid").chmod(0o755)
        self.path = "%s:%s" % (tools, os.environ["PATH"])
        (self.top / "by-partuuid").mkdir()
        self.function = "BY_PARTUUID=%s\n%s" % (self.top / "by-partuuid", function("clear_old_installation"))

    def manifest(self, root, name="manifest-a"):
        path = self.storage / "vintner/state" / name
        path.write_text('{"format":1,"seq":5,"machine_id":"0","root":{"partuuid":"%s","uuid":"1"},"boot_storage":{"partuuid":"%s"},'
                        '"images":[{"generation":1}]}\n' % (root, OTHER))

    def run_it(self, root=OURS):
        result = subprocess.run(["sh", "-c", "set -eu\n%s\nclear_old_installation \"$1\" \"$2\"; echo went on" % self.function, "sh",
                                 str(self.storage), root], env={"PATH": self.path}, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(result.stdout.endswith("went on\n"), result.stdout)
        return result.stdout

    def left(self):
        return sorted(str(p.relative_to(self.storage)) for p in self.storage.rglob("*") if p.is_file())

    def test_the_system_that_was_on_this_partition(self):
        self.manifest(OURS)
        self.manifest(OURS, "manifest-b")
        self.assertIn("removed", self.run_it())
        self.assertEqual(self.left(), sorted(FOREIGN))

    def test_the_number_in_capitals(self):
        self.manifest(OURS.upper())
        self.run_it()
        self.assertEqual(self.left(), sorted(FOREIGN))

    def test_only_the_second_manifest_can_be_read(self):
        (self.storage / "vintner/state/manifest-a").write_bytes(b"\0" * 64)
        self.manifest(OURS, "manifest-b")
        self.run_it()
        self.assertEqual(self.left(), sorted(FOREIGN))

    def test_a_partition_that_is_gone(self):
        self.manifest(GONE)
        self.run_it()
        self.assertEqual(self.left(), sorted(FOREIGN))

    def test_an_installation_on_another_partition_stays(self):
        self.manifest(OTHER)
        self.assertIn("left as it is", self.run_it())
        self.assertEqual(self.left(), sorted(OLD_FILES + FOREIGN + ["vintner/state/manifest-a"]))

    def test_one_of_two_manifests_names_another_partition(self):
        for first, second in ((OURS, OTHER), (OTHER, OURS), (GONE, OTHER)):
            self.manifest(first)
            self.manifest(second, "manifest-b")
            self.assertIn("left as it is", self.run_it())
            self.assertEqual(self.left(), sorted(OLD_FILES + FOREIGN + ["vintner/state/manifest-a", "vintner/state/manifest-b"]))

    def test_a_partition_that_only_udev_knows(self):
        (self.top / "by-partuuid" / GONE).touch()
        self.manifest(GONE)
        self.assertIn("left as it is", self.run_it())
        self.assertEqual(self.left(), sorted(OLD_FILES + FOREIGN + ["vintner/state/manifest-a"]))

    def test_without_a_manifest_nothing_is_touched(self):
        self.assertEqual(self.run_it(), "went on\n")
        self.assertEqual(self.left(), sorted(OLD_FILES + FOREIGN))

    def test_a_manifest_that_cannot_be_read_is_for_vintner_to_refuse(self):
        (self.storage / "vintner/state/manifest-a").write_text("{")
        self.run_it()
        self.assertEqual(self.left(), sorted(OLD_FILES + FOREIGN + ["vintner/state/manifest-a"]))

    def test_it_runs_before_vintner_install(self):
        text = SCRIPT.read_text(encoding="utf-8")
        call = text.index('\nclear_old_installation "$TARGET$BS_DIR" "$ROOT_PARTUUID"\n')
        self.assertLess(text.index('mount -t vfat "$BS_PART"'), call)
        self.assertLess(call, text.index("in_target vintner install"))
        esp = text.index('\n    take_over_loader_conf "$TARGET/boot/efi" ')
        self.assertLess(text.index('mount -t vfat "$ESP_PART"'), esp)
        self.assertLess(text.index('dpkg-deb -x "$TARGET$WORK/vintner-platform.deb"'), esp)
        self.assertLess(esp, text.index("in_target vintner install"))


@unittest.skipUnless(os.name == "posix", "runs a shell script")
class TakeOverLoaderConf(unittest.TestCase):
    PAYLOAD = "# of this version\ndefault vintner-*\ntimeout 0\neditor no\nauto-entries no\n"

    def run_it(self, before):
        with tempfile.TemporaryDirectory() as name:
            top = pathlib.Path(name)
            (top / "payload.conf").write_text(self.PAYLOAD)
            (top / "esp/loader").mkdir(parents=True)
            conf = top / "esp/loader/loader.conf"
            if before is not None:
                conf.write_text(before)
            result = subprocess.run(["sh", "-c", "set -eu\n%s\ntake_over_loader_conf \"$1\" \"$2\"; echo went on" % function("take_over_loader_conf"),
                                     "sh", str(top / "esp"), str(top / "payload.conf")], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(result.stdout.endswith("went on\n"), result.stdout)
            self.assertEqual([p.name for p in (top / "esp/loader").iterdir()], [] if before is None else ["loader.conf"])
            return result.stdout != "went on\n", conf.read_text() if before is not None else None

    def test_the_menu_time_was_changed(self):
        self.assertEqual(self.run_it(self.PAYLOAD.replace("timeout 0", "timeout 5")), (True, self.PAYLOAD))

    def test_one_of_an_older_version(self):
        self.assertEqual(self.run_it("# older words\ndefault vintner-*\ntimeout 0\n"), (True, self.PAYLOAD))

    def test_the_same_file(self):
        self.assertEqual(self.run_it(self.PAYLOAD), (False, self.PAYLOAD))

    def test_another_boot_managers_stays(self):
        other = "default debian-*\ntimeout 5\n# default vintner-* is somebody else's\n"
        self.assertEqual(self.run_it(other), (False, other))

    def test_none(self):
        self.assertEqual(self.run_it(None), (False, None))


if __name__ == "__main__":
    unittest.main()
