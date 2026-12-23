#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""How processes really ended, from the kernel's process accounting (root; for the suite's evidence, B155).

A Wine process that ends below Win32 (Xlib's exit, a signal, abort) has exit code 0 for the server, whatever happened. The kernel writes
the wait status of every ended process of this PID namespace into a file while accounting is on.

  process-ends.py on FILE            starts it (FILE is made anew)
  process-ends.py off                stops it
  process-ends.py show FILE [UID]    one line for each ended process (of that user): time of the end, pid, parent, name, status
"""
import ctypes, os, struct, sys, time

ACCT_V3 = struct.Struct('=BBHIIIIIIf8H16s')  # struct acct_v3 of linux/acct.h, 64 bytes


def acct(path):
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.acct(os.fsencode(path) if path else None):
        sys.exit('acct: ' + os.strerror(ctypes.get_errno()))


def show(path, uid):
    ticks = 100.0  # AHZ
    with open(path, 'rb') as f:
        data = f.read()
    for pos in range(0, len(data) - ACCT_V3.size + 1, ACCT_V3.size):
        r = ACCT_V3.unpack_from(data, pos)
        version, status, pid, parent, start, elapsed = r[1] & 0x0f, r[3], r[6], r[7], r[8], r[9]
        comm = r[-1].split(b'\0')[0].decode(errors='replace')
        if version != 3 or (uid is not None and r[4] != uid):
            continue
        if os.WIFSIGNALED(status):
            how = 'killed by signal %d%s' % (os.WTERMSIG(status), ', core dumped' if status & 0x80 else '')
        else:
            how = 'exit status %d' % os.WEXITSTATUS(status)
        print('%s pid %d (parent %d) %s: %s' % (time.strftime('%H:%M:%S', time.localtime(start + elapsed / ticks)), pid, parent, comm, how))


if len(sys.argv) == 3 and sys.argv[1] == 'on':
    open(sys.argv[2], 'wb').close()
    acct(sys.argv[2])
elif len(sys.argv) == 2 and sys.argv[1] == 'off':
    acct(None)
elif len(sys.argv) in (3, 4) and sys.argv[1] == 'show':
    show(sys.argv[2], int(sys.argv[3]) if len(sys.argv) == 4 else None)
else:
    sys.exit(__doc__)
