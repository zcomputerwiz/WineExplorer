#!/bin/bash
# Copyright 2026 WineExplorer contributors
# SPDX-License-Identifier: GPL-2.0-or-later
# step 3: the inheritance walk for files without an attribute (Linux-made), and a forged attribute
set -u
B=${B:-/root/sandbox/build/wow64}   # a WoW64 build tree
P=$(cd "$(dirname "$0")" && pwd)
export WINEPREFIX=/root/sbx-walk-prefix WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" DISPLAY=
x86_64-w64-mingw32-gcc -municode -O1 -o /root/sbx-walkprobe.exe $P/walkprobe.c -ladvapi32 || exit 1
rm -rf $WINEPREFIX
timeout 300 $B/wine wineboot -u >/dev/null 2>&1
D=$WINEPREFIX/drive_c/walk
run() { timeout 60 $B/wine /root/sbx-walkprobe.exe "$@" 2>&1 | tr -d '\r'; }
run setup 'C:\walk'
mkdir "$D/sub"; echo x > "$D/sub/linux.txt"; echo x > "$D/linux.txt"
echo "mode $(stat -c %a "$D/linux.txt")"
printf "linux file in the folder: "; run check 'C:\walk\linux.txt'
printf "linux file two levels down: "; run check 'C:\walk\sub\linux.txt'
echo x > "$D/forged.txt"; python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.WINESD", bytes(80))' "$D/forged.txt"
printf "forged attribute: "; run check 'C:\walk\forged.txt'
echo x > "$D/two.txt"; ln "$D/two.txt" "$D/two-link.txt"
printf "two links: "; run check 'C:\walk\two.txt'
echo x > /root/outside.txt; chmod 644 /root/outside.txt
printf "control, outside the folder: "; run check 'Z:\root\outside.txt'
timeout 30 $B/server/wineserver -k; rm -rf $WINEPREFIX /root/outside.txt
echo WALK-DONE
