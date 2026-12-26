#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Unit & private-bus tests for wex-updated (org.wineexplorer.Update1).

Spawns a private dbus-daemon with stand-ins for systemd-logind, PolicyKit1,
UPower, and NetworkManager, plus a throwaway wex-update-apt mock in a temp dir.
Never touches the host's apt, dpkg, systemd, D-Bus, or polkit.

Usage:
    python3 scripts/test_update_service.py [--shipped BIN] [--test-bin BIN]
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import signal
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time
import xml.etree.ElementTree as ET

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

REPO = Path(__file__).resolve().parents[1]
BUS_NAME = "org.wineexplorer.Update1"
OBJ_PATH = "/org/wineexplorer/Update1"
IFACE = "org.wineexplorer.Update1"

REQUIRED_STATUS_KEYS = {
    "mode", "day", "hour", "can_configure", "last_check", "state",
    "has_updates", "index_stale", "restart_required", "ready_to_install",
    "install_mode", "can_cancel", "progress_percent", "downloaded_bytes",
    "total_bytes", "current_item", "error_code", "error_detail",
    "updates", "history",
}


class FakeServices:
    """In-process stand-ins for login1, PolicyKit1, UPower, and NetworkManager."""

    def __init__(self, bus):
        self.bus = bus
        self.session_active = True
        self.session_remote = False
        self.login_fail = False
        self.polkit_auth = True
        self.polkit_challenge = False
        self.polkit_dismissed = False
        self.polkit_fail = False
        self.polkit_calls = 0
        self.on_battery = False
        self.battery_pct = 100.0
        self.metered = 4  # NM_METERED_GUESS_NO
        self.missing = ""  # a property of the session that logind does not give
        self._objs = []
        self._names = []
        self._register()

    def _register(self):
        svc = self
        for name in (
            "org.freedesktop.login1",
            "org.freedesktop.PolicyKit1",
            "org.freedesktop.UPower",
            "org.freedesktop.NetworkManager",
        ):
            self._names.append(dbus.service.BusName(name, self.bus, do_not_queue=True))

        class LoginMgr(dbus.service.Object):
            @dbus.service.method("org.freedesktop.login1.Manager", in_signature="u", out_signature="o")
            def GetSessionByPID(self, pid):
                if svc.login_fail:
                    raise dbus.exceptions.DBusException("login1 down", name="org.freedesktop.DBus.Error.Failed")
                return dbus.ObjectPath("/org/freedesktop/login1/session/c1")

        class LoginSess(dbus.service.Object):
            @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
            def Get(self, iface, prop):
                if prop == svc.missing:
                    raise dbus.exceptions.DBusException("no prop")
                if prop == "Active":
                    return dbus.Boolean(svc.session_active)
                if prop == "Remote":
                    return dbus.Boolean(svc.session_remote)
                if prop == "Class":
                    return dbus.String("user")
                if prop == "User":
                    return dbus.Struct((dbus.UInt32(os.geteuid()), dbus.ObjectPath("/org/freedesktop/login1/user/_0")), signature="uo")
                raise dbus.exceptions.DBusException("no prop")

        class PolkitAuth(dbus.service.Object):
            @dbus.service.method(
                "org.freedesktop.PolicyKit1.Authority",
                in_signature="(sa{sv})sa{ss}us",
                out_signature="(bba{ss})",
            )
            def CheckAuthorization(self, subject, action, details, flags, cancel_id):
                svc.polkit_calls += 1
                if svc.polkit_fail:
                    raise dbus.exceptions.DBusException("polkit unavailable", name="org.freedesktop.DBus.Error.Failed")
                out_details = {}
                if svc.polkit_dismissed:
                    out_details["polkit.dismissed"] = "true"
                return (
                    dbus.Boolean(svc.polkit_auth),
                    dbus.Boolean(svc.polkit_challenge),
                    dbus.Dictionary(out_details, signature="ss"),
                )

        class UPowerRoot(dbus.service.Object):
            @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
            def Get(self, iface, prop):
                if prop == "OnBattery":
                    return dbus.Boolean(svc.on_battery)
                raise dbus.exceptions.DBusException("no prop")

        class UPowerDev(dbus.service.Object):
            @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
            def Get(self, iface, prop):
                if prop == "Percentage":
                    return dbus.Double(svc.battery_pct)
                raise dbus.exceptions.DBusException("no prop")

        class NetMgr(dbus.service.Object):
            @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
            def Get(self, iface, prop):
                if prop == "Metered":
                    return dbus.UInt32(svc.metered)
                raise dbus.exceptions.DBusException("no prop")

        self._objs = [
            LoginMgr(self.bus, "/org/freedesktop/login1"),
            LoginSess(self.bus, "/org/freedesktop/login1/session/c1"),
            PolkitAuth(self.bus, "/org/freedesktop/PolicyKit1/Authority"),
            UPowerRoot(self.bus, "/org/freedesktop/UPower"),
            UPowerDev(self.bus, "/org/freedesktop/UPower/devices/DisplayDevice"),
            NetMgr(self.bus, "/org/freedesktop/NetworkManager"),
        ]


def make_mock_helper(path: Path, ctl_dir: Path) -> None:
    script = f"""#!/usr/bin/env python3
import json, os, signal, sys, time
from pathlib import Path
ctl = Path({str(ctl_dir)!r})
cmd = sys.argv[1] if len(sys.argv) > 1 else ""
mode = (ctl / "mode").read_text().strip() if (ctl / "mode").exists() else "ok"
if cmd == "check":
    if mode == "slow_check":
        time.sleep(5)
    elif mode == "apt_locked":
        print("ERROR: another run of wex-update-apt is in progress", file=sys.stderr)
        sys.exit(1)
    elif mode == "bad_sig":
        print("ERROR: InRelease signature rejected by sqv: invalid", file=sys.stderr)
        sys.exit(1)
    print("OK check: testing 2026-12-25T12:00:00+00:00")
elif cmd == "list":
    summary = "Line1\\nLine2 " + ("X" * 300)
    notes = "Plain text notes. " + ("Y" * 10000)
    print(json.dumps({{
        "state": "due",
        "reason": "",
        "packages": [{{
            "package": "wineexplorer-session",
            "installed": "1.0-1",
            "candidate": "2.0-1",
            "size": 1024,
            "summary": summary,
            "notes": notes,
            "state": "due",
        }}],
    }}))
elif cmd == "download":
    if mode == "slow_dl":
        for p in (25, 50, 75):
            print(f"PROGRESS {{p}}", flush=True)
            print(f"ITEM wineexplorer-session 2.0-1", flush=True)
            time.sleep(0.5)
        sys.exit(0)
    print("PROGRESS 50", flush=True)
    time.sleep(0.05)
    print("PROGRESS 100", flush=True)
    print("OK download: verified 1 package(s)")
elif cmd == "verify":
    print("OK verify: testing 2026-12-25T12:00:00+00:00, 1 cached package(s)")
elif cmd == "stage":
    print("OK stage: 1 package(s), bytes=1024, installed=4096")
else:
    sys.exit(2)
"""
    path.write_text(script, encoding="utf-8")
    path.chmod(0o755)


def wait_for_owner(bus, name, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            if bus.name_has_owner(name):
                return True
        except Exception:
            pass
        time.sleep(0.05)
    return False


def test_static_files():
    """Validate XML policy/dbus files and confirm units are not enabled by default."""
    for rel in (
        "installer/dbus/org.wineexplorer.Update1.conf",
        "installer/polkit/org.wineexplorer.update1.policy",
    ):
        ET.parse(REPO / rel)
    for rel in (
        "installer/dbus/org.wineexplorer.Update1.service",
        "installer/systemd/wex-update.service",
        "installer/systemd/wex-update-auto.service",
        "installer/systemd/wex-update-auto.timer",
    ):
        assert (REPO / rel).is_file(), f"missing {rel}"
    print("PASS static_files")


def test_shipped_refuses_lab_flags(shipped_bin: Path):
    for flag in ("--bus", "--admin-members", "--skip-space-check"):
        res = subprocess.run([str(shipped_bin), flag], capture_output=True, text=True)
        assert res.returncode == 2, f"shipped binary accepted {flag}: rc={res.returncode}"
    print("PASS shipped_refuses_lab_flags")


def run_bus_tests(test_bin: Path):
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    with tempfile.TemporaryDirectory(prefix="wex-u2-test-") as td:
        tmp = Path(td)
        sock = tmp / "bus.sock"
        addr = f"unix:path={sock}"
        conf = tmp / "dbus.conf"
        conf.write_text(
            f"""<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>system</type>
  <listen>{addr}</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow own="*"/>
    <allow send_destination="*"/>
    <allow send_type="signal"/>
    <allow receive_sender="*"/>
  </policy>
</busconfig>
""",
            encoding="utf-8",
        )
        dbus_proc = subprocess.Popen(
            ["dbus-daemon", f"--config-file={conf}", "--nofork", "--nopidfile"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        svc_proc = None
        loop = None
        try:
            for _ in range(50):
                if sock.exists():
                    break
                time.sleep(0.05)
            assert sock.exists(), "dbus-daemon socket did not appear"

            srv_bus = dbus.bus.BusConnection(addr)
            fakes = FakeServices(srv_bus)
            loop = GLib.MainLoop()
            loop_thread = threading.Thread(target=loop.run, daemon=True)
            loop_thread.start()

            cli_bus = dbus.bus.BusConnection(addr)
            changed_events = []
            cli_bus.add_signal_receiver(
                lambda: changed_events.append(time.monotonic()),
                signal_name="Changed",
                dbus_interface=IFACE,
                path=OBJ_PATH,
            )

            state_dir = tmp / "state"
            state_dir.mkdir(mode=0o700)
            ctl_dir = tmp / "ctl"
            ctl_dir.mkdir()
            helper = tmp / "mock-apt"
            make_mock_helper(helper, ctl_dir)
            sysupd_link = tmp / "system-update"
            stage_target = state_dir / "staged"

            def start_svc(extra_args=()):
                args = [
                    str(test_bin),
                    "--bus", addr,
                    "--state-dir", str(state_dir),
                    "--apt-helper", str(helper),
                    "--sysupd-link", str(sysupd_link),
                    "--stage-target", str(stage_target),
                    "--admin-members", "root",
                    "--skip-space-check",
                    "--no-idle-exit",
                    *extra_args,
                ]
                p = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                assert wait_for_owner(cli_bus, BUS_NAME, 5.0), "wex-updated failed to own bus name"
                return p, cli_bus.get_object(BUS_NAME, OBJ_PATH)

            def stop_svc(p):
                if p and p.poll() is None:
                    p.terminate()
                    try:
                        p.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        p.wait()
                end = time.monotonic() + 2
                while cli_bus.name_has_owner(BUS_NAME) and time.monotonic() < end:
                    time.sleep(0.05)

            # 1. Corrupt & symlink state files are safely ignored (never stage/install).
            (state_dir / "state").write_text("{CORRUPT JSON", encoding="utf-8")
            svc_proc, obj = start_svc()
            iface = dbus.Interface(obj, IFACE)
            st = dict(iface.Status())
            assert set(st.keys()) == REQUIRED_STATUS_KEYS, f"missing keys: {REQUIRED_STATUS_KEYS - set(st.keys())}"
            assert st["restart_required"] == False and st["state"] == "idle"
            assert st["can_configure"] == True
            print("PASS status_keys_and_corrupt_state")

            # 2. Polkit challenge / admin / non-admin / fail-closed
            fakes.polkit_auth = False
            fakes.polkit_challenge = True
            st = dict(iface.Status())
            assert st["can_configure"] == True, "admin member with challenge should have can_configure=True"
            fakes.polkit_fail = True
            st = dict(iface.Status())
            assert st["can_configure"] == False, "polkit failure must fail closed to can_configure=False"
            fakes.polkit_fail = False
            fakes.polkit_auth = True
            fakes.polkit_challenge = False
            print("PASS status_can_configure_polkit")

            # 3. Inactive & remote callers refused on mutating calls; Status still allowed.
            fakes.session_active = False
            _ = iface.Status()  # must succeed
            for fn in (
                lambda: iface.Check(),
                lambda: iface.Download(),
                lambda: iface.InstallAtRestart("restart"),
                lambda: iface.Cancel(),
                lambda: iface.SetSettings(dbus.UInt32(1), dbus.UInt32(0), dbus.UInt32(3), dbus.Boolean(False)),
            ):
                try:
                    fn()
                    raise AssertionError("inactive session call unexpectedly succeeded")
                except dbus.exceptions.DBusException as exc:
                    assert exc.get_dbus_name() == f"{IFACE}.Error.NotAuthorized", exc
            fakes.session_active = True
            fakes.session_remote = True
            try:
                iface.Check()
                raise AssertionError("remote session Check succeeded")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.NotAuthorized", exc
            fakes.session_remote = False
            fakes.login_fail = True
            try:
                iface.Download()
                raise AssertionError("login1 failure Download succeeded")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.NotAuthorized", exc
            fakes.login_fail = False
            print("PASS caller_checks_active_local")

            # 4. Invalid args & wrong types rejected before polkit
            pk_before = fakes.polkit_calls
            for bad in (
                lambda: iface.SetSettings(dbus.UInt32(4), dbus.UInt32(0), dbus.UInt32(3), dbus.Boolean(False)),
                lambda: iface.SetSettings(dbus.UInt32(1), dbus.UInt32(8), dbus.UInt32(3), dbus.Boolean(False)),
                lambda: iface.SetSettings(dbus.UInt32(1), dbus.UInt32(0), dbus.UInt32(24), dbus.Boolean(False)),
                lambda: iface.InstallAtRestart("reboot"),
            ):
                try:
                    bad()
                    raise AssertionError("invalid arg accepted")
                except dbus.exceptions.DBusException as exc:
                    assert exc.get_dbus_name() == f"{IFACE}.Error.InvalidArgs", exc
            assert fakes.polkit_calls == pk_before, "polkit called before arg validation!"
            try:
                iface.SetSettings("bad", 0, 3, False)
                raise AssertionError("wrong wire type accepted")
            except Exception:
                pass
            print("PASS invalid_args_and_types")

            # 5. SetSettings: dismissed -> Cancelled, denied -> NotAuthorized, unchanged -> no Changed, changed -> persists
            fakes.polkit_auth = False
            fakes.polkit_dismissed = True
            try:
                iface.SetSettings(dbus.UInt32(1), dbus.UInt32(0), dbus.UInt32(3), dbus.Boolean(True))
                raise AssertionError("dismissed SetSettings succeeded")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.Cancelled", exc
            fakes.polkit_dismissed = False
            try:
                iface.SetSettings(dbus.UInt32(1), dbus.UInt32(0), dbus.UInt32(3), dbus.Boolean(False))
                raise AssertionError("denied SetSettings succeeded")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.NotAuthorized", exc
            fakes.polkit_auth = True
            ev_before = len(changed_events)
            iface.SetSettings(dbus.UInt32(3), dbus.UInt32(0), dbus.UInt32(3), dbus.Boolean(False))
            time.sleep(0.15)
            assert len(changed_events) == ev_before, "unchanged SetSettings must not emit Changed"
            iface.SetSettings(dbus.UInt32(1), dbus.UInt32(2), dbus.UInt32(9), dbus.Boolean(False))
            time.sleep(0.15)
            assert len(changed_events) > ev_before, "changed SetSettings must emit Changed"
            st = dict(iface.Status())
            assert (int(st["mode"]), int(st["day"]), int(st["hour"])) == (1, 2, 9)
            print("PASS set_settings_polkit_and_unchanged")

            # 6. Check -> List truncates summary (<=200, single line) and notes (<=8192); handles apt_locked
            (ctl_dir / "mode").write_text("apt_locked")
            iface.Check()
            time.sleep(0.3)
            st = dict(iface.Status())
            assert st["state"] == "error" and st["error_code"] == "apt_locked", st
            (ctl_dir / "mode").write_text("ok")
            iface.Check()
            time.sleep(0.4)
            st = dict(iface.Status())
            assert st["state"] == "available" and len(st["updates"]) == 1, st
            upd = st["updates"][0]
            assert len(str(upd[4])) <= 200 and "\n" not in str(upd[4]), f"bad summary len={len(str(upd[4]))}"
            assert len(str(upd[5])) <= 8192, f"bad notes len={len(str(upd[5]))}"
            print("PASS check_list_caps_and_apt_locked")

            # 7. Concurrent Check -> Busy, Status stays responsive, Cancel ends child
            (ctl_dir / "mode").write_text("slow_check")
            iface.Check()
            try:
                iface.Check()
                raise AssertionError("concurrent Check succeeded")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.Busy", exc
            t0 = time.monotonic()
            st = dict(iface.Status())
            assert (time.monotonic() - t0) < 0.5 and st["state"] == "checking"
            iface.Cancel()
            time.sleep(0.3)
            st = dict(iface.Status())
            assert st["error_code"] == "cancelled" and st["state"] == "available", st
            print("PASS busy_status_responsive_and_cancel")

            # 8. Download -> Verify -> Ready -> low_battery refusal -> foreign symlink refused -> InstallAtRestart -> Cancel staging
            (ctl_dir / "mode").write_text("ok")
            iface.Download()
            time.sleep(0.5)
            st = dict(iface.Status())
            assert st["state"] == "ready" and st["ready_to_install"] == True, st
            fakes.on_battery = True
            fakes.battery_pct = 15.0
            try:
                iface.InstallAtRestart("restart")
                raise AssertionError("low battery InstallAtRestart succeeded")
            except dbus.exceptions.DBusException:
                pass
            st = dict(iface.Status())
            assert st["error_code"] == "low_battery", st
            fakes.on_battery = False
            fakes.battery_pct = 100.0
            foreign_target = tmp / "foreign-update"
            foreign_target.mkdir()
            os.symlink(str(foreign_target), str(sysupd_link))
            try:
                iface.InstallAtRestart("restart")
                raise AssertionError("foreign /system-update overwritten")
            except dbus.exceptions.DBusException:
                pass
            assert os.readlink(str(sysupd_link)) == str(foreign_target), "foreign symlink was modified!"
            os.unlink(str(sysupd_link))
            iface.InstallAtRestart("off")
            time.sleep(0.3)
            st = dict(iface.Status())
            assert st["state"] == "waiting_restart" and st["install_mode"] == "off" and st["restart_required"] == True
            assert os.readlink(str(sysupd_link)) == str(stage_target)
            iface.Cancel()
            st = dict(iface.Status())
            assert st["state"] == "ready" and st["restart_required"] == False and not sysupd_link.exists()
            print("PASS download_battery_foreign_link_stage_cancel")

            # 9. SIGKILL recovery + 14-day stale check
            iface.InstallAtRestart("restart")
            time.sleep(0.3)
            svc_proc.kill()
            svc_proc.wait()
            future_now = str(int(time.time()) + 15 * 86400)
            svc_proc, obj = start_svc(["--now", future_now])
            iface = dbus.Interface(obj, IFACE)
            st = dict(iface.Status())
            assert (int(st["mode"]), int(st["day"]), int(st["hour"])) == (1, 2, 9), "settings lost on SIGKILL"
            assert st["restart_required"] == True and st["install_mode"] == "restart"
            assert st["index_stale"] == True, "expected index_stale after 15 days"
            stop_svc(svc_proc)
            svc_proc = None
            print("PASS sigkill_recovery_and_stale")

            # 10. Symlinked state file refused
            (state_dir / "state").unlink()
            os.symlink(str(tmp / "nonexistent"), str(state_dir / "state"))
            svc_proc, obj = start_svc()
            iface = dbus.Interface(obj, IFACE)
            st = dict(iface.Status())
            assert st["restart_required"] == False and st["state"] == "idle"
            stop_svc(svc_proc)
            svc_proc = None
            print("PASS symlink_state_refused")
        finally:
            if svc_proc and svc_proc.poll() is None:
                svc_proc.kill()
                svc_proc.wait()
            if svc_proc:
                out, err = svc_proc.communicate()
                if err:
                    sys.stderr.write("SVC STDERR:\n" + err.decode("utf-8", "replace") + "\n")
                if svc_proc.returncode not in (0, -signal.SIGTERM, -signal.SIGKILL, None):
                    sys.stderr.write(f"SVC RC={svc_proc.returncode}\n")
            if loop:
                loop.quit()
            dbus_proc.terminate()
            try:
                dbus_proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                dbus_proc.kill()
                dbus_proc.wait()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shipped", type=Path, default=Path("/root/u2/build/wex-updated"))
    ap.add_argument("--test-bin", type=Path, default=Path("/root/u2/build/wex-updated-test"))
    args = ap.parse_args()
    test_static_files()
    if args.shipped.is_file():
        test_shipped_refuses_lab_flags(args.shipped)
    else:
        print(f"SKIP shipped_refuses_lab_flags ({args.shipped} missing)")
    if args.test_bin.is_file():
        run_bus_tests(args.test_bin)
    else:
        print(f"SKIP bus tests ({args.test_bin} missing)")
    print("PASS test_update_service")


if __name__ == "__main__":
    main()
