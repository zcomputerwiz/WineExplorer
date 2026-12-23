#!/usr/bin/env python3
# WineExplorer Desktop Environment - inject raw bytes into a wineserver pipe bridge socket (lab only)
#
# Copyright 2026 WineExplorer Desktop Environment Project
#
# SPDX-License-Identifier: GPL-2.0-or-later
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License along
# with this program; if not, write to the Free Software Foundation, Inc.,
# 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
"""Root-only helper to test BXSRV-23 hostile-peer rules against shipped wineservers with no hook.

Finds a pipe bridge socket by diffing /proc/<pid>/fd socket inodes before and after a client opens
the pipe, duplicates that fd using pidfd_open(2) + pidfd_getfd(2), sends raw bytes, and closes its
copy immediately (because the peer does not see EOF while a duplicate fd remains open).

Usage:
  bridge-poke.py snapshot PID                 # print "<fd> socket:[<inode>]" lines to stdout
  bridge-poke.py send PID BEFORE HEXBYTES     # send HEXBYTES on the single new AF_UNIX SOCK_STREAM fd
  bridge-poke.py wait-gone PID BEFORE SECS    # exit 0 once every new socket inode from BEFORE is gone
"""

import ctypes
import os
import platform
import socket
import sys
import time

# Linux pidfd_getfd(2) syscall number (438 on x86_64 and aarch64 since Linux 5.6).
SYS_PIDFD_GETFD = 438
SO_DOMAIN = getattr(socket, "SO_DOMAIN", 39)


def require_root():
    if os.geteuid() != 0:
        print("bridge-poke: must run as root", file=sys.stderr)
        sys.exit(2)


def list_sockets(pid):
    fd_dir = f"/proc/{pid}/fd"
    out = {}
    for name in os.listdir(fd_dir):
        if not name.isdigit():
            continue
        try:
            target = os.readlink(f"{fd_dir}/{name}")
        except OSError:
            continue
        if target.startswith("socket:["):
            out[int(name)] = target
    return out


def load_before(path):
    targets = set()
    with open(path, "r", encoding="ascii") as f:
        for line in f:
            parts = line.strip().split()
            if len(parts) >= 2 and parts[1].startswith("socket:["):
                targets.add(parts[1])
    return targets


def pidfd_getfd(pidfd, target_fd):
    arch = platform.machine()
    if arch not in ("x86_64", "aarch64"):
        raise OSError(f"unsupported architecture for SYS_pidfd_getfd: {arch}")
    libc = ctypes.CDLL(None, use_errno=True)
    libc.syscall.restype = ctypes.c_long
    dup_fd = libc.syscall(SYS_PIDFD_GETFD, ctypes.c_int(pidfd), ctypes.c_int(target_fd), ctypes.c_uint(0))
    if dup_fd < 0:
        err = ctypes.get_errno()
        raise OSError(err, os.strerror(err))
    return int(dup_fd)


def is_unix_stream(fd):
    s = socket.fromfd(fd, socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        dom = s.getsockopt(socket.SOL_SOCKET, SO_DOMAIN)
        typ = s.getsockopt(socket.SOL_SOCKET, socket.SO_TYPE)
        return dom == socket.AF_UNIX and typ == socket.SOCK_STREAM
    finally:
        # fromfd() duplicated fd, so closing s leaves the caller's dup_fd intact.
        s.close()


def cmd_snapshot(pid):
    for fd, target in sorted(list_sockets(pid).items()):
        print(f"{fd} {target}")
    return 0


def cmd_send(pid, before_path, hexbytes):
    before = load_before(before_path)
    data = bytes.fromhex(hexbytes)
    if not data:
        print("bridge-poke: empty payload", file=sys.stderr)
        return 2

    current = list_sockets(pid)
    new_fds = [(fd, target) for fd, target in sorted(current.items()) if target not in before]
    if not new_fds:
        print(f"bridge-poke: no new socket found in pid {pid}", file=sys.stderr)
        return 1

    pidfd = os.pidfd_open(pid, 0)
    try:
        matches = []
        for fd, target in new_fds:
            try:
                dup_fd = pidfd_getfd(pidfd, fd)
            except OSError as e:
                print(f"bridge-poke: pidfd_getfd({pid}, {fd}) failed: {e}", file=sys.stderr)
                continue
            try:
                if is_unix_stream(dup_fd):
                    matches.append((fd, target, dup_fd))
                    dup_fd = -1
            finally:
                if dup_fd >= 0:
                    os.close(dup_fd)

        if len(matches) != 1:
            for _, _, dfd in matches:
                os.close(dfd)
            desc = ", ".join(f"{fd}:{tgt}" for fd, tgt, _ in matches) or "none"
            print(f"bridge-poke: expected 1 new AF_UNIX SOCK_STREAM fd in pid {pid}, found {len(matches)} ({desc})",
                  file=sys.stderr)
            return 1

        fd, target, dup_fd = matches[0]
        sock = socket.socket(fileno=dup_fd)
        try:
            sock.settimeout(2.0)
            sock.sendall(data)
        finally:
            # Close our duplicate immediately so EOF/hangup is not delayed by a held reference.
            sock.close()
    finally:
        os.close(pidfd)

    print(f"sent={len(data)} fd={fd} target={target}")
    return 0


def cmd_wait_gone(pid, before_path, timeout_s):
    before = load_before(before_path)
    t0 = time.monotonic()
    deadline = t0 + timeout_s
    while True:
        try:
            current = list_sockets(pid)
        except FileNotFoundError:
            print(f"bridge-poke: pid {pid} exited", file=sys.stderr)
            return 1
        still = [(fd, target) for fd, target in sorted(current.items()) if target not in before]
        if not still:
            ms = int((time.monotonic() - t0) * 1000)
            print(f"gone ms={ms}")
            return 0
        if time.monotonic() >= deadline:
            desc = ", ".join(f"{fd}:{tgt}" for fd, tgt in still)
            print(f"still-present {desc}", file=sys.stderr)
            return 1
        time.sleep(0.05)


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    cmd = sys.argv[1]
    require_root()
    if cmd == "snapshot" and len(sys.argv) == 3:
        return cmd_snapshot(int(sys.argv[2]))
    if cmd == "send" and len(sys.argv) == 5:
        return cmd_send(int(sys.argv[2]), sys.argv[3], sys.argv[4])
    if cmd == "wait-gone" and len(sys.argv) == 5:
        return cmd_wait_gone(int(sys.argv[2]), sys.argv[3], float(sys.argv[4]))
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
