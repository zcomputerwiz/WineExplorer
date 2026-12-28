#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-max-caption.sh: the title bar of a maximized window with our styles, Luna and Aero, at 96 and 144 DPI: the same from the
# left to the right, without corners (BINT-132). No VM, no shell, less than a minute.
# W: the Wine build under test. THEMES: the folder with luna-open and aero-open (default: this repository's). BITS=32: a 32-bit
# program. OUT, WINEPREFIX (made new, removed at the end). *.bmp are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/maxcaption-out}
export WINEPREFIX=${WINEPREFIX:-/root/maxcaption-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
THEMES=${THEMES:-$SELF_DIR/../../src/resources/themes}
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb python3 rsvg-convert $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.txt "${OUT:?}"/*.bmp
$CC -O2 -municode -o "$OUT/rows.exe" "$SELF_DIR/../caption-row-probe.c" -lgdi32 -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
[ -s "$OUT/display" ] || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
key='HKCU\Software\Microsoft\Windows\CurrentVersion\ThemeManager'
bad=0
for t in luna:Luna aero:Aero; do
    IFS=: read -r src name <<<"$t"
    dir=$WINEPREFIX/drive_c/styles/$name; mkdir -p "$dir"
    python3 "$SELF_DIR/../build_msstyles.py" "$THEMES/$src-open" "$dir/$name.msstyles" >"$OUT/build-$src.log" 2>&1 ||
        { echo "FAIL the $name style does not build"; exit 1; }
    for v in "ThemeActive 1" "DllName C:\\styles\\$name\\$name.msstyles" "ColorName NormalColor" "SizeName NormalSize"; do
        lab_step "reg-$src-${v%% *}" ./wine reg add "$key" /v "${v%% *}" /t REG_SZ /d "${v#* }" /f
    done
    for dpi in 96 144; do
        lab_step "reg-dpi-$dpi" ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $dpi /f
        timeout 30 ./server/wineserver -w
        s=$SECONDS
        WINEDEBUG=err+all,fixme-all timeout 60 ./wine "$OUT/rows.exe" "Z:$OUT/$src-$dpi.log" "Z:$OUT/$src-$dpi.bmp" "Z:$OUT/$src-$dpi-tool.bmp" >"$OUT/$src-$dpi.said" 2>&1
        rc=$?
        tr -d '\r' <"$OUT/$src-$dpi.log" >"$OUT/$src-$dpi.txt"
        if [ "$(tail -1 "$OUT/$src-$dpi.txt")" = PASS ]; then echo "PASS $name, $dpi DPI"; else echo "FAIL $name, $dpi DPI (rows.exe ended with $rc after $((SECONDS - s)) s: $(tail -1 "$OUT/$src-$dpi.said" | cut -c1-160))"; bad=1; fi
        sed 's/^/    /;$d' "$OUT/$src-$dpi.txt"
    done
done
[ $bad = 0 ] && echo PASS || { echo "FAIL (logs in $OUT)"; exit 1; }
