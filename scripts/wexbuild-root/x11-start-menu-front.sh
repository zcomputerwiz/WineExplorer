#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-start-menu-front.sh: the Start menu opens in front of a window that lies over its place, each time and not only the first
# (BGFX-14), by a click and by the Windows key, in the X11 session (explorer /shell in Wine's virtual desktop). No VM, less than
# a minute. W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). *.png are for looking at. The last
# line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/startfront-out}
export WINEPREFIX=${WINEPREFIX:-/root/startfront-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import compare convert x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
cat >"$OUT/cover.c" <<'EOF'
#include <windows.h>
/* an ordinary blue window over the Start menu's place, until it is closed */
int main(void)
{
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .lpszClassName = "cover", .hbrBackground = CreateSolidBrush( RGB(0,0,200) ) };
    MSG msg;
    RegisterClassA( &wc );
    CreateWindowA( "cover", "cover", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 60, 900, 640, 0, 0, 0, 0 );
    while (GetMessageA( &msg, 0, 0, 0 ) > 0) DispatchMessageA( &msg );
    return 0;
}
EOF
x86_64-w64-mingw32-gcc -O2 -o "$OUT/cover.exe" "$OUT/cover.c" -lgdi32 -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
[ -s "$OUT/display" ] || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
for i in $(seq 60); do xwininfo -root -tree 2>/dev/null | grep -qE '"explorer.exe".* 1280x[2-9][0-9]\+' && break; sleep 0.5; done
sleep 3
(timeout 300 ./wine "$OUT/cover.exe" >/dev/null 2>&1 &)
sleep 3
bad=0
xdotool mousemove 700 400 click 1; sleep 1; import -window root "$OUT/none.png"
blue() { convert "$OUT/$1.png" -crop 300x300+60+360 +repage -fuzz 2% -fill black +opaque 'rgb(0,0,200)' -fill white -opaque 'rgb(0,0,200)' -format '%[fx:int(mean*100)]' info:; }
[ "$(blue none)" -gt 95 ] && echo "PASS the window lies over the menu's place" || { echo "FAIL the window is not there ($(blue none)% blue)"; bad=1; }
for n in click-1 click-2 click-3 key-1 key-2; do
    case $n in click*) xdotool mousemove 40 788; sleep 0.4; xdotool click 1 ;; *) xdotool key super ;; esac
    sleep 1.5; import -window root "$OUT/$n.png"
    b=$(blue $n); [ "$b" -lt 20 ] && echo "PASS $n: the menu is in front" || { echo "FAIL $n: the menu is behind the window ($b% of the place shows it)"; bad=1; }
    xdotool key Escape; sleep 0.7; xdotool mousemove 700 400 click 1; sleep 0.7
done
[ $bad = 0 ] && echo "PASS x11 start menu in front" || { echo "FAIL x11 start menu in front (pictures in $OUT)"; exit 1; }
