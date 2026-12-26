#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-clip-gone.sh: a program that lets the cursor go on a desktop whose manager has gone (B278) neither ends with an X error
# nor hides a window: the X server gives the ids of the manager's windows to the next program, the clip window's too.
# scripts/x11-clip-gone-probe.c in 64 and 32 bit; no broker, no VM. With the manager there, the clip window works as before.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is "PASS x11 clip-gone" or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11clip-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11clip-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb xwininfo xdotool
mkdir -p "$OUT" "$TOOLS"; : > "$OUT/display"
for a in x86_64:64 i686:32; do
    ${a%%:*}-w64-mingw32-gcc -o "$TOOLS/clipgone${a##*:}.exe" "$SELF_DIR/../x11-clip-gone-probe.c" -luser32 ||
        { echo "refusing to run: the probe does not build"; exit 2; }
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY WINE_X11_RETAIN_DESKTOP
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.1; done; return 1; }
till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
timeout 200 ./wine wineboot -i > "$OUT/boot.log" 2>&1
timeout 60 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f > "$OUT/reg.log" 2>&1
timeout 30 ./server/wineserver -w
RC=0
state() { xwininfo -id "0x$1" 2>/dev/null | awk '/Width:/ {w=$2} /Height:/ {h=$2} /Class: Input/ {c=$2} /Map State:/ {m=$3} END {print m ? c " " w "x" h " " m : "gone"}'; }
field() { tr -d '\r' < "$log" | awk -v n="$1" -v f="$2" '$1 == "window" && ++i == n {v = $f; sub(/^0+/, "", v); print v}'; }
for bits in 64 32; do for way in stays closed killed; do for who in thread program stored; do
    [ "$way $who" != "closed stored" ] || continue    # its window keeps the manager
    n="$bits bit, manager $way, $who"; log=$OUT/$bits-$way-$who.log; bad=
    timeout 60 ./wine "$TOOLS/clipgone$bits.exe" $way $who > "$log" 2>&1 & P=$!
    till 400 'grep -q "^at focus" "$log" || ! kill -0 $P 2>/dev/null'
    # nobody confines the cursor without the X focus; "stored" is the first window's thread
    [ $who = stored ] && f=$(field 1 2) || f=$(field 2 2)
    [ -z "$f" ] || xdotool windowfocus "0x$f" > /dev/null 2>&1
    till 400 'grep -q "^at clipped" "$log" || ! kill -0 $P 2>/dev/null'; sleep 0.5
    own=$(field 2 2); id=$(field 2 4); clipped=$(state "$id")
    till 50 'grep -q "^at released" "$log" || ! kill -0 $P 2>/dev/null'; sleep 0.7
    now=$(state "$own"); wait $P; code=$?
    case $now in "InputOutput 200x200 IsViewable") ;; *) bad="$bad; the window of the second program or thread: $now" ;; esac
    # with its manager, the clip window has the size of the rectangle
    [ $way != stays ] || [ "$clipped" = "InputOnly 50x60 IsViewable" ] || bad="$bad; the cursor is not confined: $clipped"
    [ $code = 0 ] || bad="$bad; exit code $code"
    if grep -a 'X Error\|X_[A-Z]\|^FAIL' "$log" > "$log.bad"; then bad="$bad; $(tr -d '\r' < "$log.bad" | tr '\n' ' ')"; fi
    same=; [ "$own" != "$id" ] || same=" (its window has the clip window's old id $id)"
    [ -z "$bad" ] && echo "PASS $n$same" || { RC=1; echo "FAIL $n$same$bad"; }
done; done; done
[ $RC = 0 ] && echo "PASS x11 clip-gone" || echo "FAIL x11 clip-gone"
exit $RC
