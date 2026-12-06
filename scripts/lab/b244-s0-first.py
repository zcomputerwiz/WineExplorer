# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b244-s0-first.py PIDFILE GOFILE - session 0's first process for B244's rows in s0_launchcap: run through
# "wex-s0-run --unix", it connects through root's launch capability (WINE_S0_LAUNCH_FD, as ntdll's
# connect_launch_capability does: one end of a new socket pair over the capability), so session 0 admits a process
# that becomes the user shared data's sender. It never sends anything: once GOFILE is not empty it exits, and that
# process dies before setting the user shared data. It writes its pid to PIDFILE once connected.
import os
import socket
import struct
import sys
import time

cap = socket.socket(fileno=int(os.environ["WINE_S0_LAUNCH_FD"]))
mine, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
cap.sendmsg([b"\0"], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, struct.pack("i", theirs.fileno()))])
theirs.close()
cap.close()
with open(sys.argv[1], "w") as f:
    f.write("%d\n" % os.getpid())
deadline = time.monotonic() + 300
while time.monotonic() < deadline:
    try:
        if os.path.getsize(sys.argv[2]) > 0:
            break
    except OSError:
        pass
    time.sleep(0.2)
mine.close()
