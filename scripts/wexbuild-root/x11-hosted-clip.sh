#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-hosted-clip.sh: a frame does not draw over the Linux program inside when the theme changes the size of its border (BINT-189).
# Eight xterms in plain black go through Luna and Classic; any other colour inside is the frame's. The X server is held up again and
# again meanwhile, as by a slow graphics driver: only then it has requests of both connections waiting, Wine's and the window
# manager's, and takes them in another order in about one change of two. X11 session, no VM.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). ROUNDS (6), STUTTER (0.05 s; empty: a quick server).
# The last line is PASS or FAIL. Four minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/hostedclip-out}
export WINEPREFIX=${WINEPREFIX:-/root/hostedclip-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
STUTTER=${STUTTER-0.05}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc python3 rsvg-convert Xvfb import xterm
python3 -c 'import PIL' 2>/dev/null || { echo "refusing to run: python3 has no PIL"; exit 2; }
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
build_pe wex-winctl
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SPID=; STID=; PIDS=()
finish() {
    [ "$STID" ] && kill $STID; sleep 0.2; [ "$SPID" ] && kill -CONT $SPID
    kill "${PIDS[@]}" 2>/dev/null; ./server/wineserver -k; [ "$SPID" ] && kill $SPID; rm -rf "${WINEPREFIX:?}"
}
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
Xvfb -displayfd 3 -screen 0 1280x800x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
SPID=$!
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
mkdir -p "$dir/Luna"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/luna-open" "$dir/Luna/Luna.msstyles" >"$OUT/build-luna.log" 2>&1 || { echo "FAIL the Luna style does not build"; exit 1; }
cp "$themes/Luna.theme" "$themes/Classic.theme" "$dir/"
(timeout 1200 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
ctl() { timeout 30 ./wine "Z:$TOOLS/wex-winctl.exe" "$@" 2>/dev/null | tr -d '\r'; }
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 9; }
theme Luna
for n in 0 1 2 3 4 5 6 7; do
    xterm -T zz-$n -geometry 40x10+$((20+n%4*310))+$((20+n/4*220)) -bg black -fg black -cr black -e sleep 1500 2>/dev/null & PIDS+=($!)
done
for n in 0 1 2 3 4 5 6 7; do till 40 "ctl zz-$n state | grep normal >/dev/null" || { echo "FAIL xterm $n has no frame"; exit 1; }; done
sleep 2
look() {
    local n; import -window root "$OUT/look.png"
    for n in 0 1 2 3 4 5 6 7; do echo "$n $(ctl zz-$n state | head -1 | sed 's/.*client //; s/ [a-z]*$//')"; done >"$OUT/rects"
    if python3 - "$OUT/look.png" "$OUT/rects" >"$OUT/look.txt" <<'P'
import sys
from PIL import Image
image, bad, seen, sizes = Image.open(sys.argv[1]).convert('RGB'), 0, 0, set()
for line in open(sys.argv[2]):
    n, left, top, right, bottom = map(int, line.split())
    seen += 1
    sizes.add(top)
    other = [(x - left, y - top) for x in range(left, right) for y in range(top, bottom) if image.getpixel((x, y)) != (0, 0, 0)]
    if not other: continue
    bad += 1
    xs, ys = [p[0] for p in other], [p[1] for p in other]
    print('xterm %d: columns %d to %d, rows %d to %d, %s;' % (n, min(xs), max(xs), min(ys), max(ys), image.getpixel((left + xs[0], top + ys[0]))), end=' ')
print('client areas from row', min(sizes) if sizes else 'none', end='')
sys.exit(bad != 0 or seen != 8)
P
    then ok "$1: nothing is drawn over the eight xterms ($(cat "$OUT/look.txt"))"
    else bad "$1: $(cat "$OUT/look.txt")"; cp "$OUT/look.png" "$OUT/bad-${1// /-}.png"; fi
}
look "at first"; at_first=$(cat "$OUT/look.txt")
if [ "$STUTTER" ]; then (while kill -STOP $SPID; do sleep "$STUTTER"; kill -CONT $SPID; sleep 0.01; done) & STID=$!; fi
for r in $(seq "${ROUNDS:-6}"); do
    theme Classic; look "Classic $r"
    [ "$r" != 1 ] || [ "$(cat "$OUT/look.txt")" != "$at_first" ] && : || bad "the theme does not change: the test says nothing"
    theme Luna; look "Luna $r"
done
[ $RC = 0 ] && echo "PASS x11-hosted-clip" || echo "FAIL x11-hosted-clip"
exit $RC
