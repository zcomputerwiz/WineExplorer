#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-remade-focus.sh: Wine makes a window's X window again when its visual changes, as when a program extends its frame
# into the client area (DwmExtendFrameIntoClientArea) or gives its window a picture with alpha (UpdateLayeredWindow).
# The window in front keeps the keyboard then: a key pressed afterwards reaches the program. With the DWM settings, without
# DwmFrameEffects and without any (the default), 64- and 32-bit, in the X11 session, without a VM. About four minutes.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11remadefocus-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11remadefocus-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.txt
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -o "$OUT/remade-$a.exe" "$SELF_DIR/../x11-remade-window-probe.c" -luser32 -lgdi32 -ldwmapi || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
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
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
for mode in all no-frame-effects none; do
    for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
        case $mode in all) on=1 ;; none) on=0 ;; *) [ $v = DwmFrameEffects ] && on=0 || on=1 ;; esac
        lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d $on /f
    done
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    (timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); sleep 15
    for a in x86_64 i686; do
        log=$OUT/remade-$a-$mode.txt; remade=0; last=
        (timeout 60 ./wine "$OUT/remade-$a.exe" >"$log" 2>/dev/null &)
        for i in "plain A" "extended B" "taken-back C" "layered D"; do step=${i% *} key=${i#* }
            what="$a, settings: $mode, $step"
            till 150 'grep -q "^step $step " "$log"' || { bad "$what: the program did not get there"; continue; }
            line=$(tr -d '\r' <"$log" | sed -n "s/^step $step x //p")
            [ -n "$last" ] && [ "${line%% *}" != "$last" ] && remade=$((remade + 1))
            last=${line%% *}
            case $line in *"foreground 1") ;; *) bad "$what: the window is not the foreground one" ;; esac
            sleep 1; xdotool key $key; sleep 1
            focus=$(xdotool getwindowfocus getwindowname 2>/dev/null)
            [ "$focus" = Remade ] && ok "$what: it has the X focus" || bad "$what: the X focus is at \"$focus\""
            tr -d '\r' <"$log" | grep -qx "key $key" && ok "$what: the key arrives" || bad "$what: the key does not arrive"
        done
        # else this run did not test what it is for
        [ $remade -gt 0 ] && ok "$a, settings: $mode: the X window was made again ($remade)" ||
            bad "$a, settings: $mode: the X window was never made again"
        till 60 'grep -q ^end "$log"'; sleep 1
    done
done
[ $RC = 0 ] && echo "PASS x11 remade-focus" || echo "FAIL x11 remade-focus"
exit $RC
