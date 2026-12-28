#!/bin/bash
# Copyright 2026 WineExplorer contributors
# SPDX-License-Identifier: GPL-2.0-or-later
# step 3 known folders: labels after wineboot, and the link/junction attacks at the next logon
set -u
B=${B:-/root/sandbox/build/wow64}   # a WoW64 build tree
export WINEPREFIX=/root/sbx-kf-prefix WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" DISPLAY=
rm -rf $WINEPREFIX /root/sbx-kf-target
timeout 300 $B/wine wineboot -u >/dev/null 2>&1; echo "wineboot exit $?"
U=$WINEPREFIX/drive_c/users/root
A=$U/AppData
has() { python3 -c 'import os,sys
try: print(sys.argv[1], "WINESD", len(os.getxattr(sys.argv[1], "user.WINESD")))
except OSError as e: print(sys.argv[1], "none", e.errno)' "$1"; }
for d in "$A/LocalLow" "$A/Local/Temp/Low" "$A/Local/Microsoft/Windows/INetCache/Low" "$A/Local/Temp" "$U/Documents"; do has "$d"; done
echo "== attacks"
mkdir -p /root/sbx-kf-target && rm -rf "$A/LocalLow" && ln -s /root/sbx-kf-target "$A/LocalLow"
mkdir -p "$A/Local/Packages/pkgj/AC" "$A/Local/Packages/pkgl/AC"
timeout 60 $B/wine cmd /c mklink /J 'C:\users\root\AppData\Local\Packages\pkgj\AC\Temp' 'C:\users\root\Documents' 2>&1 | tr -d '\r' | tail -1
ls -la "$A/Local/Packages/pkgj/AC/" | tail -n +2
ln -s "$U/Documents" "$A/Local/Packages/pkgl/AC/Temp"
docs_before=$(getfattr -d -m - "$U/Documents" 2>/dev/null | md5sum)
timeout 120 $B/wine wineboot >/dev/null 2>&1; echo "second wineboot exit $?"
has /root/sbx-kf-target
has "$U/Documents"
[ "$docs_before" = "$(getfattr -d -m - "$U/Documents" 2>/dev/null | md5sum)" ] && echo "Documents attributes unchanged" || echo "Documents attributes CHANGED"
has "$A/Local/Packages/pkgj/AC"; has "$A/Local/Packages/pkgl/AC"
ls -la "$A/Local/Packages/pkgj/AC/" | tail -n +2
timeout 30 $B/server/wineserver -k; rm -rf $WINEPREFIX /root/sbx-kf-target
echo KF-DONE
