#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-mouse-echo.sh: the mouse position in a virtual desktop when a program moves the pointer, and when something else does (B322).
#   echo:    a program moves the mouse several times in a row: no earlier position comes back
#   outside: the pointer leaves the desktop's window and is put back into it somewhere else, in one step: programs learn where it is
#   grab:    another X program takes the pointer, moves it and lets go, as a menu does (x11-grab-move.c): programs learn where it is
#   appear:  what a window that appears under a mouse that stands still is told (printed only: nothing, on batch 1266 too)
#   warp, raw, rawclip: games put the mouse back to the middle every frame and read the way from its position, from raw input, and
#            that with ClipCursor. A mouse that stands still has no way; one that is moved has the way it was moved
# W: the Wine build under test. ROUNDS (default 10). OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11echo-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11echo-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc Xvfb xdotool xwininfo x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.txt
gcc -o "$OUT/grab-move" "$SELF_DIR/../x11-grab-move.c" -lX11 || exit 2
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -o "$OUT/echo-$a.exe" "$SELF_DIR/../mouse-echo-probe.c" -mwindows || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
timeout 30 ./server/wineserver -w
start() { # LOG PROGRAM MODE SECONDS: in a desktop that is smaller than the X screen
    : >"$1"
    (timeout 90 ./wine explorer.exe /desktop=echo,800x600 "Z:$2" $3 $4 "Z:$1" >>"$OUT/wine.err" 2>&1 &)
}
result() { local log=$1; till 300 'grep -q ^RESULT "$log"'; tr -d '\r' <"$1" | sed -n 's/^RESULT //p'; }
for a in x86_64 i686; do
    log=$OUT/$a-echo.txt; start "$log" "$OUT/echo-$a.exe" echo 0; r=$(result "$log"); sleep 1
    [ "$r" = "echo: rounds 100, wrong 0 0 0" ] && ok "$a, $r" || bad "$a, ${r:-echo: no answer}"
    log=$OUT/$a-watch.txt; xdotool mousemove 1200 780; start "$log" "$OUT/echo-$a.exe" watch $((${ROUNDS:-10} * 4 + 5))
    till 150 'grep -q READY "$log"' || bad "$a, outside: the program did not start"
    set -- $(xwininfo -root -tree | sed -n 's/.*800x600+[-0-9]*+[-0-9]*  *+\([-0-9]*\)+\([-0-9]*\).*/\1 \2/p' | head -1)
    dx=${1:-0} dy=${2:-0} n=0
    for i in $(seq "${ROUNDS:-10}"); do
        x=$((50 + i * 37)) y=$((500 - i * 23))
        xdotool mousemove 1200 780; sleep 0.7; xdotool mousemove $((dx + x)) $((dy + y)); sleep 0.7
        [ "$(tr -d '\r' <"$log" | grep '^at' | tail -1)" = "at $x,$y" ] && n=$((n + 1))
    done
    [ $n = "${ROUNDS:-10}" ] && ok "$a, outside: $n of ${ROUNDS:-10} positions right" || bad "$a, outside: only $n of ${ROUNDS:-10} positions right"
    n=0
    for i in $(seq "${ROUNDS:-10}"); do
        x=$((700 - i * 41)) y=$((60 + i * 29))
        sleep 0.4; "$OUT/grab-move" $((dx + x)) $((dy + y)); sleep 0.5
        [ "$(tr -d '\r' <"$log" | grep '^at' | tail -1)" = "at $x,$y" ] && n=$((n + 1))
    done
    [ $n = "${ROUNDS:-10}" ] && ok "$a, grab: $n of ${ROUNDS:-10} positions right" || bad "$a, grab: only $n of ${ROUNDS:-10} positions right"
    result "$log" >/dev/null; sleep 1
    log=$OUT/$a-appear.txt; start "$log" "$OUT/echo-$a.exe" appear 0; echo "INFO $a: $(result "$log")"; sleep 1
    for mode in warp raw rawclip; do
        for way in 0 600; do
            log=$OUT/$a-$mode-$way.txt; start "$log" "$OUT/echo-$a.exe" $mode 8
            till 150 'grep -q READY "$log"' || bad "$a, $mode: the program did not start"
            if [ $way != 0 ]; then
                set --; for i in $(seq 200); do set -- "$@" mousemove_relative 3 0 sleep 0.02; done
                xdotool "$@"
            fi
            r=$(result "$log"); sleep 1
            # the way from the positions misses the steps between the last look and the way back to the middle, on Windows too: a few on a quiet
            # machine, four in ten when others compete for the processor, with builds before and after 1268 alike. So it only has to be more than
            # half, and never more than the mouse went (an echo counts twice). The way from raw input is exact
            set -- $(echo "$r" | sed -n 's/.*middle \([0-9]*\), way \([-0-9]*\),\([-0-9]*\), WM_INPUT \([0-9]*\) (empty \([0-9]*\)), way \([-0-9]*\),\([-0-9]*\)$/\1 \2 \3 \4 \5 \6 \7/p')
            raw=$way; [ $mode = warp ] && raw=0
            if [ $# = 7 ] && [ $2 -le $way ] && [ $2 -ge $((way / 2)) ] && [ $3 = 0 ] && [ $5 = 0 ] && [ $6 = $raw ] && [ $7 = 0 ] &&
                    { [ $way != 0 ] || [ $1 = 0 ]; }; then ok "$a, moved by $way: $r"
            else bad "$a, moved by $way: ${r:-no answer}"; fi
        done
    done
done
[ $RC = 0 ] && echo "PASS x11 mouse-echo" || echo "FAIL x11 mouse-echo"
exit $RC
