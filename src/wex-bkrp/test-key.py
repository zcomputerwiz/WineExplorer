#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests of what wex-bkrp-key keeps and when it adopts another key: no network, folders and keys of its own. test-key.py wex-bkrp-key.py"""
import importlib.util
import os
import sys
import tempfile
import uuid

spec = importlib.util.spec_from_file_location('key', sys.argv[1])
key = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(key)
DAY = key.WAIT
A, B, C = (uuid.uuid4() for _ in range(3))
failures = 0


def check(name, good, note=''):
    global failures
    failures += not good
    print('%s: %s%s' % (name, 'PASS' if good else 'FAIL', ' (%s)' % note if note else ''))


def preferred(d):
    return os.readlink(d + '/preferred')


with tempfile.TemporaryDirectory() as d:
    def offer(guid, at, cert=None):
        return key.keep(d, guid.bytes_le, cert or b'cert ' + guid.bytes, at)
    t = 1000000
    check('the first key is used at once', offer(A, t) == 'adopted' and preferred(d) == '%s.cer' % A)
    check('the same key again changes nothing', offer(A, t + 60) == 'same' and sorted(os.listdir(d)) == ['%s.cer' % A, 'preferred'])
    check('another key waits', offer(B, t + 100) == 'waiting' and preferred(d) == '%s.cer' % A and not os.path.exists('%s/%s.cer' % (d, B)))
    check('it still waits after 23 hours', offer(B, t + 100 + 23 * 3600) == 'waiting' and preferred(d) == '%s.cer' % A)
    check('the old key in between starts the wait anew', offer(A, t + 100 + DAY - 10) == 'same' and offer(B, t + 100 + DAY + 1) == 'waiting')
    check('a third key starts the wait anew', offer(C, t + 200 + DAY) == 'waiting' and offer(B, t + 300 + DAY) == 'waiting')
    check('a clock that was set back starts the wait anew', offer(B, t) == 'waiting' and offer(B, t + DAY - 1) == 'waiting')
    check('after a day it is used, and the old one stays', offer(B, t + DAY) == 'adopted' and preferred(d) == '%s.cer' % B and
          sorted(os.listdir(d)) == sorted(['%s.cer' % A, '%s.cer' % B, 'preferred']))
    check('another key under the preferred name is not taken', offer(B, t + 2 * DAY, b'something else') == 'other key, same name' and
          open('%s/%s.cer' % (d, B), 'rb').read() == b'cert ' + B.bytes)
    check('another key under a known name is not taken', offer(A, t + 3 * DAY, b'something else') == 'waiting' and
          offer(A, t + 4 * DAY, b'something else') == 'other key, same name' and preferred(d) == '%s.cer' % B)
    check('back to a known key takes a day too', offer(C, t + 5 * DAY) == 'waiting' and offer(A, t + 5 * DAY + 1) == 'waiting' and
          offer(A, t + 6 * DAY + 1) == 'adopted' and preferred(d) == '%s.cer' % A)
    os.unlink('%s/%s.cer' % (d, A))
    check('a lost file of the preferred key is written again', offer(A, t + 7 * DAY) == 'same' and os.path.exists('%s/%s.cer' % (d, A)))
    os.unlink(d + '/preferred')
    check('with the link lost, a known key is no first key: it waits', offer(A, t + 7 * DAY + 60) == 'waiting' and not os.path.lexists(d + '/preferred') and
          offer(A, t + 8 * DAY + 60) == 'adopted' and preferred(d) == '%s.cer' % A)
    open(d + '/.new-left', 'w').close()
    os.symlink('nowhere', d + '/.new-link')
    check('what a stopped run left is removed', offer(A, t + 8 * DAY + 70) == 'same' and not [n for n in os.listdir(d) if n.startswith('.new-')])
    t += DAY
    open(d + '/candidate', 'w').write('nonsense')
    check('a damaged note starts the wait anew', offer(C, t + 8 * DAY) == 'waiting' and preferred(d) == '%s.cer' % A)
    check('everybody may read the files', all(os.stat('%s/%s' % (d, n)).st_mode & 0o777 == 0o644 for n in os.listdir(d) if n != 'preferred'))
print('test-key: %s' % ('FAIL, %d' % failures if failures else 'PASS'))
sys.exit(1 if failures else 0)
