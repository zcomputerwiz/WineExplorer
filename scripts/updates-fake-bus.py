#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Stand-in for org.wineexplorer.Update1 on a private D-Bus (python3-dbus).

Usage:
    updates-fake-bus.py BUS_ADDRESS SCENARIO [CONTROL_FILE]

Scenarios:
    no_updates, available, downloading, error, ready, waiting_restart, no_rights, stale
"""

import json
import os
import sys
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

BUS_NAME = "org.wineexplorer.Update1"
OBJ_PATH = "/org/wineexplorer/Update1"
IFACE = "org.wineexplorer.Update1"


def make_state(scenario):
    now = int(time.time())
    st = {
        "mode": 3,
        "day": 0,
        "hour": 3,
        "can_configure": True,
        "last_check": now - 300,
        "state": "no_updates",
        "has_updates": False,
        "index_stale": False,
        "restart_required": False,
        "ready_to_install": False,
        "install_mode": "",
        "can_cancel": False,
        "progress_percent": 0,
        "downloaded_bytes": 0,
        "total_bytes": 0,
        "current_item": "",
        "error_code": "",
        "error_detail": "",
        "updates": [],
        "history": [
            (now - 86400 * 3, "WineExplorer desktop", "1271.0", "install", "ok"),
            (now - 86400 * 10, "Vintner Boot", "0.9.4", "install", "ok"),
        ],
    }
    if scenario == "available":
        st["state"] = "available"
        st["has_updates"] = True
        st["total_bytes"] = 15 * 1024 * 1024 + 2 * 1024 * 1024
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Faster folder refresh and updated Automatic Updates window.",
             "Details:\n- Keeps the taskbar responsive while storage stalls.\n- Adds Automatic Updates in Control Panel and System Properties.",
             "due"),
            ("Vintner Boot", "0.9.4", "0.9.5", 2 * 1024 * 1024,
             "Improved offline update recovery reporting.",
             "Reports failed offline updates clearly in the recovery console.",
             "due"),
            ("WineExplorer data", "1272.0", "1273.0", 120 * 1024 * 1024,
             "Staged rollout begins tomorrow.",
             "Includes updated locale and timezone tables.",
             "later"),
        ]
    elif scenario == "downloading":
        st["state"] = "downloading"
        st["has_updates"] = True
        st["can_cancel"] = True
        st["progress_percent"] = 42
        st["downloaded_bytes"] = 7 * 1024 * 1024
        st["total_bytes"] = 17 * 1024 * 1024
        st["current_item"] = "WineExplorer desktop 1273.0"
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Faster folder refresh and Automatic Updates window.",
             "Downloading package data (plain text notes).", "downloading"),
            ("Vintner Boot", "0.9.4", "0.9.5", 2 * 1024 * 1024,
             "Improved offline update recovery reporting.",
             "Waiting in download queue.", "due"),
        ]
    elif scenario == "ready":
        st["state"] = "ready"
        st["has_updates"] = True
        st["ready_to_install"] = True
        st["progress_percent"] = 100
        st["downloaded_bytes"] = 15 * 1024 * 1024
        st["total_bytes"] = 15 * 1024 * 1024
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Ready to install at your next restart or shut down.",
             "All files verified against the signed index.", "ready"),
        ]
    elif scenario == "waiting_restart":
        st["state"] = "waiting_restart"
        st["has_updates"] = True
        st["ready_to_install"] = True
        st["restart_required"] = True
        st["install_mode"] = "restart"
        st["can_cancel"] = True
        st["progress_percent"] = 100
        st["downloaded_bytes"] = 15 * 1024 * 1024
        st["total_bytes"] = 15 * 1024 * 1024
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Scheduled for installation at next restart.",
             "Click Cancel to undo staging.", "ready"),
        ]
    elif scenario == "error":
        st["state"] = "error"
        st["error_code"] = "disk_full"
        st["error_detail"] = "need 30 MB free"
        st["index_stale"] = True
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Update could not be prepared.",
             "Not enough free space on disk.", "failed"),
        ]
    elif scenario == "stale":
        st["state"] = "no_updates"
        st["index_stale"] = True
        st["last_check"] = now - 86400 * 15
    elif scenario == "no_rights":
        st["can_configure"] = False
        st["mode"] = 2
        st["state"] = "available"
        st["has_updates"] = True
        st["updates"] = [
            ("WineExplorer desktop", "1272.0", "1273.0", 15 * 1024 * 1024,
             "Updates available (standard user view).",
             "Administrator permission is required to change Automatic Updates settings.", "due"),
        ]
    return st


class UpdateService(dbus.service.Object):
    def __init__(self, bus, scenario):
        super().__init__(bus, OBJ_PATH)
        self.bus = bus
        self.st = make_state(scenario)

    @dbus.service.signal(IFACE, signature="")
    def Changed(self):
        pass

    @dbus.service.method(IFACE, in_signature="", out_signature="a{sv}")
    def Status(self):
        updates = dbus.Array(
            [dbus.Struct((dbus.String(n), dbus.String(c), dbus.String(v),
                          dbus.UInt64(sz), dbus.String(s), dbus.String(nt), dbus.String(st)),
                         signature="ssstsss")
             for (n, c, v, sz, s, nt, st) in self.st["updates"]],
            signature="(ssstsss)",
        )
        history = dbus.Array(
            [dbus.Struct((dbus.Int64(ts), dbus.String(n), dbus.String(v),
                          dbus.String(a), dbus.String(r)),
                         signature="xssss")
             for (ts, n, v, a, r) in self.st["history"]],
            signature="(xssss)",
        )
        return dbus.Dictionary({
            "mode": dbus.UInt32(self.st["mode"]),
            "day": dbus.UInt32(self.st["day"]),
            "hour": dbus.UInt32(self.st["hour"]),
            "can_configure": dbus.Boolean(self.st["can_configure"]),
            "last_check": dbus.Int64(self.st["last_check"]),
            "state": dbus.String(self.st["state"]),
            "has_updates": dbus.Boolean(self.st["has_updates"]),
            "index_stale": dbus.Boolean(self.st["index_stale"]),
            "restart_required": dbus.Boolean(self.st["restart_required"]),
            "ready_to_install": dbus.Boolean(self.st["ready_to_install"]),
            "install_mode": dbus.String(self.st["install_mode"]),
            "can_cancel": dbus.Boolean(self.st["can_cancel"]),
            "progress_percent": dbus.UInt32(self.st["progress_percent"]),
            "downloaded_bytes": dbus.UInt64(self.st["downloaded_bytes"]),
            "total_bytes": dbus.UInt64(self.st["total_bytes"]),
            "current_item": dbus.String(self.st["current_item"]),
            "error_code": dbus.String(self.st["error_code"]),
            "error_detail": dbus.String(self.st["error_detail"]),
            "updates": updates,
            "history": history,
        }, signature="sv")

    @dbus.service.method(IFACE, in_signature="", out_signature="")
    def Check(self):
        self.st["last_check"] = int(time.time())
        self.Changed()

    @dbus.service.method(IFACE, in_signature="", out_signature="")
    def Download(self):
        self.st["state"] = "downloading"
        self.st["can_cancel"] = True
        self.st["progress_percent"] = 25
        self.st["downloaded_bytes"] = 4 * 1024 * 1024
        self.st["total_bytes"] = 17 * 1024 * 1024
        self.st["current_item"] = "WineExplorer desktop 1273.0"
        self.Changed()

    @dbus.service.method(IFACE, in_signature="s", out_signature="")
    def InstallAtRestart(self, action):
        action = str(action)
        if action not in ("restart", "off"):
            raise dbus.exceptions.DBusException("invalid action", name=IFACE + ".Error.InvalidArgs")
        self.st["state"] = "waiting_restart"
        self.st["restart_required"] = True
        self.st["install_mode"] = action
        self.st["can_cancel"] = True
        self.Changed()

    @dbus.service.method(IFACE, in_signature="", out_signature="")
    def Cancel(self):
        self.st["can_cancel"] = False
        if self.st["state"] == "waiting_restart":
            self.st["state"] = "ready"
            self.st["restart_required"] = False
            self.st["install_mode"] = ""
        elif self.st["state"] == "downloading":
            self.st["state"] = "available"
            self.st["progress_percent"] = 0
            self.st["downloaded_bytes"] = 0
        self.Changed()

    @dbus.service.method(IFACE, in_signature="uuub", out_signature="")
    def SetSettings(self, mode, day, hour, interactive):
        if not self.st["can_configure"]:
            raise dbus.exceptions.DBusException("not authorized", name=IFACE + ".Error.NotAuthorized")
        if int(mode) > 3 or int(day) > 7 or int(hour) > 23:
            raise dbus.exceptions.DBusException("invalid settings", name=IFACE + ".Error.InvalidArgs")
        changed = (self.st["mode"] != int(mode) or self.st["day"] != int(day) or self.st["hour"] != int(hour))
        self.st["mode"] = int(mode)
        self.st["day"] = int(day)
        self.st["hour"] = int(hour)
        if changed:
            self.Changed()


def main():
    if len(sys.argv) < 3:
        sys.exit("usage: updates-fake-bus.py BUS_ADDRESS SCENARIO [CONTROL_FILE]")
    address, scenario = sys.argv[1], sys.argv[2]
    DBusGMainLoop(set_as_default=True)
    bus = dbus.bus.BusConnection(address)
    bus_name = dbus.service.BusName(BUS_NAME, bus)
    svc = UpdateService(bus, scenario)
    print("READY", flush=True)
    GLib.MainLoop().run()


if __name__ == "__main__":
    main()
