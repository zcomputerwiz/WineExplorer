#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# applets-check.sh: exercises P2 Control Panel applets (desk.cpl, main.cpl, mmsys.cpl, sysdm.cpl)
# through rundll32 shell32.dll,Control_RunDLL using the console helper scripts/applets-check.c.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/applets-out}
export WINEPREFIX=${WINEPREFIX:-/root/applets-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT/applets-check.exe"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY

x86_64-w64-mingw32-gcc -O2 -Wall -o "$OUT/applets-check.exe" "$SELF_DIR/applets-check.c" \
    -lcomctl32 -luser32 -ladvapi32 -lshell32 || { echo "FAIL compile applets-check.c"; exit 1; }

cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")

./wine wineboot -i >/dev/null 2>&1; timeout 60 ./server/wineserver -w
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1

timeout 300 ./wine "$OUT/applets-check.exe"
RC=$?
if [ "$RC" = 0 ]; then
    echo "PASS applets-check"
    exit 0
fi
echo "FAIL applets-check"
exit 1
