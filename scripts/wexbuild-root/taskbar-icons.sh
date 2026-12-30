#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# taskbar-icons.sh: a taskbar button shows the icon of its window, 64 and 32 bit (BGFX-28): taskbar-icon-probe.c with explorer /shell.
# The same checks in both sessions: SESSION=x11 (default) or wayland; on Wayland also a Linux program (foot), whose icon is found by the
# id of its windows. W: the Wine build under test, COMP: the compositor (wayland). OUT, WINEPREFIX (made new, removed at the end).
# folder.png is for looking at: the button of the folder window has the picture of a drive. The last line is PASS or FAIL. Under a minute.
SESSION=${SESSION:-x11}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP names the compositor under test"; exit 2; }
OUT=${OUT:-/root/taskbaricons-out}
export WINEPREFIX=${WINEPREFIX:-/root/taskbaricons-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
if [ $SESSION = x11 ]; then need_tools Xvfb import; else need_tools wlr-randr foot grim convert; fi
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display"
x86_64-w64-mingw32-gcc -municode -o "$OUT/probe64.exe" "$SELF_DIR/../taskbar-icon-probe.c" -lgdi32 -luser32 || exit 2
i686-w64-mingw32-gcc -municode -o "$OUT/probe32.exe" "$SELF_DIR/../taskbar-icon-probe.c" -lgdi32 -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset DISPLAY WAYLAND_DISPLAY
R=$(mktemp -d /tmp/wex-icons-XXXXXX); chmod 700 "$R"
finish() { (cd "$W" && ./server/wineserver -k); kill $SPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
if [ $SESSION = x11 ]; then
    Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display"); DESKTOP=/desktop=Default,1280x800
else
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    export WLR_RENDERER_ALLOW_SOFTWARE=1
    mkdir -p "$R/cfg"
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/server.log"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1; DESKTOP=
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
fi
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
if [ $SESSION = wayland ]; then   # a program as a package installs it: a desktop entry and a picture
    export HOME="$R/home"; unset XDG_DATA_HOME
    mkdir -p "$HOME/.local/share/applications" "$HOME/.local/share/icons/hicolor/48x48/apps"
    printf '[Desktop Entry]\nType=Application\nName=Icon test\nExec=foot\nIcon=wex-test-picture\n' >"$HOME/.local/share/applications/wex-icon-test.desktop"
    convert -size 48x48 xc:'#fd02fc' "$HOME/.local/share/icons/hicolor/48x48/apps/wex-test-picture.png"
fi
(timeout 200 ./wine explorer.exe $DESKTOP /shell >"$OUT/shell.log" 2>&1 &); sleep 8
bad=0
for bits in 64 32; do
    timeout 60 ./wine "$OUT/probe$bits.exe" 2>/dev/null | tr -d '\r' >"$OUT/probe$bits.txt"
    sed "s/^\(PASS\|FAIL\)/\1 $SESSION $bits bit:/" "$OUT/probe$bits.txt"
    [ "$(grep -c '^PASS' "$OUT/probe$bits.txt")" = 5 ] || bad=1
done
if [ $SESSION = wayland ]; then
    (WAYLAND_DISPLAY=wayland-0 timeout 60 foot --app-id=Wex-Icon-Test sleep 50 >"$OUT/foot.log" 2>&1 &)
    timeout 60 ./wine "$OUT/probe64.exe" look fd02fc 2>/dev/null | tr -d '\r' >"$OUT/linux.txt"
    sed "s/^\(PASS\|FAIL\)/\1 $SESSION Linux program:/" "$OUT/linux.txt"; grep -q '^PASS' "$OUT/linux.txt" || bad=1
fi
(timeout 60 ./wine explorer.exe 'C:\' >/dev/null 2>&1 &); sleep 5
if [ $SESSION = x11 ]; then import -window root "$OUT/folder.png"; else grim "$OUT/folder.png"; fi
[ $bad = 0 ] && { echo "PASS taskbar-icons $SESSION"; exit 0; }
echo "FAIL taskbar-icons $SESSION"; exit 1
