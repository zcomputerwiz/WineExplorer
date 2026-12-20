# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""lab: the uwp-xaml install steps of wex-components.py against a real Wine prefix (standing in for the machine root):
unpack the release zip, reg import the generated registry text with that Wine, read the hive back, verify.
usage: e2e-component.py COMPONENTS_PY ZIP PREFIX WINE"""
import importlib.util, os, subprocess, sys, tempfile
from pathlib import Path

spec = importlib.util.spec_from_file_location('components', sys.argv[1])
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)
zip_path, machine, wine = Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4]
c.UWP_XAML_OWNER = os.getuid()
c.machine_group_gid = lambda: machine.stat().st_gid
for d in (machine / 'drive_c/Program Files',):
    os.chmod(d, 0o755)
files, classes = c.uwp_xaml_unpack(zip_path, machine, 'x64')
print(f'unpacked {len(files)} files, {len(classes)} classes')
print('hive before import:', c.uwp_xaml_hive_has(machine, 'x64', classes))
with tempfile.NamedTemporaryFile('w', encoding='utf-8', newline='', suffix='.reg', delete=False) as out:
    out.write(c.uwp_xaml_registry_text('x64', classes))
env = dict(os.environ, WINEPREFIX=str(machine), WINEDEBUG='-all')
r = subprocess.run([wine, 'reg.exe', 'import', out.name], env=env, capture_output=True)
print('reg import', r.returncode, r.stderr.decode(errors='replace')[-300:])
subprocess.run([os.path.join(os.path.dirname(wine), 'server/wineserver'), '-w'], env=env)
print('hive after import:', c.uwp_xaml_hive_has(machine, 'x64', classes))
c.verify_uwp_xaml(machine, {'payload_architecture': 'x64', 'files': files, 'classes': classes}, full=True)
print('verify full: ok')
