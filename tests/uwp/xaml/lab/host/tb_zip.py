# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
import os, sys, zipfile
src, base, out = sys.argv[1:4]
names = zipfile.ZipFile(base).namelist()
top = names[0].split('/')[0] + '/' if all(n.startswith(names[0].split('/')[0] + '/') for n in names) else ''
have = {n[len(top):] for n in names}
new = set()
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for b, _, fs in os.walk(src):
        for f in sorted(fs):
            full = os.path.join(b, f); rel = os.path.relpath(full, src).replace(os.sep, '/')
            if rel.endswith('.pdb'): continue
            new.add(rel); z.write(full, top + rel)
    old = zipfile.ZipFile(base)
    for n in sorted(have - new):
        if n and not n.endswith('/') and n.endswith('.txt'): z.writestr(top + n, old.read(top + n)); new.add(n)
print('top', repr(top), 'files', len(new), 'only new', sorted(new - have)[:10], 'missing', sorted(n for n in have - new if not n.endswith('/'))[:10])
