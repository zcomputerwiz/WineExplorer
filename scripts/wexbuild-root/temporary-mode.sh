#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# temporary-mode.sh: a program changes the display mode for itself (CDS_FULLSCREEN), as games do: the windows of other programs stay as
# they are and are right once the mode is back, also when the program is killed (BINT-84). The rows are those of
# temporary-mode-probe.c, with our shell running.
# SESSION: x11 (default; Xorg with the dummy driver) or wayland (COMP: the compositor, one monitor). MONITORS: 1 or 2 (default 2 on X11).
# ROWS (default: all of them that fit), BITS (default "64 32"), DPI (LOGPIXELS, default 96), AWARE=1.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Needs xserver-xorg-core and xserver-xorg-video-dummy.
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SESSION=${SESSION:-x11}
OUT=${OUT:-/root/tempmode-out}
export WINEPREFIX=${WINEPREFIX:-/root/tempmode-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
case $SESSION in x11) MONITORS=${MONITORS:-2} ;; wayland) MONITORS=1 ;; *) echo "refusing to run: SESSION=$SESSION is not x11 or wayland"; exit 2 ;; esac
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.txt "${OUT:?}/display"
for b in 64:x86_64 32:i686; do
    ${b#*:}-w64-mingw32-gcc -mwindows -o "$OUT/temporary-mode-${b%:*}.exe" "$SELF_DIR/../temporary-mode-probe.c" || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
SRV= RC=0
finish() { "$W/server/wineserver" -k; [ -z "$SRV" ] || kill $SRV; [ $SESSION = x11 ] || rm -rf "${XDG_RUNTIME_DIR:?}"; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
desk=1280x800
if [ $SESSION = x11 ]; then
    need_tools Xorg xrandr xwininfo
    cat >"$OUT/xorg.conf" <<'EOC'
Section "ServerFlags"
  Option "AutoAddDevices" "false"
  Option "AutoAddGPU" "false"
  Option "DontVTSwitch" "true"
EndSection
Section "Device"
  Identifier "D"
  Driver "dummy"
  VideoRam 256000
EndSection
Section "Monitor"
  Identifier "M"
  HorizSync 5.0-1000.0
  VertRefresh 5.0-200.0
  Modeline "1280x800" 83.50 1280 1352 1480 1680 800 803 809 831
EndSection
Section "Screen"
  Identifier "S"
  Device "D"
  Monitor "M"
  DefaultDepth 24
  SubSection "Display"
    Depth 24
    Virtual 4096 2048
    Modes "1280x800"
  EndSubSection
EndSection
EOC
    cd "$OUT" || exit 2
    Xorg -noreset -config "$OUT/xorg.conf" -logfile "$OUT/xorg.log" -novtswitch -sharevts -keeptty -displayfd 3 3>"$OUT/display" >"$OUT/xorg.out" 2>&1 &
    SRV=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display")
    # two modes of 1024x768, one for each output, as in x11-two-monitors.sh
    xrandr --newmode game1 65.00 1024 1048 1184 1344 768 771 777 806; xrandr --newmode game2 40.00 800 840 968 1056 600 601 605 628
    xrandr --newmode big2 65.00 1024 1048 1184 1344 768 771 777 806; xrandr --newmode small2 40.00 800 840 968 1056 600 601 605 628
    for m in game1 game2; do xrandr --addmode DUMMY0 $m; done
    for m in big2 small2; do xrandr --addmode DUMMY1 $m; done
    second() { if [ $1 = off ]; then xrandr --output DUMMY1 --off; else xrandr --output DUMMY1 --mode big2 --right-of DUMMY0; fi; xrandr -q >/dev/null; }
    xrandr --output DUMMY0 --mode 1280x800 --pos 0x0 --primary
    [ $MONITORS = 1 ] && second off || { second on; desk=2304x800; }
else
    need_tools wlr-randr
    export XDG_RUNTIME_DIR=$(mktemp -d /tmp/wex-tempmode-XXXXXX) WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    chmod 700 "$XDG_RUNTIME_DIR"; mkdir "$XDG_RUNTIME_DIR/cfg"
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' >"$XDG_RUNTIME_DIR/cfg/rc.xml"
    "$COMP" -C "$XDG_RUNTIME_DIR/cfg" >"$OUT/comp.log" 2>&1 & SRV=$!
    till 40 '[ -S "$XDG_RUNTIME_DIR/wex-shell-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0
fi
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
[ "${DPI:-96}" = 96 ] || lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $DPI /f
timeout 30 ./server/wineserver -w
if [ $SESSION = x11 ]; then
    (timeout 3000 ./wine explorer.exe /desktop=Default,$desk /shell /monitors >"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; exit 1; }
else
    (timeout 3000 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &)
    sleep 12
fi
sleep 5
[ -n "$ROWS" ] || { ROWS="kill twice during native other hidden"; [ $MONITORS = 1 ] || ROWS="$ROWS split splitkill unplug"; }
[ -z "$AWARE" ] || export AWARE
for b in ${BITS:-64 32}; do
    log=$OUT/rows-$b.txt
    (timeout 600 ./wine "Z:$OUT/temporary-mode-$b.exe" "Z:$log" $ROWS >>"$OUT/wine.err" 2>&1 &)
    if [[ " $ROWS " = *" unplug "* ]]; then
        till 1100 'grep -qs "^READY unplug\|^RESULT" "$log"'; second off
        till 200 'grep -qs "^READY plug\|^RESULT" "$log"'; second on
    fi
    till 1100 'grep -qs ^RESULT "$log"' || { RC=1; echo "FAIL $b-bit: no answer"; }
    tr -d '\r' <"$log" | grep -v ^PASS | sed "s/^/$b-bit: /"
    [ "$(tr -d '\r' <"$log" | tail -1)" = "RESULT 0" ] || RC=1
    n=$(grep -c ^PASS "$log"); [ "$n" -ge 5 ] || RC=1; echo "$b-bit: $n checks passed"
    sleep 3
done
if [ $RC = 0 ]; then echo "PASS temporary-mode $SESSION $MONITORS"; else echo "FAIL temporary-mode $SESSION $MONITORS"; fi
exit $RC
