# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
import sys, zipfile
z = zipfile.ZipFile('D:/WSL/wex-iso/component-cache/uwp-xaml/xamlshim-0.3.16-win-x86.zip')
for n in z.namelist():
    if n.endswith(('icudt77.dll', 'icuuc77.dll')):
        open(sys.argv[1] + '/' + n.split('/')[-1], 'wb').write(z.read(n))
        print(n)
