#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# desk-pages.sh: "control desk.cpl" opens the page that a number or a name after it stands for, as measured on XP (BINT-190).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/deskpages-out}
export WINEPREFIX=${WINEPREFIX:-/root/deskpages-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display"
x86_64-w64-mingw32-gcc -municode -O2 -o "$OUT/page.exe" "$SELF_DIR/../sheet-page-probe.c" || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1024x768x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
bad=0
# 1 is Screen Saver on XP, a page that ours does not have
while read -r arg want; do
    (timeout 60 ./wine control.exe "$arg" >/dev/null 2>&1 &)
    got=$(timeout 60 ./wine "Z:$OUT/page.exe" 2>/dev/null | tr -d '\r')
    [ "$got" = "$want" ] && echo "PASS $arg: $got" || { echo "FAIL $arg: ${got:-no page}, not $want"; bad=1; }
done <<'X'
desk.cpl Themes
desk.cpl,,0 Desktop
desk.cpl,,1 Themes
desk.cpl,,2 Appearance
desk.cpl,,3 Settings
desk.cpl,,4 Settings
desk.cpl,,5 Themes
desk.cpl,,-1 Themes
desk.cpl,@Themes Themes
desk.cpl,,@Appearance Appearance
X
[ $bad = 0 ] && { echo "PASS desk-pages"; exit 0; }
echo "FAIL desk-pages"; exit 1
