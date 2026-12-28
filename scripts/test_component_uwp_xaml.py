#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""UWP XAML component (uwp-xaml-extract-register-v1): synthetic archives and hives; no download, root or Wine needed."""
import contextlib
import copy
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import stat
import tempfile
import types
import unittest
from unittest.mock import patch
import zipfile

spec = importlib.util.spec_from_file_location('components', Path(__file__).with_name('wex-components.py'))
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)

CLASSES = ['Windows.UI.Xaml.Application', 'Windows.UI.Xaml.Controls.Page']
# the names outside Windows.UI.Xaml, written out here again: a change of the list in wex-components.py must fail a test
SEVEN = ['Windows.UI.Composition.CompositionPath',
         'Windows.UI.Composition.Interactions.CompositionConditionalValue',
         'Windows.UI.Composition.Interactions.InteractionTracker',
         'Windows.UI.Composition.Interactions.InteractionTrackerInertiaMotion',
         'Windows.UI.Composition.Interactions.InteractionTrackerInertiaNaturalMotion',
         'Windows.UI.Composition.Interactions.InteractionTrackerInertiaRestingValue',
         'Windows.UI.Composition.Interactions.VisualInteractionSource']
# names that must stop an installation, an upgrade's cleaning up, a verification and an uninstall
REFUSED = ['Windows.UI.Composition.Compositor', 'Windows.UI.Composition.Interactions.InteractionTrackerX',
           'Windows.UI.Composition.Interactions.InteractionTracker.X', 'Windows.UI.Composition.Interactions.',
           'windows.ui.composition.compositionpath', 'Windows.UI.Composition.CompositionPath\n',
           'Windows.UI.Xaml.Application\n', 'XWindows.UI.Xaml.Application', 'Windows.UI.XamlX.Application',
           'Windows.UI.Core.CoreWindow', '', None, 7]
REAL_MACHINE_GROUP_GID = c.machine_group_gid


def archive(path, members=None, classes=CLASSES, symlink=None):
    members = members if members is not None else {
        'XamlShim/XamlShim.exe': b'exe', 'XamlShim/XamlShim.dll': b'dll', 'XamlShim/hostfxr.dll': b'fxr',
        'XamlShim/LICENSE.txt': b'Apache', 'XamlShim/NOTICE.txt': b'notices', 'XamlShim/Assets/a.png': b'png'}
    with zipfile.ZipFile(path, 'w') as z:
        for name, data in members.items():
            z.writestr(name, data)
        if classes is not None:
            z.writestr('XamlShim/classes.txt', '\n'.join(classes) + '\n')
        if symlink:
            info = zipfile.ZipInfo(symlink)
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            z.writestr(info, '/etc/passwd')
    return path


class UwpXamlTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.machine = self.root / 'machine'
        (self.machine / 'drive_c/Program Files').mkdir(parents=True)
        os.chmod(self.machine / 'drive_c/Program Files', 0o755)
        patcher = patch.object(c, 'UWP_XAML_OWNER', os.getuid())
        patcher.start()
        self.addCleanup(patcher.stop)
        # the configured machine group is the test machine's own group
        patcher = patch.object(c, 'machine_group_gid', lambda: self.machine.stat().st_gid)
        patcher.start()
        self.addCleanup(patcher.stop)

    def unpack(self, path):
        return c.uwp_xaml_unpack(path, self.machine, 'x64')

    def test_unpack_publishes_by_rename(self):
        files, classes = self.unpack(archive(self.root / 'a.zip'))
        target = self.machine / c.UWP_XAML_ROOT / 'x64'
        self.assertEqual(classes, CLASSES)
        self.assertEqual(files['XamlShim.dll'], [3, hashlib.sha256(b'dll').hexdigest()])
        self.assertEqual((target / 'Assets/a.png').read_bytes(), b'png')
        self.assertEqual(sorted(p.name for p in target.parent.iterdir()), ['x64'])   # no staging left

    def test_reinstall_replaces_and_removes_old(self):
        self.unpack(archive(self.root / 'a.zip'))
        (self.machine / c.UWP_XAML_ROOT / 'x64' / 'stale.txt').write_text('old')
        self.unpack(archive(self.root / 'b.zip'))
        target = self.machine / c.UWP_XAML_ROOT / 'x64'
        self.assertFalse((target / 'stale.txt').exists())
        self.assertEqual(sorted(p.name for p in target.parent.iterdir()), ['x64'])

    def test_machine_root_modes(self):
        # setup-machine-root.sh: every directory 2775, group the machine's administrators
        program_files = self.machine / 'drive_c/Program Files'
        for path in (self.machine, self.machine / 'drive_c', program_files):
            os.chmod(path, 0o2775)
        self.unpack(archive(self.root / 'a.zip'))
        os.chmod(self.machine / c.UWP_XAML_ROOT / 'x64', 0o2775)
        self.unpack(archive(self.root / 'b.zip'))                     # a reinstall after the script ran again
        os.chmod(program_files, 0o2777)                               # writable by everybody: refused
        with self.assertRaises(ValueError):
            self.unpack(archive(self.root / 'c.zip'))
        os.chmod(program_files, 0o2775)
        real_fstat, inode = os.fstat, program_files.stat().st_ino

        def fstat(fd):
            info = real_fstat(fd)
            if info.st_ino == inode:      # the directory is group-writable for a group that is not the machine's
                return os.stat_result((info.st_mode, info.st_ino, info.st_dev, info.st_nlink, info.st_uid,
                                       info.st_gid + 1, info.st_size, 0, 0, 0))
            return info
        with patch.object(c.os, 'fstat', fstat):
            with self.assertRaises(ValueError):                      # group-writable for another group: refused
                self.unpack(archive(self.root / 'd.zip'))

    def test_machine_root_of_another_group_is_refused(self):
        # root:users or root:sudo (not migrated, or made by hand): group write there would mean desktop users may write
        with patch.object(c, 'machine_group_gid', lambda: self.machine.stat().st_gid + 1):
            with self.assertRaises(ValueError):
                self.unpack(archive(self.root / 'a.zip'))
        self.assertFalse((self.machine / c.UWP_XAML_ROOT).exists())
        with patch.dict(os.environ, {'WEX_MACHINE_GROUP': 'no-such-group-for-wex-tests'}):
            with self.assertRaises(ValueError):
                REAL_MACHINE_GROUP_GID()                              # a configured group that does not exist

    def test_new_entries_follow_the_machine_layout(self):
        self.unpack(archive(self.root / 'a.zip', {
            'XamlShim/XamlShim.exe': b'exe', 'XamlShim/XamlShim.dll': b'dll', 'XamlShim/hostfxr.dll': b'fxr',
            'XamlShim/LICENSE.txt': b'Apache', 'XamlShim/NOTICE.txt': b'notices', 'XamlShim/Assets/a.png': b'png'}))
        root = self.machine / c.UWP_XAML_ROOT / 'x64'
        for directory in (root.parent.parent, root.parent, root, root / 'Assets'):
            self.assertEqual(stat.S_IMODE(directory.stat().st_mode), 0o2775, directory)
        self.assertEqual(stat.S_IMODE((root / 'Assets/a.png').stat().st_mode), 0o664)
        self.assertEqual(stat.S_IMODE((root / 'XamlShim.dll').stat().st_mode), 0o775)

    def test_rejects_unsafe_members(self):
        for name in ('../evil', 'XamlShim/../evil', 'XamlShim/a/../../evil', 'other/file', 'XamlShim/a\\b',
                     'XamlShim/c:x', '/abs'):
            with self.subTest(name=name):
                path = archive(self.root / 'bad.zip', {'XamlShim/XamlShim.exe': b'x', name: b'x'})
                with self.assertRaises(ValueError):
                    self.unpack(path)
                self.assertFalse((self.root / 'evil').exists())
                self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x64').exists())

    def test_rejects_symlink_member(self):
        with self.assertRaises(ValueError):
            self.unpack(archive(self.root / 'l.zip', symlink='XamlShim/link'))

    def test_rejects_missing_required_file_and_bad_classes(self):
        members = {'XamlShim/XamlShim.exe': b'exe'}
        with self.assertRaises(ValueError):
            self.unpack(archive(self.root / 'm.zip', members))
        for classes in (['Windows.ApplicationModel.Activation.LaunchActivatedEventArgs'], ['Windows.UI.Xaml.'],
                        ['Windows.UI.Xaml.A;rm'], []):
            with self.subTest(classes=classes):
                with self.assertRaises(ValueError):
                    self.unpack(archive(self.root / 'c.zip', classes=classes))

    def hive(self, classes, path='C:\\\\Program Files\\\\WineExplorer\\\\Xaml\\\\x64'):
        lines = ['WINE REGISTRY Version 2', ';; All keys relative to \\\\Machine', '',
                 '[Software\\\\Wine\\\\Xaml] 1731600000', '#time=1db', '"ComponentPath"="' + path + '"', '']
        for name in classes:
            lines += ['[Software\\\\Microsoft\\\\WindowsRuntime\\\\ActivatableClassId\\\\' + name + '] 1731600000',
                      '#time=1db', '"ActivationType"=dword:00000000',
                      '"DllPath"="C:\\\\windows\\\\system32\\\\windows.ui.xaml.dll"', '"Threading"=dword:00000000', '']
        (self.machine / 'system.reg').write_text('\n'.join(lines) + '\n')

    def test_registry_text_and_hive_check(self):
        text = c.uwp_xaml_registry_text('x64', CLASSES)
        self.assertTrue(text.startswith('Windows Registry Editor Version 5.00\r\n'))
        self.assertIn('"ComponentPath"="C:\\\\Program Files\\\\WineExplorer\\\\Xaml\\\\x64"', text)
        self.assertIn('[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\WindowsRuntime\\ActivatableClassId\\Windows.UI.Xaml.Application]', text)
        self.hive(CLASSES)
        self.assertTrue(c.uwp_xaml_hive_has(self.machine, 'x64', CLASSES))
        self.hive(CLASSES[:1])
        self.assertFalse(c.uwp_xaml_hive_has(self.machine, 'x64', CLASSES))
        self.hive(CLASSES, 'C:\\\\elsewhere')
        self.assertFalse(c.uwp_xaml_hive_has(self.machine, 'x64', CLASSES))

    def test_verify_detects_changes(self):
        files, classes = self.unpack(archive(self.root / 'a.zip'))
        self.hive(classes)
        data = {'payload_architecture': 'x64', 'files': files, 'classes': classes}
        c.verify_uwp_xaml(self.machine, data, full=True)
        (self.machine / c.UWP_XAML_ROOT / 'x64' / 'XamlShim.dll').write_bytes(b'DLL')   # same size, other bytes
        with self.assertRaises(ValueError):
            c.verify_uwp_xaml(self.machine, data)
        (self.machine / c.UWP_XAML_ROOT / 'x64' / 'XamlShim.dll').write_bytes(b'dll')
        (self.machine / c.UWP_XAML_ROOT / 'x64' / 'hostfxr.dll').unlink()
        with self.assertRaises(ValueError):
            c.verify_uwp_xaml(self.machine, data)

    def test_verify_does_not_hang_on_a_fifo_or_follow_a_link(self):
        import signal
        files, classes = self.unpack(archive(self.root / 'a.zip'))
        self.hive(classes)
        data = {'payload_architecture': 'x64', 'files': files, 'classes': classes}
        target = self.machine / c.UWP_XAML_ROOT / 'x64' / 'hostfxr.dll'

        def alarm(signum, frame):
            raise AssertionError('blocked (a FIFO was opened or read)')
        previous = signal.signal(signal.SIGALRM, alarm)
        self.addCleanup(signal.signal, signal.SIGALRM, previous)
        self.addCleanup(signal.alarm, 0)
        signal.alarm(30)
        target.unlink()
        os.mkfifo(target)
        with self.assertRaisesRegex(ValueError, 'missing or changed'):
            c.verify_uwp_xaml(self.machine, data)
        target.unlink()
        outside = self.root / 'outside'
        outside.write_bytes(b'x' * files['hostfxr.dll'][0])
        target.symlink_to(outside)
        with self.assertRaisesRegex(ValueError, 'missing or changed'):
            c.verify_uwp_xaml(self.machine, data)

    def test_plain_text_terms_only_for_this_policy(self):
        text = 'Apache License\n' + 'x' * 600
        data = text.encode()
        digest = hashlib.sha256(data).hexdigest()
        metadata = copy.deepcopy(c.COMPONENTS_METADATA)
        metadata['uwp-xaml'].update(terms_sha256=digest, terms_text_sha256=digest)

        class Response(io.BytesIO):
            url = metadata['uwp-xaml']['terms_url']
            def __enter__(self): return self
            def __exit__(self, *a): return False

        with patch.object(c, 'COMPONENTS_METADATA', metadata), \
                patch.object(c.urllib.request, 'urlopen', lambda *a, **k: Response(data)), \
                patch.object(c.os, 'getuid', lambda: 1000):
            got, _ = c.fetch_vendor_terms('uwp-xaml', self.root / 'terms')
            self.assertEqual(got, text)
            metadata['vcrun2022']['terms_url'] = 'https://example.invalid/terms.txt'
            metadata['vcrun2022'].update(terms_sha256=digest, terms_text_sha256=digest)
            with self.assertRaises(ValueError):
                c.fetch_vendor_terms('vcrun2022', self.root / 'terms2')
            metadata['uwp-xaml']['terms_sha256'] = '0' * 64
            with self.assertRaises(ValueError):
                c.fetch_vendor_terms('uwp-xaml', self.root / 'terms3')

    def test_rollback_removes_unpacked_files_and_keeps_going(self):
        self.unpack(archive(self.root / 'a.zip'))
        calls = []

        class FailingWine:
            def reg(self, *args, **kwargs):
                calls.append(args)
                raise OSError('wine is not available here')

            def import_file(self, path):
                self.reg('import', str(path))

        c.uwp_xaml_rollback(self.machine, 'x64', CLASSES, FailingWine())   # registry cleanup fails, directory still goes
        self.assertTrue(calls and calls[0][0] == 'import')
        self.assertEqual(list((self.machine / c.UWP_XAML_ROOT).iterdir()), [])

    def test_rollback_goes_on_with_the_second_view(self):
        self.unpack(archive(self.root / 'a.zip'))
        calls = []
        Wine = self.fake_wine(calls)
        real_import = Wine.import_file

        def import_file(wine, path):
            if 'Wow6432Node' not in Path(path).read_text(encoding='utf-8'):
                raise c.subprocess.CalledProcessError(1, 'reg.exe')
            real_import(wine, path)
        Wine.import_file = import_file
        c.uwp_xaml_rollback(self.machine, 'x64', CLASSES, Wine())
        deleted, paths = self.deleted_keys(calls)
        self.assertEqual(sorted(deleted), sorted(('Wow6432Node', n) for n in CLASSES))
        self.assertEqual(paths, ['Wow6432Node'])
        self.assertEqual(list((self.machine / c.UWP_XAML_ROOT).iterdir()), [])

    def test_previous_classes_from_receipt(self):
        receipts = self.root / 'receipts'
        receipts.mkdir()
        self.assertEqual(c.uwp_xaml_previous_classes(receipts, 'uwp-xaml'), [])
        (receipts / 'uwp-xaml.json').write_text('{"classes": ["Windows.UI.Xaml.Old"]}')
        self.assertEqual(c.uwp_xaml_previous_classes(receipts, 'uwp-xaml'), ['Windows.UI.Xaml.Old'])
        for bad in ('{"classes": ["Windows.UI.Xaml.A;rm"]}', '{"classes": "x"}', 'not json', '[1]'):
            with self.subTest(receipt=bad):
                (receipts / 'uwp-xaml.json').write_text(bad)
                self.assertEqual(c.uwp_xaml_previous_classes(receipts, 'uwp-xaml'), [])

    def hive_views(self, classes, arches=('x64', 'x86')):
        lines = ['WINE REGISTRY Version 2', ';; All keys relative to \\\\Machine', '']
        for arch in arches:
            view = c.UWP_XAML_VIEWS[arch].replace('\\', '\\\\')
            lines += ['[' + view + '\\\\Wine\\\\Xaml] 1731600000', '#time=1db',
                      '"ComponentPath"="C:\\\\Program Files\\\\WineExplorer\\\\Xaml\\\\' + arch + '"', '']
            for name in classes:
                lines += ['[' + view + '\\\\Microsoft\\\\WindowsRuntime\\\\ActivatableClassId\\\\' + name + '] 1731600000',
                          '#time=1db', '"DllPath"="C:\\\\windows\\\\system32\\\\windows.ui.xaml.dll"', '']
        (self.machine / 'system.reg').write_text('\n'.join(lines) + '\n')

    def test_registry_text_has_each_architectures_view(self):
        text = c.uwp_xaml_registry_text(['x64', 'x86'], CLASSES)
        self.assertEqual(text.count('Windows Registry Editor Version 5.00'), 1)
        self.assertIn('[HKEY_LOCAL_MACHINE\\Software\\Wine\\Xaml]\r\n"ComponentPath"="C:\\\\Program Files\\\\WineExplorer'
                      '\\\\Xaml\\\\x64"', text)
        self.assertIn('[HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Wine\\Xaml]\r\n"ComponentPath"="C:\\\\Program Files'
                      '\\\\WineExplorer\\\\Xaml\\\\x86"', text)
        self.assertIn('[HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Microsoft\\WindowsRuntime\\ActivatableClassId\\'
                      'Windows.UI.Xaml.Application]', text)
        self.assertEqual(text.count('"DllPath"='), 2 * len(CLASSES))
        self.hive_views(CLASSES)
        self.assertTrue(c.uwp_xaml_hive_has(self.machine, 'x86', CLASSES))
        self.hive_views(CLASSES, ('x64',))                       # the 32-bit view empty
        self.assertTrue(c.uwp_xaml_hive_has(self.machine, 'x64', CLASSES))
        self.assertFalse(c.uwp_xaml_hive_has(self.machine, 'x86', CLASSES))

    def test_verify_each_architecture(self):
        files64, classes = c.uwp_xaml_unpack(archive(self.root / 'a.zip'), self.machine, 'x64')
        files86, _ = c.uwp_xaml_unpack(archive(self.root / 'b.zip'), self.machine, 'x86')
        self.hive_views(classes)
        data = {'architectures': ['x64', 'x86'], 'files': {'x64': files64, 'x86': files86}, 'classes': classes}
        c.verify_uwp_xaml(self.machine, data, full=True)
        (self.machine / c.UWP_XAML_ROOT / 'x86' / 'XamlShim.dll').write_bytes(b'DLL')
        with self.assertRaisesRegex(ValueError, 'x86/XamlShim.dll'):
            c.verify_uwp_xaml(self.machine, data)
        (self.machine / c.UWP_XAML_ROOT / 'x86' / 'XamlShim.dll').write_bytes(b'dll')
        self.hive_views(classes, ('x64',))
        with self.assertRaisesRegex(ValueError, 'registration missing: x86'):
            c.verify_uwp_xaml(self.machine, data)

    def test_receipt_files_formats(self):
        old = {'payload_architecture': 'x64', 'files': {'a': [1, 'x']}}
        self.assertEqual(c.uwp_xaml_receipt_files(old), {'x64': {'a': [1, 'x']}})
        new = {'architectures': ['x64', 'x86'], 'files': {'x64': {}, 'x86': {}}}
        self.assertEqual(list(c.uwp_xaml_receipt_files(new)), ['x64', 'x86'])
        for bad in ({'payload_architecture': 'x86', 'files': {}}, {'files': {}},
                    {'architectures': ['x86'], 'files': {'x86': {}}},
                    {'architectures': ['x64', 'x64'], 'files': {'x64': {}}},
                    {'architectures': ['x64', 'arm64'], 'files': {'x64': {}, 'arm64': {}}},
                    {'architectures': ['x64', 'x86'], 'files': {'x64': {}}},
                    {'architectures': ['x64'], 'files': {'x64': []}}, {'architectures': 'x64', 'files': {}}):
            with self.subTest(receipt=bad):
                with self.assertRaises(ValueError):
                    c.uwp_xaml_receipt_files(bad)

    def test_payloads_x64_first_and_checked(self):
        metadata = copy.deepcopy(c.COMPONENTS_METADATA)
        x64 = {'name': 'a-win-x64.zip', 'architecture': 'x64', 'sha256': 'a'}
        x86 = {'name': 'a-win-x86.zip', 'architecture': 'x86', 'sha256': 'b'}
        with patch.object(c, 'COMPONENTS_METADATA', metadata):
            metadata['uwp-xaml']['payloads'] = [x86, x64]
            self.assertEqual([p['architecture'] for p in c.uwp_xaml_payloads('uwp-xaml')], ['x64', 'x86'])
            self.assertEqual(c.uwp_xaml_payload('uwp-xaml', 'x86'), x86)
            metadata['uwp-xaml']['payloads'] = [x64]
            self.assertEqual(c.uwp_xaml_payloads('uwp-xaml'), [x64])
            for bad in ([x86], [x64, x64], [x64, dict(x86, architecture='arm64')], []):
                with self.subTest(payloads=bad):
                    metadata['uwp-xaml']['payloads'] = bad
                    with self.assertRaises(ValueError):
                        c.uwp_xaml_payloads('uwp-xaml')

    @staticmethod
    def fake_wine(calls):
        class FakeWine:
            """MachineWine without Wine: reg.exe calls are recorded, the keys are missing; a key that an import deletes
            is recorded as a deleted one."""
            def reg(self, *args, **kwargs):
                calls.append(args)
                return types.SimpleNamespace(returncode=1, stdout=b'')

            def import_file(self, path):
                calls.append(('import', str(path)))
                for line in Path(path).read_text(encoding='utf-8').splitlines():
                    if line.startswith('[-HKEY_LOCAL_MACHINE\\'):
                        calls.append(('delete', 'HKLM' + line[len('[-HKEY_LOCAL_MACHINE'):-1], 'by import'))

            def require_idle(self):
                pass

            def wait_idle(self):
                pass
        return FakeWine

    @staticmethod
    def deleted_keys(calls):
        """(view, class) of each class key deleted, and the views whose ComponentPath was deleted"""
        def view(key):
            return 'Wow6432Node' if '\\Wow6432Node\\' in key else 'Software'
        classes = [(view(a[1]), a[1].rsplit('\\', 1)[1]) for a in calls
                   if a[0] == 'delete' and 'ActivatableClassId' in a[1]]
        paths = sorted(view(a[1]) for a in calls if a[0] == 'delete' and 'ComponentPath' in a)
        return classes, paths

    def run_install(self, previous, verify_error=None, x86_classes=CLASSES, arches=('x64', 'x86')):
        """install_uwp_xaml over an earlier receipt listing PREVIOUS, with Wine, the downloads and the lock stubbed."""
        receipts = self.machine.parent / 'component-receipts'
        receipts.mkdir(exist_ok=True)
        (receipts / 'uwp-xaml.json').write_text('{"classes": ' + str(previous).replace("'", '"') + '}')
        (receipts / 'uwp-xaml.sha256').write_text('old\n')
        calls = self.calls = []

        def verify(*args, **kwargs):
            if verify_error:
                raise verify_error

        FakeWine = self.fake_wine(calls)
        pins = [p for p in ({'architecture': 'x64', 'sha256': 'p'}, {'architecture': 'x86', 'sha256': 'q'})
                if p['architecture'] in arches]
        payloads = {'x64': archive(self.root / 'new64.zip'), 'x86': archive(self.root / 'new86.zip', classes=x86_classes)}
        self.imported = []
        real_import = FakeWine.import_file

        def import_file(wine, path):
            text = Path(path).read_text(encoding='utf-8')
            if '"DllPath"' in text:
                self.imported.append(text)
            real_import(wine, path)
        FakeWine.import_file = import_file
        with patch.object(c, 'MACHINE', self.machine), patch.object(c, 'CACHE', self.root / 'cache'), \
                patch.object(c, '_machine_maintenance', lambda: contextlib.nullcontext(FakeWine())), \
                patch.object(c, 'license_text', lambda verb: ('terms', 'digest')), \
                patch.object(c, 'is_installed', lambda *a, **k: False), \
                patch.object(c, 'uwp_xaml_payloads', lambda verb: pins), \
                patch.object(c, 'cache_uwp_xaml_payload', lambda verb, cache, arch='x64': payloads[arch]), \
                patch.object(c.subprocess, 'run', lambda *a, **k: None), \
                patch.object(c, 'verify_uwp_xaml', verify):
            if verify_error:
                with self.assertRaises(type(verify_error)):
                    c.install_uwp_xaml('uwp-xaml', 'digest')
            else:
                c.install_uwp_xaml('uwp-xaml', 'digest')
        return receipts, self.deleted_keys(calls)[0]

    @unittest.skipUnless(os.getuid() == 0, 'the cache and receipt checks want root-owned directories')
    def test_upgrade_unregisters_dropped_classes(self):
        receipts, deleted = self.run_install(CLASSES + ['Windows.UI.Xaml.Controls.Old'])
        self.assertEqual(sorted(deleted), [('Software', 'Windows.UI.Xaml.Controls.Old'),
                                           ('Wow6432Node', 'Windows.UI.Xaml.Controls.Old')])
        self.assertEqual(c.uwp_xaml_previous_classes(receipts, 'uwp-xaml'), CLASSES)
        self.assertEqual((receipts / 'uwp-xaml.sha256').read_text(), 'digest\n')
        data = c.json.loads((receipts / 'uwp-xaml.json').read_text())
        self.assertEqual(data['architectures'], ['x64', 'x86'])
        self.assertEqual(data['payload_sha256s'], {'x64': 'p', 'x86': 'q'})
        self.assertEqual(sorted(data['files']), ['x64', 'x86'])
        self.assertEqual(len(self.imported), 1)
        self.assertIn('[HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Wine\\Xaml]', self.imported[0])
        for arch in ('x64', 'x86'):
            self.assertTrue((self.machine / c.UWP_XAML_ROOT / arch / 'XamlShim.dll').is_file())

    @unittest.skipUnless(os.getuid() == 0, 'the cache and receipt checks want root-owned directories')
    def test_failed_upgrade_leaves_nothing_installed(self):
        receipts, deleted = self.run_install(['Windows.UI.Xaml.Controls.Old'], verify_error=ValueError('broken'))
        names = CLASSES + ['Windows.UI.Xaml.Controls.Old']
        self.assertEqual(sorted(deleted), sorted((v, n) for v in ('Software', 'Wow6432Node') for n in names))
        self.assertFalse((receipts / 'uwp-xaml.json').exists())
        self.assertFalse((receipts / 'uwp-xaml.sha256').exists())
        self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x64').exists())
        self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x86').exists())

    @unittest.skipUnless(os.getuid() == 0, 'the cache and receipt checks want root-owned directories')
    def test_architectures_with_other_classes_are_refused(self):
        with self.assertRaisesRegex(ValueError, 'other classes'):
            self.run_install(CLASSES, x86_classes=CLASSES[:1])
        receipts = self.machine.parent / 'component-receipts'
        self.assertFalse((receipts / 'uwp-xaml.json').exists())
        self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x64').exists())
        self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x86').exists())
        self.assertEqual(self.imported, [])

    @unittest.skipUnless(os.getuid() == 0, 'the cache and receipt checks want root-owned directories')
    def test_dropped_architecture_loses_its_view(self):
        old_x86 = self.machine / c.UWP_XAML_ROOT / 'x86'
        old_x86.mkdir(parents=True)
        (old_x86 / 'XamlShim.dll').write_bytes(b'old')
        receipts, deleted = self.run_install(CLASSES, arches=('x64',))
        self.assertEqual(sorted(deleted), [('Wow6432Node', n) for n in CLASSES])
        self.assertEqual(self.deleted_keys(self.calls)[1], ['Wow6432Node'])
        self.assertFalse(old_x86.exists())
        self.assertTrue((self.machine / c.UWP_XAML_ROOT / 'x64' / 'XamlShim.dll').is_file())
        self.assertNotIn('Wow6432Node', self.imported[0])
        self.assertEqual(c.json.loads((receipts / 'uwp-xaml.json').read_text())['architectures'], ['x64'])

    @unittest.skipUnless(os.getuid() == 0, 'the receipt must be root-owned')
    def test_uninstall_with_an_old_format_receipt(self):
        receipts = self.machine.parent / 'component-receipts'
        receipts.mkdir()
        files, classes = self.unpack(archive(self.root / 'old.zip'))
        (receipts / 'uwp-xaml.json').write_text(c.json.dumps(
            {'payload_architecture': 'x64', 'files': files, 'classes': classes}))
        (receipts / 'uwp-xaml.sha256').write_text('old\n')
        calls = []
        with patch.object(c, 'MACHINE', self.machine), \
                patch.object(c, '_machine_maintenance', lambda: contextlib.nullcontext(self.fake_wine(calls)())):
            c.uninstall('uwp-xaml')
        deleted, paths = self.deleted_keys(calls)
        self.assertEqual(sorted(deleted), sorted((v, n) for v in ('Software', 'Wow6432Node') for n in CLASSES))
        self.assertEqual(paths, ['Software', 'Wow6432Node'])
        self.assertFalse((self.machine / c.UWP_XAML_ROOT / 'x64').exists())
        self.assertFalse((receipts / 'uwp-xaml.json').exists())
        self.assertFalse((receipts / 'uwp-xaml.sha256').exists())

    def test_xaml_key_with_values_or_subkeys_stays(self):
        for view in c.UWP_XAML_VIEWS.values():
            key = 'HKEY_LOCAL_MACHINE\\' + view + '\\Wine\\Xaml'
            outputs = {'empty': ('\r\n' + key + '\r\n\r\n', True),
                       'value': ('\r\n' + key + '\r\n    Other    REG_SZ    x\r\n\r\n', False),
                       'subkey': ('\r\n' + key + '\r\n\r\n' + key + '\\Sub\r\n', False),
                       'short root': ('\r\n' + key + '\r\n\r\nHKLM\\' + view.upper() + '\\WINE\\XAML\\Sub\r\n', False),
                       'sibling': ('\r\n' + key + '\r\n\r\n' + key + 'Other\r\n', True)}
            for name, (output, empty) in outputs.items():
                with self.subTest(view=view, case=name):
                    self.assertEqual(c.uwp_xaml_key_is_empty(output, view), empty)
            calls = []

            class Wine:
                def reg(self, *args):
                    calls.append(args)
                    stdout = outputs['subkey'][0] if args[0] == 'query' else ''
                    return types.SimpleNamespace(returncode=0, stdout=stdout.encode())

                def import_file(self, path):
                    pass
            c.uwp_xaml_unregister_view(Wine(), view, CLASSES[:1])
            self.assertNotIn(('delete', 'HKLM\\' + view + '\\Wine\\Xaml', '/f'), calls)

    def test_the_seven_names_and_no_other(self):
        self.assertEqual(sorted(c.UWP_XAML_OTHER_CLASSES), SEVEN)
        self.assertTrue(c.uwp_xaml_classes_valid(CLASSES + SEVEN))
        for name in REFUSED:
            with self.subTest(name=name):
                self.assertFalse(c.uwp_xaml_classes_valid(CLASSES + [name]))
        for wrong in (None, 'Windows.UI.Xaml.Application', {'Windows.UI.Xaml.Application': 1}, tuple(CLASSES)):
            self.assertFalse(c.uwp_xaml_classes_valid(wrong))

    def test_install_registers_the_seven_and_uninstall_removes_them(self):
        everything = CLASSES + SEVEN
        files, classes = self.unpack(archive(self.root / 'a.zip', classes=everything))
        self.assertEqual(classes, everything)
        text = c.uwp_xaml_registry_text(['x64', 'x86'], classes)
        for view in ('Software', 'Software\\Wow6432Node'):
            for name in SEVEN:
                self.assertEqual(text.count('[HKEY_LOCAL_MACHINE\\' + view + '\\Microsoft\\WindowsRuntime\\ActivatableClassId\\' +
                                            name + ']'), 1)
        self.hive(everything)
        data = {'payload_architecture': 'x64', 'files': files, 'classes': classes}
        c.verify_uwp_xaml(self.machine, data, full=True)
        self.hive(everything[:-1])                               # one of the seven is not registered
        with self.assertRaisesRegex(ValueError, 'registration missing'):
            c.verify_uwp_xaml(self.machine, data)
        calls = []
        c.uwp_xaml_unregister(self.fake_wine(calls)(), classes)
        deleted, _ = self.deleted_keys(calls)
        self.assertEqual(sorted(deleted), sorted((v, n) for v in ('Software', 'Wow6432Node') for n in everything))

    def test_all_class_keys_go_in_one_import(self):
        many = ['Windows.UI.Xaml.Controls.C%d' % n for n in range(300)]
        calls = []
        c.uwp_xaml_unregister(self.fake_wine(calls)(), many)
        self.assertEqual(len(self.deleted_keys(calls)[0]), 600)
        self.assertEqual(len([a for a in calls if a[0] == 'import']), 2)                      # one for each view
        self.assertEqual([a for a in calls if a[0] == 'delete' and 'ActivatableClassId' in a[1] and a[2] == '/f'], [])
        self.assertLess(len([a for a in calls if 'by import' not in a]), 10)                  # programs started
        for path in (a[1] for a in calls if a[0] == 'import'):
            self.assertFalse(os.path.exists(path))
        calls.clear()
        c.uwp_xaml_unregister_classes(self.fake_wine(calls)(), [])
        self.assertEqual(calls, [])

    def test_a_failed_import_stops_the_removal_and_keeps_the_receipt(self):
        receipts = self.machine.parent / 'component-receipts'
        receipts.mkdir()
        files, classes = self.unpack(archive(self.root / 'a.zip'))
        (receipts / 'uwp-xaml.json').write_text(c.json.dumps({'payload_architecture': 'x64', 'files': files, 'classes': classes}))
        Wine = self.fake_wine([])

        def import_file(wine, path):
            raise c.subprocess.CalledProcessError(1, 'reg.exe')
        Wine.import_file = import_file
        with patch.object(c, 'MACHINE', self.machine), patch.object(c.os, 'getuid', lambda: 0), \
                patch.object(c, '_machine_maintenance', lambda: contextlib.nullcontext(Wine())):
            with self.assertRaises((c.subprocess.CalledProcessError, ValueError) if os.geteuid() else c.subprocess.CalledProcessError):
                c.uninstall('uwp-xaml')
        self.assertTrue((receipts / 'uwp-xaml.json').is_file())
        self.assertTrue((self.machine / c.UWP_XAML_ROOT / 'x64' / 'XamlShim.dll').is_file())

    def test_another_name_stops_the_installation_and_the_verification(self):
        for name in REFUSED[:5]:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'invalid class list'):
                self.unpack(archive(self.root / 'o.zip', classes=CLASSES + SEVEN + [name]))
        self.assertFalse((self.machine / 'drive_c/Program Files/WineExplorer/Xaml/x64').exists())
        files, classes = self.unpack(archive(self.root / 'a.zip'))
        for name in REFUSED:
            with self.subTest(receipt=name), self.assertRaisesRegex(ValueError, 'Malformed'):
                c.verify_uwp_xaml(self.machine, {'payload_architecture': 'x64', 'files': files, 'classes': classes + [name]})

    @unittest.skipUnless(os.getuid() == 0, 'the cache and receipt checks want root-owned directories')
    def test_upgrade_from_and_to_the_seven(self):
        receipts, deleted = self.run_install(CLASSES + SEVEN)    # the new version no longer serves them
        self.assertEqual(sorted(deleted), sorted((v, n) for v in ('Software', 'Wow6432Node') for n in SEVEN))
        self.assertEqual(c.uwp_xaml_previous_classes(receipts, 'uwp-xaml'), CLASSES)

    def test_no_winetricks_recipe(self):
        c.validate_recipe_files('uwp-xaml', self.root / 'no-winetricks')
        self.assertEqual(c.uwp_xaml_payload('uwp-xaml')['architecture'], 'x64')
        self.assertEqual(c.uwp_xaml_payloads('uwp-xaml')[0]['architecture'], 'x64')
        self.assertIn('uwp-xaml', c.COMPONENTS)


if __name__ == '__main__':
    unittest.main()
