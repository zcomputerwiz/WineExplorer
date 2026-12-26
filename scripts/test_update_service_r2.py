#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Round-2 regression tests for wex-updated (C7-C12, S1-S2)."""

from __future__ import annotations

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
import dbus.service
from gi.repository import GLib

REPO = Path(__file__).resolve().parents[1]
BUS_NAME = "org.wineexplorer.Update1"
OBJ_PATH = "/org/wineexplorer/Update1"
IFACE = "org.wineexplorer.Update1"


def test_s1_s2_static():
    tree = ET.parse(REPO / "installer/polkit/org.wineexplorer.update1.policy")
    root = tree.getroot()
    assert root.findtext(".//defaults/allow_any") == "no", "S1 FAIL: allow_any must be no"
    assert root.findtext(".//defaults/allow_inactive") == "no", "S1 FAIL: allow_inactive must be no"
    svc = (REPO / "installer/systemd/wex-update.service").read_text(encoding="utf-8")
    assert "NoNewPrivileges=yes" in svc, "S2 FAIL: missing NoNewPrivileges=yes"
    assert "RestrictAddressFamilies=" in svc, "S2 FAIL: missing RestrictAddressFamilies="
    assert "StateDirectory=" in svc, "S2 FAIL: missing StateDirectory="
    print("PASS S1_S2")


def run_r2_bus_tests(test_bin: Path):
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    with tempfile.TemporaryDirectory(prefix="wex-u2-svc-r2-") as td:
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
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        svc_proc = None
        loop = None
        try:
            for _ in range(50):
                if sock.exists():
                    break
                time.sleep(0.05)
            srv_bus = dbus.bus.BusConnection(addr)
            state = {
                "on_battery": True,
                "pct": 10.0,
                "sess_class": "user",
                "sess_uid": os.geteuid(),
                "metered": 4,
            }
            names = [dbus.service.BusName(n, srv_bus, do_not_queue=True) for n in (
                "org.freedesktop.login1", "org.freedesktop.PolicyKit1",
                "org.freedesktop.UPower", "org.freedesktop.NetworkManager",
            )]

            class LoginMgr(dbus.service.Object):
                @dbus.service.method("org.freedesktop.login1.Manager", in_signature="u", out_signature="o")
                def GetSessionByPID(self, pid):
                    return dbus.ObjectPath("/org/freedesktop/login1/session/c1")

            class LoginSess(dbus.service.Object):
                @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
                def Get(self, iface, prop):
                    if prop == "Active":
                        return dbus.Boolean(True)
                    if prop == "Remote":
                        return dbus.Boolean(False)
                    if prop == "Class":
                        return dbus.String(state["sess_class"])
                    if prop == "User":
                        return dbus.Struct((dbus.UInt32(state["sess_uid"]), dbus.ObjectPath("/org/freedesktop/login1/user/_0")), signature="uo")
                    raise dbus.exceptions.DBusException("no prop")

            class Polkit(dbus.service.Object):
                @dbus.service.method("org.freedesktop.PolicyKit1.Authority", in_signature="(sa{sv})sa{ss}us", out_signature="(bba{ss})")
                def CheckAuthorization(self, subj, act, det, flags, cid):
                    return (dbus.Boolean(True), dbus.Boolean(False), dbus.Dictionary({}, signature="ss"))

            # C11: UPower OnBattery lives on /org/freedesktop/UPower (NOT DisplayDevice!)
            class UPowerRoot(dbus.service.Object):
                @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
                def Get(self, iface, prop):
                    if prop == "OnBattery":
                        return dbus.Boolean(state["on_battery"])
                    raise dbus.exceptions.DBusException("no prop")

            class UPowerDisp(dbus.service.Object):
                @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
                def Get(self, iface, prop):
                    if prop == "Percentage":
                        return dbus.Double(state["pct"])
                    raise dbus.exceptions.DBusException("no prop")

            class NM(dbus.service.Object):
                @dbus.service.method(dbus.PROPERTIES_IFACE, in_signature="ss", out_signature="v")
                def Get(self, iface, prop):
                    if prop == "Metered":
                        return dbus.UInt32(state["metered"])
                    raise dbus.exceptions.DBusException("no prop")

            objs = [
                LoginMgr(srv_bus, "/org/freedesktop/login1"),
                LoginSess(srv_bus, "/org/freedesktop/login1/session/c1"),
                Polkit(srv_bus, "/org/freedesktop/PolicyKit1/Authority"),
                UPowerRoot(srv_bus, "/org/freedesktop/UPower"),
                UPowerDisp(srv_bus, "/org/freedesktop/UPower/devices/DisplayDevice"),
                NM(srv_bus, "/org/freedesktop/NetworkManager"),
            ]
            loop = GLib.MainLoop()
            threading.Thread(target=loop.run, daemon=True).start()

            state_dir = tmp / "state"
            state_dir.mkdir(mode=0o700)
            helper = tmp / "mock-apt"
            helper.write_text("""#!/usr/bin/env python3
import json, sys
cmd = sys.argv[1] if len(sys.argv) > 1 else ""
if cmd == "check":
    print("OK check: testing 2026-12-25T12:00:00+00:00")
elif cmd == "list":
    # 10 items x 8KB notes = >80KB stdout (tests C12 64KB truncation bug!)
    pkgs = []
    for i in range(10):
        pkgs.append({
            "package": f"wex-pkg-{i}", "installed": "1.0-1", "candidate": "2.0-1",
            "size": 1000, "installed_size": 4000, "summary": f"Summary {i}", "notes": "N" * 8000, "state": "due",
        })
    print(json.dumps({"state": "due", "reason": "", "packages": pkgs}))
elif cmd == "download":
    print("OK download: nothing to do (none)")
elif cmd == "verify":
    print("OK verify: testing 2026-12-25T12:00:00+00:00, 0 cached package(s)")
elif cmd == "stage":
    print("OK stage: 1 package(s), bytes=1000, installed=4000")
""", encoding="utf-8")
            helper.chmod(0o755)
            # C12: corrupt settings file must default mode to 0 (off), NEVER 3 (auto)!
            (state_dir / "settings").write_text("{CORRUPT", encoding="utf-8")
            svc_proc = subprocess.Popen(
                [str(test_bin), "--bus", addr, "--state-dir", str(state_dir),
                 "--apt-helper", str(helper), "--sysupd-link", str(tmp / "sysupd"),
                 "--stage-target", str(state_dir / "staged"), "--admin-members", "root",
                 "--skip-space-check", "--no-idle-exit"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )
            cli_bus = dbus.bus.BusConnection(addr)
            for _ in range(50):
                if cli_bus.name_has_owner(BUS_NAME):
                    break
                time.sleep(0.05)
            iface = dbus.Interface(cli_bus.get_object(BUS_NAME, OBJ_PATH), IFACE)

            # C12a: corrupt settings -> mode == 0 (off), and never-checked -> index_stale == True
            st = dict(iface.Status())
            assert int(st["mode"]) == 0, f"C12 FAIL: corrupt settings gave mode={st['mode']} (expected 0)"
            assert bool(st["index_stale"]) is True, f"C12 FAIL: never checked must report index_stale=True"
            print("PASS C12_settings_and_stale")

            # C9: non-user session class (e.g. greeter) must be refused
            state["sess_class"] = "greeter"
            try:
                iface.Check()
                raise AssertionError("C9 FAIL: greeter session allowed Check()")
            except dbus.exceptions.DBusException as exc:
                assert exc.get_dbus_name() == f"{IFACE}.Error.NotAuthorized", exc
            state["sess_class"] = "user"
            print("PASS C9_session_class_and_uid")

            # C12b: >64KB list stdout parses cleanly without getting stuck at "checking"
            iface.Check()
            time.sleep(0.6)
            st = dict(iface.Status())
            assert st["state"] == "available" and len(st["updates"]) == 10, f"C12 FAIL: state={st['state']} n={len(st['updates'])} err={st['error_code']} det={st['error_detail']} lc={st['last_check']} hist={list(st['history'])}"
            print("PASS C12_large_list_stdout")

            # C12c: Download returning "nothing to do" must NOT end in "ready"
            iface.Download()
            time.sleep(0.5)
            st = dict(iface.Status())
            assert st["state"] != "ready" and not st["ready_to_install"], f"C12 FAIL: nothing-to-do became ready! {st['state']}"
            print("PASS C12_download_nothing_to_do")

            # C10: ScheduledTick method exists
            iface.ScheduledTick()
            print("PASS C10_scheduled_tick")
        finally:
            if svc_proc and svc_proc.poll() is None:
                svc_proc.kill()
                svc_proc.wait()
            if loop:
                loop.quit()
            dbus_proc.terminate()
            dbus_proc.wait()


def main():
    test_bin = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/root/u2/build/wex-updated-test")
    test_s1_s2_static()
    run_r2_bus_tests(test_bin)
    print("PASS test_update_service_r2")


if __name__ == "__main__":
    main()
