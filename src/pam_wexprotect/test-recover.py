# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""For test-recover.sh. A logon through PAM (service "login") that stays open until a file is gone:  test-recover.py USER FILE [ignore|closed]
The password comes on standard input and is never printed. FILE gets one line when the session is open or the logon has failed.
With "ignore" the program ignores SIGCHLD, as some that log people on do; with "closed" it has no standard descriptors."""
import ctypes
import os
import signal
import sys
import time

user, state = sys.argv[1], sys.argv[2]
if sys.argv[3:] == ['ignore']:
    signal.signal(signal.SIGCHLD, signal.SIG_IGN)
password = sys.stdin.readline().rstrip('\n').encode()
if sys.argv[3:] == ['closed']:
    os.closerange(0, 3)
pam, libc = ctypes.CDLL('libpam.so.0'), ctypes.CDLL(None)
libc.calloc.restype = libc.strdup.restype = ctypes.c_void_p
libc.strdup.argtypes = [ctypes.c_char_p]
pam.pam_getenv.restype = ctypes.c_char_p


class Message(ctypes.Structure):
    _fields_ = [('style', ctypes.c_int), ('text', ctypes.c_char_p)]


class Response(ctypes.Structure):
    _fields_ = [('text', ctypes.c_void_p), ('code', ctypes.c_int)]


CONV = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.POINTER(Message)), ctypes.POINTER(ctypes.POINTER(Response)), ctypes.c_void_p)


def conv(n, msgs, resp, data):
    p = ctypes.cast(libc.calloc(n, ctypes.sizeof(Response)), ctypes.POINTER(Response))
    for i in range(n):
        if msgs[i].contents.style in (1, 2):
            p[i].text = libc.strdup(password)
    resp[0] = p
    return 0


class Conv(ctypes.Structure):
    _fields_ = [('conv', CONV), ('data', ctypes.c_void_p)]


def tell(text):
    with open(state + '.new', 'w') as f:
        f.write(text + '\n')
    os.rename(state + '.new', state)


handle = ctypes.c_void_p()
c = Conv(CONV(conv), None)
if pam.pam_start(b'login', user.encode(), ctypes.byref(c), ctypes.byref(handle)):
    sys.exit(2)
for step, arg in (('authenticate', 0), ('acct_mgmt', 0), ('setcred', 2), ('open_session', 0)):
    r = getattr(pam, 'pam_' + step)(handle, arg)
    if r:
        tell('%s failed: %d' % (step, r))
        sys.exit(1)
    if step == 'authenticate':
        start = time.monotonic()
tell('open ccache=%s ms=%d' % ((pam.pam_getenv(handle, b'KRB5CCNAME') or b'none').decode(), (time.monotonic() - start) * 1000))
while os.path.exists(state):
    time.sleep(0.1)
pam.pam_close_session(handle, 0)
pam.pam_setcred(handle, 4)
pam.pam_end(handle, 0)
