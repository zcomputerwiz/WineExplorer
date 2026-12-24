#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""wex-bkrp-key: fetches the public DPAPI backup key of this computer's domain and keeps it (docs/DPAPI_SECRETS.md 4.9.3). Run as root by
wex-bkrp-key.service: after joining, at boot and once a day. No user's data goes in; what it keeps is public.

    /var/lib/wineexplorer/bkrp/DOMAIN-SID/GUID.cer    every key that was ever adopted (the controller restores by the key's GUID, so old ones stay)
    .../preferred                                     a link to the one that new records use
    .../candidate                                     another key that the domain offers now: its GUID and when it was first seen

A domain changes its key hardly ever, and whoever could make us take another one would get every secret wrapped for it. So a key other than the
preferred one is adopted only when it is still offered a day after it was first seen (4.9.4)."""
import os
import re
import struct
import subprocess
import sys
import syslog
import tempfile
import time
import uuid

HELPER = '/usr/local/libexec/wineexplorer/wex-bkrp'
STATE = '/var/lib/wineexplorer/bkrp'
WAIT = 24 * 3600
ENV = {'PATH': '/usr/sbin:/usr/bin:/sbin:/bin', 'LANG': 'C'}
UNREACHABLE = 1
TRY_AGAIN = 75              # EX_TEMPFAIL: the unit starts it again after a while
MAX_ANSWER = 16 + 16 + 8 * 1024


def log(level, text):
    syslog.syslog(level, text)
    print(text, file=sys.stderr)


def output(argv, env=None):
    r = subprocess.run(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=60, env=env or ENV, check=False)
    return r.stdout.decode('utf-8', 'replace') if not r.returncode else ''


def domain_sid():
    """from the join's own state, not from the network"""
    m = re.search(r'\b(S-1-5-21-\d{1,10}-\d{1,10}-\d{1,10})\s*$', output(['net', 'getdomainsid']))
    return m.group(1) if m else None


def fetch():
    """(status, the key's GUID, the certificate) with a ticket of the computer's account, which is gone afterwards"""
    with tempfile.TemporaryDirectory(prefix='wex-bkrp-') as d:
        env = dict(ENV, KRB5CCNAME='FILE:%s/cc' % d)
        name = output(['testparm', '-s', '--parameter-name=netbios name']).strip()
        if not re.fullmatch(r'[A-Za-z0-9_-]{1,15}', name):
            return UNREACHABLE, None, None
        if subprocess.run(['kinit', '-k', name.upper() + '$'], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL, timeout=60, check=False).returncode:
            return UNREACHABLE, None, None
        r = subprocess.run(['/usr/bin/python3', '-I', HELPER], input=b'WXBK' + struct.pack('<III', 1, 1, 0), stdout=subprocess.PIPE, env=env,
                           timeout=60, check=False)
    # an end without a complete answer counts as "unreachable"
    if not 16 <= len(r.stdout) <= MAX_ANSWER:
        return UNREACHABLE, None, None
    magic, version, status, size = struct.unpack_from('<4sIII', r.stdout)
    if magic != b'WXBK' or version != 1 or len(r.stdout) != 16 + size or (not status and size <= 16):
        return UNREACHABLE, None, None
    return (status, None, None) if status else (0, r.stdout[16:32], r.stdout[32:])


def write(folder, name, data):
    fd, tmp = tempfile.mkstemp(dir=folder, prefix='.new-')
    with os.fdopen(fd, 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
        os.fchmod(f.fileno(), 0o644)
    os.rename(tmp, os.path.join(folder, name))


def read_candidate(folder):
    try:
        with open(os.path.join(folder, 'candidate'), encoding='ascii') as f:
            name, seen = f.read(200).split()
        return name, int(seen)
    except (OSError, ValueError):
        return None, 0


def forget_candidate(folder):
    try:
        os.unlink(os.path.join(folder, 'candidate'))
    except FileNotFoundError:
        pass


def keep(folder, guid, cert, now):
    """what the domain offers now; returns what happened: "same", "adopted", "waiting" """
    name = str(uuid.UUID(bytes_le=guid)) + '.cer'
    link = os.path.join(folder, 'preferred')
    try:
        preferred = os.readlink(link)
    except OSError:
        preferred = None
    for n in os.listdir(folder):
        if n.startswith('.new-'):               # of a run that was stopped
            os.unlink(os.path.join(folder, n))
    if preferred == name:
        try:
            with open(os.path.join(folder, name), 'rb') as f:
                known = f.read(len(cert) + 1)
        except OSError:
            known = None
        if known is None:
            write(folder, name, cert)
        elif known != cert:         # the same name for another key: never taken over
            return 'other key, same name'
        forget_candidate(folder)
        return 'same'
    # (a link that is lost or leads nowhere is not a first key when there were others)
    if preferred or any(n.endswith('.cer') for n in os.listdir(folder)):
        seen_name, seen = read_candidate(folder)
        if seen_name != name or seen > now:
            write(folder, 'candidate', ('%s %d\n' % (name, now)).encode('ascii'))
            return 'waiting'
        if now - seen < WAIT:
            return 'waiting'
    path = os.path.join(folder, name)
    if os.path.exists(path):
        with open(path, 'rb') as f:
            if f.read(len(cert) + 1) != cert:
                return 'other key, same name'
    else:
        write(folder, name, cert)
    tmp = os.path.join(folder, '.new-link')
    os.symlink(name, tmp)
    os.rename(tmp, link)
    forget_candidate(folder)
    return 'adopted'


def main():
    syslog.openlog('wex-bkrp-key', 0, syslog.LOG_AUTHPRIV)
    os.umask(0o022)
    sid = domain_sid()
    if not sid:
        return 0                    # in no domain
    status, guid, cert = fetch()
    if status == UNREACHABLE:
        log(syslog.LOG_INFO, 'the domain\'s backup key was not fetched: no controller could be reached and proved; tried again later')
        return TRY_AGAIN
    if status:
        log(syslog.LOG_WARNING, 'the domain\'s backup key was not fetched (status %d)' % status)
        return 1
    folder = os.path.join(STATE, sid)
    os.makedirs(folder, 0o755, exist_ok=True)
    result = keep(folder, guid, cert, int(time.time()))
    name = uuid.UUID(bytes_le=guid)
    if result == 'adopted':
        log(syslog.LOG_WARNING, 'the domain\'s backup key %s is used from now on' % name)
    elif result == 'waiting':
        log(syslog.LOG_WARNING, 'the domain offers another backup key, %s; it is used only if that is still so a day after it was first seen' % name)
    elif result != 'same':
        log(syslog.LOG_ERR, 'the domain offers another key under the name of a known one, %s: not used' % name)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
