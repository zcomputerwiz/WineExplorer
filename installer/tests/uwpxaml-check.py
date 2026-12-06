#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The uwp-xaml component's state on an installed image, through the setup backend's own checks (the uwpxaml phase of
installer/tests/safe-mode.sh). Runs as root in the guest; reads only, prints one line.

  uwpxaml-check.py digest    the accepted digest of the prepared terms (what the setup front end passes to --install)
  uwpxaml-check.py source    before the install: where the payloads (one per architecture, x64 first) will come from,
                             against the backend's pins: "source=cache file=NAME,... match=yes|no" when every pinned
                             name is in the component cache (match: each one's size and SHA-256 are its pin's),
                             "source=download pins=N stale=NAME,..." when none is (stale lists other zips in the cache:
                             a cache left behind by a pin change, which the backend ignores), "source=mixed cached=NAME,..."
                             when only some are
  uwpxaml-check.py state     "installed=yes|no receipt=yes|no dir=yes|no|partial path=yes|no|partial classes=N/M files=N
                             arches=x64,x86 reason=..." for the pinned architectures: dir, their directories; path, their
                             views' ComponentPath; classes, the (class, view) pairs registered to windows.ui.xaml.dll / the
                             classes listed by the receipt (or by the list saved at the last state with a receipt, so that
                             an uninstall can be checked class by class) times the views; files, over all architectures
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
    arches = [p['architecture'] for p in m.uwp_xaml_payloads(VERB)]
    views = [m.UWP_XAML_VIEWS[a] for a in arches]
    registered = sum(dll in keys.get(double(view + '\\Microsoft\\WindowsRuntime\\ActivatableClassId\\' + name), [])
                     for view in views for name in classes)
    paths = [any(line.startswith('"ComponentPath"=') for line in keys.get(double(view + '\\Wine\\Xaml'), []))
             for view in views]
    directories = [(machine / m.UWP_XAML_ROOT / a).is_dir() for a in arches]
    files = 0
    if receipt:
        try:
            files = sum(len(f) for f in m.uwp_xaml_receipt_files(receipt).values())
        except ValueError:
            files = -1
    yn = lambda value: 'yes' if value else 'no'
    some = lambda values: 'yes' if all(values) else 'partial' if any(values) else 'no'
    print(f'installed={yn(installed)} receipt={yn(receipt)} dir={some(directories)} path={some(paths)} '
          f'classes={registered}/{len(classes) * len(views)} files={files} arches={",".join(arches)} reason={reason}')


def source(m):
    payloads = m.uwp_xaml_payloads(VERB)
    cache = m.CACHE / VERB
    cached = [p for p in payloads if (cache / p['name']).is_file()]
    if cached and len(cached) == len(payloads):
        match = all(m.file_sha256(cache / p['name']) == p['sha256'] and (cache / p['name']).stat().st_size == p['size']
                    for p in payloads)
        print(f'source=cache file={",".join(p["name"] for p in payloads)} match={"yes" if match else "no"}')
    elif cached:
        print(f'source=mixed cached={",".join(p["name"] for p in cached)} pins={len(payloads)}')
    else:
        others = sorted(p.name for p in cache.glob('*.zip')) if cache.is_dir() else []
        print(f'source=download pins={len(payloads)} stale={",".join(others) or "-"}')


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
