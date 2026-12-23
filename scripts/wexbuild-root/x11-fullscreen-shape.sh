#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fullscreen-shape.sh: a window that drops its caption and covers the screen is seen whole (BINT-73: it stayed cut to its
# old size), and one with a region or a color key keeps it when it gets a new surface by a resize. In the X11 session's
# desktop on Xvfb, without a VM, in 64 and 32 bit.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11shape-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11shape-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb xwininfo import convert
mkdir -p "$OUT" "$TOOLS"; rm -f "$OUT/display"
for a in x86_64:64 i686:32; do
    ${a%%:*}-w64-mingw32-gcc -municode -mwindows -o "$TOOLS/shape${a##*:}.exe" "$SELF_DIR/../fullscreen-shape.c" -luser32 -lgdi32 -lopengl32 -ld3d11 \
        >"$OUT/build.log" 2>&1 || tool_failed fullscreen-shape "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+0+7"' || bad "no taskbar"
sleep 4
shot() { import -window root "$OUT/$1.png"; }
# magenta PICTURE X Y yes|no WHAT
magenta() {
    local c; c=$(convert "$OUT/$1.png" -crop 1x1+$2+$3 -depth 8 txt:- 2>/dev/null | grep -io '#[0-9a-f]\{6\}' | head -1)
    [ -n "$c" ] || { bad "$1: no picture"; return; }
    [ "$([ "$c" = '#FF00FF' ] && echo yes || echo no)" = "$4" ] && ok "$1: $5 ($c)" || bad "$1: $5 ($c)"
}
for bits in 64 32; do for mode in full gl d3d vulkan ulw region glregion colorkey; do
    cp "$TOOLS/shape$bits.exe" "$WINEPREFIX/drive_c/"
    arg=$mode; debug=$WINEDEBUG; config=$WINE_D3D_CONFIG
    # Vulkan: Direct3D 11 through Wine's Vulkan renderer. ulw: a surface without a shape says so in the driver's trace
    [ $mode != vulkan ] || { arg=d3d; config=renderer=vulkan; }
    [ $mode != ulw ] || debug=trace+bitblt
    (WINEDEBUG=$debug WINE_D3D_CONFIG=$config timeout 60 ./wine "C:\\shape$bits.exe" $arg >"$OUT/$mode-$bits.log" 2>&1; echo "exit $?" >"$OUT/$mode-$bits.exit") &
    till 40 'xwininfo -name "Fullscreen shape" >/dev/null 2>&1' || bad "$mode, $bits bit: no window"
    sleep 1.5; shot $mode-$bits-before; sleep 5; shot $mode-$bits-after
    xwininfo -name "Fullscreen shape" -shape >"$OUT/$mode-$bits.txt" 2>&1
    case $mode in
    ulw)
        magenta $mode-$bits-before 300 300 yes "the disc"
        magenta $mode-$bits-before 205 205 no "around it"
        magenta $mode-$bits-after 400 400 yes "larger: the disc"
        magenta $mode-$bits-after 590 590 no "larger: around it"
        n=$(grep -c "has no shape" "$OUT/$mode-$bits.log")
        [ "$n" = 0 ] && ok "$mode-$bits: its shape is never taken away while it grows" || bad "$mode-$bits: its shape is taken away $n times" ;;
    full|gl|d3d|vulkan)
        magenta $mode-$bits-before 350 320 yes "the window is seen"
        magenta $mode-$bits-after 30 30 yes "its upper left corner is seen on the whole screen"
        magenta $mode-$bits-after 640 400 yes "the middle"
        magenta $mode-$bits-after 1279 799 yes "the last pixel" ;;
    region|glregion)
        magenta $mode-$bits-before 240 300 yes "inside the region"
        magenta $mode-$bits-before 400 300 no "outside of it"
        magenta $mode-$bits-after 240 300 yes "larger: inside the region"
        magenta $mode-$bits-after 400 300 no "larger: right of it"
        magenta $mode-$bits-after 240 500 no "larger: below it" ;;
    colorkey)
        magenta $mode-$bits-before 240 300 yes "the painted half"
        magenta $mode-$bits-before 400 300 no "the transparent half"
        magenta $mode-$bits-after 450 500 yes "larger: the painted half"
        magenta $mode-$bits-after 700 500 no "larger: the transparent half"
        # what is transparent is not painted green either
        [ "$(convert "$OUT/$mode-$bits-after.png" -crop 1x1+700+500 -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | head -1)" != '#00FF00' ] &&
            ok "$mode-$bits-after: the key's color is not seen" || bad "$mode-$bits-after: the key's color is seen" ;;
    esac
    till 40 '! xwininfo -name "Fullscreen shape" >/dev/null 2>&1' || bad "$mode, $bits bit: the window stays"
done; done
[ "$RC" = 0 ] && echo "PASS x11 fullscreen shape" || echo "FAIL x11 fullscreen shape"
exit $RC
