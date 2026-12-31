#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-hosted-remade.sh: Linux programs in Wine frames whose X windows are made again, because the theme changes to one with desktop
# effects or back (BINT-179): the programs run on, fill their frames, keep the keyboard, and the frames go on obeying them. There and
# back twice, then maximized, then minimized. Programs: a plain one with a dialog, one with a window inside, one that shows its
# parent's background, one with OpenGL, and xterm and glxgears where they are installed. X11 session, no VM.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About four minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/hostedremade-out}
export WINEPREFIX=${WINEPREFIX:-/root/hostedremade-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc python3 rsvg-convert Xvfb import xdotool
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.do
build_pe wex-winctl
gcc -o "$TOOLS/client" "$SELF_DIR/../x11-hosted-client.c" -lX11 -lGL || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
SPID=; PIDS=()
finish() { kill "${PIDS[@]}" 2>/dev/null; ./server/wineserver -k; [ "$SPID" ] && kill $SPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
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
mkdir -p "$dir/Fluent"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$dir/Fluent/Fluent.msstyles" >"$OUT/build-fluent.log" 2>&1 || { echo "FAIL the Fluent style does not build"; exit 1; }
cp "$themes/Classic.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
ctl() { timeout 30 ./wine "Z:$TOOLS/wex-winctl.exe" "$@" 2>/dev/null | tr -d '\r'; }
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 7; }
theme Classic
# name:colour of the ones whose picture is known
COLORS="plain:338855 owner:777733 owner-dialog:8888cc inner:884422 relative:2266aa gl:aa8811"
declare -A PID
start() { local name=$1; shift; rm -f "${OUT:?}/$name.do"; (cd "$OUT" && exec "$TOOLS/client" $name "$@" >"$OUT/$name.txt" 2>"$OUT/$name.err") & PID[$name]=$!; PIDS+=($!); }
start plain 60 60 240 160 338855
start owner 860 60 160 160 777733 dialog
start inner 60 300 240 160 884422 inner
start relative 60 540 240 160 2266aa relative
start gl 560 60 240 160 aa8811 gl
if command -v xterm >/dev/null; then xterm -T remade-xterm -geometry 40x10+560+300 -bg '#224466' 2>"$OUT/xterm.err" & PID[remade-xterm]=$!; PIDS+=($!); else echo "SKIP xterm is not installed"; fi
if command -v glxgears >/dev/null; then glxgears -geometry 240x160+560+540 >"$OUT/glxgears.txt" 2>&1 & PID[glxgears]=$!; PIDS+=($!); else echo "SKIP glxgears is not installed"; fi
for name in "${!PID[@]}" owner-dialog; do till 30 'ctl '$name' state | grep -q normal' || bad "$name has no frame"; done
sleep 2; n=0
# where the pixels of a colour are in the last picture
box() { python3 - "$OUT/last.png" "$1" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); c = tuple(bytes.fromhex(sys.argv[2]))
mask = Image.new("1", im.size); mask.putdata([max(abs(a - b) for a, b in zip(p, c)) <= 1 for p in im.getdata()])
b = mask.getbbox(); print(*b) if b else print("none")
PY
}
client_of() { ctl $1 state | sed -n 's/.* client \([-0-9]* [-0-9]* [-0-9]* [-0-9]*\) .*/\1/p'; }
depth() { sed -n 's/^in //p' "$OUT/$1.txt" | tail -1; }
# look WHAT DEPTH NAME...: they run, their windows are in frames of that depth and fill them
look() {
    local what=$1 depth=$2 name color at client gone=""; shift 2; n=$((n + 1))
    import -window root "$OUT/last.png"; cp "$OUT/last.png" "$OUT/$n-${what// /-}.png"
    for name in "${!PID[@]}"; do kill -0 ${PID[$name]} 2>/dev/null || gone="$gone $name"; done
    [ -z "$gone" ] && ok "$n $what: all ${#PID[@]} programs run" || bad "$n $what: ended:$gone $(cat "$OUT"/*.err | head -3)"
    for name in "$@"; do
        color=$(tr ' ' '\n' <<<"$COLORS" | sed -n "s/^$name://p"); at=$(box $color); client=$(client_of $name)
        # an empty place is no place: "none" in "none" is a program that has ended
        [ -n "$client" ] && [ "$at" = "$client" ] && ok "$n $what: $name fills its frame ($at)" || bad "$n $what: $name at $at, its frame's client area ${client:-is gone}"
        [ $name = owner-dialog ] && continue
        [ "$(depth $name)" = $depth ] || bad "$n $what: $name is in a window of depth $(depth $name), not $depth: the frame was not made again, and this run says nothing"
        ! grep -q root "$OUT/$name.txt" || bad "$n $what: $name was given back to the root window on the way"
    done
}
ALL="plain owner owner-dialog inner relative gl"
look "at first" 24 $ALL
inside() { convert "$OUT/last.png" -format "%[hex:p{$1,$2}]" info: | cut -c1-6; }
c=($(client_of inner)); INNER="$(((c[0] + c[2]) / 2)) $(((c[1] + c[3]) / 2))"
type_in() { : >"$OUT/before"; local k; k=$(grep -c key "$OUT/$1.txt"); xdotool key a; sleep 0.5; [ "$(grep -c key "$OUT/$1.txt")" -gt "$k" ]; }
click_on() { local c; c=($(client_of $1)); xdotool mousemove $((c[0] + 20)) $((c[1] + 20)); sleep 0.2; xdotool click 1; sleep 1; }
do_it() { echo "$((++COUNT)) ${*:2}" >"$OUT/$1.do"; sleep 2; }
click_on inner; type_in inner && ok "the clicked program has the keyboard" || bad "the clicked program has no keyboard before any change"
click_on plain; type_in plain && ok "and another one after a click on it" || bad "a click does not bring another one to the front before any change"
click_on owner; type_in owner && ok "a program with a tool window or \"Find\" gets the keyboard by a click" || bad "a click on a program with a dialog that does not lock it gives the dialog the keyboard (BINT-182)"
(cd "$OUT" && exec "$TOOLS/client" lock 860 300 160 160 555577 modal >"$OUT/lock.txt" 2>/dev/null) & LOCK=$!; PIDS+=($LOCK)
till 30 'ctl lock-dialog state | grep -q normal'; sleep 1
click_on lock
keys=$(xdotool getwindowfocus getwindowname 2>/dev/null); [ "$keys" = lock-dialog ] && ok "a dialog that locks its window has the keyboard after a click on the window" || bad "a click on a locked window: '$keys' has the keyboard"
kill $LOCK; sleep 1
click_on inner
for round in 1 2; do
    for t in Fluent:32 Classic:24; do
        theme ${t%:*}; what="${t%:*}, round $round"
        look "$what" ${t#*:} $ALL
        c=($(client_of inner)); [ "$(inside $(((c[0] + c[2]) / 2)) $(((c[1] + c[3]) / 2)))" = FFFFFF ] && ok "$n $what: the window inside is there" || bad "$n $what: the window inside is gone"
        type_in inner && ok "$n $what: the program in front still has the keyboard" || bad "$n $what: the program in front has lost the keyboard"
        click_on plain; type_in plain && ok "$n $what: a click brings another one to the front, and it has the keyboard" || bad "$n $what: a click does not bring another one to the front"
        do_it plain size $((250 + n)) 150; c=($(client_of plain))
        [ "$((c[2] - c[0]))x$((c[3] - c[1]))" = "$((250 + n))x150" ] && ok "$n $what: a program changes its size, and its frame with it" || bad "$n $what: asked for $((250 + n))x150, the frame has $((c[2] - c[0]))x$((c[3] - c[1]))"
        click_on inner
    done
done
ctl gl max >/dev/null; sleep 2; look "maximized" 24 gl
for t in Fluent:32 Classic:24; do theme ${t%:*}; look "maximized ${t%:*}" ${t#*:} gl; done
ctl gl restore >/dev/null; sleep 2; look "restored" 24 $ALL
for t in Fluent:32 Classic:24; do
    do_it relative min; ctl relative state | grep -q min || bad "it is not minimized"
    [ -z "${PID[remade-xterm]}" ] || ctl remade-xterm min >/dev/null
    theme ${t%:*}; ctl relative restore >/dev/null; [ -z "${PID[remade-xterm]}" ] || ctl remade-xterm restore >/dev/null; sleep 3; look "minimized during the change to ${t%:*}" ${t#*:} $ALL
    c=($(client_of relative)); [ "$((c[2] - c[0]))x$((c[3] - c[1]))" = 240x160 ] && ok "$n: it has the size of before in the new frame" || bad "$n: it had 240x160 and comes back with $((c[2] - c[0]))x$((c[3] - c[1])) (BINT-183)"
    grep -qx "size 1 1" "$OUT/relative.txt" && bad "$n: the minimized program was told that it is 1x1" || ok "$n: the minimized program was not told that it is 1x1"
done
# in frames that were made again: a program that ends or hides takes its frame along, and one can start with the effects on
theme Fluent
gone() { till 20 '! ctl '$1' state | grep -q client' && ok "$2" || bad "$2: its frame is still there"; }
kill ${PID[inner]}; unset "PID[inner]"; gone inner "a program that ends takes its frame along"
do_it plain hide; gone plain "a window that its program hides takes its frame along"
do_it plain show; till 20 'ctl plain state | grep -q normal' && ok "shown again, it has a frame" || bad "shown again, it has no frame"
kill ${PID[relative]}; unset "PID[relative]"; gone relative "another one that ends"
start relative 60 540 240 160 2266aa relative
till 20 'ctl relative state | grep -q normal' || bad "a program that shows its parent as its background gets no frame with the effects on"
sleep 3; sed -i '/^root/d' "$OUT/plain.txt"; look "started with the effects on" 32 plain relative
[ $RC = 0 ] && echo "PASS x11 hosted-remade" || { echo "FAIL x11 hosted-remade (pictures in $OUT)"; exit 1; }
