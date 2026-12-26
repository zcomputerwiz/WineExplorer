#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Components in a newer version than the pinned one: moved by Microsoft's updater (docs/KNOWN_BUGS.md B396), or the
Visual C++ runtime by another program's installer (B397). Stand-in files and registry entries in a private folder; no
vendor binary, download, or Wine needed."""
from contextlib import contextmanager
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('components', Path(__file__).with_name('wex-components.py'))
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)

PIN = '100.0.50.9'
NEWER = '100.0.50.10'      # lower than the pin when compared as text
OLDER = '99.0.4000.100'    # higher than the pin when compared as text
TERMS, NEW_TERMS = 'a' * 64, 'b' * 64


def dll(version, machine, native=True):
    """A PE image for MACHINE with nothing but a version resource."""
    info = bytearray(40 + 52)
    struct.pack_into('<HHH', info, 0, len(info), 52, 0)
    info[6:38] = 'VS_VERSION_INFO\0'.encode('utf-16-le')
    struct.pack_into('<IIII', info, 40, 0xfeef04bd, 0x10000, version[0] << 16 | version[1], version[2] << 16 | version[3])
    rsrc = bytearray(0x200)
    for level, entry in enumerate((16, 1, 0x409)):      # type, name, language: one directory with one entry each
        struct.pack_into('<IIHHHH', rsrc, 24 * level, 0, 0, 0, 0, 0, 1)
        struct.pack_into('<II', rsrc, 24 * level + 16, entry, 24 * (level + 1) | (0x80000000 if level < 2 else 0))
    struct.pack_into('<IIII', rsrc, 72, 0x1000 + 0x60, len(info), 0, 0)
    rsrc[0x60:0x60 + len(info)] = info
    data = bytearray(0x400)
    data[:2] = b'MZ'
    data[0x40:0x50] = b'\x0e\x1f\xba\x0e\x00\xb4\x09\xcd\x21\xb8\x01\x4c\xcd\x21Th' if native else b'Wine builtin DLL'
    struct.pack_into('<I', data, 0x3c, 0x80)
    data[0x80:0x84] = b'PE\0\0'
    plus = machine == 0x8664
    base, size = (112, 240) if plus else (96, 224)
    struct.pack_into('<HHIIIHH', data, 0x84, machine, 1, 0, 0, 0, size, 0x2000)
    struct.pack_into('<H', data, 0x98, 0x20b if plus else 0x10b)
    struct.pack_into('<I', data, 0x98 + base - 4, 16)
    struct.pack_into('<II', data, 0x98 + base + 16, 0x1000, len(rsrc))
    struct.pack_into('<8sIIII', data, 0x98 + size, b'.rsrc', len(rsrc), 0x1000, len(rsrc), len(data))
    return bytes(data + rsrc)


class Wine:
    """MachineWine's stand-in: run() is what the installer does."""
    WINE = '/usr/bin/true'

    def __init__(self, installer):
        self.installer, self.commands = installer, []

    def require_idle(self):
        pass

    def wait_idle(self):
        pass

    def stop(self, check=True):
        pass

    def stage(self, path):
        return path

    def run(self, argv, **_):
        self.commands.append(argv)
        return subprocess.CompletedProcess(argv, self.installer())


class NewerVersionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='wex-newer-test-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.machine = self.root / 'machine'
        self.cache = self.root / 'cache'
        self.machine.mkdir()
        self.registered = {}
        self.wine = Wine(lambda: self.fail('the installer ran'))
        self.addCleanup(patch.stopall)
        patch.object(c, 'MACHINE', self.machine).start()
        patch.object(c, 'CACHE', self.cache).start()
        for verb in c.EDGEUPDATE_APPS:
            patch.dict(c.COMPONENTS_METADATA[verb], release=PIN).start()

    def put(self, verb, version):
        """VERB in VERSION, as its installer or the updater leaves it: its files and its registration."""
        base = self.machine / 'drive_c/Program Files (x86)/Microsoft'
        names = c.COMPONENTS_METADATA[verb].get('artifacts', ['EdgeWebView/Application/{release}/msedgewebview2.exe',
                                                              'EdgeWebView/Application/{release}/msedge.dll'])
        old = self.registered.get(verb)
        for name in names:
            if old:
                (base / name.format(release=old)).unlink(missing_ok=True)
            path = base / name.format(release=version)
            path.parent.mkdir(parents=True, exist_ok=True)
            with open(path, 'wb') as out:
                out.truncate(2 * 1024 * 1024)
        self.registered[verb] = version
        self.write_hive()

    def write_hive(self):
        key = r'[Software\\Wow6432Node\\Microsoft\\EdgeUpdate\\Clients\\'
        (self.machine / 'system.reg').write_text('WINE REGISTRY Version 2\n\n' + ''.join(
            key + c.COMPONENTS_METADATA[verb]['client_guid'] + '] 1\n"name"="x"\n"pv"="' + version + '"\n\n'
            for verb, version in self.registered.items()), encoding='utf-8')

    def receipt(self, verb):
        return json.loads((self.root / 'component-receipts' / (verb + '.json')).read_text(encoding='utf-8'))

    @contextmanager
    def installing(self, digest=TERMS):
        @contextmanager
        def maintenance():
            yield self.wine

        @contextmanager
        def nothing(*_args, **_kwargs):
            yield None

        payload = self.cache / 'payload'
        with patch.object(c, 'validate_winetricks_integrity'), patch.object(c, 'validate_recipe_files'), \
                patch.object(c, 'license_text', return_value=('terms', digest)), \
                patch.object(c, '_machine_maintenance', maintenance), patch.object(c, 'protect_builtins', nothing), \
                patch.object(c, 'cache_webview2_payload', return_value=payload), \
                patch.object(c, 'cache_pinned_download', return_value=payload), \
                patch.object(c, 'check_free_space'), patch.object(c, 'msi_dos_path', return_value='Z:payload'):
            yield

    def root_only(self):
        if os.getuid() != 0:
            self.skipTest('install() and its receipts need root')

    def runtime(self, x86, x64, **other):
        """The runtime's DLLs: X86 and X64 are the version of each architecture; OTHER: a DLL's own bytes (x64)."""
        for arch, directory, machine, version in (('x86', 'syswow64', 0x14c, x86), ('x64', 'system32', 0x8664, x64)):
            path = self.machine / 'drive_c/windows' / directory
            path.mkdir(parents=True, exist_ok=True)
            for name in c.RUNTIME_ARTIFACTS[arch]:
                data = other.get(name) if arch == 'x64' and name in other else dll(version, machine)
                (path / (name + '.dll')).write_bytes(data)

    def pin_runtime(self):
        """The stand-ins of version 14.44.35211.0 are the approved ones."""
        pinned = (14, 44, 35211, 0)
        patch.dict(c.COMPONENTS_METADATA['vcrun2022'], release='14.44.35211.0').start()
        patch.object(c, 'RUNTIME_ARTIFACTS', {
            arch: {name: hashlib.sha256(dll(pinned, machine)).hexdigest() for name in ('msvcp140', 'vcruntime140')}
            for arch, machine in (('x86', 0x14c), ('x64', 0x8664))}).start()
        return pinned

    def test_a_newer_runtime_counts_an_older_or_mixed_one_does_not(self):
        pinned = self.pin_runtime()
        newer, older = (14, 50, 35710, 0), (14, 38, 33135, 0)
        x64 = 0x8664
        self.assertIsNone(c.newer_runtime(self.machine))        # nothing there
        for case, x86, amd64, other, expected in (
                ('both newer', newer, newer, {}, 'x86 14.50.35710.0, x64 14.50.35710.0'),
                ('one newer, as on Windows', pinned, newer, {}, 'x86 14.44.35211.0, x64 14.50.35710.0'),
                ('the pinned one: the receipt decides', pinned, pinned, {}, None),
                ('older', older, older, {}, None),
                ('one older', older, newer, {}, None),
                ('mixed', newer, newer, {'msvcp140': dll(pinned, x64)}, None),
                ('mixed with an older one', newer, newer, {'msvcp140': dll(older, x64)}, None),
                ('mixed with a third one', newer, newer, {'msvcp140': dll((14, 51, 1, 0), x64)}, None),
                ("Wine's own DLL", newer, newer, {'msvcp140': dll(newer, x64, native=False)}, None),
                ('the other architecture', newer, newer, {'msvcp140': dll(newer, 0x14c)}, None),
                ('no DLL', newer, newer, {'msvcp140': b''}, None),
                ('cut off', newer, newer, {'msvcp140': dll(newer, x64)[:0x440]}, None)):
            with self.subTest(case=case):
                self.runtime(x86, amd64, **other)
                self.assertEqual(c.newer_runtime(self.machine), expected)
                self.assertEqual(c.is_installed('vcrun2022'), expected is not None)
        self.runtime(newer, newer)
        (self.machine / 'drive_c/windows/system32/msvcp140.dll').unlink()
        self.assertIsNone(c.newer_runtime(self.machine))
        os.symlink('vcruntime140.dll', self.machine / 'drive_c/windows/system32/msvcp140.dll')
        self.assertIsNone(c.newer_runtime(self.machine))        # a link is not followed

    def test_new_users_get_the_native_setting_for_a_newer_runtime(self):
        self.pin_runtime()
        self.runtime((14, 50, 35710, 0), (14, 50, 35710, 0))
        prefix = self.root / 'prefix'
        prefix.mkdir()
        (prefix / 'user.reg').write_text('WINE REGISTRY Version 2\n\n[Software\\\\Other] 1\n', encoding='utf-8')
        with patch.dict(os.environ, WINEPREFIX=str(prefix)), patch.object(c.subprocess, 'run'), \
                patch.object(c.os, 'getuid', return_value=1000), \
                patch.object(c.Path, 'stat', lambda path, **kw: self.as_user(os.stat(path, **kw))), \
                patch.object(c.Path, 'lstat', lambda path: self.as_user(os.lstat(path))):
            c.apply_user_defaults()
        self.assertIn('"msvcp140"="native,builtin"', (prefix / 'user.reg').read_text(encoding='utf-8'))

    @staticmethod
    def as_user(info):
        """INFO with the owner 1000: the test's user stands in for the interactive one."""
        names = [name for name in dir(info) if name.startswith('st_')]
        return type('Info', (), {**{name: getattr(info, name) for name in names}, 'st_uid': 1000})()

    def test_installing_the_runtime_over_a_newer_one_runs_nothing(self):
        self.root_only()
        self.pin_runtime()
        self.runtime((14, 50, 35710, 0), (14, 50, 35710, 0))
        before = (self.machine / 'drive_c/windows/system32/msvcp140.dll').read_bytes()
        with self.installing():
            c.install('vcrun2022', TERMS)
        self.assertEqual(self.receipt('vcrun2022')['found_release'], 'x86 14.50.35710.0, x64 14.50.35710.0')
        self.assertIsNone(self.receipt('vcrun2022')['release'])
        self.assertTrue(c.is_installed('vcrun2022', TERMS))
        self.assertFalse(c.is_installed('vcrun2022', NEW_TERMS))
        self.assertEqual((self.machine / 'drive_c/windows/system32/msvcp140.dll').read_bytes(), before)

    def test_versions_compare_as_numbers(self):
        self.assertLess(c.release_key(PIN), c.release_key(NEWER))
        self.assertLess(c.release_key(OLDER), c.release_key(PIN))
        for text in (None, '', '1.2.3', '1.2.3.4.5', '1.2.3.x', ' 1.2.3.4', '1.2.3.4\n', '-1.2.3.4', '1..3.4', '\u0661.2.3.4'):
            self.assertIsNone(c.release_key(text), text)

    def test_the_pin_and_a_newer_version_count_an_older_one_does_not(self):
        for verb in c.EDGEUPDATE_APPS:
            with self.subTest(verb=verb):
                self.assertFalse(c.is_installed(verb))
                self.put(verb, OLDER)
                self.assertFalse(c.is_installed(verb))
                with self.assertRaisesRegex(ValueError, 'is older than ' + PIN):
                    c.verify_webview2_artifacts(self.machine, verb)
                for version in (PIN, NEWER):
                    self.put(verb, version)
                    self.assertEqual(c.verify_webview2_artifacts(self.machine, verb), version)
                    self.assertTrue(c.is_installed(verb))
        self.assertEqual(c.get_installed_receipts(), set(c.EDGEUPDATE_APPS))

    def test_a_registration_without_its_files_does_not_count(self):
        self.put('webview2', PIN)
        self.registered['webview2'] = NEWER     # registered, while the files are still the pin's
        self.write_hive()
        self.assertFalse(c.is_installed('webview2'))
        for version in ('', 'newest', '100.0.50'):
            self.registered['webview2'] = version
            self.write_hive()
            with self.assertRaisesRegex(ValueError, 'not registered'):
                c.verify_webview2_artifacts(self.machine)

    def test_a_newer_webview2_is_enough_for_what_needs_it(self):
        self.put('webview2', NEWER)
        self.assertEqual(c.with_prerequisites(['edge']), ['edge'])
        self.root_only()

        def msi():
            self.put('edge', PIN)
            return 0
        self.wine = Wine(msi)
        with self.installing():
            c.install('edge', TERMS)
        self.assertEqual(len(self.wine.commands), 1)
        self.assertEqual(self.receipt('edge')['release'], PIN)
        self.assertTrue(c.is_installed('edge', TERMS))

    def test_an_older_webview2_is_not(self):
        self.put('webview2', OLDER)
        self.assertEqual(c.with_prerequisites(['edge']), ['webview2', 'edge'])
        self.root_only()
        with self.installing(), self.assertRaisesRegex(ValueError, 'install it first'):
            c.install('edge', TERMS)

    def test_installing_over_a_newer_version_is_a_success_and_runs_nothing(self):
        self.root_only()

        def installer():
            self.put('webview2', PIN)
            return 0
        self.wine = Wine(installer)
        with self.installing():
            c.install('webview2', TERMS)
        first = self.receipt('webview2')
        self.assertEqual((first['release'], first['found_release']), (PIN, PIN))
        self.assertEqual(len(self.wine.commands), 1)     # the installer alone: no update policy is set
        self.put('webview2', NEWER)
        self.assertTrue(c.is_installed('webview2', TERMS))
        # the same terms: nothing to do; other terms: they are noted, and the version found, but the pin stays
        self.wine = Wine(lambda: self.fail('the installer ran'))
        with self.installing():
            c.install('webview2', TERMS)
        self.assertEqual(self.receipt('webview2'), first)
        self.assertFalse(c.is_installed('webview2', NEW_TERMS))
        with self.installing(NEW_TERMS):
            c.install('webview2', NEW_TERMS)
        second = self.receipt('webview2')
        self.assertEqual((second['release'], second['found_release']), (PIN, NEWER))
        self.assertEqual((second['terms_sha256'], second['installed_at']), (NEW_TERMS, first['installed_at']))
        self.assertTrue(c.is_installed('webview2', NEW_TERMS))

    def test_a_version_this_program_did_not_install(self):
        self.root_only()
        self.put('webview2', NEWER)
        self.assertFalse(c.is_installed('webview2', TERMS))     # no terms were accepted here yet
        with self.installing():
            c.install('webview2', TERMS)
        self.assertIsNone(self.receipt('webview2')['release'])
        self.assertEqual(self.receipt('webview2')['found_release'], NEWER)
        self.assertTrue(c.is_installed('webview2', TERMS))

    def test_the_updater_is_faster_than_the_installer(self):
        self.root_only()
        self.put('webview2', OLDER)

        def installer():
            self.put('webview2', NEWER)
            return 13
        self.wine = Wine(installer)
        with self.installing():
            c.install('webview2', TERMS)
        self.assertEqual(self.receipt('webview2')['found_release'], NEWER)

    def test_a_failed_installer_stays_a_failure(self):
        self.root_only()
        self.put('webview2', OLDER)
        self.wine = Wine(lambda: 13)
        with self.installing(), self.assertRaisesRegex(ValueError, 'exit 13'):
            c.install('webview2', TERMS)
        self.assertFalse((self.root / 'component-receipts').exists())
        # nor is an installer that ends well and leaves an old version one that worked
        self.wine = Wine(lambda: 0)
        with self.installing(), self.assertRaisesRegex(ValueError, 'is older than'):
            c.install('webview2', TERMS)

    def test_a_receipt_of_somebody_else_is_not_read(self):
        self.root_only()
        self.put('webview2', NEWER)
        with self.installing():
            c.install('webview2', TERMS)
        path = self.root / 'component-receipts/webview2.json'
        self.assertIsNotNone(c.component_receipt('webview2', self.machine))
        os.chown(path, 65534, 65534)
        self.assertIsNone(c.component_receipt('webview2', self.machine))
        self.assertFalse(c.is_installed('webview2', TERMS))
        os.chown(path, 0, 0)
        for text in ('', '[]', '{"verb": "edge"}', '{'):
            path.write_text(text)
            self.assertIsNone(c.component_receipt('webview2', self.machine), text)


if __name__ == '__main__':
    unittest.main()
