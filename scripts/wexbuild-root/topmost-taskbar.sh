#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# topmost-taskbar.sh: the taskbar and topmost windows are one stack, the one raised last is in front (BINT-66), 64 and 32 bit:
# topmost-taskbar-probe.c with explorer /shell. The same checks in both sessions: SESSION=x11 (default) or wayland. W: the Wine
# build under test, COMP: the compositor (wayland). OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or
# FAIL. Under a minute.
SESSION=${SESSION:-x11}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP names the compositor under test"; exit 2; }
OUT=${OUT:-/root/topmosttaskbar-out}
export WINEPREFIX=${WINEPREFIX:-/root/topmosttaskbar-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
if [ $SESSION = x11 ]; then need_tools Xvfb; else need_tools wlr-randr; fi
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display"
x86_64-w64-mingw32-gcc -municode -o "$OUT/probe64.exe" "$SELF_DIR/../topmost-taskbar-probe.c" -lgdi32 -luser32 || exit 2
i686-w64-mingw32-gcc -municode -o "$OUT/probe32.exe" "$SELF_DIR/../topmost-taskbar-probe.c" -lgdi32 -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset DISPLAY WAYLAND_DISPLAY
R=$(mktemp -d /tmp/wex-topmost-XXXXXX); chmod 700 "$R"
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
(timeout 200 ./wine explorer.exe $DESKTOP /shell >"$OUT/shell.log" 2>&1 &); sleep 8
bad=0
for bits in 64 32; do
    timeout 60 ./wine "$OUT/probe$bits.exe" 2>/dev/null | tr -d '\r' >"$OUT/probe$bits.txt"
    sed "s/^\(PASS\|FAIL\)/\1 $SESSION $bits bit:/" "$OUT/probe$bits.txt"
    [ "$(grep -c '^PASS' "$OUT/probe$bits.txt")" = 13 ] || bad=1
done
[ $bad = 0 ] && { echo "PASS topmost-taskbar $SESSION"; exit 0; }
echo "FAIL topmost-taskbar $SESSION"; exit 1
