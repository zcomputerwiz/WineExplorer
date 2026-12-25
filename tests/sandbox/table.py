# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""table.py FILE [WIDTH]: the outputs of containment64.exe and containment32.exe as one table, action by variant; says where runs or widths differ.
FILE holds sections "=== 64 bit, run 1 ..."."""
import collections
import re
import sys
runs, name = collections.OrderedDict(), None
for l in open(sys.argv[1], encoding='utf-8-sig', errors='replace'):
    l = l.rstrip('\r\n')
    m = re.match(r'=== (\d+) bit, run (\d)', l)
    if m:
        name = (m.group(1), m.group(2))
        runs[name] = collections.OrderedDict()
        print(l)
    elif name and re.match(r'[a-hw]  ', l):
        v, action, value = l[0], l[3:37].strip(), l[38:].strip()
        runs[name].setdefault(action, collections.OrderedDict())[v] = value
    elif l.startswith('stderr') or 'FAILED' in l or 'left' in l:
        print('   ' + l)
short = lambda x: x.replace('no, error ', '').replace('no, status ', '')
want = sys.argv[2] if len(sys.argv) > 2 else '64'
first = runs[(want, '1')]
order = [v for v in 'abghcwdef' if any(v in d for d in first.values())]
print('%-36s' % 'action' + ''.join('%-10s' % v for v in order))
for action, d in first.items():
    print('%-36s' % action + ''.join('%-10s' % short(d.get(v, '-'))[:9] for v in order))
print('== differences to run 1 of %s bit' % want)
for n, r in runs.items():
    for action in list(first) + [a for a in r if a not in first]:
        for v in order:
            x, y = first.get(action, {}).get(v), r.get(action, {}).get(v)
            if x != y:
                print('   %s bit run %s, %s, %s: %s instead of %s' % (n[0], n[1], v, action, y, x))
