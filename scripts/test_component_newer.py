#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Components that Microsoft's updater moves past the pinned version (docs/KNOWN_BUGS.md B396). Stand-in files and
registry entries in a private folder; no vendor binary, download, or Wine needed."""
from contextlib import contextmanager
import importlib.util
import json
import os
from pathlib import Path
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
