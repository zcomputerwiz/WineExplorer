#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Test images only (installer/tests/test-diag.sh installs it as wex-test-stuck-dump.service). B93: a boot where
# LightDM never opens the logon, with nothing in the journal. The harness cannot log on to such a guest, so this
# service needs no login, no D-Bus and no host-side helper in the guest: it follows the kernel log, and when the
# harness presses Alt+SysRq+W (the key fail() in safe-mode.sh sends, which logs "Show Blocked State") it writes the
# state of the units, the bus and the blocked tasks to /var/log/wex-test/stuck-state-N.txt (synced) and to the
# first serial port between WEX-STUCK-STATE markers. Every command has its own time limit and all run at once, so a
# wedged daemon costs one line, not the dump. Also: "wex-stuck-dump.py now" dumps at once, and a dump is made on
# its own when Xorg has sat in vt_waitactive for 60 seconds (B268: it shows plymouthd and who holds the console).
import glob
import os
import subprocess
import sys
import threading
import time

LOGDIR = "/var/log/wex-test"
DEADLINE = 45     # seconds for the whole dump
SETTLE = 4        # seconds after the SysRq line, so that the blocked-task dump is complete in dmesg
BUS_TIMEOUT = "10"

PING = ["busctl", "--system", "--timeout=" + BUS_TIMEOUT, "call"]


def ping(name, path):
    return PING + [name, path, "org.freedesktop.DBus.Peer", "Ping"]


COMMANDS = [
    ("uptime", ["sh", "-c", "date; cat /proc/uptime /proc/loadavg; systemctl is-system-running"]),
    ("systemctl list-jobs", ["systemctl", "list-jobs", "--no-pager"]),
    ("systemctl status", ["systemctl", "status", "--no-pager", "-l", "lightdm", "accounts-daemon", "systemd-logind",
                          "plymouth-quit", "plymouth-quit-wait", "plymouth-start", "wex-plymouth-quit", "wex-splash-end", "getty@tty1",
                          "dbus", "wex-accounts", "wex-session-choice",
                          "wex-startup-check", "NetworkManager-wait-online"]),
    ("units not active", ["systemctl", "list-units", "--no-pager", "--state=activating,deactivating,failed"]),
    ("busctl list", ["busctl", "--system", "--timeout=" + BUS_TIMEOUT, "list", "--no-pager"]),
    # does each service answer? A wedged one times out here (the 30 s signature of B93 is a call that waits)
    ("ping accounts-daemon", ping("org.freedesktop.Accounts", "/org/freedesktop/Accounts")),
    ("ping systemd-logind", ping("org.freedesktop.login1", "/org/freedesktop/login1")),
    ("DisplayManager (LightDM's bus name)", ["busctl", "--system", "--timeout=" + BUS_TIMEOUT, "status", "org.freedesktop.DisplayManager"]),
    ("ping polkit", ping("org.freedesktop.PolicyKit1", "/org/freedesktop/PolicyKit1/Authority")),
    ("loginctl list-sessions", ["loginctl", "list-sessions", "--no-pager"]),
    ("loginctl seat0", ["loginctl", "seat-status", "seat0", "--no-pager"]),
    ("ps", ["ps", "-eo", "pid,ppid,stat,wchan:30,etime,args", "--sort=pid"]),
    ("lightdm logs", ["sh", "-c", "ls -l /var/log/lightdm/; for f in /var/log/lightdm/*.log; do echo \"--- $f\"; "
                      "tail -n 200 \"$f\"; done"]),
    ("Xorg.0.log", ["sh", "-c", "tail -n 120 /var/log/Xorg.0.log"]),
    ("dmesg", ["sh", "-c", "dmesg | tail -n 200"]),
    ("journal lightdm, accounts, logind", ["journalctl", "-b", "--no-pager", "-o", "short-monotonic", "-n", "300",
                                           "-u", "lightdm", "-u", "accounts-daemon", "-u", "systemd-logind",
                                           "-u", "plymouth-quit", "-u", "plymouth-quit-wait", "-u", "plymouth-start",
                                           "-u", "wex-plymouth-quit", "-u", "wex-splash-end", "-u", "getty@tty1"]),
    ("journal tail", ["journalctl", "-b", "--no-pager", "-o", "short-monotonic", "-n", "150"]),
    # wineboot, services.exe and session 0's services write there, not to the journal (B108)
    ("session 0 logs", ["sh", "-c", "ls -lR /var/log/wineexplorer/; for f in /var/log/wineexplorer/session0.log "
                        "/var/log/wineexplorer/services/*.log; do [ -s \"$f\" ] || continue; echo \"--- $f\"; "
                        "tail -n 100 \"$f\"; done"]),
    # B268: a plymouthd that is still alive when Xorg waits for its VT (vt_waitactive). Who has the console, what the
    # splash daemon waits on, and what the kernel thinks the active VT is.
    ("plymouthd", ["sh", "-c",
                   "plymouth --ping; echo \"plymouth --ping exit $?\"; for p in $(pidof plymouthd); do "
                   "echo \"--- plymouthd $p\"; grep -E 'State|Threads' /proc/$p/status; ls -l /proc/$p/fd; "
                   "for t in /proc/$p/task/*; do echo \"task ${t##*/} $(cat $t/comm) wchan $(cat $t/wchan)\"; "
                   "cat $t/stack; done; done"]),
    ("console", ["sh", "-c",
                 "echo \"fgconsole: $(fgconsole 2>&1)\"; echo \"active VT: $(cat /sys/class/tty/tty0/active)\"; "
                 "for p in /proc/[0-9]*; do for f in $p/fd/*; do case $(readlink $f) in /dev/tty[0-9]*) "
                 "echo \"${p#/proc/} $(cat $p/comm) $f -> $(readlink $f)\";; esac; done; done 2>/dev/null"]),
    ("stacks", ["sh", "-c",
                "for n in lightdm accounts-daemon systemd-logind dbus-daemon plymouthd Xorg; do "
                "for p in $(pidof $n); do echo \"--- $n $p\"; cat /proc/$p/wchan; echo; cat /proc/$p/stack; done; done"]),
]


def serial_write(text):
    try:
        fd = os.open("/dev/ttyS0", os.O_WRONLY | os.O_NOCTTY | os.O_NONBLOCK)
    except OSError:
        return
    try:
        data = text.replace("\n", "\r\n").encode("utf-8", "replace")
        while data:
            try:
                n = os.write(fd, data)
                data = data[n:]
            except BlockingIOError:
                time.sleep(0.02)
            except OSError:
                break
    finally:
        os.close(fd)


DUMP_LOCK = threading.Lock()
VT_WAIT = 60      # seconds Xorg may sit in vt_waitactive before the dump (B268)


def dump(reason):
    with DUMP_LOCK:
        dump_locked(reason)


def dump_locked(reason):
    start = time.monotonic()
    procs = []
    for title, cmd in COMMANDS:
        try:
            p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        except OSError as e:
            procs.append((title, None, "cannot start: %s" % e))
            continue
        procs.append((title, p, None))
    out = ["=== WEX-STUCK-STATE BEGIN (%s) uptime %s" % (reason, open("/proc/uptime").read().split()[0])]
    for title, p, err in procs:
        out.append("")
        out.append("##### %s" % title)
        if p is None:
            out.append(err)
            continue
        left = max(1.0, DEADLINE - (time.monotonic() - start))
        try:
            data, _ = p.communicate(timeout=left)
            out.append(data.decode("utf-8", "replace").rstrip())
            out.append("(exit %d)" % p.returncode)
        except subprocess.TimeoutExpired:
            p.kill()
            try:
                data, _ = p.communicate(timeout=2)
            except Exception:
                data = b""
            out.append(data.decode("utf-8", "replace").rstrip())
            out.append("(no answer in time: killed)")
    out.append("")
    out.append("=== WEX-STUCK-STATE END")
    text = "\n".join(out) + "\n"
    try:
        os.makedirs(LOGDIR, exist_ok=True)
        n = len(glob.glob(os.path.join(LOGDIR, "stuck-state-*.txt"))) + 1
        path = os.path.join(LOGDIR, "stuck-state-%d.txt" % n)
        with open(path, "w") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        subprocess.run(["sync"], timeout=10, stdin=subprocess.DEVNULL)
    except (OSError, subprocess.SubprocessError):
        pass
    serial_write(text)


def watch_vt():
    """B268: Xorg that sits in vt_waitactive for VT_WAIT seconds has not got its VT: dump once, at once, while the
    state is still there (the harness' own dump comes minutes later, after its timeout)."""
    since = None
    while True:
        time.sleep(5)
        waiting = False
        for entry in glob.glob("/proc/[0-9]*/comm"):
            try:
                if open(entry).read().strip() not in ("Xorg", "X"):
                    continue
                if open(entry.replace("comm", "wchan")).read().strip() == "vt_waitactive":
                    waiting = True
            except OSError:
                continue
        if not waiting:
            since = None
        elif since is None:
            since = time.monotonic()
        elif time.monotonic() - since >= VT_WAIT:
            dump("xorg in vt_waitactive for %d s" % VT_WAIT)
            return


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "now":
        dump("manual")
        return 0
    threading.Thread(target=watch_vt, daemon=True).start()
    start_us = int(float(open("/proc/uptime").read().split()[0]) * 1e6)
    last = 0.0
    fd = os.open("/dev/kmsg", os.O_RDONLY)
    buf = b""
    while True:
        try:
            line = os.read(fd, 8192)
        except BlockingIOError:
            continue
        except OSError:      # EPIPE: the ring buffer moved on past the reader; read again from where it is now
            continue
        if not line:
            time.sleep(1)
            continue
        head, _, msg = line.partition(b";")
        fields = head.split(b",")
        try:
            ts = int(fields[2])
        except (IndexError, ValueError):
            continue
        # only a request made after this service started (the ring buffer replays what came before)
        if ts >= start_us and b"Show Blocked State" in msg and time.monotonic() - last > 30:
            last = time.monotonic()
            time.sleep(SETTLE)
            dump("sysrq-w")
            last = time.monotonic()


if __name__ == "__main__":
    sys.exit(main())
