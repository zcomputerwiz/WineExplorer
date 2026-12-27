#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""A stand-in for AccountsService, logind and systemd on a private D-Bus, for the tests of wex-accountsd
(scripts/test_accountsd.py). Usage: accountsd-fake-bus.py BUS-ADDRESS LOGFILE. Prints READY when the names are owned.

The state: alice (50001, administrator), bob (50002, administrator, locked), carol (50003, standard), dave (50004,
standard, logged in), svc (999, a system account), builtin (50005, administrator: the account the helper's configuration
names as the built-in administrator). The uids are far above the ones useradd hands out (the lowest free one from 1000:
a fresh machine gives the suite's test users 1001, 1002, ...; a FAKE_EXTRA user at a fixed user's uid replaces it) and
inside the helper's range of regular accounts (UID_MIN 1000 to UID_MAX 60000, tools/wex-accountsd/wex-accountsd.c). Every call that changes something is appended to LOGFILE as one JSON line, so that the test
can see what the helper asked for and, above all, that a password hash is only ever sent to SetPassword.

It also serves wexhost (GetAll, the caller's own account, logind's sessions) for scripts/user-accounts-check.sh, where another
program stands in for the accounts service: that one writes its changes as JSON lines to the file FAKE_COMMANDS names, which is
read, applied and removed here."""
import json
import os
import sys
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

address, logfile = sys.argv[1], sys.argv[2]
DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(address)

users = {}   # name -> dict
next_uid = [2000]


def log(**kw):
    with open(logfile, 'a') as f:
        f.write(json.dumps(kw) + '\n')
    # LOGFILE.thenfail "OP METHOD": METHOD fails from the moment OP was asked for
    try:
        with open(logfile + '.thenfail') as f:
            op, method = f.read().split()
    except (OSError, ValueError):
        return
    if kw.get('op') == op:
        with open(logfile + '.fail', 'w') as f:
            f.write(method)


def slowly():
    """LOGFILE.slowall: every call to AccountsService that uses this takes so many seconds"""
    try:
        with open(logfile + '.slowall') as f:
            time.sleep(float(f.read()))
    except OSError:
        pass


def add(name, uid, full='', admin=False, locked=False, system=False):
    users[name] = dict(name=name, uid=uid, full=full, type=1 if admin else 0, locked=locked, system=system)


add('alice', 50001, 'Alice A', admin=True)
add('bob', 50002, 'Bob B', admin=True, locked=True)
add('carol', 50003, 'Carol C')
add('dave', 50004, 'Dave D')
add('svc', 999, 'Service', system=True)
add('builtin', 50005, 'Built-in Administrator', admin=True)
LOGGED_IN = {50004}
# FAKE_MANY=N: N more users with long full names, for the paging of the list (F1)
for i in range(int(os.environ.get('FAKE_MANY', '0'))):
    add('many%04d' % i, 3000 + i, 'M' * 250)


# FAKE_EXTRA=name:uid,name:uid:admin: more users with these uids (the suite's chain test names the account of its caller)
for spec in filter(None, os.environ.get('FAKE_EXTRA', '').split(',')):
    extra_name, extra_uid, *extra_admin = spec.split(':')
    for other in [n for n, u in users.items() if u['uid'] == int(extra_uid)]:
        del users[other]   # the extra user takes that uid (a path of the bus is one user's)
    add(extra_name, int(extra_uid), extra_name + ' extra', admin=bool(extra_admin))
# FAKE_ONLY=name,name: no other users than these; FAKE_BLANK=name,name: these have no password
if os.environ.get('FAKE_ONLY'):
    for n in [n for n in users if n not in os.environ['FAKE_ONLY'].split(',')]:
        del users[n]
for n in filter(None, os.environ.get('FAKE_BLANK', '').split(',')):
    users[n]['blank'] = True


def injected(method):
    """LOGFILE.fail lists the methods that fail now (F2); LOGFILE.slow makes SetRealName take 12 s (F6). LOGFILE.lost lists methods
    whose next call is not answered in time, once each."""
    try:
        with open(logfile + '.lost') as f:
            lost = f.read().split()
    except OSError:
        lost = []
    if method in lost:
        lost.remove(method)
        with open(logfile + '.lost', 'w') as f:
            f.write(' '.join(lost))
        log(op='lost', method=method)
        raise dbus.exceptions.DBusException('too late', name='org.freedesktop.DBus.Error.NoReply')
    try:
        with open(logfile + '.fail') as f:
            if method in f.read().split():
                raise dbus.exceptions.DBusException('injected failure', name='org.freedesktop.Accounts.Error.Failed')
    except OSError:
        pass


def late():
    """LOGFILE.late: so many seconds for CreateUser, in which nothing is answered, as with the real service while useradd copies
    /etc/skel. The caller gets the error of a call that waited too long at once, unless there is LOGFILE.quiet."""
    try:
        with open(logfile + '.late') as f:
            return float(f.read())
    except (OSError, ValueError):
        return 0


def path_of(name):
    return '/org/freedesktop/Accounts/User%d' % users[name]['uid']


class User(dbus.service.Object):
    def __init__(self, name):
        self.name = name
        dbus.service.Object.__init__(self, bus, path_of(name))

    def u(self):
        return users[self.name]

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        injected('Get')
        u = self.u()
        if prop == 'Uid': return dbus.UInt64(u['uid'])
        if prop == 'UserName': return dbus.String(u['name'])
        if prop == 'RealName': return dbus.String(u['full'])
        if prop == 'AccountType': return dbus.Int32(u['type'])
        if prop == 'Locked': return dbus.Boolean(u['locked'])
        if prop == 'SystemAccount': return dbus.Boolean(u['system'])
        if prop == 'IconFile': return dbus.String(u.get('icon', ''))
        if prop == 'XSession': return dbus.String('')
        raise dbus.exceptions.DBusException('no such property', name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return {p: self.Get(iface, p) for p in ('Uid', 'UserName', 'RealName', 'AccountType', 'Locked', 'SystemAccount',
                                                'IconFile', 'XSession')}

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='s')
    def SetIconFile(self, name):
        """AccountsService copies the file, which the caller may remove afterwards"""
        with open(str(name), 'rb') as f:
            data = f.read()
        log(op='SetIconFile', user=self.name, png=data.startswith(b'\x89PNG'))
        copy = '%s.icon-%s' % (logfile, self.name)
        with open(copy, 'wb') as f:
            f.write(data)
        self.u()['icon'] = copy

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='s')
    def SetXSession(self, name):
        injected('SetXSession')
        log(op='SetXSession', user=self.name, value=str(name))

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='b')
    def SetAutomaticLogin(self, v):
        injected('SetAutomaticLogin')
        log(op='SetAutomaticLogin', user=self.name, value=bool(v))

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='s')
    def SetRealName(self, name):
        log(op='SetRealName', user=self.name, value=str(name))
        if os.path.exists(logfile + '.slow'):
            time.sleep(12)
        self.u()['full'] = str(name)

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='i')
    def SetAccountType(self, t):
        injected('SetAccountType')
        slowly()
        log(op='SetAccountType', user=self.name, value=int(t))
        self.u()['type'] = int(t)

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='b')
    def SetLocked(self, v):
        injected('SetLocked')
        log(op='SetLocked', user=self.name, value=bool(v))
        u = self.u()
        if v:
            # usermod -L -e 1: an empty field becomes "!", so the account is no longer blank
            u['wasblank'] = u.get('blank', False)
            u['blank'] = False
        elif u.get('wasblank'):
            # usermod -U would leave "!" empty: shadow refuses, and AccountsService (seen on the real machine, Debian 13)
            # still returns success: the account stays locked
            return
        u['locked'] = bool(v)

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='s')
    def SetUserName(self, name):
        injected('SetUserName')
        # what the account map's tool would find now (the helper's --state-dir is beside the log)
        try:
            with open(os.path.join(os.path.dirname(logfile), 'state', 'rename')) as f:
                note = f.read()
        except OSError:
            note = None
        log(op='SetUserName', user=self.name, value=str(name), note=note)
        u = users.pop(self.name)
        u['name'] = str(name)
        users[str(name)] = u
        self.name = str(name)

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='ss')
    def SetPassword(self, password, hint):
        injected('SetPassword')
        slowly()
        log(op='SetPassword', user=self.name, value=str(password))
        # the whole shadow field, with the "!" of a disabled account or without it (measured on Debian 13)
        self.u()['locked'] = str(password).startswith('!')
        self.u()['blank'] = False
        self.u()['wasblank'] = False

    @dbus.service.method('org.freedesktop.Accounts.User', in_signature='i')
    def SetPasswordMode(self, mode):
        """2 is none: passwd -d. Nothing here touches the group nopasswdlogin: on Debian AccountsService does not."""
        injected('SetPasswordMode')
        log(op='SetPasswordMode', user=self.name, value=int(mode))
        self.u()['blank'] = int(mode) == 2
        self.u()['wasblank'] = False   # passwd -d: the field is empty, no "!" left


objects = {}


def make(name):
    objects[name] = User(name)


for n in list(users):
    make(n)


class Accounts(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/Accounts')

    @dbus.service.method('org.freedesktop.Accounts', in_signature='', out_signature='ao')
    def ListCachedUsers(self):
        return [dbus.ObjectPath(path_of(n)) for n in users]

    @dbus.service.method('org.freedesktop.Accounts', in_signature='s', out_signature='o')
    def FindUserByName(self, name):
        injected('FindUserByName')
        if os.path.exists(logfile + '.slowfind'):
            time.sleep(12)
        if str(name) not in users:
            raise dbus.exceptions.DBusException('no such user', name='org.freedesktop.Accounts.Error.Failed')
        return dbus.ObjectPath(path_of(str(name)))

    @dbus.service.method('org.freedesktop.Accounts', in_signature='x', out_signature='o')
    def FindUserById(self, uid):
        injected('FindUserById')
        for n, u in users.items():
            if u['uid'] == int(uid):
                return dbus.ObjectPath(path_of(n))
        raise dbus.exceptions.DBusException('no such user', name='org.freedesktop.Accounts.Error.Failed')

    @dbus.service.method('org.freedesktop.Accounts', in_signature='ssi', out_signature='o', async_callbacks=('answer', 'fail'))
    def CreateUser(self, name, full, t, answer, fail):
        name = str(name)
        slowly()
        log(op='CreateUser', user=name, full=str(full), type=int(t))
        if name in users:
            fail(dbus.exceptions.DBusException('exists', name='org.freedesktop.Accounts.Error.UserExists'))
            return
        seconds, quiet = late(), os.path.exists(logfile + '.quiet')
        if seconds and not quiet:
            fail(dbus.exceptions.DBusException('too late', name='org.freedesktop.DBus.Error.NoReply'))
            bus.flush()
        time.sleep(seconds)
        add(name, next_uid[0], str(full), admin=(int(t) == 1))
        if os.environ.get('FAKE_PASSWD'):
            with open(os.environ['FAKE_PASSWD'], 'a') as f:
                f.write('%s:x:%d:%d::/home/%s:/bin/sh\n' % (name, next_uid[0], next_uid[0], name))
        next_uid[0] += 1
        make(name)
        if quiet or not seconds:
            answer(dbus.ObjectPath(path_of(name)))

    @dbus.service.method('org.freedesktop.Accounts', in_signature='xb')
    def DeleteUser(self, uid, remove):
        """Block in DeleteUser (as real AccountsService does via g_spawn_sync on userdel) when .slowdel is set."""
        uid_i, rem_b = int(uid), bool(remove)
        log(op='DeleteUser', uid=uid_i, remove=rem_b)
        if rem_b and os.path.exists(logfile + '.slowdel'):
            time.sleep(12)
        if os.path.exists(logfile + '.faildel'):
            log(op='DeleteUserDone', uid=uid_i, remove=rem_b, ok=False)
            raise dbus.exceptions.DBusException('injected delete failure',
                                                name='org.freedesktop.Accounts.Error.Failed')
        for n, u in list(users.items()):
            if u['uid'] == uid_i:
                objects.pop(n).remove_from_connection()
                del users[n]
                log(op='DeleteUserDone', uid=uid_i, remove=rem_b, ok=True)
                return
        raise dbus.exceptions.DBusException('none', name='org.freedesktop.Accounts.Error.Failed')


class Login(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/login1')

    @dbus.service.method('org.freedesktop.login1.Manager', in_signature='u', out_signature='o')
    def GetUser(self, uid):
        if int(uid) in LOGGED_IN:
            return dbus.ObjectPath('/org/freedesktop/login1/user/_%d' % int(uid))
        raise dbus.exceptions.DBusException('no user', name='org.freedesktop.login1.NoSuchUser')

    @dbus.service.method('org.freedesktop.login1.Manager', in_signature='', out_signature='a(uso)')
    def ListUsers(self):
        return [(dbus.UInt32(u['uid']), n, dbus.ObjectPath('/org/freedesktop/login1/user/_%d' % u['uid']))
                for n, u in users.items() if u['uid'] in LOGGED_IN]

    @dbus.service.method('org.freedesktop.login1.Manager', in_signature='s', out_signature='o')
    def GetSession(self, session):
        return dbus.ObjectPath('/org/freedesktop/login1/session/_31')

    @dbus.service.method('org.freedesktop.login1.Manager', in_signature='u', out_signature='o')
    def GetSessionByPID(self, pid):
        return dbus.ObjectPath('/org/freedesktop/login1/session/_31')


class Session(dbus.service.Object):
    """The caller's session, which began on 2026-12-23 at 08:09:10 UTC"""
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/login1/session/_31')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return {'Timestamp': dbus.UInt64(1798013350 * 1000000)}


def reconcile(groupfile):
    """what installer/blank/wex-accounts-blank-reconcile does: the members of nopasswdlogin are the users whose field is empty"""
    members = sorted(n for n, u in users.items() if u.get('blank'))
    lines = []
    try:
        with open(groupfile) as f:
            lines = [l.rstrip('\n') for l in f if l.strip() and not l.startswith('nopasswdlogin:')]
    except OSError:
        pass
    lines.append('nopasswdlogin:x:1234:' + ','.join(members))
    with open(groupfile, 'w') as f:
        f.write('\n'.join(lines) + '\n')


class Systemd(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/systemd1')

    @dbus.service.method('org.freedesktop.systemd1.Manager', in_signature='s', out_signature='o')
    def GetUnit(self, name):
        return dbus.ObjectPath('/org/freedesktop/systemd1/unit/fake')

    @dbus.service.method('org.freedesktop.systemd1.Manager', in_signature='ss', out_signature='o')
    def StartUnit(self, name, mode):
        log(op='StartUnit', unit=str(name), mode=str(mode))
        if str(name) == 'wex-accounts-blank.service' and os.path.exists(logfile + '.denystart'):
            raise dbus.exceptions.DBusException('injected refusal', name='org.freedesktop.DBus.Error.AccessDenied')
        if str(name) == 'wex-accounts-blank.service' and os.environ.get('FAKE_GROUPFILE') and \
                not os.path.exists(logfile + '.noreconcile'):
            reconcile(os.environ['FAKE_GROUPFILE'])
        return dbus.ObjectPath('/org/freedesktop/systemd1/job/1')


class Timedate(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/timedate1')

    @dbus.service.method('org.freedesktop.timedate1', in_signature='sb')
    def SetTimezone(self, zone, interactive):
        injected('SetTimezone')
        log(op='SetTimezone', value=str(zone))


class Hostname(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, '/org/freedesktop/hostname1')

    @dbus.service.method('org.freedesktop.hostname1', in_signature='sb')
    def SetStaticHostname(self, name, interactive):
        injected('SetStaticHostname')
        log(op='SetStaticHostname', value=str(name))


# (the last two for setup.exe, scripts/setup-slow-check.sh)
names = [dbus.service.BusName(n, bus) for n in
         ('org.freedesktop.Accounts', 'org.freedesktop.login1', 'org.freedesktop.systemd1', 'org.freedesktop.timedate1',
          'org.freedesktop.hostname1')]
Timedate()
Hostname()
Accounts()
Login()
Session()
Systemd()


def commands():
    """the changes that the stand-in for the accounts service made (FAKE_COMMANDS); the file is removed when they are made"""
    path = os.environ['FAKE_COMMANDS']
    try:
        with open(path) as f:
            lines = [json.loads(l) for l in f if l.strip()]
    except (OSError, ValueError):   # none, or not completely written yet
        return True
    for c in lines:
        if c['op'] == 'add':
            add(c['name'], next_uid[0], c['full'], admin=c.get('type') == 1)
            users[c['name']]['blank'] = c['blank']
            next_uid[0] += 1
            make(c['name'])
        elif c['op'] == 'delete':
            log(op='DeleteUser', uid=users[c['name']]['uid'], remove=bool(c.get('remove', False)))
            objects.pop(c['name']).remove_from_connection()
            del users[c['name']]
        else:
            users[c['name']].update({k: v for k, v in c.items() if k in ('full', 'type', 'blank')})
    if os.environ.get('FAKE_GROUPFILE'):
        reconcile(os.environ['FAKE_GROUPFILE'])
    os.unlink(path)
    return True


if os.environ.get('FAKE_COMMANDS'):
    if os.environ.get('FAKE_GROUPFILE'):
        reconcile(os.environ['FAKE_GROUPFILE'])
    GLib.timeout_add(50, commands)
print('READY', flush=True)
GLib.MainLoop().run()
