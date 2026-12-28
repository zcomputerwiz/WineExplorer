#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""A stand-in for logind, UPower, power-profiles-daemon and LightDM on a private D-Bus, for audio-power-check.sh.
Usage: power-fake-bus.py BUS-ADDRESS LOGFILE. Prints READY when the names are owned.

Every call that does something is a line in LOGFILE. A sleep goes as logind's: PrepareForSleep(true), the wait for the
"delay" inhibitors (at most five seconds), the sleep (a second here), PrepareForSleep(false). The test changes the state
through org.wineexplorer.Test1 at /test: Battery(has, on_battery), Active(yes), Blocked(what)."""
import os
import sys

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

address, logfile = sys.argv[1], sys.argv[2]
DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(address)

PROPS = "org.freedesktop.DBus.Properties"
LOGIN = "org.freedesktop.login1.Manager"
UPOWER = "org.freedesktop.UPower"
PROFILES = "org.freedesktop.UPower.PowerProfiles"

state = {
    "/org/freedesktop/login1": {"HandlePowerKey": "poweroff", "HandleLidSwitch": "suspend", "BlockInhibited": "handle-lid-switch"},
    "/org/freedesktop/login1/session/auto": {"Active": True},
    "/org/freedesktop/UPower": {"OnBattery": False, "LidIsPresent": True},
    "/org/freedesktop/UPower/devices/DisplayDevice": {
        "IsPresent": True, "Percentage": 80.0, "State": dbus.UInt32(1), "TimeToEmpty": dbus.Int64(0),
        "TimeToFull": dbus.Int64(1800)},
    "/org/freedesktop/UPower/PowerProfiles": {"ActiveProfile": "balanced"},
}
inhibitors = {}   # the read end of each open inhibitor: what and mode


def log(line):
    with open(logfile, "a") as f:
        f.write(line + "\n")


class Properties(dbus.service.Object):
    def __init__(self, path):
        super().__init__(bus, path)
        self.path = path

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        values = dict(state[self.path])
        blocked = [what for what, mode in inhibitors.values() if mode == "block"]
        if "BlockInhibited" in values and blocked:
            values["BlockInhibited"] = ":".join([values["BlockInhibited"]] * bool(values["BlockInhibited"]) + blocked)
        return values

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, interface, name, value):
        state[self.path][str(name)] = str(value)
        log(f"set {name} {value}")

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass


class Manager(Properties):
    @dbus.service.method(LOGIN, out_signature="s")
    def CanSuspend(self):
        return "yes"

    @dbus.service.method(LOGIN, out_signature="s")
    def CanHibernate(self):
        return "na"

    @dbus.service.method(LOGIN, in_signature="b")
    def Suspend(self, interactive):
        log("suspend")
        self.PrepareForSleep(True)
        self.waited = 0
        GLib.timeout_add(100, self.wait)

    def wait(self):
        self.waited += 1
        delayed = any(mode == "delay" for what, mode in inhibitors.values())
        if delayed and self.waited < 50:
            return True
        log("asleep " + ("after the inhibitors" if not delayed else "in spite of an inhibitor"))
        GLib.timeout_add(1000, self.wake)
        return False

    def wake(self):
        log("awake")
        self.PrepareForSleep(False)
        return False

    @dbus.service.signal(LOGIN, signature="b")
    def PrepareForSleep(self, start):
        pass

    @dbus.service.method(LOGIN, in_signature="ssss", out_signature="h")
    def Inhibit(self, what, who, why, mode):
        ours, theirs = os.pipe()
        inhibitors[ours] = (str(what), str(mode))
        GLib.io_add_watch(ours, GLib.IO_HUP, self.released)
        log(f"inhibit {what} {mode}")
        fd = dbus.types.UnixFd(theirs)
        os.close(theirs)
        return fd

    def released(self, fd, condition):
        what, mode = inhibitors.pop(fd, ("", "delay"))
        os.close(fd)
        log("inhibitor released" if mode == "delay" else f"released {what} {mode}")
        return False


class Seat(dbus.service.Object):
    @dbus.service.method("org.freedesktop.DisplayManager.Seat")
    def Lock(self):
        log("lock")


class Test(dbus.service.Object):
    @dbus.service.method("org.wineexplorer.Test1", in_signature="bb")
    def Battery(self, has, on_battery):
        display = state[device.path]
        state[upower.path]["OnBattery"] = bool(on_battery)
        display["IsPresent"] = bool(has)
        display["State"] = dbus.UInt32(2 if on_battery else 1)
        display["TimeToEmpty"] = dbus.Int64(5400 if on_battery else 0)
        upower.PropertiesChanged(UPOWER, {"OnBattery": bool(on_battery)}, [])
        device.PropertiesChanged("org.freedesktop.UPower.Device", {"IsPresent": bool(has)}, [])

    @dbus.service.method("org.wineexplorer.Test1", in_signature="b")
    def Active(self, yes):
        state["/org/freedesktop/login1/session/auto"]["Active"] = bool(yes)

    @dbus.service.method("org.wineexplorer.Test1", in_signature="s")
    def Blocked(self, what):
        state["/org/freedesktop/login1"]["BlockInhibited"] = str(what)


manager = Manager("/org/freedesktop/login1")
session = Properties("/org/freedesktop/login1/session/auto")
upower = Properties("/org/freedesktop/UPower")
device = Properties("/org/freedesktop/UPower/devices/DisplayDevice")
profiles = Properties("/org/freedesktop/UPower/PowerProfiles")
seat = Seat(bus, "/org/freedesktop/DisplayManager/Seat0")
test = Test(bus, "/test")
names = [dbus.service.BusName(name, bus) for name in
         ("org.freedesktop.login1", UPOWER, PROFILES, "org.freedesktop.DisplayManager", "org.wineexplorer.Test1")]
print("READY", flush=True)
GLib.MainLoop().run()
