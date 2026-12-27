#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""wex-update-offline: how it judges the packages, what it counts, and when it does nothing.

The real dpkg-query reads throwaway databases; dpkg itself, the APT helper and systemctl are stand-ins, so nothing is installed
and nothing restarts. The same with real packages and real starts: scripts/lab/updates-u2.py.
"""

from __future__ import annotations

import hashlib
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
V1, V2 = "11.19+wex1-1", "11.19+wex2-1"
CORE = ("wineexplorer", "wexcomp", "wineexplorer-session")


def load(path: Path = REPO / "installer/update/wex-update-offline"):
    loader = importlib.machinery.SourceFileLoader("wex_update_offline", str(path))
    module = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
    sys.modules[loader.name] = module
    loader.exec_module(module)
    return module


@unittest.skipUnless(shutil.which("dpkg-query"), "needs dpkg-query")
class OfflineTest(unittest.TestCase):
    def setUp(self) -> None:
        self.mod = load()
        tmp = tempfile.TemporaryDirectory(prefix="wex-offline-")
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.state = self.tmp / "update"
        self.dpkg = self.tmp / "dpkg"
        for directory in (self.state, self.dpkg / "updates", self.dpkg / "info", self.tmp / "run", self.tmp / "etc",
                          self.tmp / "machine/drive_c/windows/system32"):
            directory.mkdir(parents=True)
        self.paths = self.mod.Paths(
            state_dir=self.state, cache_archives=self.tmp / "cache", apt_helper=self.tmp / "helper", setup_machine=self.tmp / "setup",
            machine_dir=self.tmp / "machine/drive_c/windows/system32",
            sysupd_link=self.tmp / "system-update", stage_target=self.state / "staged", offline_flag=self.tmp / "run/offline",
            end_mark=self.tmp / "run/end", session0_run=self.tmp / "run/session0", mixed_flag=self.tmp / "etc/mixed", dpkg_admin=self.dpkg)
        self.power: list[str] = []
        self.commands: list[list[str]] = []
        self.on_dpkg = lambda command: 0        # what "dpkg" does
        self.on_helper = lambda word: 0         # what wex-update-apt does
        real_run = self.mod.run

        def run(command, **kwargs):
            if command[0] == "systemctl":
                self.power.append(command[-1])
                return subprocess.CompletedProcess(command, 0, "", "")
            if command[0] == "dpkg" and "--compare-versions" not in command:
                self.assertTrue(self.paths.offline_flag.exists(), "dpkg without the flag for the packages' scripts")
                self.commands.append(command)
                return subprocess.CompletedProcess(command, self.on_dpkg(command), "", "")
            if command[0] == str(self.paths.apt_helper):
                self.commands.append(command)
                return subprocess.CompletedProcess(command, self.on_helper(command[1]), "", "")
            return real_run(command, **kwargs)

        self.mod.run = run
        self.mod.announce = lambda message: None
        self.mod.log = lambda message: None
        self.mod.DPKG_LOCK_WAIT_S = 0

    # ---- the world

    def packages(self, version: str = V1, status: str = "install ok installed", **others: str) -> None:
        """All three at VERSION; others: package=STATUS[|VERSION], with _ for -."""
        entries = {name: (status, version) for name in CORE}
        for name, text in others.items():
            state, _, ver = text.partition("|")
            entries[name.replace("_", "-")] = (state, ver or version)
        (self.dpkg / "status").write_text("\n".join(self.stanza(n, *e) for n, e in entries.items()))

    @staticmethod
    def stanza(name: str, status: str, version: str) -> str:
        return (f"Package: {name}\nStatus: {status}\nMaintainer: x <x@x.invalid>\nArchitecture: amd64\nVersion: {version}\n"
                + ("Triggers-Awaited: man-db\n" if "awaited" in status else "")
                + ("Triggers-Pending: x\n" if "pending" in status else "")
                + ("Config-Version: 0\n" if "half-configured" in status or "unpacked" in status else "")
                + ("Conffiles:\n /etc/x 0123456789abcdef0123456789abcdef\n" if "config-files" in status else "") + "Description: x\n")

    def staged(self, version: str = V2, stage_id: str = "a" * 32) -> None:
        self.write_set("staged", version, {"id": stage_id})

    def previous(self, version: str = V1, for_stage: str = "a" * 32, names=CORE) -> None:
        self.write_set("previous", version, {"id": "b" * 32, "for": for_stage}, names)

    def write_set(self, directory: str, version: str, extra: dict, names=CORE) -> None:
        (self.state / directory / "archives").mkdir(parents=True, exist_ok=True)
        files = {}
        for name in names:
            data = f"{name} {version}".encode()
            (self.state / directory / "archives" / f"{name}.deb").write_bytes(data)
            files[f"{name}.deb"] = {"package": name, "version": version, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        self.write(f"{directory}/manifest.json", {**extra, "targets": dict.fromkeys(names, version), "files": files})

    def write(self, name: str, data: object) -> None:
        (self.state / name).write_text(json.dumps(data))
        (self.state / name).chmod(0o600)

    def read(self, name: str) -> dict:
        return json.loads((self.state / name).read_text())

    def link(self) -> None:
        self.paths.sysupd_link.symlink_to(self.paths.stage_target)

    def update_waits(self) -> None:
        self.packages(V1)
        self.staged()
        self.write("state", {"restart_required": True, "install_mode": "restart"})
        self.link()

    def record(self, **values) -> None:
        self.write("offline-record", {**self.mod.default_record(), **values})

    def judged(self):
        return self.mod.judge(self.paths)

    # ---- how the packages are judged (C2)

    def test_the_wanted_word_and_triggers_are_no_fault(self) -> None:
        for status in ("hold ok installed", "install ok triggers-awaited", "install ok triggers-pending", "deinstall ok installed"):
            self.packages(wineexplorer=status)
            self.assertTrue(self.judged().all_ok, status)

    def test_removed_with_its_settings_left_is_not_there(self) -> None:
        self.packages(wexcomp="deinstall ok config-files|0.9-1")
        now = self.judged()
        self.assertTrue(now.all_ok, now.text)
        self.assertNotIn("wexcomp", now.core_versions)

    def test_what_is_broken(self) -> None:
        for status in ("install ok unpacked", "install ok half-configured", "install ok half-installed", "install reinstreq half-installed",
                       "install reinstreq installed"):
            self.packages(wineexplorer=status)
            self.assertFalse(self.judged().core_ok, status)
        self.packages(wexcomp=f"install ok installed|{V2}")
        self.assertFalse(self.judged().core_ok, "two versions")
        self.paths.mixed_flag.touch()
        self.assertTrue(self.judged().core_ok, "a lab machine may have two")

    def test_dpkgs_journal_counts(self) -> None:
        """After a power cut the news is in updates/, and status still says that all is well."""
        self.packages()
        (self.dpkg / "updates/0000").write_text(self.stanza("wineexplorer", "install reinstreq half-installed", V1))
        self.assertEqual(self.judged().broken, ["wineexplorer"])

    def test_others_decide_nothing(self) -> None:
        self.packages(other_program="install reinstreq half-installed")
        self.assertTrue(self.judged().all_ok)
        self.packages(vintner_core="install ok half-configured|1.0")
        self.assertTrue(self.judged().core_ok)          # ours, but the desktop runs without it
        self.assertFalse(self.judged().all_ok)

    def test_no_answer_is_no_verdict(self) -> None:
        (self.dpkg / "status").unlink(missing_ok=True)      # dpkg-query alone would say that nothing is installed
        self.assertIsNone(self.judged())
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 0)    # nothing was being installed
        self.record(doing="install")
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)    # but now something was
        self.assertEqual(self.power, [])

    # ---- the update boot

    def test_two_attempts_and_no_more(self) -> None:
        """C1: "nothing to do" with 0 is no success as long as a package of ours is broken, and only a healthy start resets."""
        self.update_waits()
        self.on_helper = lambda word: self.packages(V2, vintner_core="install ok half-configured|1.0") or 0
        self.mod.cmd_install(self.paths)
        self.assertEqual([c[1] for c in self.commands if c[0] != "dpkg"], ["verify-staged", "install-staged"] * 2)
        self.assertEqual(self.read("offline-record")["install_attempts"], 2)
        self.assertEqual(self.power, ["reboot"])
        self.assertEqual(self.read("history")[0]["result"], "failed")

    def test_somebody_elses_failure_is_not_ours(self) -> None:
        self.update_waits()
        self.on_helper = lambda word: 0 if word == "verify-staged" else self.packages(V2) or 100
        self.assertEqual(self.mod.cmd_install(self.paths), 0)
        self.assertEqual(self.read("history")[0]["result"], "ok")
        self.assertEqual(self.read("offline-record")["install_attempts"], 1)    # given back by a healthy start

    def test_the_link_stays(self) -> None:
        """C7: nothing is installed, and nothing restarts: it would come straight back."""
        self.update_waits()
        self.mod.remove_link = lambda paths: False
        self.assertEqual(self.mod.cmd_install(self.paths), 1)
        self.assertEqual((self.power, self.commands), ([], []))
        self.assertFalse(self.paths.end_mark.exists())

    def test_the_unit_restarts_nothing_by_itself(self) -> None:
        unit = [line for line in (REPO / "installer/systemd/wex-update-install.service").read_text().splitlines() if not line.startswith("#")]
        self.assertFalse([line for line in unit if line.startswith(("FailureAction=", "JobTimeoutAction="))])
        self.assertIn("ExecStopPost=/usr/lib/wineexplorer/update/wex-update-end", unit)

    def test_another_programs_update(self) -> None:
        self.paths.sysupd_link.symlink_to(self.tmp / "etc")
        self.assertEqual(self.mod.cmd_install(self.paths), 0)
        self.assertTrue(self.paths.sysupd_link.is_symlink())
        self.assertEqual(self.power, [])
        self.assertTrue(self.paths.end_mark.exists())       # so that wex-update-end leaves it alone too

    def test_no_attempt_without_a_record(self) -> None:
        self.update_waits()
        (self.state / "offline-record").mkdir()
        self.mod.cmd_install(self.paths)
        self.assertEqual(self.commands, [])
        self.assertEqual(self.power, ["reboot"])            # the link is gone: an ordinary start, with the old version

    def test_a_damaged_record_or_state_installs_nothing(self) -> None:
        for name in ("offline-record", "state", "staged/manifest.json"):
            self.update_waits()
            (self.state / name).write_text("{damaged")
            self.mod.cmd_install(self.paths)
            self.assertEqual(self.commands, [], name)
            self.assertFalse(self.paths.sysupd_link.is_symlink())
            (self.state / name).unlink()

    def test_install_and_turn_off(self) -> None:
        self.update_waits()
        self.write("state", {"restart_required": True, "install_mode": "off"})
        self.on_helper = lambda word: 1
        self.mod.cmd_install(self.paths)
        self.assertEqual(self.power, ["poweroff"])          # also when it failed
        self.assertFalse(self.paths.machine_needed_file.exists())       # nothing was changed

    def test_the_mark_is_there_before_the_order(self) -> None:
        """The shutdown ends this program at once; without the mark wex-update-end ordered a restart over "turn off"."""
        self.update_waits()
        self.write("state", {"restart_required": True, "install_mode": "off"})
        self.on_helper = lambda word: 1
        run, seen = self.mod.run, []

        def systemctl(command, **kwargs):
            if command[0] == "systemctl":
                seen.append(self.paths.end_mark.read_text().strip() if self.paths.end_mark.exists() else "no mark")
                return subprocess.CompletedProcess(command, self.code, "", "")
            return run(command, **kwargs)

        self.mod.run = systemctl
        self.code = 0
        self.mod.cmd_install(self.paths)
        self.assertEqual(seen, ["poweroff"])
        # and gone again when the order failed: then the failure screen may come
        self.code = 1
        self.assertFalse(self.mod.do_power(self.paths, "restart"))
        self.assertFalse(self.paths.end_mark.exists())

    # ---- going back

    def failing_update(self) -> None:
        self.update_waits()
        self.on_helper = lambda word: 0 if word == "verify-staged" else self.packages(V2, wineexplorer_session="install ok half-configured") or 1

    def test_back_in_the_same_boot(self) -> None:
        self.failing_update()
        self.previous()

        def dpkg(command):
            self.assertIn(V2, self.read("refused")["wineexplorer"], "refused only after dpkg")
            self.assertTrue(self.paths.order_file.exists(), "the order is gone before it is done")
            self.assertTrue(self.paths.machine_needed_file.exists())
            self.assertEqual(self.read("offline-record")["order_attempts"], 1)
            self.packages(V1)
            return 0

        self.on_dpkg = dpkg
        self.mod.cmd_install(self.paths)
        self.assertEqual(self.power, ["reboot"])
        self.assertFalse(self.paths.order_file.exists())
        self.assertEqual([(h["action"], h["result"]) for h in self.read("history")], [("rollback", "ok"), ("install", "failed")])
        self.assertEqual(self.read("state")["error_code"], "taken_back")

    def test_no_automatic_way_back(self) -> None:
        """Not without the exact set, not twice, and not once session 0 may have written with the new version."""
        for name, prepare in (
                ("none kept", lambda: None),
                ("of another update", lambda: self.previous(for_stage="c" * 32)),
                ("one missing", lambda: self.previous(names=CORE[:2])),
                ("damaged", lambda: (self.previous(), (self.state / "previous/archives/wexcomp.deb").write_text("x" * 20))),
                ("tried", lambda: (self.previous(), self.record(stage_id="a" * 32, way_back_for="a" * 32))),
                ("started", lambda: (self.previous(), self.record(stage_id="a" * 32, started="a" * 32)))):
            self.commands.clear()
            self.power.clear()
            self.failing_update()
            prepare()
            self.mod.cmd_install(self.paths)
            self.assertFalse([c for c in self.commands if c[0] == "dpkg"], name)
            self.assertEqual(self.power, ["reboot"], name)
            shutil.rmtree(self.state)
            self.state.mkdir()

    def test_the_start_after_that_shows_the_screen(self) -> None:
        self.failing_update()
        self.mod.cmd_install(self.paths)
        self.power.clear()
        self.paths.end_mark.unlink()
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])
        info = self.mod.failure_info(self.paths)
        self.assertEqual((info["what"], info["can_go_back"], info["back_reason"]),
                         ("packages", False, "The version before was not kept on this computer."))

    def test_an_order_from_outside_is_checked(self) -> None:
        self.packages(V2)
        self.previous()
        good = {"package": "wexcomp", "version": V1, "filename": "wexcomp.deb"}
        for name, change in (("kernel", {"package": "linux-image-amd64"}), ("dkms", {"package": "evdi-dkms"}), ("path", {"filename": "../wexcomp.deb"}),
                             ("other package", {"package": "wineexplorer"}), ("other version", {"version": V2}), ("unknown", {"filename": "x.deb"})):
            self.write("order", {"packages": [{**good, **change}]})
            self.assertEqual(self.mod.cmd_rollback_order(self.paths, self.state / "order"), 1, name)
            self.assertFalse(self.paths.order_file.exists() or self.paths.sysupd_link.is_symlink(), name)
        self.write("order", {"packages": [good]})
        self.assertEqual(self.mod.cmd_rollback_order(self.paths, self.state / "order"), 0)
        self.assertTrue(self.paths.sysupd_link.is_symlink())

    def test_a_cut_while_going_back_goes_on_going_back(self) -> None:
        self.staged()
        self.previous()
        self.packages(V2, wineexplorer=f"install reinstreq half-installed|{V1}")
        order = {"id": "d" * 32, "packages": [{"package": n, "version": V1, "filename": f"{n}.deb"} for n in CORE]}
        self.write("rollback-order", order)
        self.record(order_id="d" * 32, order_attempts=1, doing="rollback")
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, ["reboot"])
        self.on_dpkg = lambda command: self.packages(V1) or 0
        self.commands.clear()
        self.assertEqual(self.mod.cmd_install(self.paths), 0)
        self.assertEqual([c[0] for c in self.commands], ["dpkg"])       # never the helper, which would install V2
        # a second failure ends it
        self.power.clear()
        self.packages(V2, wineexplorer="install ok half-configured")
        self.write("rollback-order", order)
        self.record(order_id="d" * 32, order_attempts=2, doing="rollback")
        self.on_dpkg = lambda command: 1
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])
        self.assertTrue(self.paths.order_failed_file.exists() and not self.paths.order_file.exists())
        self.assertEqual(self.mod.failure_info(self.paths)["what"], "rollback")

    # ---- the ordinary start

    def test_a_healthy_computer_starts_whatever_else_is_wrong(self) -> None:
        self.packages(V1)
        self.assertEqual((self.mod.cmd_check_packages(self.paths), self.mod.cmd_check(self.paths)), (0, 0))
        for name in ("state", "offline-record", "history"):
            (self.state / name).mkdir(exist_ok=True) if not (self.state / name).exists() else None
        self.assertEqual((self.mod.cmd_check_packages(self.paths), self.mod.cmd_check(self.paths)), (0, 0))
        self.assertEqual((self.power, self.commands), ([], []))

    def test_no_restart_without_a_record(self) -> None:
        self.packages(V1, wineexplorer="install ok half-configured")
        self.staged()
        (self.state / "offline-record").mkdir()
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])
        self.assertFalse(self.paths.sysupd_link.is_symlink())
        info = self.mod.failure_info(self.paths)
        self.assertEqual((info["what"], info["can_go_back"]), ("record", False))

    def test_restarts_are_counted_even_when_the_update_boot_never_comes(self) -> None:
        """The units of the update boot may be switched off: then its counters never move."""
        self.packages(V1, wineexplorer="install ok half-configured")
        self.staged()
        for _ in range(10):
            self.paths.sysupd_link.unlink(missing_ok=True)
            self.mod.cmd_check_packages(self.paths)
        self.assertEqual(self.power, ["reboot"] * self.mod.MAX_RESTARTS)

    def test_a_finished_set_is_no_waiting_one(self) -> None:
        """staged/ stays after a success as the next way back. When something newer was installed since, it may not come by itself."""
        self.staged(V1)
        self.packages(V2, wineexplorer=f"install reinstreq half-installed|{V2}")
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])
        self.assertFalse(self.paths.sysupd_link.is_symlink())
        # nor when only one is newer, and it is the broken one
        self.packages(V1, wineexplorer=f"install reinstreq half-installed|{V2}")
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])
        # "Try again" does not go back under that name either: an ordinary restart
        self.assertEqual(self.mod.cmd_try_again(self.paths), 0)
        self.assertEqual(self.power, ["reboot"])
        self.assertFalse(self.paths.sysupd_link.is_symlink())
        # and nothing newer: mended with it
        self.power.clear()
        self.packages(V1, wineexplorer="install reinstreq half-installed")
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, ["reboot"])
        self.assertTrue(self.paths.sysupd_link.is_symlink())

    def test_a_set_without_the_broken_package_is_no_help(self) -> None:
        self.packages(V1, wineexplorer="install ok half-configured")
        self.write_set("staged", V2, {"id": "a" * 32}, names=("vintner-core",))
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)
        self.assertEqual(self.power, [])

    def test_a_newer_version_came_before_the_restart(self) -> None:
        """Prepared, then something newer by hand, then the restart: nothing is installed, and nothing is wrong."""
        self.packages("11.19+wex3-1")
        self.staged()
        self.write("state", {"restart_required": True, "install_mode": "restart"})
        self.link()
        self.mod.cmd_install(self.paths)
        self.assertEqual((self.commands, self.power), ([], ["reboot"]))
        self.assertEqual(self.read("state")["error_code"], "")
        self.assertFalse(self.paths.machine_needed_file.exists())

    def test_session_0_that_is_started_again_is_not_held_back(self) -> None:
        """A package's script restarts it in the middle of an installation."""
        self.packages(V1, wineexplorer="install ok half-configured")
        self.paths.session0_run.mkdir()
        self.mod.is_dpkg_lock_held = lambda path: True
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 0)
        self.assertEqual((self.power, self.commands), ([], []))
        # a soft reboot keeps /run, and nobody installs then: the packages are looked at
        self.mod.is_dpkg_lock_held = lambda path: False
        self.on_dpkg = lambda command: 1
        self.assertEqual(self.mod.cmd_check_packages(self.paths), 1)

    def test_the_lock_is_seen_and_not_taken(self) -> None:
        self.assertFalse(self.mod.is_dpkg_lock_held(self.paths.dpkg_lock))
        holder = subprocess.Popen([sys.executable, "-c", "import fcntl,sys\nf=open(sys.argv[1],'w')\nfcntl.lockf(f,fcntl.LOCK_EX)\n"
                                   "print('held',flush=True)\nsys.stdin.read()", str(self.paths.dpkg_lock)],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        holder.stdout.readline()
        try:
            self.assertTrue(self.mod.is_dpkg_lock_held(self.paths.dpkg_lock))
        finally:
            holder.communicate()
        self.assertFalse(self.mod.is_dpkg_lock_held(self.paths.dpkg_lock))

    def test_the_machines_step(self) -> None:
        self.packages(V2)
        self.paths.setup_machine.write_text(f"#!/bin/sh\necho x >> {self.tmp}/count\n[ $(wc -l < {self.tmp}/count) -ge 2 ]\n")
        self.paths.setup_machine.chmod(0o755)
        self.paths.machine_needed_file.touch()
        self.assertEqual(self.mod.cmd_finish(self.paths), 1)
        self.assertEqual(self.read("offline-record")["finish_attempts"], 1)
        self.assertEqual(self.mod.cmd_check(self.paths), 0)
        self.assertEqual(self.read("offline-record")["finish_attempts"], 0)
        self.assertEqual((self.tmp / "count").read_text(), "x\nx\n")
        # and always failing: twice in one start, not more
        self.paths.setup_machine.write_text(f"#!/bin/sh\necho x >> {self.tmp}/count\nexit 1\n")
        self.paths.machine_needed_file.touch()
        self.assertEqual((self.mod.cmd_finish(self.paths), self.mod.cmd_check(self.paths)), (1, 1))
        self.assertEqual((self.tmp / "count").read_text(), "x\n" * 4)

    def test_the_check_runs_the_step_once(self) -> None:
        """Also when the attempts cannot be counted: its unit has 20 minutes, and the step 15."""
        self.packages(V2)
        self.paths.setup_machine.write_text(f"#!/bin/sh\necho x >> {self.tmp}/count\nexit 1\n")
        self.paths.setup_machine.chmod(0o755)
        self.paths.machine_needed_file.touch()
        (self.state / "offline-record").mkdir()
        self.assertEqual(self.mod.cmd_check(self.paths), 1)
        self.assertEqual((self.tmp / "count").read_text(), "x\n")

    def test_the_units_have_time_for_what_they_run(self) -> None:
        for name in ("finish", "check"):
            unit = (REPO / f"installer/systemd/wex-update-{name}.service").read_text()
            minutes = int(next(line for line in unit.splitlines() if line.startswith("TimeoutStartSec=")).split("=")[1].removesuffix("min"))
            self.assertGreater(minutes * 60, self.mod.STEP_LIMIT_S + 60, name)
            self.assertIn("wex-session0-services.service", " ".join(line for line in unit.splitlines() if line.startswith("After=")), name)

    def test_the_machines_step_on_a_full_disk(self) -> None:
        """It restarts nothing, so it need not be counted; people get in when it succeeds."""
        self.packages(V2)
        self.paths.setup_machine.write_text("#!/bin/sh\nexit 0\n")
        self.paths.setup_machine.chmod(0o755)
        self.paths.machine_needed_file.touch()
        (self.state / "offline-record").mkdir()
        self.assertEqual((self.mod.cmd_finish(self.paths), self.mod.cmd_check(self.paths)), (0, 0))

    # ---- the screen's choices

    def test_try_again_is_one_attempt(self) -> None:
        self.failing_update()
        self.mod.cmd_install(self.paths)
        self.power.clear()
        self.commands.clear()
        self.assertEqual(self.mod.cmd_try_again(self.paths), 0)
        self.assertEqual(self.power, ["reboot"])
        self.mod.cmd_install(self.paths)
        self.assertEqual([c[1] for c in self.commands if c[0] != "dpkg"], ["verify-staged", "install-staged"])

    def test_going_back_by_hand(self) -> None:
        """Also after session 0 has run, with the word about the settings."""
        self.packages(V2)
        self.staged()
        self.previous()
        self.record(stage_id="a" * 32, touched="a" * 32, started="a" * 32)
        self.paths.machine_needed_file.touch()
        info = self.mod.failure_info(self.paths)
        self.assertEqual((info["what"], info["can_go_back"], info["back_version"], info["settings_at_risk"]), ("machine", True, V1, True))
        self.assertEqual(self.mod.cmd_go_back(self.paths), 0)
        self.assertEqual((self.power, self.read("rollback-order")["by"]), (["reboot"], "user"))
        self.on_dpkg = lambda command: self.packages(V1) or 0
        self.mod.cmd_install(self.paths)
        self.assertEqual(self.read("refused")["wexcomp"], [V2])
        self.assertEqual(self.mod.failure_info(self.paths)["back_reason"], "This is already the version before the last update.")

    def test_the_link_is_stuck(self) -> None:
        self.update_waits()
        info = self.mod.failure_info(self.paths)
        self.assertEqual((info["what"], info["can_start"], info["can_go_back"]), ("link", True, False))

    def write_multi_set(self, directory: str, pkg_versions: dict[str, str], extra: dict) -> None:
        (self.state / directory / "archives").mkdir(parents=True, exist_ok=True)
        files = {}
        for name, version in pkg_versions.items():
            data = f"{name} {version}".encode()
            (self.state / directory / "archives" / f"{name}.deb").write_bytes(data)
            files[f"{name}.deb"] = {"package": name, "version": version, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        self.write(f"{directory}/manifest.json", {**extra, "targets": dict(pkg_versions), "files": files})

    def test_half_installed_refuses_whole_set(self) -> None:
        """C1: wineexplorer half-installed V2 while the other two stayed on V1; all three V2 versions are refused."""
        self.update_waits()
        self.previous()
        self.on_helper = lambda word: 0 if word == "verify-staged" else self.packages(
            V1, wineexplorer=f"install reinstreq half-installed|{V2}") or 1
        self.on_dpkg = lambda command: self.packages(V1) or 0
        self.mod.cmd_install(self.paths)
        refused = self.read("refused")
        for name in CORE:
            self.assertEqual(refused.get(name), [V2], name)
        self.assertEqual(self.power, ["reboot"])
        self.assertEqual(self.read("state")["error_code"], "taken_back")

    def test_vintner_only_leaves_wineexplorer_alone(self) -> None:
        """C2: a staged set of vintner-core alone, WineExplorer raised by hand after stage: only vintner-core goes back."""
        self.write_multi_set("staged", {"vintner-core": "0.3.0"}, {"id": "a" * 32})
        self.write_multi_set("previous", {**dict.fromkeys(CORE, V1), "vintner-core": "0.2.0"}, {"id": "b" * 32, "for": "a" * 32})
        self.packages(V2, vintner_core="install ok installed|0.2.0")
        self.write("state", {"restart_required": True, "install_mode": "restart"})
        self.link()
        self.on_helper = lambda word: 0 if word == "verify-staged" else self.packages(
            V2, vintner_core="install ok half-configured|0.3.0") or 1

        def dpkg(command):
            self.assertEqual([Path(a).name for a in command if a.endswith(".deb")], ["vintner-core.deb"])
            self.packages(V2, vintner_core="install ok installed|0.2.0")
            return 0

        self.on_dpkg = dpkg
        self.mod.cmd_install(self.paths)
        refused = self.read("refused")
        self.assertEqual(refused, {"vintner-core": ["0.3.0"]})
        self.assertEqual(self.judged().version("wineexplorer"), V2)
        self.assertEqual(self.judged().version("vintner-core"), "0.2.0")

        # Also with manual go-back: only vintner-core is in the order and refused.
        self.write_multi_set("staged", {"vintner-core": "0.3.0"}, {"id": "a" * 32})
        self.write_multi_set("previous", {**dict.fromkeys(CORE, V1), "vintner-core": "0.2.0"}, {"id": "b" * 32, "for": "a" * 32})
        self.record(stage_id="a" * 32, touched="a" * 32, started="a" * 32)
        self.packages(V2, vintner_core="install ok installed|0.3.0")
        self.power.clear()
        self.assertEqual(self.mod.cmd_go_back(self.paths), 0)
        order = self.read("rollback-order")
        self.assertEqual([p["package"] for p in order["packages"]], ["vintner-core"])
        self.assertEqual(order["refuse"], [{"package": "vintner-core", "version": "0.3.0"}])

    def test_finish_without_setup_program(self) -> None:
        """S1: all packages whole, no setup program: finish fails and keeps the marker; without wineexplorer-session it may go."""
        self.packages(V2)
        self.paths.machine_needed_file.touch()
        self.assertFalse(self.paths.setup_machine.exists())
        logged: list[str] = []
        self.mod.log = logged.append
        self.assertEqual(self.mod.cmd_finish(self.paths), 1)
        self.assertTrue(self.paths.machine_needed_file.exists())
        self.assertTrue(logged)
        # Only without wineexplorer-session may the marker go.
        self.packages(V2, wineexplorer_session="deinstall ok config-files")
        self.assertEqual(self.mod.cmd_finish(self.paths), 0)
        self.assertFalse(self.paths.machine_needed_file.exists())

    def test_no_machine_dir_skips_machine_step_mark(self) -> None:
        """N1: without the machine folder, request_machine_step() leaves no marker, and automatic rollback still works."""
        shutil.rmtree(self.paths.machine_dir)
        self.assertTrue(self.mod.request_machine_step(self.paths))
        self.assertFalse(self.paths.machine_needed_file.exists())
        self.update_waits()
        self.previous()
        self.on_helper = lambda word: 0 if word == "verify-staged" else self.packages(
            V1, wineexplorer=f"install reinstreq half-installed|{V2}") or 1
        self.on_dpkg = lambda command: self.packages(V1) or 0
        self.mod.cmd_install(self.paths)
        self.assertFalse(self.paths.machine_needed_file.exists())
        self.assertEqual(self.read("state")["error_code"], "taken_back")

    def test_untouched_staged_set_is_not_refused(self) -> None:
        """N2: a staged set that was prepared but never installed is not refused when a person goes back."""
        v3 = "11.19+wex3-1"
        self.packages(V2)
        self.previous(V1, for_stage="a" * 32)
        self.staged(v3, stage_id="c" * 32)
        self.record(stage_id="a" * 32, touched="a" * 32, started="a" * 32)
        order, why = self.mod.make_order(self.paths, self.judged(), "user")
        self.assertIsNotNone(order, why)
        self.assertEqual({(i["package"], i["version"]) for i in order["refuse"]}, {(n, V2) for n in CORE})
        # Even if previous["for"] matches staged["id"], untouched staged is not refused.
        self.previous(V1, for_stage="c" * 32)
        order, why = self.mod.make_order(self.paths, self.judged(), "user")
        self.assertIsNotNone(order, why)
        self.assertEqual({(i["package"], i["version"]) for i in order["refuse"]}, {(n, V2) for n in CORE})


if __name__ == "__main__":
    unittest.main()
