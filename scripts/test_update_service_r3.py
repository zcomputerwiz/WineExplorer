#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""wex-updated: InstallAtRestart answers when the update boot is prepared, the callers, the timer's method.

Usage: python3 scripts/test_update_service_r3.py [wex-updated built with -DWEX_UPDATED_LAB_TEST]
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import xml.etree.ElementTree as ET

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_update_service import BUS_NAME, FakeServices, IFACE, OBJ_PATH, REPO, wait_for_owner  # noqa: E402

# what wex-update-apt does, from files in the control folder: "check-fails", "version" (what the index offers), "stage-fails",
# "stage-seconds"
HELPER = """#!/usr/bin/env python3
import json, os, sys, time
from pathlib import Path
ctl = Path({ctl!r})
word = lambda name, default="": (ctl / name).read_text() if (ctl / name).exists() else default
with open(ctl / "calls", "a") as f:
    f.write(sys.argv[1] + "\\n")
if sys.argv[1] == "check" and word("check-fails"):
    sys.exit("ERROR: apt-get update failed: Could not resolve host")
if sys.argv[1] == "list":
    version = word("version", "2.0-1")
    packages = [dict(package="wineexplorer-session", installed="1.0-1", candidate=version, size=1000)] if version else []
    print(json.dumps(dict(state="due" if version else "none", reason="", packages=packages)))
elif sys.argv[1] == "stage":
    time.sleep(float(word("stage-seconds", "0")))
    if word("stage-fails"):
        sys.exit(word("stage-fails"))
    (ctl / "staged").touch()
print("OK")
"""


class Service:
    def __init__(self, binary: Path, tmp: Path, bus, address: str) -> None:
        self.tmp, self.bus, self.ctl = tmp, bus, tmp / "ctl"
        self.ctl.mkdir()
        self.state = tmp / "state"
        self.state.mkdir(mode=0o700)
        self.link = tmp / "system-update"
        helper = tmp / "helper"
        helper.write_text(HELPER.format(ctl=str(self.ctl)))
        helper.chmod(0o755)
        self.process = subprocess.Popen(
            [str(binary), "--bus", address, "--state-dir", str(self.state), "--apt-helper", str(helper), "--sysupd-link", str(self.link),
             "--stage-target", str(self.state / "staged"), "--admin-members", "root", "--skip-space-check", "--no-idle-exit"],
            stdout=subprocess.DEVNULL)
        assert wait_for_owner(bus, BUS_NAME)
        self.iface = dbus.Interface(bus.get_object(BUS_NAME, OBJ_PATH), IFACE)

    def status(self) -> dict:
        return dict(self.iface.Status())

    def wait_for(self, state: str) -> dict:
        for _ in range(100):
            st = self.status()
            if st["state"] == state:
                return st
            time.sleep(0.05)
        raise AssertionError(f"never {state}: {st['state']} {st['error_code']}")

    def make_ready(self) -> None:
        for name in ("version", "check-fails", "stage-fails", "stage-seconds", "staged", "calls"):
            (self.ctl / name).unlink(missing_ok=True)
        # in test mode there is no pause between two checks
        self.iface.Check()
        self.wait_for("available")
        self.iface.Download()
        self.wait_for("ready")
        (self.ctl / "calls").unlink()

    def error_of(self, call, *args) -> str:
        try:
            call(*args, timeout=60)
        except dbus.exceptions.DBusException as exc:
            return exc.get_dbus_name().removeprefix(IFACE + ".Error.")
        return ""

    def calls(self) -> list[str]:
        return (self.ctl / "calls").read_text().split() if (self.ctl / "calls").exists() else []


def test_answer_when_prepared(s: Service, fakes: FakeServices) -> None:
    """C6: the window restarts the computer as soon as it has the answer, so everything has to be there by then."""
    s.make_ready()
    (s.ctl / "stage-seconds").write_text("1.5")
    assert s.error_of(s.iface.InstallAtRestart, "restart") == ""
    assert s.link.is_symlink(), "the answer came before /system-update was there"
    assert (s.ctl / "staged").exists()
    assert json.loads((s.state / "state").read_text())["restart_required"] is True
    s.iface.Cancel()
    assert not s.link.is_symlink()


def test_status_while_preparing(s: Service, fakes: FakeServices) -> None:
    s.make_ready()
    (s.ctl / "stage-seconds").write_text("1.5")
    errors: list[str] = []
    waiting = threading.Thread(target=lambda: errors.append(s.error_of(s.iface.InstallAtRestart, "off")))
    other = dbus.Interface(dbus.bus.BusConnection(s.address).get_object(BUS_NAME, OBJ_PATH), IFACE)
    waiting.start()
    time.sleep(0.6)
    before = time.monotonic()
    other.Status()
    assert time.monotonic() - before < 0.5, "Status waited for the preparation"
    assert s.error_of(other.Check) == "Busy"
    other.Cancel()
    waiting.join(10)
    assert errors == ["Cancelled"], errors
    assert not s.link.is_symlink()
    st = s.status()
    assert st["install_mode"] == "" and not st["restart_required"], st


def test_failed_stage_is_an_error(s: Service, fakes: FakeServices) -> None:
    s.make_ready()
    (s.ctl / "stage-fails").write_text("ERROR: cached package hash mismatch for x.deb")
    assert s.error_of(s.iface.InstallAtRestart, "restart") == "Failed"
    st = s.status()
    assert st["error_code"] == "hash_mismatch" and st["state"] == "error" and not st["ready_to_install"], dict(st)
    assert not s.link.is_symlink()


def test_index_is_asked_again(s: Service, fakes: FakeServices) -> None:
    """S4: stopped (nothing is offered), another version, and no network."""
    for version, state in (("", "no_updates"), ("3.0-1", "available")):
        s.make_ready()
        (s.ctl / "version").write_text(version)
        assert s.error_of(s.iface.InstallAtRestart, "restart") == "Failed"
        st = s.status()
        assert (st["state"], st["error_code"]) == (state, "update_changed"), (st["state"], st["error_code"])
        assert not s.link.is_symlink() and "stage" not in s.calls()
    s.make_ready()
    (s.ctl / "check-fails").write_text("1")
    assert s.error_of(s.iface.InstallAtRestart, "restart") == ""
    assert s.link.is_symlink() and s.calls() == ["check", "stage"], s.calls()
    s.iface.Cancel()


def test_unreadable_session_is_refused(s: Service, fakes: FakeServices) -> None:
    """C9: what logind does not say is no yes."""
    for name in ("Class", "User"):
        fakes.missing = name
        assert s.error_of(s.iface.Check) == "NotAuthorized", f"{name} unreadable and accepted"
    fakes.missing = ""


def test_state_file_has_no_counters(s: Service, fakes: FakeServices) -> None:
    """C8: this file is written from memory; a number in it would come back."""
    s.make_ready()
    text = (s.state / "state").read_text()
    assert "attempts" not in text, "the service writes counters"


def test_scheduled_tick_is_roots(s: Service, fakes: FakeServices) -> None:
    """S1: the bus policy denies it, and sd-bus refuses it to everybody else as well."""
    policy = ET.parse(REPO / "installer/dbus/org.wineexplorer.Update1.conf").getroot()
    default = next(p for p in policy.iter("policy") if p.get("context") == "default")
    assert [r.tag for r in default if r.get("send_member") == "ScheduledTick"] == ["deny"], "the policy does not deny ScheduledTick"
    for path in (s.tmp, s.tmp / "bus.sock"):
        path.chmod(0o777)
    for uid, good in ((0, True), (65534, False)):
        res = subprocess.run(["setpriv", f"--reuid={uid}", "--clear-groups", "busctl", f"--address={s.address}", "call", BUS_NAME, OBJ_PATH,
                              IFACE, "ScheduledTick"], capture_output=True, text=True)
        assert (res.returncode == 0) == good, (uid, res.returncode, res.stderr)
        # refused before the method is entered: not by its own check, which test mode leaves out
        assert good or "denied" in res.stderr.lower() or "access" in res.stderr.lower(), res.stderr


TESTS = [test_answer_when_prepared, test_status_while_preparing, test_failed_stage_is_an_error, test_index_is_asked_again,
         test_unreadable_session_is_refused, test_state_file_has_no_counters, test_scheduled_tick_is_roots]


def main() -> int:
    binary = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/root/u2/build/wex-updated-test")
    dbus.mainloop.glib.threads_init()       # one test calls from two threads
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    loop = GLib.MainLoop()
    threading.Thread(target=loop.run, daemon=True).start()
    failed = 0
    for test in TESTS:
        # another account has to reach the bus in the last one, so not below /root
        with tempfile.TemporaryDirectory(prefix="wex-u2-r3-", dir="/tmp" if test is test_scheduled_tick_is_roots else None) as td:
            tmp = Path(td)
            address = f"unix:path={tmp / 'bus.sock'}"
            (tmp / "bus.conf").write_text(
                '<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" '
                '"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">\n'
                f"<busconfig><type>system</type><listen>{address}</listen><auth>EXTERNAL</auth><policy context=\"default\">"
                '<allow user="*"/><allow own="*"/><allow send_destination="*"/><allow send_type="signal"/><allow receive_sender="*"/></policy>'
                # a mistake in it ends the daemon here; on a computer the file would be left out and nobody could call the service
                f"<include>{REPO / 'installer/dbus/org.wineexplorer.Update1.conf'}</include></busconfig>")
            daemon = subprocess.Popen(["dbus-daemon", f"--config-file={tmp / 'bus.conf'}", "--nofork", "--nopidfile"],
                                      stdout=subprocess.DEVNULL)
            for _ in range(100):
                if (tmp / "bus.sock").exists():
                    break
                time.sleep(0.05)
            service = None
            try:
                fakes = FakeServices(dbus.bus.BusConnection(address))
                service = Service(binary, tmp, dbus.bus.BusConnection(address), address)
                service.address = address
                test(service, fakes)
                print(f"PASS {test.__name__}", flush=True)
            except Exception as exc:
                failed += 1
                print(f"FAIL {test.__name__}: {type(exc).__name__}: {exc}", flush=True)
            finally:
                if service:
                    service.process.kill()
                    service.process.wait()
                daemon.kill()
                daemon.wait()
    print("PASS test_update_service_r3" if not failed else f"FAIL test_update_service_r3: {failed}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
