#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests of wex-bkrp in the lab domain of scripts/lab/bxdom.sh, on its member. Only accounts and secrets that the test makes itself.

    test-bkrp.py HELPER fetch CERT            as the computer's account: fetches the domain's public key into CERT, and what is refused
    test-bkrp.py HELPER restore CERT SID      as a user: wraps random test secrets for SID and restores them, and what is refused; SID is the user's
    test-bkrp.py HELPER foreign CERT SID      as a user: a record for another account's SID is refused
    test-bkrp.py HELPER offline CERT SID      no ticket, or no controller: a clear status, and nothing hangs
    test-bkrp.py HELPER fake CERT SID         winbind names a computer of the domain that is no controller (the lab puts a program in wbinfo's place)
    test-bkrp.py HELPER silent CERT SID       a controller that takes the connection and never answers: the helper ends by itself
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


def ask(op, data=b'', *args, raw=None, env_more=None):
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C'}
    if 'KRB5CCNAME' in os.environ:
        env['KRB5CCNAME'] = os.environ['KRB5CCNAME']
    env.update(env_more or {})
    r = subprocess.run(['/usr/bin/python3', '-I', HELPER, *args], input=raw if raw is not None else b'WXBK' + struct.pack('<III', 1, op, len(data)) + data,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, timeout=60)
    if r.returncode < 0 and not r.stdout:
        return 'signal %d' % -r.returncode, b'', r.stderr.decode().strip()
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
    protected()
    status, cert, log = ask(1, env_more={'PASSWD': 'nonsense', 'USER': 'administrator%nonsense', 'LOGNAME': 'nobody'})
    guid, cert = cert[:16], cert[16:]
    check('fetch', status == OK and len(cert) > 256 and guid in cert, log or 'the GUID and %d bytes' % len(cert))
    if status == OK:
        with open(CERT, 'wb') as f:
            f.write(cert)
    for name, raw in (('nothing', b''), ('another magic', b'XXXX' + bytes(12)), ('another version', b'WXBK' + struct.pack('<III', 2, 1, 0)),
                      ('too long', b'WXBK' + struct.pack('<III', 1, 3, 1 << 20)), ('cut', b'WXBK' + struct.pack('<III', 1, 3, 40) + b'x'),
                      ('an unknown operation', b'WXBK' + struct.pack('<III', 1, 9, 0)), ('fetch with data', b'WXBK' + struct.pack('<III', 1, 1, 1) + b'x')):
        status, out, log = ask(0, raw=raw)
        check('refuses ' + name, status == BAD_REQUEST and not out, NAMES[status])


def protected():
    """the helper while it waits for its request, as another user: no core dump, and not dumpable, so its process' files are root's"""
    p = subprocess.Popen(['setpriv', '--reuid=65534', '--regid=65534', '--clear-groups', '/usr/bin/python3', '-I', HELPER],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    for _ in range(100):
        time.sleep(0.05)
        limit = [l.split()[4:6] for l in open('/proc/%d/limits' % p.pid) if l.startswith('Max core')][0]
        if limit == ['0', '0']:
            break
    owner = os.stat('/proc/%d/environ' % p.pid).st_uid
    uid = os.stat('/proc/%d' % os.getpid()).st_uid
    p.stdin.close()
    p.wait(10)
    check('no core dump of the helper', limit == ['0', '0'])
    check('the helper is not dumpable', uid == 0 and owner == 0, 'as user 65534 its environ belongs to %d' % owner)


def fake(what='a computer that is no controller', why='no ticket for ldap/', only=False):
    """winbind names a wrong machine: it is not used, and a writable controller is found instead, if there is one"""
    cert = open(CERT, 'rb').read()
    secret = os.urandom(32)
    record = wrap(cert, 3, sid_bytes(sys.argv[4]), secret)[1]
    for name, op, data in (('fetch', 1, b''), ('restore', 3, record)):
        status, out, log = ask(op, data)
        if only:          # (the KDC is away too, so its own time may run out: without an answer, which counts as unreachable)
            check('%s: %s alone is "unreachable", not "refused"' % (name, what), status in (UNREACHABLE, 'signal 14') and not out, log.split('\n')[-1] or status)
        else:
            check('%s: %s is not used' % (name, what), why in log, log.split('\n')[0])
            check('%s: another one answers' % name, status == OK and (out[16:] == cert if op == 1 else out == secret))


def readonly():
    fake('a read-only controller', 'is not a writable controller')


def readonly_alone():
    fake('a read-only controller', 'is not a writable controller', True)


def silent():
    cert = open(CERT, 'rb').read()
    record = wrap(cert, 3, sid_bytes(sys.argv[4]), os.urandom(32))[1]
    start = time.monotonic()
    status, out, log = ask(3, record)
    took = time.monotonic() - start
    check('a controller that never answers', not out and status in (UNREACHABLE, 'signal 14') and took < 35, '%s after %.0f s' % (status, took))


def tlv(tag, *parts):
    body = b''.join(parts)
    n = len(body)
    return bytes([tag]) + (bytes([n]) if n < 128 else bytes([0x80 | (n.bit_length() + 7) // 8]) + n.to_bytes((n.bit_length() + 7) // 8, 'big')) + body


def certificates():
    """certificates made here, with a key of our own: as Samba and as a Windows controller write them, and what has to be refused"""
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import padding, rsa
    domain = sys.argv[4].lower()
    PKCS1 = bytes((0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1))
    good, small = rsa.generate_private_key(65537, 2048), rsa.generate_private_key(65537, 1024)
    guid, utf16 = os.urandom(16), (domain + '\0').encode('utf-16-le')

    def make(name=domain.encode(), tag=0x13, serial=b'\x11' * 16, key=good, algorithm=PKCS1 + b'\x0b', digest=hashes.SHA256, unique=None, signer=None, names=1, outer=0x31, inner=0x30):
        alg = tlv(0x30, tlv(6, algorithm), tlv(5))
        dn = tlv(0x30, *[tlv(outer, tlv(inner, tlv(6, bytes((0x55, 4, 3))), tlv(tag, name)))] * names)
        spki = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
        ids = [tlv(t, b'\0' + guid) for t in (0x81, 0x82)] if unique is None else unique
        tbs = tlv(0x30, tlv(0xa0, tlv(2, b'\2')), tlv(2, serial), alg, dn, tlv(0x30, tlv(0x17, b'260101000000Z'), tlv(0x17, b'270101000000Z')), dn, spki, *ids)
        return tlv(0x30, tbs, alg, tlv(3, b'\0' + (signer or key).sign(tbs, padding.PKCS1v15(), digest())))

    sid = sid_bytes('S-1-5-21-1-2-3-1000')
    for name, cert in (('plain text, as Samba', make()), ('UTF-16 in a PrintableString, a negative serial number and SHA-1, as Windows', make(utf16, serial=b'\x91' * 16, algorithm=bytes((0x2b, 0x0e, 3, 2, 0x1d)), digest=hashes.SHA1)),
                       ('plain text, signed with SHA-1 under its newer number', make(algorithm=PKCS1 + b'\x05', digest=hashes.SHA1)),
                       ('UTF8String', make(tag=0x0c)), ('BMPString', make(domain.encode('utf-16-be'), 0x1e)), ('capitals', make(domain.upper().encode()))):
        status, out, log = wrap(cert, 3, sid, b'x' * 32)
        check('a certificate with its name as %s' % name, status == OK and out[12:28] == guid, log)
    other = 'x' + domain
    for name, cert in (('another domain', make(other.encode())), ('another domain in UTF-16', make((other + '\0').encode('utf-16-le'))), ('the domain and more behind a zero', make((domain + '\0x').encode())),
                       ('the domain and more behind a zero in UTF-16', make((domain + '\0x').encode('utf-16-le'))), ('a number in place of its name', make(tag=2)), ('a wrong tag for the set', make(outer=0x30)), ('a wrong tag for the attribute', make(inner=0x31)), ('two names', make(names=2)), ('no name', make(names=0)),
                       ('a key of 1024 bits', make(key=small)), ('another key\'s signature', make(signer=rsa.generate_private_key(65537, 2048))), ('an unknown signature', make(algorithm=PKCS1 + b'\x04')),
                       ('no GUID', make(unique=[])), ('a short GUID', make(unique=[tlv(0x82, b'\0' + guid[:8])])), ('two GUIDs', make(unique=[tlv(0x82, b'\0' + guid)] * 2)),
                       ('something behind it', make() + b'\0'), ('a length that is too long', make()[:-20])):
        status, out, log = wrap(cert, 3, sid, b'x' * 32)
        check('refused: a certificate with %s' % name, status == BAD_KEY and not out, log)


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
        check('and again with the tickets that are there now, format %d' % version, all(ask(3, record)[:2] == (OK, secret) for _ in range(3)))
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


{'fetch': fetch, 'certificates': certificates, 'restore': restore, 'foreign': foreign, 'offline': offline, 'fake': fake, 'readonly': readonly, 'readonly-alone': readonly_alone,
 'silent': silent}[MODE]()
print('%s: %s' % (MODE, 'FAIL, %d' % failures if failures else 'PASS'))
sys.exit(1 if failures else 0)
