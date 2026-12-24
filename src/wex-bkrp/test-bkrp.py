#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests of wex-bkrp in the lab domain of scripts/lab/bxdom.sh, on its member. Only accounts and secrets that the test makes itself.

    test-bkrp.py HELPER fetch CERT            as the computer's account: fetches the domain's public key into CERT, and what is refused
    test-bkrp.py HELPER restore CERT SID      as a user: wraps random test secrets for SID and restores them, and what is refused; SID is the user's
    test-bkrp.py HELPER foreign CERT SID      as a user: a record for another account's SID is refused
    test-bkrp.py HELPER offline CERT SID      no ticket, or no controller: a clear status, and nothing hangs
"""
import os
import struct
import subprocess
import sys
import time

HELPER, MODE, CERT = sys.argv[1:4]
OK, UNREACHABLE, REFUSED, BAD_REQUEST, BAD_KEY, FAILED = range(6)
NAMES = ['ok', 'unreachable', 'refused', 'bad request', 'bad key', 'failed']
failures = 0


def ask(op, data=b'', *args, raw=None):
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C'}
    if 'KRB5CCNAME' in os.environ:
        env['KRB5CCNAME'] = os.environ['KRB5CCNAME']
    r = subprocess.run(['/usr/bin/python3', '-I', HELPER, *args], input=raw if raw is not None else b'WXBK' + struct.pack('<III', 1, op, len(data)) + data,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, timeout=60)
    magic, version, status, size = struct.unpack_from('<4sIII', r.stdout)
    assert magic == b'WXBK' and version == 1 and len(r.stdout) == 16 + size, r.stdout[:32]
    return status, r.stdout[16:], r.stderr.decode().strip()


def check(name, good, note=''):
    global failures
    failures += not good
    print('%s: %s%s' % (name, 'PASS' if good else 'FAIL', ' (%s)' % note if note else ''))


def sid_bytes(text):
    parts = text.split('-')
    return bytes([1, len(parts) - 3]) + int(parts[2]).to_bytes(6, 'big') + b''.join(struct.pack('<I', int(p)) for p in parts[3:])


def wrap(cert, version, sid, secret):
    return ask(2, struct.pack('<II', version, len(cert)) + cert + struct.pack('<I', len(sid)) + sid + secret)


def fetch():
    status, cert, log = ask(1)
    check('fetch', status == OK and len(cert) > 256, log or '%d bytes' % len(cert))
    if status == OK:
        with open(CERT, 'wb') as f:
            f.write(cert)
    for name, raw in (('nothing', b''), ('another magic', b'XXXX' + bytes(12)), ('another version', b'WXBK' + struct.pack('<III', 2, 1, 0)),
                      ('too long', b'WXBK' + struct.pack('<III', 1, 3, 1 << 20)), ('cut', b'WXBK' + struct.pack('<III', 1, 3, 40) + b'x'),
                      ('an unknown operation', b'WXBK' + struct.pack('<III', 1, 9, 0)), ('fetch with data', b'WXBK' + struct.pack('<III', 1, 1, 1) + b'x')):
        status, out, log = ask(0, raw=raw)
        check('refuses ' + name, status == BAD_REQUEST and not out, NAMES[status])


def restore():
    cert = open(CERT, 'rb').read()
    sid = sid_bytes(sys.argv[4])
    for version in (2, 3):
        secret = os.urandom(32)
        status, record, log = wrap(cert, version, sid, secret)
        check('wrap, format %d' % version, status == OK and secret not in record, log or '%d bytes' % len(record))
        if status != OK:
            continue
        status, out, log = ask(3, record)
        check('restore, format %d' % version, status == OK and out == secret, log or 'the same 32 bytes')
        for name, at in (('the key\'s GUID', 12), ('the secret', 40), ('the access check', len(record) - 9)):
            bad = bytearray(record)
            bad[at] ^= 1
            status, out, log = ask(3, bytes(bad))
            check('format %d with a changed byte in %s is refused' % (version, name), status == REFUSED and not out, log)
        a, b = wrap(cert, version, sid, secret)[1], wrap(cert, version, sid, secret)[1]
        check('format %d never looks the same twice' % version, a != b and a[28:] != b[28:])
    bad = bytearray(cert)
    bad[len(cert) // 2] ^= 1
    check('a certificate with a changed byte is refused', wrap(bytes(bad), 3, sid, b'x' * 32)[0] == BAD_KEY)
    check('a certificate that is cut is refused', wrap(cert[:-1], 3, sid, b'x' * 32)[0] == BAD_KEY)
    for name, args in (('a secret that is too long', (cert, 3, sid, b'x' * 200)), ('no secret', (cert, 3, sid, b'')), ('format 1', (cert, 1, sid, b'x')),
                       ('a SID of another size', (cert, 3, sid + b'x', b'x' * 32))):
        check('wrap refuses ' + name, wrap(*args)[0] == BAD_REQUEST)
    check('restore refuses what is no record', ask(3, b'x' * 300)[0] == BAD_REQUEST)


def foreign():
    cert = open(CERT, 'rb').read()
    record = wrap(cert, 3, sid_bytes(sys.argv[4]), os.urandom(32))[1]
    status, out, log = ask(3, record)
    check('a record of another account is refused', status == REFUSED and not out, log)


def offline():
    cert = open(CERT, 'rb').read()
    record = wrap(cert, 3, sid_bytes(sys.argv[4]), os.urandom(32))[1]
    check('wrapping needs no controller', len(record) > 300)
    start = time.monotonic()
    status, out, log = ask(3, record)
    check('no answer from a controller', status == UNREACHABLE and not out, '%s; %.1f s' % (log, time.monotonic() - start))


{'fetch': fetch, 'restore': restore, 'foreign': foreign, 'offline': offline}[MODE]()
print('%s: %s' % (MODE, 'FAIL, %d' % failures if failures else 'PASS'))
sys.exit(1 if failures else 0)
