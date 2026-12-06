#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The uwp-xaml component's state on an installed image, through the setup backend's own checks (the uwpxaml phase of
installer/tests/safe-mode.sh). Runs as root in the guest; reads only, prints one line.

  uwpxaml-check.py digest    the accepted digest of the prepared terms (what the setup front end passes to --install)
  uwpxaml-check.py source    before the install: where the payload will come from, against the backend's pin:
                             "source=cache file=NAME sha256=X pin=Y match=yes|no" for the pinned name in the
                             component cache, "source=download pin=Y stale=NAME,..." when it is not there (stale lists
                             other zips in the cache: a cache left behind by a pin change, which the backend ignores)
  uwpxaml-check.py state     "installed=yes|no receipt=yes|no dir=yes|no path=yes|no classes=N/M files=N reason=..."
                             (classes: registered to windows.ui.xaml.dll / listed by the receipt, or by the list saved
                             at the last state with a receipt, so that an uninstall can be checked class by class)
"""
import importlib.machinery
import importlib.util
import sys
from pathlib import Path

BACKEND = '/usr/local/bin/wex-components'
VERB = 'uwp-xaml'
SAVED = Path('/var/tmp/wex-test-uwpxaml-classes.txt')


def backend():
    loader = importlib.machinery.SourceFileLoader('wex_components', BACKEND)
    spec = importlib.util.spec_from_loader('wex_components', loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


def state(m):
    machine = m.MACHINE
    receipt_file = machine.parent / 'component-receipts' / (VERB + '.json')
    receipt = None
    if receipt_file.is_file():
        receipt = m.json.loads(receipt_file.read_text(encoding='utf-8'))
    reason = '-'
    try:
        installed = m.is_installed(VERB, machine=machine)
    except Exception as error:   # the backend's own verification says why
        installed, reason = False, str(error).replace(' ', '_')
    if receipt and isinstance(receipt.get('classes'), list):
        classes = receipt['classes']
        SAVED.write_text('\n'.join(classes) + '\n', encoding='utf-8')
    elif SAVED.is_file():
        classes = [line for line in SAVED.read_text(encoding='utf-8').splitlines() if line]
    else:
        classes = []
    keys = m.read_machine_hive(machine)
    double = lambda s: s.replace('\\', '\\\\')
    dll = '"DllPath"="' + double(m.UWP_XAML_DLL) + '"'
    registered = sum(dll in keys.get(double('Software\\Microsoft\\WindowsRuntime\\ActivatableClassId\\' + name), [])
                     for name in classes)
    path = any(line.startswith('"ComponentPath"=') for line in keys.get(double('Software\\Wine\\Xaml'), []))
    directory = (machine / m.UWP_XAML_ROOT / 'x64').is_dir()
    files = len(receipt.get('files', {})) if receipt else 0
    yn = lambda value: 'yes' if value else 'no'
    print(f'installed={yn(installed)} receipt={yn(receipt)} dir={yn(directory)} path={yn(path)} '
          f'classes={registered}/{len(classes)} files={files} reason={reason}')


def source(m):
    payload = m.uwp_xaml_payload(VERB)
    cache = m.CACHE / VERB
    target = cache / payload['name']
    if target.is_file():
        digest = m.file_sha256(target)
        match = digest == payload['sha256'] and target.stat().st_size == payload['size']
        print(f'source=cache file={target.name} sha256={digest} pin={payload["sha256"]} match={"yes" if match else "no"}')
        return
    others = sorted(p.name for p in cache.glob('*.zip')) if cache.is_dir() else []
    print(f'source=download pin={payload["sha256"]} stale={",".join(others) or "-"}')


def main():
    if len(sys.argv) != 2 or sys.argv[1] not in ('digest', 'source', 'state'):
        sys.exit(__doc__)
    m = backend()
    if sys.argv[1] == 'digest':
        print('digest=' + m.license_text(VERB)[1])
    elif sys.argv[1] == 'source':
        source(m)
    else:
        state(m)


if __name__ == '__main__':
    main()
