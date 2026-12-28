#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# copy-skip.sh: files and folders are copied and moved to where some are already, each answer to "replace it?" is given, and the
# operation is undone (BINT-177, BINT-184), 64 and 32 bit, without a VM. "No" leaves one file out, "Cancel" stops; undo takes
# back only what was copied, also from a folder that was there. In the lines: s and d are source and target, then the
# files a, b, c, z: n(ew), o(ld) or - (none); "asked" has the buttons of each question (y, a = Yes to all, n, c).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/copyskip-out}
export WINEPREFIX=${WINEPREFIX:-/root/copyskip-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display"
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -municode -O2 -o "$OUT/probe-$a.exe" "$SELF_DIR/../copy-skip-probe.c" -lole32 -lshell32 -luuid -luser32 || exit 2
done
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
cat >"$OUT/expected.txt" <<'X'
copy no: ret 0 aborted 0 asked yanc/ s:nnn- d:nono undo asked yn/ s:nnn- d:-o-o
move no: ret 0 aborted 0 asked yanc/ s:-n-- d:nono undo asked  s:nnn- d:-o-o
copy cancel: ret 0x4c7 aborted 1 asked yanc/ s:nnn- d:no-o
copy closed: ret 0x4c7 aborted 1 asked yanc/ s:nnn- d:no-o
copy yes: ret 0 aborted 0 asked yanc/ s:nnn- d:nnno
one no: ret 0 aborted 0 asked yn/ s:nnn- d:-o-o
one move no: ret 0 aborted 0 asked yn/ s:nnn- d:-o-o
one closed: ret 0x4c7 aborted 1 asked yn/ s:nnn- d:-o-o
folder no: ret 0 aborted 0 asked yanc/ s:nnn- d:-o-o
folder yes no: ret 0 aborted 0 asked yanc/yanc/ s:nnn- d:nono undo asked yn/ s:nnn- d:-o-o
folder yes yes: ret 0 aborted 0 asked yanc/yanc/ s:nnn- d:nnno undo asked yn/ s:nnn- d:---o
folder yes cancel: ret 0x4c7 aborted 1 asked yanc/yanc/ s:nnn- d:no-o
folder move yes no: ret 0 aborted 0 asked yanc/yanc/ s:-n-- d:nono undo asked  s:nnn- d:-o-o
new folder: ret 0 aborted 0 asked  s:nnn- d:nnn- undo asked yn/ s:nnn- gone:----
new folder move: ret 0 aborted 0 asked  gone:---- d:nnn- undo asked  s:nnn- gone:----
X
bad=0
for a in x86_64 i686; do
    timeout 120 ./wine "Z:$OUT/probe-$a.exe" 2>/dev/null | tr -d '\r' >"$OUT/got-$a.txt"
    while IFS= read -r line; do
        got=$(grep "^${line%%:*}:" "$OUT/got-$a.txt")
        [ "$got" = "$line" ] && echo "PASS $a $line" || { echo "FAIL $a $got"; echo "     expected ${line#*: }"; bad=1; }
    done <"$OUT/expected.txt"
done
[ $bad = 0 ] && { echo "PASS copy-skip"; exit 0; }
echo "FAIL copy-skip"; exit 1
