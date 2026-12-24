#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 WineExplorer contributors
#
# This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the
# Free Software Foundation, either version 3 of the License, or (at your option) any later version. It is distributed WITHOUT ANY WARRANTY; see
# the GNU General Public License for more details.
"""wex-bkrp: one request of the BackupKey Remote Protocol ([MS-BKRP], ClientWrap only) to a domain controller (docs/DPAPI_SECRETS.md 4.9).

It uses Samba's Python bindings and so is GPL-3.0-or-later, a program of its own: others start it and speak to it over its standard input and
output, and nothing imports it. It reads ONE request and writes ONE answer:

    request:  "WXBK", version 1, operation, size of the data (32-bit little-endian numbers), data
    answer:   "WXBK", version 1, status, size of the data, data

    1 fetch    no data                                            answer: the key's GUID (16 bytes) and the domain's public key, a DER certificate
                                                                          that passed check_certificate
    2 wrap     format (2 or 3), size of the certificate, the certificate, size of the SID, the SID (binary), the secret
                                                                  answer: a Client-Side-Wrapped Secret (2.2.2); no network
    3 restore  a Client-Side-Wrapped Secret                       answer: the secret

"Refused" is only what the call itself returned, since a record is given up in the end when that goes on (4.9.10, C3): a controller without the
service, or a fault in it, is "unreachable". An end without a complete answer (its time ran out, it crashed, it was stopped) counts as "unreachable".

Who asks is the owner of the Kerberos tickets in KRB5CCNAME: the computer's account for "fetch", the user for "restore" (the controller gives a
secret only to the account that the record names). There is no password and no other authentication than Kerberos. winbind names a controller, but that
is only a hint: before anything is sent to it, the KDC has to have a ticket for ldap/HOST/DOMAIN, a name that only a controller of the domain can
have. A read-only controller has it too, and could be in the wrong hands without the domain being so. So the calls are sealed for the name that
controllers replicate from, which a read-only one must not have ([MS-DRSR] 2.2.3.2). When winbind names such a one, another is looked for. Messages go to standard error and never contain data of a request."""
import ctypes
import hashlib
import hmac
import os
import re
import resource
import signal
import struct
import subprocess
import sys
import uuid

MAGIC, VERSION = b'WXBK', 1
FETCH, WRAP, RESTORE = 1, 2, 3
# the answer's status
OK, UNREACHABLE, REFUSED, BAD_REQUEST, BAD_KEY, FAILED = 0, 1, 2, 3, 4, 5
MAX_DATA = 16 * 1024
MAX_REPLY = 64 * 1024
MAX_CERTIFICATE = 8 * 1024
NONCE = 32
SECONDS = 30                # for the whole request; who starts this at a logon ends it earlier

INTERFACE = ('3dde7c30-165d-11d1-ab8f-00805f14db40', 1)            # [MS-BKRP] 1.9
NDR = ('8a885d04-1ceb-11c9-9fe8-08002b104860', 2)
RETRIEVE_KEY = uuid.UUID('018ff48a-eaba-40c6-8f6d-72370240e967')   # BACKUPKEY_RETRIEVE_BACKUP_KEY_GUID
REPLICATION = 'E3514235-4B06-11D1-AB04-00C04FC2DCD2'                 # the service of "REPLICATION/<the controller's DSA GUID>/<domain>"
RESTORE_SECRET = uuid.UUID('47270c64-2fc7-499b-ac5b-0e37cdce899a')  # BACKUPKEY_RESTORE_GUID


class Problem(Exception):
    """a status for the answer and a sentence for the log"""

    def __init__(self, status, text):
        super().__init__(text)
        self.status = status


# ---- the certificate (2.2.1) ----

def der(data, at, end):
    """one DER element: tag, start of its contents, end"""
    if at + 2 > end:
        raise ValueError('cut')
    tag, size, at = data[at], data[at + 1], at + 2
    if size & 0x80:
        n = size & 0x7f
        if not 1 <= n <= 3 or at + n > end:
            raise ValueError('length')
        size, at = int.from_bytes(data[at:at + n], 'big'), at + n
    if at + size > end:
        raise ValueError('cut')
    return tag, at, at + size


def parts_of(data, at, end):
    """the elements between two places: (tag, start of the contents, end), and where each begins"""
    out = []
    while at < end:
        tag, start, stop = der(data, at, end)
        out.append((tag, start, stop, at))
        at = stop
    return out


def common_names(data, at, end):
    """the common names of a Name. A Windows controller puts UTF-16 with its zero at the end into a PrintableString; Samba writes plain text"""
    found = []
    for relative, s, e, _ in parts_of(data, at, end):              # each RelativeDistinguishedName
        for attribute, s2, e2, _ in parts_of(data, s, e):          # each attribute: its type, its value
            (_, a, b, _), (tag, c, d, _) = parts_of(data, s2, e2)
            if relative != 0x31 or attribute != 0x30:
                raise ValueError('not a name')
            if data[a:b] == bytes((0x55, 4, 3)):
                if tag not in (0x0c, 0x13, 0x14, 0x16, 0x1e):      # the string types
                    raise ValueError('its name is no text')
                value = data[c:d]
                text = value.decode('utf-16-be' if tag == 0x1e else 'utf-16-le' if len(value) > 1 and not len(value) % 2 and not value[1] else 'utf-8')
                found.append(text[:-1] if text.endswith('\0') else text)
    return found


# Windows signs with SHA-1 and says so with the old number, 1.3.14.3.2.29. The signature only shows that the certificate is whole: who sent it is the
# connection's part. The others are 1.2.840.113549.1.1.x
PKCS1 = bytes((0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1))
SIGNATURES = {bytes((0x2b, 0x0e, 3, 2, 0x1d)): 'SHA1', PKCS1 + b'\x05': 'SHA1', PKCS1 + b'\x0b': 'SHA256', PKCS1 + b'\x0c': 'SHA384', PKCS1 + b'\x0d': 'SHA512'}


def check_certificate(data, domain):
    """the format checks of 3.2.4.1; returns the public key and the key's GUID (16 bytes, as they are in the certificate). They say nothing about who
    sent it: that is the connection's part. The certificate is taken apart here, because Windows gives it a negative serial number, which libraries refuse
    or are going to."""
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import padding, rsa
    try:
        if not 0 < len(data) <= MAX_CERTIFICATE:
            raise ValueError('its size is %d' % len(data))
        tag, at, end = der(data, 0, len(data))
        if tag != 0x30 or end != len(data):
            raise ValueError('not a certificate')
        outer = parts_of(data, at, end)
        if [p[0] for p in outer] != [0x30, 0x30, 0x03]:
            raise ValueError('not a certificate')
        (_, at, end, begin), algorithm, signature = outer
        signed = data[begin:end]
        fields = parts_of(data, at, end)
        if fields and fields[0][0] == 0xa0:                 # the version
            fields.pop(0)
        if [f[0] for f in fields[:6]] != [0x02, 0x30, 0x30, 0x30, 0x30, 0x30]:
            raise ValueError('not a certificate')
        subject, public = fields[4], fields[5]
        guid = None
        for tag, start, stop, _ in fields[6:]:              # subjectUniqueID ([RFC5280] 4.1.2.8) names the key
            if tag not in (0x82, 0xa2):
                continue
            if guid is not None:
                raise ValueError('two of subjectUniqueID')
            if tag == 0xa2:       # (as a constructed element, some encoders wrap the bit string)
                inner = parts_of(data, start, stop)
                if len(inner) != 1 or inner[0][0] != 0x03:
                    raise ValueError('no bit string')
                start, stop = inner[0][1:3]
            guid = data[start:stop]
        if guid is None or len(guid) != 17 or guid[0]:
            raise ValueError('no 16 bytes of subjectUniqueID')
        key = serialization.load_der_public_key(data[public[3]:public[2]])
        if not isinstance(key, rsa.RSAPublicKey) or key.key_size != 2048 or key.public_numbers().e < 3:
            raise ValueError('not an RSA key with 2048 bits')
        names = common_names(data, subject[1], subject[2])
        if len(names) != 1 or names[0].rstrip('.').lower() != domain.rstrip('.').lower():
            raise ValueError('it is for another domain')
        oid = parts_of(data, algorithm[1], algorithm[2])[0]
        digest = SIGNATURES.get(data[oid[1]:oid[2]])
        if oid[0] != 6 or not digest or data[signature[1]]:
            raise ValueError('an unknown signature')
        key.verify(data[signature[1] + 1:signature[2]], signed, padding.PKCS1v15(), getattr(hashes, digest)())
    except Problem:
        raise
    except Exception as e:
        raise Problem(BAD_KEY, 'the domain\'s public key is not usable: %s' % (e or type(e).__name__))
    return key, guid[1:]


# ---- the wrapped secret (2.2.2) ----

def cipher(version, payload):
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    if version == 3:
        return Cipher(algorithms.AES(payload[:32]), modes.CBC(payload[32:]))
    try:
        from cryptography.hazmat.decrepit.ciphers.algorithms import TripleDES
    except ImportError:
        TripleDES = algorithms.TripleDES
    return Cipher(TripleDES(payload[:24]), modes.CBC(payload[24:]))


def valid_sid(sid):
    return 12 <= len(sid) <= 68 and sid[0] == 1 and len(sid) == 8 + 4 * sid[1]


def wrap(version, key, guid, sid, secret):
    from cryptography.hazmat.primitives.asymmetric import padding
    if version not in (2, 3) or not valid_sid(sid) or not secret or len(secret) > key.key_size // 8 - (75 if version == 3 else 51):
        raise Problem(BAD_REQUEST, 'a wrap request with values out of range')
    digest, block, payload_size = (hashlib.sha512, 16, 48) if version == 3 else (hashlib.sha1, 8, 32)
    check = struct.pack('<II', 1, NONCE) + os.urandom(NONCE) + sid
    check += os.urandom(-(len(check) + digest().digest_size) % block)
    check += digest(check).digest()
    payload = os.urandom(payload_size)
    enc = cipher(version, payload).encryptor()
    check = enc.update(check) + enc.finalize()
    head = struct.pack('<II', len(secret), payload_size) + (struct.pack('<II', 0x6610, 0x800e) if version == 3 else b'')
    wrapped = key.encrypt(head + secret + payload, padding.PKCS1v15())[::-1]
    return struct.pack('<III', version, len(wrapped), len(check)) + guid + wrapped + check


def check_wrapped(data):
    if len(data) < 28:
        raise Problem(BAD_REQUEST, 'a record that is cut')
    version, secret, check = struct.unpack_from('<III', data)
    if version not in (2, 3) or secret != 256 or not check or len(data) != 28 + secret + check:
        raise Problem(BAD_REQUEST, 'not a record of a known format')


# ---- the controller ----

def run(argv):
    try:
        return subprocess.run(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=5, check=False,
                              env={'PATH': '/usr/sbin:/usr/bin:/sbin:/bin', 'LANG': 'C'}).stdout.decode('ascii', 'replace')
    except (OSError, subprocess.SubprocessError):
        return ''


def a_controller():
    """the name of the controller that winbind talks to. Only a hint: winbind has it from an answer that nobody signed. Pipe proves it (4.9.4)"""
    m = re.search(r'to "([A-Za-z0-9.-]{1,255})" succeeded', run(['wbinfo', '--ping-dc']))
    if not m or '.' not in m.group(1):
        raise Problem(UNREACHABLE, 'winbind has no connection to a controller now')
    return m.group(1)


def controllers(domain, lp):
    """winbind's, then one that says it is writable (a hint as well), each once"""
    first = a_controller()
    yield first
    try:
        from samba.dcerpc import nbt
        from samba.net import Net
        flags = nbt.NBT_SERVER_LDAP | nbt.NBT_SERVER_DS | nbt.NBT_SERVER_KDC | nbt.NBT_SERVER_WRITABLE
        found = Net(None, lp=lp).finddc(domain=domain, flags=flags).pdc_dns_name
    except Exception as e:
        raise Problem(UNREACHABLE, 'no writable controller was found: %s' % type(e).__name__)
    if re.fullmatch(r'[A-Za-z0-9.-]{1,255}', found or '') and found.lower() != first.lower():
        yield found


def connect(domain, lp):
    """a connection to a writable controller"""
    names, problem = controllers(domain, lp), None
    while True:
        try:
            name = next(names, None)
            if name:
                return Pipe(name, domain, lp)
        except Problem as e:
            print('wex-bkrp: %s' % e, file=sys.stderr)
            problem = e
            continue
        raise Problem(problem.status, 'no controller is left to ask')


class Pipe:
    """one connection to the interface: Kerberos only, every request and reply sealed. (The general connection of Samba's bindings crashes as soon as
    it is to authenticate, 4.25.4; this is made of the parts below it.)

    The seal proves the controller, and that it is a writable one: its ticket is for REPLICATION/<DSA GUID>/DOMAIN. The GUID comes from the host itself,
    over LDAP; a wrong one gives no ticket, or one that the host cannot read. The SMB connection around it proves nothing and need not."""

    def __init__(self, controller, domain, lp):
        from samba import credentials, gensec, ntstatus, NTSTATUSError
        from samba.dcerpc import dcerpc
        from samba.samba3 import libsmb_samba_internal as libsmb
        from samba.samba3 import param as s3param
        self.d, self.errors = dcerpc, NTSTATUSError
        self.auth, self.level = dcerpc.DCERPC_AUTH_TYPE_KRB5, dcerpc.DCERPC_AUTH_LEVEL_PRIVACY
        self.call_id = 0
        self.lp = lp
        self.creds = credentials.Credentials()
        self.creds.guess(lp)
        self.creds.set_kerberos_state(credentials.MUST_USE_KERBEROS)
        self.s3 = s3param.get_context()             # (the SMB client takes only this kind)
        self.s3.load(lp.configfile)
        self.rest = b''
        try:
            # the ticket first: without it nothing is sent to that host. A computer of the domain can neither register such a name for itself nor
            # get one from the mapping of short names, as it could with cifs
            self.ticket(gensec, lp, 'ldap/' + controller, domain)
        except NTSTATUSError as e:
            raise Problem(UNREACHABLE, 'no ticket for ldap/%s/%s: %s' % (controller, domain, e.args[1]))
        dsa = self.dsa_guid(controller, lp)
        try:
            token = self.ticket(gensec, lp, '%s/%s' % (REPLICATION, dsa), domain)
        except NTSTATUSError as e:
            raise Problem(UNREACHABLE, '%s is not a writable controller (no ticket for its replication name: %s)' % (controller, e.args[1]))
        try:
            self.smb = libsmb.Conn(controller, 'IPC$', self.s3, self.creds, ipc=True)
            self.pipe = self.smb.create('protected_storage', DesiredAccess=0x12019f, ShareAccess=3, CreateDisposition=1)
            self.bind(gensec, token)
        except NTSTATUSError as e:
            raise Problem(UNREACHABLE, 'no connection to %s: %s' % (controller, e.args[1]))

    def ticket(self, gensec, lp, service, domain):
        """a security context for SERVICE/DOMAIN (Samba joins the two), and its first token"""
        self.sec = gensec.Security.start_client({'lp_ctx': lp, 'target_hostname': domain})
        self.sec.set_credentials(self.creds)
        self.sec.set_target_service(service)
        for f in (gensec.FEATURE_SIGN, gensec.FEATURE_SEAL, gensec.FEATURE_DCE_STYLE):
            self.sec.want_feature(f)
        self.sec.start_mech_by_authtype(self.auth, self.level)
        return self.sec.update(b'')[1]

    def dsa_guid(self, controller, lp):
        """what the host says its name for replication is"""
        import ldb
        from samba import Ldb
        from samba.auth import system_session
        try:
            db = Ldb('ldap://' + controller, session_info=system_session(), credentials=self.creds, lp=lp)
            settings = str(db.search('', ldb.SCOPE_BASE, attrs=['dsServiceName'])[0]['dsServiceName'][0])
            # A SECURITY CHECK, not only parsing: the name proves something because its middle part is a GUID. With its own host name there, a read-only
            # controller may register the same form for itself (the rule of the validated write, and Samba's acl_validate_spn_value)
            return str(uuid.UUID(bytes_le=bytes(db.search(settings, ldb.SCOPE_BASE, attrs=['objectGUID'])[0]['objectGUID'][0])))
        except (ldb.LdbError, KeyError, IndexError, ValueError) as e:
            raise Problem(UNREACHABLE, '%s does not give its replication name: %s' % (controller, type(e).__name__))

    def receive(self):
        """one packet; what a read brings beyond it is kept for the next"""
        data = self.rest
        while len(data) < 16 or len(data) < struct.unpack_from('<H', data, 8)[0]:
            part = self.smb.read(self.pipe, 0, 4280)
            if not part or len(data) > MAX_REPLY:
                raise Problem(FAILED, 'the controller ended the connection')
            data += part
        size, = struct.unpack_from('<H', data, 8)
        if size < 16:
            raise Problem(FAILED, 'a malformed packet from the controller')
        self.rest = data[size:]
        return data[:size]

    def send(self, kind, body, token, pad=0):
        tail = struct.pack('<BBBBI', self.auth, self.level, pad, 0, 1) + token
        head = struct.pack('<BBBBIHHI', 5, 0, kind, self.d.DCERPC_PFC_FLAG_FIRST | self.d.DCERPC_PFC_FLAG_LAST, 0x10,
                           16 + len(body) + len(tail), len(token), self.call_id)
        self.smb.write(self.pipe, head + body + tail, 0, 8)          # (8: one message)

    @staticmethod
    def parts(data):
        """packet type, flags, call number, body with its padding, the padding's length, token"""
        size, auth, call = struct.unpack_from('<HHI', data, 8)
        if size > len(data) or size < 16 + (auth + 8 if auth else 0):
            raise Problem(FAILED, 'a malformed packet from the controller')
        if not auth:
            return data[2], data[3], call, data[16:size], 0, b''
        end = size - auth
        return data[2], data[3], call, data[16:end - 8], data[end - 6], data[end:size]

    def bind(self, gensec, token):
        def syntax(pair):
            return uuid.UUID(pair[0]).bytes_le + struct.pack('<I', pair[1])
        body = struct.pack('<HHIB3xHBB', 4280, 4280, 0, 1, 0, 1, 0) + syntax(INTERFACE) + syntax(NDR)
        self.call_id += 1
        self.send(self.d.DCERPC_PKT_BIND, body, token)
        kind, _, _, body, _, answer = self.parts(self.receive())
        if kind == self.d.DCERPC_PKT_BIND_NAK:
            reason, = struct.unpack_from('<H', body) if len(body) >= 2 else (0,)
            raise Problem(UNREACHABLE, 'the controller refuses the connection, reason %d%s' % (reason, ' (the authentication)' if reason in (8, 9) else ''))
        if kind != self.d.DCERPC_PKT_BIND_ACK or not answer or self.bind_result(body):
            raise Problem(UNREACHABLE, 'the controller does not offer the interface')    # (says nothing about a record)
        done, token = self.sec.update(answer)
        if token:
            self.send(self.d.DCERPC_PKT_AUTH3, bytes(4), token)
        if not done or not self.sec.have_feature(gensec.FEATURE_SEAL) or not self.sec.have_feature(gensec.FEATURE_SIGN):
            raise Problem(FAILED, 'the connection is not sealed')

    @staticmethod
    def bind_result(body):
        """the answer to the one interface that was offered: 0 is accepted"""
        try:
            at = 10 + struct.unpack_from('<H', body, 8)[0]        # behind the sizes, the group and the second address
            at += -at % 4
            count, result = struct.unpack_from('<B3xH', body, at)
            return result if count == 1 else -1
        except struct.error:
            return -1

    def request(self, op, stub):
        pad = -len(stub) % 16
        sig = self.sec.sig_size(len(stub) + pad)
        wrapped = self.sec.wrap(stub + bytes(pad))
        if len(wrapped) != sig + len(stub) + pad:
            raise Problem(FAILED, 'a sealed request of unexpected size')
        self.call_id += 1
        self.send(self.d.DCERPC_PKT_REQUEST, struct.pack('<IHH', len(stub), 0, op) + wrapped[sig:], wrapped[:sig], pad)
        out = b''
        while True:
            kind, flags, call, body, pad, token = self.parts(self.receive())
            if kind == self.d.DCERPC_PKT_FAULT:
                raise Problem(UNREACHABLE, 'the controller answers with fault %#x' % (struct.unpack_from('<I', body, 8)[0] if len(body) >= 12 else 0))
            if kind != self.d.DCERPC_PKT_RESPONSE or call != self.call_id or not token or len(body) < 8 + pad:
                raise Problem(FAILED, 'not a sealed answer to this request')
            plain = self.sec.unwrap(token + body[8:])
            if pad > len(plain):
                raise Problem(FAILED, 'a malformed answer')
            out += plain[:len(plain) - pad]
            if len(out) > MAX_REPLY:
                raise Problem(FAILED, 'an answer that is too long')
            if flags & self.d.DCERPC_PFC_FLAG_LAST:
                return out

    def backupkey(self, action, data):
        """BackuprKey (3.1.4.1), operation 0"""
        try:
            reply = self.request(0, action.bytes_le + struct.pack('<I', len(data)) + data + bytes(-len(data) % 4) + struct.pack('<II', len(data), 0))
        except self.errors as e:
            raise Problem(UNREACHABLE, 'the connection failed: %s' % e.args[1])
        try:
            out, at = None, 4
            if struct.unpack_from('<I', reply)[0]:
                count, = struct.unpack_from('<I', reply, 4)
                out, at = reply[8:8 + count], 8 + count + (-count % 4)
                if len(out) != count:
                    raise ValueError
            size, status = struct.unpack_from('<II', reply, at)
            if size != len(out or b''):
                raise ValueError
        except (struct.error, ValueError):
            raise Problem(FAILED, 'a malformed answer')
        if status:
            raise Problem(REFUSED, 'the controller answers with error %d' % status)
        return out or b''


def say_the_realm(domain):
    """The third part of the service names is the domain's own name, and the Kerberos library takes a host's realm from what is behind the first dot: for
    corp.example.com it would ask the realm EXAMPLE.COM. The controller's referral puts that right for the first connection, but the ticket is kept under the
    wrong realm, and a Windows controller refuses the next connection that is made with it. So the realm is said here, in front of the computer's own settings,
    for this process only and without a file on the disk."""
    fd = os.memfd_create('krb5.conf')
    os.write(fd, ('[domain_realm]\n .%s = %s\n %s = %s\n' % (domain, domain.upper(), domain, domain.upper())).encode('ascii'))
    os.environ['KRB5_CONFIG'] = '/proc/self/fd/%d:%s' % (fd, '/etc/krb5.conf')


# ---- requests ----

def serve(op, data):
    from samba import param
    lp = param.LoadParm()
    lp.load_default()
    domain = (lp.get('realm') or '').lower()
    if not re.fullmatch(r'[a-z0-9-]+(\.[a-z0-9-]+)+', domain):
        raise Problem(UNREACHABLE, 'this computer is in no domain')
    if op in (FETCH, RESTORE) and not os.environ.get('KRB5CCNAME'):       # (else the library takes a file in /tmp)
        raise Problem(UNREACHABLE, 'no tickets were given')
    if op in (FETCH, RESTORE):
        say_the_realm(domain)
    if op == FETCH:
        if data:
            raise Problem(BAD_REQUEST, 'a fetch request with data')
        cert = connect(domain, lp).backupkey(RETRIEVE_KEY, b'')
        return check_certificate(cert, domain)[1] + cert
    if op == WRAP:
        try:
            version, size = struct.unpack_from('<II', data)
            cert, at = data[8:8 + size], 8 + size
            sid_size, = struct.unpack_from('<I', data, at)
            sid, secret = data[at + 4:at + 4 + sid_size], data[at + 4 + sid_size:]
        except struct.error:
            raise Problem(BAD_REQUEST, 'a wrap request that is cut')
        if len(cert) != size or len(sid) != sid_size:
            raise Problem(BAD_REQUEST, 'a wrap request that is cut')
        key, guid = check_certificate(cert, domain)
        return wrap(version, key, guid, sid, secret)
    if op == RESTORE:
        check_wrapped(data)
        out = connect(domain, lp).backupkey(RESTORE_SECRET, data)
        if len(out) < 5 or not hmac.compare_digest(out[:4], bytes(4)):        # 2.2.3
            raise Problem(FAILED, 'not a restored secret')
        return out[4:]
    raise Problem(BAD_REQUEST, 'an unknown request')


def main():
    # a secret passes through this process: no core dump, also not when a library crashes, and nobody attaches to it
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    if ctypes.CDLL(None, use_errno=True).prctl(4, 0, 0, 0, 0):            # PR_SET_DUMPABLE
        return 1
    signal.signal(signal.SIGALRM, signal.SIG_DFL)
    signal.alarm(SECONDS)
    for name in ('PASSWD', 'PASSWD_FD', 'PASSWD_FILE', 'USER', 'LOGNAME'):  # Samba would take a password or another account from these
        os.environ.pop(name, None)
    stdin, stdout = sys.stdin.buffer, sys.stdout.buffer
    status, out = FAILED, b''
    try:
        head = stdin.read(16)
        if len(head) != 16 or head[:4] != MAGIC:
            raise Problem(BAD_REQUEST, 'not a request')
        version, op, size = struct.unpack_from('<III', head, 4)
        if version != VERSION or size > MAX_DATA:
            raise Problem(BAD_REQUEST, 'a request of another version or too long')
        data = stdin.read(size)
        if len(data) != size:
            raise Problem(BAD_REQUEST, 'a request that is cut')
        status, out = OK, serve(op, data)
    except Problem as e:
        status, out = e.status, b''
        print('wex-bkrp: %s' % e, file=sys.stderr)
    except Exception as e:           # (the type only: a message of a library could contain data)
        print('wex-bkrp: an internal error, %s' % type(e).__name__, file=sys.stderr)
    stdout.write(MAGIC + struct.pack('<III', VERSION, status, len(out)) + out)
    stdout.flush()
    return 0


if __name__ == '__main__':
    sys.exit(main())
