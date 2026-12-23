#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-two-monitors.sh: the X11 session's desktop on two monitors of different sizes (BINT-65), without a VM: Xorg with the
# dummy driver has the outputs. The second one is put right of the primary, left of it, below it and in another mode,
# and unplugged and plugged again, all with the shell running; then the shell starts with it on the left. Each time: the
# monitors and work areas programs see, taskbar on the primary only, desktop view over all, wallpaper on each, a window
# maximized and full screen on the second, a click there, and where the window goes when its monitor goes.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). SHELL_ARGS: default "/shell /monitors", as the
# session script has it. PARTS: default "layouts start settings". Needs xserver-xorg-core and xserver-xorg-video-dummy. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11two-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11two-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc Xorg xrandr xdotool import convert
mkdir -p "$OUT" "$TOOLS"; rm -f "$OUT/display"
x86_64-w64-mingw32-gcc -municode -mwindows -o "$TOOLS/two-monitors.exe" "$SELF_DIR/../two-monitors.c" -luser32 -lgdi32 >"$OUT/build.log" 2>&1 ||
    tool_failed two-monitors "$OUT/build.log"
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
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$OUT" || exit 2
Xorg -noreset -config "$OUT/xorg.conf" -logfile "$OUT/xorg.log" -novtswitch -sharevts -keeptty -displayfd 3 3>"$OUT/display" >"$OUT/xorg.out" 2>&1 &
XPID=$!
cd "$W" || exit 2
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
xrandr --newmode big2 65.00 1024 1048 1184 1344 768 771 777 806
xrandr --newmode small2 40.00 800 840 968 1056 600 601 605 628
for m in big2 small2; do xrandr --addmode DUMMY1 $m; done
# outputs X,Y of the primary, then mode and X,Y of the second, or off. The query afterwards makes the server look at the
# outputs again: the dummy driver has no hotplug interrupt, and its cached state calls the second one disconnected.
layout() {
    if [ "$2" = off ]; then xrandr --output DUMMY1 --off --output DUMMY0 --mode 1280x800 --pos $1 --primary
    else xrandr --output DUMMY0 --mode 1280x800 --pos $1 --primary --output DUMMY1 --mode $2 --pos $3; fi
    xrandr -q >/dev/null; sleep 3
}
layout 0x0 big2 1280x0
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
C=$WINEPREFIX/drive_c; RC=0
convert -size 200x100 xc:'#00ff00' -type truecolor BMP3:"$C/paper.bmp"
lab_step reg-paper ./wine reg add 'HKCU\Control Panel\Desktop' /v Wallpaper /t REG_SZ /d 'C:\paper.bmp' /f
lab_step reg-style ./wine reg add 'HKCU\Control Panel\Desktop' /v WallpaperStyle /t REG_SZ /d 0 /f
lab_step reg-tile ./wine reg add 'HKCU\Control Panel\Desktop' /v TileWallpaper /t REG_SZ /d 0 /f
timeout 30 ./server/wineserver -w
cp "$TOOLS/two-monitors.exe" "$C/"
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
same() { if [ "$2" = "$3" ]; then ok "$1 ($2)"; else bad "$1: $2, expected $3"; fi; }
tell() { echo "$*" >"$C/cmd.new"; mv "$C/cmd.new" "$C/cmd.txt"; till 20 '[ ! -e "$C/cmd.txt" ]' || bad "the test window does not answer ($*)"; sleep 1; }
ask() { rm -f "$C/answer.txt"; tell report; till 20 '[ -s "$C/answer.txt" ]' || bad "no answer"; tr -d '\r' <"$C/answer.txt" >"$OUT/answer-$tag.txt"; }
get() { sed -n "s/^$1 //p" "$OUT/answer-$tag.txt" | head -1; }
# the colour of the screen at a Win32 point; the X screen starts at the upper left corner of all monitors
pixel() { import -window root -crop 1x1+$(($1 - ox))+$(($2 - oy)) -depth 8 txt:- 2>/dev/null | grep -io '#[0-9a-f]\{6\}' | head -1; }
picture() { import -window root "$OUT/$tag.png"; }
session() { (timeout 1500 ./wine explorer.exe /desktop=Default,2304x800 ${SHELL_ARGS:-/shell /monitors} >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || bad "no taskbar"; sleep 4; }
probe() { (timeout 1500 ./wine 'C:\two-monitors.exe' 'C:\cmd.txt' 'C:\answer.txt' >/dev/null 2>&1 &); sleep 3; }
# check TAG L T R B: the second monitor's rectangle in Win32 coordinates; the primary is always 0,0-1280,800
check() {
    local l=$2 t=$3 r=$4 b=$5 w h vr vb
    tag=$1; ox=$((l < 0 ? l : 0)); oy=$((t < 0 ? t : 0)); vr=$((r > 1280 ? r : 1280)); vb=$((b > 800 ? b : 800))
    tell move $((l + 60)) $((t + 60)) 300 200; ask
    same "$tag: monitors" "$(get monitors)" 2
    same "$tag: virtual screen" "$(get virtual)" "$ox,$oy,$((vr - ox)),$((vb - oy))"
    same "$tag: the primary monitor" "$(get primary)" 0,0,1280,800
    same "$tag: the second monitor" "$(get monitor)" "$l,$t,$r,$b"
    same "$tag: its work area is all of it" "$(get monitorwork)" "$l,$t,$r,$b"
    same "$tag: the taskbar is on the primary one" "$(get tray | sed 's/^0,7[0-9]*,1280,800$/ok/')" ok
    same "$tag: the primary work area ends at the taskbar" "$(get primarywork)" "0,0,1280,$(get tray | cut -d, -f2)"
    same "$tag: the desktop view is over all" "$(get view)" "$ox,$oy,$vr,$vb"
    w=$(((l + r) / 2)); h=$(((t + b) / 2))
    same "$tag: wallpaper in the middle of the primary" "$(pixel 640 400)" '#00FF00'
    same "$tag: wallpaper in the middle of the second" "$(pixel $((w + 80)) $((h + 40)))" '#00FF00'
    [ "$(pixel $((w + 110)) $h)" != '#00FF00' ] && ok "$tag: and it ends there" || bad "$tag: the wallpaper on the second is not centered"
    same "$tag: the window on the second is seen" "$(pixel $((l + 200)) $((t + 200)))" '#FF00FF'
    picture
    xdotool mousemove $((l + 150 - ox)) $((t + 180 - oy)) click 1; sleep 1; ask
    same "$tag: a click on it" "$(get click)" "$((l + 150)),$((t + 180))"
    tell max; ask
    same "$tag: maximized" "$(get zoomed)" 1
    # a maximized window's frame lies outside the work area, equally on each side
    same "$tag: over the second monitor's work area" "$(get window | awk -F, -v l=$l -v t=$t -v r=$r -v b=$b \
        '{ f = l - $1; print (f >= 0 && f <= 8 && $2 == t - f && $3 == r + f && $4 == b + f) ? "ok" : $0 }')" ok
    same "$tag: the primary's middle is still the desktop" "$(pixel 640 400)" '#00FF00'
    tell normal; tell full; ask
    same "$tag: full screen" "$(get window)" "$l,$t,$r,$b"
    same "$tag: its last pixel" "$(pixel $((r - 1)) $((b - 1)))" '#FF00FF'
    import -window root "$OUT/$tag-full.png"
    tell normal; tell move $((l + 60)) $((t + 60)) 300 200
}
PARTS=${PARTS:-layouts start settings}
export XDG_CONFIG_HOME=$OUT/config
session; probe
if [[ " $PARTS " = *" layouts "* ]]; then
check right 1280 0 2304 768
tag=unplugged; layout 0x0 off; ox=0; oy=0; ask; picture
same "$tag: monitors" "$(get monitors)" 1
same "$tag: virtual screen" "$(get virtual)" 0,0,1280,800
same "$tag: the desktop view" "$(get view)" 0,0,1280,800
get window | awk -F, '{ exit !($1 < 1280 && $3 > 0 && $2 < 800 && $4 > 0) }' && ok "$tag: the window is on the monitor that is left ($(get window))" ||
    bad "$tag: the window stays outside ($(get window))"
# the window's place, 60,60 on its monitor, is kept when the monitor goes, moves or gets smaller
place() { tag=$1; ask; same "$tag" "$(get window)" "$2"; }
same "$tag: the window keeps its place on the monitor" "$(get window)" 60,60,360,260
layout 0x0 big2 1280x0; check again 1280 0 2304 768
layout 1024x0 big2 0x0; place moved-left -964,60,-664,260
layout 0x0 big2 1280x0; place moved-right 1340,60,1640,260
tell max; layout 0x0 off; tag=unplugged-max; ask
same "$tag: still maximized" "$(get zoomed)" 1
same "$tag: over the primary's work area" "$(get window | awk -F, -v b=$(get tray | cut -d, -f2) \
    '{ f = -$1; print (f >= 0 && f <= 8 && $2 == -f && $3 == 1280 + f && $4 == b + f) ? "ok" : $0 }')" ok
picture; tell normal; ask
get window | awk -F, '{ exit !($1 >= 0 && $3 <= 1280 && $2 >= 0 && $4 <= 800) }' && ok "$tag: restored on the monitor that is left ($(get window))" ||
    bad "$tag: restored outside ($(get window))"
layout 0x0 big2 1280x0; tell move 1340 60 300 200; tell full; layout 0x0 off; place unplugged-full 0,0,1280,800
tell normal; layout 0x0 big2 1280x0; tell move 2000 560 300 200
layout 0x0 small2 1280x0; place smaller-moved 1780,400,2080,600
check smaller 1280 0 2080 600
layout 1024x0 big2 0x0; check left -1024 0 0 768
layout 0x0 big2 100x800; check below 100 800 1124 1568
layout 0x768 big2 0x0; check above 0 -768 1024 0
fi
if [[ " $PARTS " = *" start "* ]]; then
layout 1024x0 big2 0x0
timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
session; probe
check start-left -1024 0 0 768
fi
# Display Properties with both monitors: choose one, change its mode, say no and yes, unplug it with the dialog open
if [[ " $PARTS " = *" settings "* ]]; then
    dask() { rm -f "$C/answer.txt"; tell settings-report; till 20 'grep -q "^end" "$C/answer.txt" 2>/dev/null' || bad "no answer"
        tr -d '\r' <"$C/answer.txt" >"$OUT/answer-$tag.txt"; }
    question() { till 40 'dask; [ "$(get question)" = '$1' ]' || bad "$tag: the question is $(get question), expected $1"; }
    layout 0x0 big2 1280x0; tag=settings
    tell move 1340 60 300 200
    (timeout 600 ./wine rundll32 shell32.dll,Control_RunDLL desk.cpl desk,@Settings /open >/dev/null 2>&1 &)
    till 40 'dask; [ -n "$(get list)" ]' || { bad "$tag: the Settings page does not open"; picture; exit 1; }
    sleep 1; dask; picture
    same "$tag: the list of monitors is shown, the single name not" "$(get list),$(get label)" 1,0
    same "$tag: monitors in it" "$(get count)" 2
    same "$tag: the primary one is chosen" "$(get chosen),$(get resolution)" "1,1280 by 800 pixels"
    same "$tag: nothing to apply" "$(get apply)" 0
    tell settings-monitor 2; tag=settings-second; dask; picture
    same "$tag: chosen" "$(get chosen),$(get resolution)" "2,1024 by 768 pixels"
    same "$tag: still nothing to apply" "$(get apply)" 0
    tell settings-resolution 800 by 600; tag=settings-no; dask
    same "$tag: chosen mode" "$(get resolution),$(get apply)" "800 by 600 pixels,1"
    tell settings-apply; question 1; sleep 1; picture; ask
    same "$tag: the second monitor in the new mode" "$(get monitor)" 1280,0,2080,600
    same "$tag: the primary one as before" "$(get primary)" 0,0,1280,800
    tell answer-no; question 0; sleep 2; ask
    same "$tag: the mode before is back" "$(get monitor)" 1280,0,2304,768
    [ ! -e "$XDG_CONFIG_HOME/wineexplorer/display-layout" ] && ok "$tag: nothing is kept" || bad "$tag: it was kept"
    dask; same "$tag: the page shows it" "$(get chosen),$(get resolution)" "2,1024 by 768 pixels"
    tag=settings-yes; tell settings-resolution 800 by 600; tell settings-apply; question 1; tell answer-yes; question 0; sleep 2; ask; picture
    same "$tag: the second monitor in the new mode" "$(get monitor)" 1280,0,2080,600
    cp "$XDG_CONFIG_HOME/wineexplorer/display-layout" "$OUT/layout.txt" 2>/dev/null
    same "$tag: both are kept for the next logon" "$(cut -d' ' -f1-3,5 "$OUT/layout.txt" 2>/dev/null | tr '\n' ';')" "DUMMY0 0 0 1;DUMMY1 1280 0 0;"
    tag=settings-primary; tell settings-monitor 1; tell settings-resolution 1024 by 768; tell settings-apply; question 1; tell answer-yes; question 0
    sleep 2; ask; picture
    same "$tag: the primary one in the new mode" "$(get primary)" 0,0,1024,768
    echo "INFO the second one is now at $(get monitor)"
    [ "$(get monitor | cut -d, -f1)" -ge 1024 ] && ok "$tag: no overlap" || bad "$tag: the monitors overlap"
    layout 0x0 off; tag=settings-unplugged; ask; echo "INFO unplugged: monitors $(get monitors), primary $(get primary), tray $(get tray)"; dask; picture
    same "$tag: one monitor, its name as before" "$(get list),$(get label),$(get count)" 0,1,0
    get dialog | awk -F, '{ exit !($1 < 1280 && $3 > 0) }' && ok "$tag: the dialog is on the monitor that is left" || bad "$tag: the dialog is outside ($(get dialog))"
    layout 0x0 big2 1280x0; tag=settings-plugged; dask; same "$tag: both again" "$(get list),$(get count)" 1,2
    tell settings-close
    # what the session script does at the next logon with what was kept
    sed -n '/^DISPLAY_PROFILE=/,/^if \[ "\$ACTIVE_OUTPUTS" -le 1/p' "$SELF_DIR/../wine-explorer-session.sh" | sed '$d' >"$OUT/restore.sh"
    cp "$OUT/layout.txt" "$XDG_CONFIG_HOME/wineexplorer/display-layout"
    restore() { (WEXMODE=normal WEXOPTION= WIDTH=; . "$OUT/restore.sh") >"$OUT/restore-$1.txt" 2>&1; xrandr -q >/dev/null
        xrandr --current | grep -oE '^DUMMY[01] connected (primary )?[0-9]+x[0-9]+[+][0-9]+[+][0-9]+' | tr '\n' ';'; }
    layout 1024x0 big2 0x0
    same "logon with the same monitors" "$(restore same)" "DUMMY0 connected primary 1280x800+0+0;DUMMY1 connected 800x600+1280+0;"
    layout 0x0 off
    same "logon with one of them" "$(restore one)" "DUMMY0 connected primary 1280x800+0+0;"
fi
[ "$RC" = 0 ] && echo "PASS x11 two monitors" || echo "FAIL x11 two monitors"
exit $RC
