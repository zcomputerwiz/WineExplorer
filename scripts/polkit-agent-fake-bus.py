#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""A stand-in for polkit on a private system bus, for scripts/polkit-agent-check.sh: polkit-agent-fake-bus.py ANSWER...

Each ANSWER is what one call of RegisterAuthenticationAgent gets, in order: "hang" (none), "fail" (an error) or "ok"; the
last one stays. "ok:9" first asks for 9 passwords and withdraws each request. After "ok" it asks the agent for a password (BeginAuthentication), as polkit does. "ok:forged"
also sends the agent a NameOwnerChanged for polkit's name, as any program can, while its window is open. Prints a line for each call, and what the agent answered."""

import sys
import time

import dbus
import dbus.lowlevel
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

NAME = "org.freedesktop.PolicyKit1"


class Authority(dbus.service.Object):
    def __init__(self, bus, answers):
        super().__init__(bus, "/org/freedesktop/PolicyKit1/Authority")
        self.bus, self.answers, self.began = bus, answers, time.monotonic()

    def say(self, text):
        print(f"{time.monotonic() - self.began:.1f} {text}", flush=True)

    @dbus.service.method(NAME + ".Authority", in_signature="(sa{sv})ss", out_signature="", sender_keyword="sender",
                         async_callbacks=("done", "failed"))
    def RegisterAuthenticationAgent(self, subject, locale, path, sender=None, done=None, failed=None):
        answer = self.answers.pop(0) if len(self.answers) > 1 else self.answers[0]
        self.say(f"register {subject[1]['session-id']} {answer}")
        if answer == "fail":
            failed(dbus.exceptions.DBusException("not now", name=NAME + ".Error.Failed"))
        elif answer.startswith("ok"):
            done()
            if answer == "ok:forged":
                GLib.timeout_add(1200, self.forge, sender)
                answer = "ok"
            GLib.timeout_add(200, self.ask, sender, path, int(answer[3:] or 0))

    def forge(self, agent):
        signal = dbus.lowlevel.SignalMessage("/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged")
        signal.append(NAME, "", ":1.4711", signature="sss")
        signal.set_destination(agent)
        self.bus.send_message(signal)
        self.say("forged signal sent")
        return False

    def ask(self, sender, path, withdrawn):
        """The request that counts, after so many that are withdrawn."""
        agent = dbus.Interface(self.bus.get_object(sender, path, introspect=False), NAME + ".AuthenticationAgent")
        cookie = f"cookie-{withdrawn}"
        if withdrawn:
            GLib.timeout_add(50, lambda: agent.CancelAuthentication(cookie, reply_handler=lambda: None, error_handler=print))
            GLib.timeout_add(100, self.ask, sender, path, withdrawn - 1)
        agent.BeginAuthentication(
            "org.example.withdrawn" if withdrawn else "org.example.test", "a test", "", dbus.Dictionary({}, signature="ss"), cookie,
            dbus.Array([("unix-user", dbus.Dictionary({"uid": dbus.UInt32(0)}, signature="sv"))], signature="(sa{sv})"),
            reply_handler=lambda: self.say(f"agent: {cookie} authorized"),
            error_handler=lambda error: self.say(f"agent: {cookie} {error.get_dbus_name()}"), timeout=30)
        return False


if __name__ == "__main__":
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    system_bus = dbus.SystemBus()
    owner = dbus.service.BusName(NAME, system_bus)
    authority = Authority(system_bus, sys.argv[1:])
    print("ready", flush=True)
    GLib.MainLoop().run()
