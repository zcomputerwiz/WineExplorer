#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""A stand-in for NetworkManager (and optionally systemd-resolved) on a private D-Bus for
scripts/network-connections-check.sh.

Usage: net-fake-bus.py BUS-ADDRESS LOGFILE
Prints READY when bus names are owned.
Environment:
  FAKE_NO_RESOLVED=1   do not own org.freedesktop.resolve1
  FAKE_WIFI_KEY=...    accepted WPA2 passphrase (default: correctpass)
  FAKE_DROP_FILE=...   if this file exists when ActivateConnection/Update2 runs, return UnknownConnection
  FAKE_SAE=1           two more saved networks with WPA3: Guarded, also on the air with WPA2 alone, by a stronger access point that
                       comes first; Moved, now on the air with WPA2 alone
  FAKE_SETUP=ready|none|firmware|off|switch   (setup-wifi-check.sh) a laptop at the first start: no cable, no saved wireless network;
                       its wireless adapter works, is not there, has no firmware, is turned off, or off by a key
Control files alongside LOGFILE:
  LOGFILE.hang_wifi    a new wireless connection never comes to an end
  LOGFILE.deny         refuse Update2 with PermissionDenied
  LOGFILE.bad          refuse Update2 with InvalidProperty error message
  LOGFILE.no_reapply   fail Device.Reapply so client falls back to ActivateConnection
  LOGFILE.timeout_wifi fail Wi-Fi ActivateConnection with org.freedesktop.DBus.Error.NoReply
Every mutating call and GetSettings/GetSecrets is appended to LOGFILE as JSON. Wi-Fi passphrases are never logged.
"""
import json
import os
import sys
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

NM_DEST = 'org.freedesktop.NetworkManager'
NM_PATH = '/org/freedesktop/NetworkManager'
NM_DEV = 'org.freedesktop.NetworkManager.Device'
NM_WIRED = 'org.freedesktop.NetworkManager.Device.Wired'
NM_WIFI = 'org.freedesktop.NetworkManager.Device.Wireless'
NM_AP = 'org.freedesktop.NetworkManager.AccessPoint'
NM_SETTINGS = 'org.freedesktop.NetworkManager.Settings'
NM_SETTINGS_PATH = '/org/freedesktop/NetworkManager/Settings'
NM_CONN = 'org.freedesktop.NetworkManager.Settings.Connection'
NM_ACTIVE = 'org.freedesktop.NetworkManager.Connection.Active'
NM_IP4 = 'org.freedesktop.NetworkManager.IP4Config'
NM_IP6 = 'org.freedesktop.NetworkManager.IP6Config'
NM_DHCP4 = 'org.freedesktop.NetworkManager.DHCP4Config'

RES_DEST = 'org.freedesktop.resolve1'
RES_PATH = '/org/freedesktop/resolve1'
RES_IFACE = 'org.freedesktop.resolve1.Manager'

address, logfile = sys.argv[1], sys.argv[2]
accepted_key = os.environ.get('FAKE_WIFI_KEY', 'correctpass')
no_resolved = os.environ.get('FAKE_NO_RESOLVED', '') == '1'
setup = os.environ.get('FAKE_SETUP', '')
access_points = []

DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(address)

now = int(time.time())
next_active_id = [10]
next_conn_id = [10]
objects = {}


def log(**kw):
    with open(logfile, 'a') as f:
        f.write(json.dumps(kw) + '\n')


def flag_file(suffix):
    return os.path.exists(logfile + suffix)


def deep_plain(val):
    if isinstance(val, dbus.Dictionary):
        return {str(k): deep_plain(v) for k, v in val.items()}
    if isinstance(val, dbus.Array):
        return [deep_plain(v) for v in val]
    if isinstance(val, dbus.Byte):
        return int(val)
    if isinstance(val, dbus.Boolean):
        return bool(val)
    if isinstance(val, (dbus.Int16, dbus.Int32, dbus.Int64, dbus.UInt16, dbus.UInt32, dbus.UInt64)):
        return int(val)
    if isinstance(val, dbus.String):
        return str(val)
    return val


def to_variant_dict(d):
    out = {}
    for k, v in d.items():
        if isinstance(v, str):
            out[k] = dbus.String(v, variant_level=1)
        elif isinstance(v, bool):
            out[k] = dbus.Boolean(v, variant_level=1)
        elif isinstance(v, int):
            out[k] = dbus.UInt32(v, variant_level=1)
        else:
            out[k] = v
    return dbus.Dictionary(out, signature='sv')


def wifi_profile_count(ssid):
    count = 0
    for c in connections.values():
        plain = deep_plain(c.settings)
        if plain.get('connection', {}).get('type') != '802-11-wireless':
            continue
        raw = plain.get('802-11-wireless', {}).get('ssid', [])
        if bytes(raw).decode('utf-8', errors='replace') == ssid:
            count += 1
    return count


def wifi_ssid_of(settings):
    plain = deep_plain(settings)
    if plain.get('connection', {}).get('type') != '802-11-wireless':
        return None
    raw = plain.get('802-11-wireless', {}).get('ssid', [])
    return bytes(raw).decode('utf-8', errors='replace') if raw else None


class IP4Config(dbus.service.Object):
    def __init__(self, path, addresses, gateway, dns, wins=None):
        self.path = path
        self.props = {
            'AddressData': dbus.Array([
                dbus.Dictionary({'address': dbus.String(a, variant_level=1),
                                 'prefix': dbus.UInt32(p, variant_level=1)}, signature='sv')
                for a, p in addresses
            ], signature='a{sv}'),
            'Gateway': dbus.String(gateway),
            'NameserverData': dbus.Array([
                dbus.Dictionary({'address': dbus.String(d, variant_level=1)}, signature='sv')
                for d in dns
            ], signature='a{sv}'),
            'WinsServerData': dbus.Array([dbus.String(w) for w in (wins or [])], signature='s'),
        }
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop in self.props:
            return self.props[prop]
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary(self.props, signature='sv')


class IP6Config(dbus.service.Object):
    def __init__(self, path, addresses):
        self.props = {
            'AddressData': dbus.Array([
                dbus.Dictionary({'address': dbus.String(a, variant_level=1),
                                 'prefix': dbus.UInt32(p, variant_level=1)}, signature='sv')
                for a, p in addresses
            ], signature='a{sv}'),
        }
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop in self.props:
            return self.props[prop]
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary(self.props, signature='sv')


class DHCP4Config(dbus.service.Object):
    def __init__(self, path, server, lease_time, expiry):
        self.props = {
            'Options': dbus.Dictionary({
                'dhcp_server_identifier': dbus.String(server, variant_level=1),
                'dhcp_lease_time': dbus.String(str(lease_time), variant_level=1),
                'expiry': dbus.String(str(expiry), variant_level=1),
            }, signature='sv'),
        }
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop in self.props:
            return self.props[prop]
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary(self.props, signature='sv')


class Connection(dbus.service.Object):
    def __init__(self, path, settings, flags=0):
        self.path = path
        self.settings = settings
        self.flags = flags
        self.deleted = False
        dbus.service.Object.__init__(self, bus, path)

    def uuid(self):
        return str(self.settings['connection']['uuid'])

    @dbus.service.method(NM_CONN, in_signature='', out_signature='a{sa{sv}}')
    def GetSettings(self):
        ssid = wifi_ssid_of(self.settings)
        extra = {'ssid': ssid} if ssid is not None else {}
        log(op='GetSettings', uuid=self.uuid(), **extra)
        # Match real NetworkManager: never return secrets from GetSettings.
        out = {}
        for sec, kv in self.settings.items():
            clean = dict(kv)
            if sec == '802-11-wireless-security':
                clean.pop('psk', None)
            out[sec] = dbus.Dictionary(clean, signature='sv')
        return dbus.Dictionary(out, signature='sa{sv}')

    @dbus.service.method(NM_CONN, in_signature='s', out_signature='a{sa{sv}}')
    def GetSecrets(self, setting_name):
        sec_name = str(setting_name)
        ssid = wifi_ssid_of(self.settings)
        extra = {'ssid': ssid} if ssid is not None else {}
        log(op='GetSecrets', uuid=self.uuid(), setting=sec_name, **extra)
        sec = self.settings.get(sec_name, {})
        if sec_name == '802-11-wireless-security' and 'psk' in sec:
            return dbus.Dictionary({
                sec_name: dbus.Dictionary({'psk': sec['psk']}, signature='sv')
            }, signature='sa{sv}')
        return dbus.Dictionary({}, signature='sa{sv}')

    @dbus.service.method(NM_CONN, in_signature='a{sa{sv}}ua{sv}', out_signature='a{sv}')
    def Update2(self, new_settings, flags, args):
        if flag_file('.deny'):
            raise dbus.exceptions.DBusException(
                'Insufficient privileges.',
                name='org.freedesktop.NetworkManager.Settings.Connection.PermissionDenied')
        if flag_file('.bad'):
            raise dbus.exceptions.DBusException(
                'ipv4.addresses: invalid prefix',
                name='org.freedesktop.NetworkManager.Settings.Connection.InvalidProperty')
        plain = deep_plain(new_settings)
        if not plain:   # the profile as it is, on the disk (flags 1)
            ssid = wifi_ssid_of(self.settings)
            log(op='Save', uuid=self.uuid(), flags=int(flags), **({'ssid': ssid} if ssid is not None else {}))
            return dbus.Dictionary({}, signature='sv')
        # Never log secret material
        new_psk = None
        if '802-11-wireless-security' in plain:
            new_psk = plain['802-11-wireless-security'].pop('psk', None)
        old_sec = self.settings.get('802-11-wireless-security', {})
        old_psk = old_sec.get('psk')
        updated = {str(s): dict(kv) for s, kv in new_settings.items()}
        if old_psk is not None and 'psk' not in updated.get('802-11-wireless-security', {}):
            updated.setdefault('802-11-wireless-security', {})['psk'] = old_psk
        if int(updated.get('802-11-wireless-security', {}).get('psk-flags', 0)) == 2:
            updated['802-11-wireless-security'].pop('psk', None)   # not saved: only this drops the key it had (1.52.1)
        extra = {}
        ssid = wifi_ssid_of(updated)
        if ssid is not None and flag_file('.deny_restore'):
            # Refuse the second (restore) Update2 and consume the flag so only the restore fails.
            armed = logfile + '.deny_restore_armed'
            if os.path.exists(armed):
                os.unlink(armed)
                log(op='Update2Denied', uuid=self.uuid(), ssid=ssid)
                raise dbus.exceptions.DBusException(
                    'Restore denied.',
                    name='org.freedesktop.NetworkManager.Settings.Connection.PermissionDenied')
            open(armed, 'w').close()
        if ssid is not None:
            extra['ssid'] = ssid
            extra['wifi_profiles'] = wifi_profile_count(ssid)
            extra['has_psk_in_request'] = (new_psk is not None)
            extra['has_psk_flags'] = 'psk-flags' in plain.get('802-11-wireless-security', {})
            if extra['has_psk_flags']:
                extra['psk_flags'] = plain['802-11-wireless-security']['psk-flags']
            if new_psk is not None:
                extra['psk_matches_accepted'] = (str(new_psk) == accepted_key)
        log(op='Update2', uuid=self.uuid(), flags=int(flags), settings=plain, **extra)
        self.settings = updated
        self.Updated()
        return dbus.Dictionary({}, signature='sv')

    @dbus.service.method(NM_CONN, in_signature='', out_signature='')
    def Delete(self):
        ssid = wifi_ssid_of(self.settings)
        self.deleted = True
        connections.pop(self.path, None)
        extra = {'ssid': ssid, 'wifi_profiles': wifi_profile_count(ssid)} if ssid is not None else {}
        log(op='Delete', uuid=self.uuid(), path=self.path, **extra)
        self.remove_from_connection()
        settings_obj.ConnectionRemoved(dbus.ObjectPath(self.path))

    @dbus.service.signal(NM_CONN, signature='')
    def Updated(self):
        pass

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop == 'Flags':
            return dbus.UInt32(self.flags)
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary({'Flags': dbus.UInt32(self.flags)}, signature='sv')


class ActiveConnection(dbus.service.Object):
    def __init__(self, path, uuid, conn_path, dev_paths, ip4='/', ip6='/', dhcp4='/', state=2):
        self.path = path
        self.props = {
            'Uuid': dbus.String(uuid),
            'Connection': dbus.ObjectPath(conn_path),
            'Devices': dbus.Array([dbus.ObjectPath(p) for p in dev_paths], signature='o'),
            'State': dbus.UInt32(state),
            'Ip4Config': dbus.ObjectPath(ip4),
            'Ip6Config': dbus.ObjectPath(ip6),
            'Dhcp4Config': dbus.ObjectPath(dhcp4),
        }
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop in self.props:
            return self.props[prop]
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary(self.props, signature='sv')

    @dbus.service.signal(NM_ACTIVE, signature='uu')
    def StateChanged(self, state, reason):
        pass


class AccessPoint(dbus.service.Object):
    def __init__(self, path, ssid, strength, flags=0, wpa=0, rsn=0):
        self.path = path
        self.props = {
            'Ssid': dbus.Array([dbus.Byte(b) for b in ssid.encode('utf-8')], signature='y'),
            'Strength': dbus.Byte(strength),
            'Flags': dbus.UInt32(flags),
            'WpaFlags': dbus.UInt32(wpa),
            'RsnFlags': dbus.UInt32(rsn),
        }
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        # each scan sees the network; not the one called Gone, which was there an hour ago
        gone = bytes(self.props['Ssid']) == b'Gone'
        self.props['LastSeen'] = dbus.Int32(int(time.clock_gettime(time.CLOCK_BOOTTIME)) - (3600 if gone else 0))
        return dbus.Dictionary(self.props, signature='sv')


class Device(dbus.service.Object):
    def __init__(self, path, ifname, driver, dev_type, state, hwaddr,
                 carrier=True, speed=1000, active='/', avail=None,
                 ip4='/', ip4_conn=4, ip6_conn=4, aps=None, active_ap='/'):
        self.path = path
        self.ifname = ifname
        self.dev_props = {
            'Interface': dbus.String(ifname),
            'Driver': dbus.String(driver),
            'DeviceType': dbus.UInt32(dev_type),
            'State': dbus.UInt32(state),
            'ActiveConnection': dbus.ObjectPath(active),
            'AvailableConnections': dbus.Array([dbus.ObjectPath(p) for p in (avail or [])], signature='o'),
            'Ip4Config': dbus.ObjectPath(ip4),
            'Ip4Connectivity': dbus.UInt32(ip4_conn),
            'Ip6Connectivity': dbus.UInt32(ip6_conn),
            'StateReason': dbus.Struct((dbus.UInt32(state), dbus.UInt32(39 if state == 30 else 0)), signature='uu'),
        }
        self.wired_props = {
            'HwAddress': dbus.String(hwaddr),
            'Carrier': dbus.Boolean(carrier),
            'Speed': dbus.UInt32(speed),
        }
        self.wifi_props = {
            'HwAddress': dbus.String(hwaddr),
            'ActiveAccessPoint': dbus.ObjectPath(active_ap),
            'Bitrate': dbus.UInt32(speed * 1000),
        }
        self.aps = aps or []
        dbus.service.Object.__init__(self, bus, path)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        for d in (self.dev_props, self.wired_props, self.wifi_props):
            if prop in d:
                return d[prop]
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        if iface == NM_WIRED:
            return dbus.Dictionary(self.wired_props, signature='sv')
        if iface == NM_WIFI:
            return dbus.Dictionary(self.wifi_props, signature='sv')
        return dbus.Dictionary(self.dev_props, signature='sv')

    @dbus.service.method(NM_DEV, in_signature='', out_signature='')
    def Disconnect(self):
        log(op='Disconnect', device=self.ifname)
        old = int(self.dev_props['State'])
        self.dev_props['State'] = dbus.UInt32(30)
        self.dev_props['StateReason'] = dbus.Struct((dbus.UInt32(30), dbus.UInt32(39)), signature='uu')
        self.dev_props['ActiveConnection'] = dbus.ObjectPath('/')
        self.StateChanged(30, old, 39)

    @dbus.service.method(NM_DEV, in_signature='a{sa{sv}}tu', out_signature='')
    def Reapply(self, connection, version_id, flags):
        log(op='Reapply', device=self.ifname, flags=int(flags))
        if flag_file('.no_reapply'):
            raise dbus.exceptions.DBusException(
                'cannot reapply',
                name='org.freedesktop.NetworkManager.Device.IncompatibleConnection')

    @dbus.service.method(NM_WIFI, in_signature='a{sv}', out_signature='')
    def RequestScan(self, options):
        log(op='RequestScan', device=self.ifname)

    @dbus.service.method(NM_WIFI, in_signature='', out_signature='ao')
    def GetAllAccessPoints(self):
        return [dbus.ObjectPath(p) for p in self.aps]

    @dbus.service.signal(NM_DEV, signature='uuu')
    def StateChanged(self, new_state, old_state, reason):
        pass


connections = {}
active_connections = {}
devices = {}


class Settings(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, NM_SETTINGS_PATH)

    @dbus.service.method(NM_SETTINGS, in_signature='', out_signature='ao')
    def ListConnections(self):
        return [dbus.ObjectPath(p) for p in connections]

    @dbus.service.method(NM_SETTINGS, in_signature='s', out_signature='o')
    def GetConnectionByUuid(self, uuid):
        for path, c in connections.items():
            if c.uuid() == str(uuid):
                return dbus.ObjectPath(path)
        raise dbus.exceptions.DBusException('no connection', name='org.freedesktop.NetworkManager.Settings.InvalidConnection')

    @dbus.service.signal(NM_SETTINGS, signature='o')
    def NewConnection(self, path):
        pass

    @dbus.service.signal(NM_SETTINGS, signature='o')
    def ConnectionRemoved(self, path):
        pass


class NetworkManager(dbus.service.Object):
    def __init__(self):
        self.wireless_enabled = True
        self.wireless_hw_enabled = True
        dbus.service.Object.__init__(self, bus, NM_PATH)

    @dbus.service.method(NM_DEST, in_signature='', out_signature='ao')
    def GetDevices(self):
        return [dbus.ObjectPath(p) for p in devices]

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, iface, prop):
        if prop == 'ActiveConnections':
            return dbus.Array([dbus.ObjectPath(p) for p in active_connections], signature='o')
        if prop == 'WirelessEnabled':
            return dbus.Boolean(self.wireless_enabled)
        if prop == 'WirelessHardwareEnabled':
            return dbus.Boolean(self.wireless_hw_enabled)
        raise dbus.exceptions.DBusException('unknown prop ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, iface):
        return dbus.Dictionary({
            'WirelessEnabled': dbus.Boolean(self.wireless_enabled),
            'WirelessHardwareEnabled': dbus.Boolean(self.wireless_hw_enabled),
            'ActiveConnections': dbus.Array([dbus.ObjectPath(p) for p in active_connections], signature='o'),
        }, signature='sv')

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ssv', out_signature='')
    def Set(self, iface, prop, val):
        if prop == 'WirelessEnabled':
            self.wireless_enabled = bool(val)
            log(op='SetWirelessEnabled', value=self.wireless_enabled)
            wdev = devices.get('/org/freedesktop/NetworkManager/Devices/2')
            if wdev:
                old = int(wdev.dev_props['State'])
                new_st = 30 if self.wireless_enabled else 20
                wdev.dev_props['State'] = dbus.UInt32(new_st)
                wdev.StateChanged(new_st, old, 0)
            return
        raise dbus.exceptions.DBusException('readonly ' + prop, name='org.freedesktop.DBus.Error.InvalidArgs')

    @dbus.service.method(NM_DEST, in_signature='ooo', out_signature='o')
    def ActivateConnection(self, conn_path, dev_path, specific):
        conn = connections.get(str(conn_path))
        if not conn:
            raise dbus.exceptions.DBusException('no connection', name='org.freedesktop.NetworkManager.UnknownConnection')
        ssid = wifi_ssid_of(conn.settings)
        extra = {'ssid': ssid, 'wifi_profiles': wifi_profile_count(ssid)} if ssid is not None else {}
        log(op='ActivateConnection', uuid=conn.uuid(), device=str(dev_path), **extra)
        if ssid is not None and flag_file('.timeout_wifi'):
            raise dbus.exceptions.DBusException('timed out waiting for NetworkManager',
                                                name='org.freedesktop.DBus.Error.NoReply')
        aid = next_active_id[0]
        next_active_id[0] += 1
        apath = '/org/freedesktop/NetworkManager/ActiveConnection/%d' % aid
        dev_list = [str(dev_path)] if str(dev_path) != '/' else []
        ac = ActiveConnection(apath, conn.uuid(), str(conn_path), dev_list, state=1)
        active_connections[apath] = ac
        sec = deep_plain(conn.settings.get('802-11-wireless-security', {}))
        has_psk = 'psk' in sec
        ok = (not has_psk) or (sec.get('psk', '') == accepted_key)
        dev = devices.get(str(dev_path))

        def finish():
            if ok:
                if ssid is not None: log(op='Connected', ssid=ssid)
                ac.props['State'] = dbus.UInt32(2)
                if dev:
                    dev.dev_props['State'] = dbus.UInt32(100)
                    dev.dev_props['ActiveConnection'] = dbus.ObjectPath(apath)
                ac.StateChanged(2, 0)
            else:
                if dev:
                    dev.StateChanged(120, 60, 7)
                ac.props['State'] = dbus.UInt32(4)
                ac.StateChanged(4, 9)
            return False

        GLib.timeout_add(100, finish)
        return dbus.ObjectPath(apath)

    @dbus.service.method(NM_DEST, in_signature='o', out_signature='')
    def DeactivateConnection(self, active_path):
        ac = active_connections.pop(str(active_path), None)
        if ac:
            log(op='DeactivateConnection', path=str(active_path))
            ac.StateChanged(4, 2)
            ac.remove_from_connection()

    @dbus.service.method(NM_DEST, in_signature='a{sa{sv}}ooa{sv}', out_signature='ooa{sv}')
    def AddAndActivateConnection2(self, settings_in, dev_path, specific, options):
        return self.add_and_activate(settings_in, dev_path, str(options.get('persist', 'disk'))) + (dbus.Dictionary({}, signature='sv'),)

    @dbus.service.method(NM_DEST, in_signature='a{sa{sv}}oo', out_signature='oo')
    def AddAndActivateConnection(self, settings_in, dev_path, specific):
        return self.add_and_activate(settings_in, dev_path, 'disk')

    def add_and_activate(self, settings_in, dev_path, persist):
        plain = deep_plain(settings_in)
        ssid_bytes = plain.get('802-11-wireless', {}).get('ssid', [])
        ssid = bytes(ssid_bytes).decode('utf-8', errors='replace') if ssid_bytes else ''
        sec = plain.get('802-11-wireless-security', {})
        has_psk = 'psk' in sec
        psk = sec.get('psk', '')
        cid = next_conn_id[0]
        next_conn_id[0] += 1
        cpath = '/org/freedesktop/NetworkManager/Settings/%d' % cid
        uuid = '99999999-9999-9999-9999-%012d' % cid
        conn_dict = {str(s): dict(kv) for s, kv in settings_in.items()}
        conn_dict.setdefault('connection', {})['uuid'] = dbus.String(uuid, variant_level=1)
        cobj = Connection(cpath, conn_dict)
        connections[cpath] = cobj
        settings_obj.NewConnection(dbus.ObjectPath(cpath))
        # Never log the passphrase value.
        log(op='AddAndActivateConnection', persist=persist, ssid=ssid, has_psk=has_psk, psk_len=len(psk),
            key_mgmt=sec.get('key-mgmt', ''), wifi_profiles=wifi_profile_count(ssid),
            permissions=plain.get('connection', {}).get('permissions', []), psk_flags=sec.get('psk-flags', 0),
            hidden=plain.get('802-11-wireless', {}).get('hidden', False))
        in_range = [a for a in access_points if bytes(a.props['Ssid']).decode('utf-8') == ssid]
        # a hidden network is only found by a profile that says so, and there is none called Nowhere
        found = not setup or in_range or (plain.get('802-11-wireless', {}).get('hidden', False) and ssid != 'Nowhere')

        aid = next_active_id[0]
        next_active_id[0] += 1
        apath = '/org/freedesktop/NetworkManager/ActiveConnection/%d' % aid
        ac = ActiveConnection(apath, uuid, cpath, [str(dev_path)], state=1)
        active_connections[apath] = ac

        ok = found and ((not has_psk) or (psk == accepted_key))
        if setup and not has_psk and any(a.props['RsnFlags'] for a in in_range):
            ok = False   # an open profile for a network with a password
        dev = devices.get(str(dev_path))
        if flag_file('.hang_wifi'):
            return dbus.ObjectPath(cpath), dbus.ObjectPath(apath)

        def finish():
            if ok:
                log(op='Connected', ssid=ssid)
                ac.props['State'] = dbus.UInt32(2)
                if dev:
                    dev.dev_props['State'] = dbus.UInt32(100)
                    dev.dev_props['ActiveConnection'] = dbus.ObjectPath(apath)
                    if setup and in_range:
                        dev.wifi_props['ActiveAccessPoint'] = dbus.ObjectPath(in_range[0].path)
                ac.StateChanged(2, 0)
            else:
                if dev:
                    # a wrong WPA3 password is "not found", too (NetworkManager 1.52.1)
                    sae = any(a.props['RsnFlags'] & 0x400 for a in in_range)
                    dev.StateChanged(120, 60, 7 if found and not sae else 53)
                ac.props['State'] = dbus.UInt32(4)
                ac.StateChanged(4, 9)
            return False

        GLib.timeout_add(120, finish)
        return dbus.ObjectPath(cpath), dbus.ObjectPath(apath)


class ResolveManager(dbus.service.Object):
    def __init__(self):
        dbus.service.Object.__init__(self, bus, RES_PATH)

    @dbus.service.method(RES_IFACE, in_signature='', out_signature='')
    def FlushCaches(self):
        log(op='FlushCaches')


# Populate fixtures
ip4_eth = IP4Config('/org/freedesktop/NetworkManager/IP4Config/1',
                    [('192.168.10.25', 24)], '192.168.10.1', ['192.168.10.1', '1.1.1.1'])
ip6_eth = IP6Config('/org/freedesktop/NetworkManager/IP6Config/1', [('2001:db8::25', 64)])
dhcp_eth = DHCP4Config('/org/freedesktop/NetworkManager/DHCP4Config/1', '192.168.10.1', 3600, now + 3600)

c_eth = Connection('/org/freedesktop/NetworkManager/Settings/1', {
    'connection': {'id': dbus.String('Wired', variant_level=1),
                   'uuid': dbus.String('00000000-0000-0000-0000-000000000001', variant_level=1),
                   'type': dbus.String('802-3-ethernet', variant_level=1),
                   'interface-name': dbus.String('eth0', variant_level=1)},
    'ipv4': {'method': dbus.String('auto', variant_level=1)},
    'ipv6': {'method': dbus.String('auto', variant_level=1)},
})
c_vpn = Connection('/org/freedesktop/NetworkManager/Settings/2', {
    'connection': {'id': dbus.String('Work VPN', variant_level=1),
                   'uuid': dbus.String('11111111-1111-1111-1111-111111111111', variant_level=1),
                   'type': dbus.String('vpn', variant_level=1)},
    'ipv4': {'method': dbus.String('auto', variant_level=1)},
    'ipv6': {'method': dbus.String('auto', variant_level=1)},
})
c_br = Connection('/org/freedesktop/NetworkManager/Settings/3', {
    'connection': {'id': dbus.String('Lab Bridge', variant_level=1),
                   'uuid': dbus.String('22222222-2222-2222-2222-222222222222', variant_level=1),
                   'type': dbus.String('bridge', variant_level=1)},
    'ipv4': {'method': dbus.String('manual', variant_level=1),
             'address-data': dbus.Array([
                 dbus.Dictionary({'address': dbus.String('10.20.0.1', variant_level=1),
                                  'prefix': dbus.UInt32(24, variant_level=1)}, signature='sv')
             ], signature='a{sv}'),
             'gateway': dbus.String('10.20.0.254', variant_level=1)},
    'ipv6': {'method': dbus.String('disabled', variant_level=1)},
}, flags=0)
c_docker = Connection('/org/freedesktop/NetworkManager/Settings/4', {
    'connection': {'id': dbus.String('docker0', variant_level=1),
                   'uuid': dbus.String('33333333-3333-3333-3333-333333333333', variant_level=1),
                   'type': dbus.String('bridge', variant_level=1)},
}, flags=2)  # NM_SETTINGS_CONNECTION_FLAG_NM_GENERATED: must stay hidden
c_eap = Connection('/org/freedesktop/NetworkManager/Settings/5', {
    'connection': {'id': dbus.String('CorpEAP', variant_level=1),
                   'uuid': dbus.String('44444444-4444-4444-4444-444444444444', variant_level=1),
                   'type': dbus.String('802-11-wireless', variant_level=1)},
    '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in b'CorpEAP'], signature='y'),
                        'mode': dbus.String('infrastructure', variant_level=1)},
    '802-11-wireless-security': {'key-mgmt': dbus.String('wpa-eap', variant_level=1)},
})
c_ap = Connection('/org/freedesktop/NetworkManager/Settings/6', {
    'connection': {'id': dbus.String('APSameName', variant_level=1),
                   'uuid': dbus.String('55555555-5555-5555-5555-555555555555', variant_level=1),
                   'type': dbus.String('802-11-wireless', variant_level=1)},
    '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in b'APSameName'], signature='y'),
                        'mode': dbus.String('ap', variant_level=1)},
    '802-11-wireless-security': {'key-mgmt': dbus.String('wpa-psk', variant_level=1),
                                 'psk': dbus.String('hotspotsecret', variant_level=1)},
})
c_keyring = Connection('/org/freedesktop/NetworkManager/Settings/7', {
    'connection': {'id': dbus.String('KeyringWifi', variant_level=1),
                   'uuid': dbus.String('66666666-6666-6666-6666-666666666666', variant_level=1),
                   'type': dbus.String('802-11-wireless', variant_level=1)},
    '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in b'KeyringWifi'], signature='y')},
    '802-11-wireless-security': {'key-mgmt': dbus.String('wpa-psk', variant_level=1),
                                 'psk-flags': dbus.UInt32(1, variant_level=1),
                                 'psk': dbus.String(accepted_key, variant_level=1)},
})
c_nokey = Connection('/org/freedesktop/NetworkManager/Settings/8', {
    'connection': {'id': dbus.String('NoKeyWifi', variant_level=1),
                   'uuid': dbus.String('77777777-7777-7777-7777-777777777777', variant_level=1),
                   'type': dbus.String('802-11-wireless', variant_level=1)},
    '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in b'NoKeyWifi'], signature='y')},
    '802-11-wireless-security': {'key-mgmt': dbus.String('wpa-psk', variant_level=1)},
})
c_kr_nosec = Connection('/org/freedesktop/NetworkManager/Settings/9', {
    'connection': {'id': dbus.String('KeyringNoSecWifi', variant_level=1),
                   'uuid': dbus.String('88888888-8888-8888-8888-888888888888', variant_level=1),
                   'type': dbus.String('802-11-wireless', variant_level=1)},
    '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in b'KeyringNoSecWifi'], signature='y')},
    '802-11-wireless-security': {'key-mgmt': dbus.String('wpa-psk', variant_level=1),
                                 'psk-flags': dbus.UInt32(1, variant_level=1)},
})

for c in (c_eth, c_vpn, c_br, c_docker, c_eap, c_ap, c_keyring, c_nokey, c_kr_nosec):
    connections[c.path] = c

ap1 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/1', 'HomeWifi', 82, 1, 0, 0x100)
ap2 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/2', 'OpenCafe', 55, 0, 0, 0)
ap3 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/3', 'CorpEAP', 60, 1, 0, 0x200)
ap4 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/4', 'APSameName', 70, 1, 0, 0x100)
ap5 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/5', 'KeyringWifi', 75, 1, 0, 0x100)
ap6 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/6', 'NoKeyWifi', 65, 1, 0, 0x100)
ap7 = AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/7', 'KeyringNoSecWifi', 68, 1, 0, 0x100)

ac_eth = ActiveConnection('/org/freedesktop/NetworkManager/ActiveConnection/1',
                          c_eth.uuid(), c_eth.path, ['/org/freedesktop/NetworkManager/Devices/1'],
                          ip4='/org/freedesktop/NetworkManager/IP4Config/1',
                          ip6='/org/freedesktop/NetworkManager/IP6Config/1',
                          dhcp4='/org/freedesktop/NetworkManager/DHCP4Config/1',
                          state=2)
active_connections[ac_eth.path] = ac_eth

devices['/org/freedesktop/NetworkManager/Devices/1'] = Device(
    '/org/freedesktop/NetworkManager/Devices/1', 'eth0', 'virtio_net', 1, 100, '52:54:00:12:34:56',
    carrier=True, speed=1000, active=ac_eth.path, avail=[c_eth.path],
    ip4='/org/freedesktop/NetworkManager/IP4Config/1', ip4_conn=4, ip6_conn=4)
devices['/org/freedesktop/NetworkManager/Devices/2'] = Device(
    '/org/freedesktop/NetworkManager/Devices/2', 'wlan0', 'iwlwifi', 2, 30, '52:54:00:AB:CD:EF',
    carrier=False, speed=300, active='/',
    aps=[ap1.path, ap2.path, ap3.path, ap4.path, ap5.path, ap6.path, ap7.path], active_ap='/')

access_points += [ap1, ap2, ap3, ap4, ap5, ap6, ap7]
if os.environ.get('FAKE_SAE', '') == '1':
    for n, name in ((20, 'Guarded'), (21, 'Moved')):
        c = Connection('/org/freedesktop/NetworkManager/Settings/%d' % (n + 100), {
            'connection': {'id': dbus.String(name, variant_level=1),
                           'uuid': dbus.String('aaaaaaaa-aaaa-aaaa-aaaa-%012d' % n, variant_level=1),
                           'type': dbus.String('802-11-wireless', variant_level=1)},
            '802-11-wireless': {'ssid': dbus.Array([dbus.Byte(b) for b in name.encode()], signature='y')},
            '802-11-wireless-security': {'key-mgmt': dbus.String('sae', variant_level=1),
                                         'psk': dbus.String('oldpassword', variant_level=1)},
        })
        connections[c.path] = c
    more = [AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/20', 'Guarded', 95, 1, 0, 0x100),
            AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/21', 'Guarded', 40, 1, 0, 0x400),
            AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/22', 'Moved', 60, 1, 0, 0x100)]
    access_points += more
    devices['/org/freedesktop/NetworkManager/Devices/2'].aps += [a.path for a in more]
if setup:
    for c in list(connections):
        if c != c_eth.path:
            del connections[c]
    active_connections.clear()
    eth = devices['/org/freedesktop/NetworkManager/Devices/1']
    eth.dev_props.update({'State': dbus.UInt32(20), 'ActiveConnection': dbus.ObjectPath('/')})
    eth.wired_props['Carrier'] = dbus.Boolean(False)
    access_points[:] = [ap1, ap2, ap3,
                        AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/8', 'B\u00fcro', 30, 1, 0, 0x400),
                        AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/9', 'OldWep', 10, 1, 0, 0),
                        AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/10', 'Mixed', 20, 1, 0, 0x500),
                        AccessPoint('/org/freedesktop/NetworkManager/AccessPoint/11', 'Gone', 20, 1, 0, 0x400)]
    wlan = devices['/org/freedesktop/NetworkManager/Devices/2']
    wlan.aps = [a.path for a in access_points]
    wlan.dev_props['FirmwareMissing'] = dbus.Boolean(setup == 'firmware')
    if setup in ('off', 'switch', 'firmware'):
        wlan.dev_props['State'] = dbus.UInt32(20)
    if setup == 'none':
        del devices['/org/freedesktop/NetworkManager/Devices/2']

nm_name = dbus.service.BusName(NM_DEST, bus)
nm_obj = NetworkManager()
nm_obj.wireless_enabled = setup not in ('off', 'switch')
nm_obj.wireless_hw_enabled = setup != 'switch'
settings_obj = Settings()
res_name = None
res_obj = None
if not no_resolved:
    res_name = dbus.service.BusName(RES_DEST, bus)
    res_obj = ResolveManager()

print('READY', flush=True)
GLib.MainLoop().run()
