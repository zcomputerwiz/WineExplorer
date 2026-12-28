#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-two-monitors.sh: the X11 session's desktop on two monitors of different sizes (BINT-65), without a VM: Xorg with the
# dummy driver has the outputs. The second one is put right of the primary, left of it, below it and in another mode,
# and unplugged and plugged again, all with the shell running; then the shell starts with it on the left. Each time: the
# monitors and work areas programs see, taskbar on the primary only, desktop view over all, wallpaper on each, a window
# maximized and full screen on the second, a click there, and where the window goes when its monitor goes. An icon dragged to the
# second monitor stays there when a folder option changes (shell-setting.c).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). SHELL_ARGS: default "/shell /monitors", as the
# session script has it. PARTS: default "layouts place metrics plug icons restart start settings one dock dark"; "composition"
# (all effects on, in a run of its own) and BITS=32 (the test window as a 32-bit program) by request. Needs xserver-xorg-core and xserver-xorg-video-dummy. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11two-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11two-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xorg xrandr xdotool import convert
mkdir -p "$OUT" "$TOOLS"; rm -rf "$OUT/display" "$OUT/config"
CC=x86_64-w64-mingw32-gcc; [ "${BITS:-64}" = 64 ] || CC=i686-w64-mingw32-gcc
$CC -municode -mwindows -o "$TOOLS/two-monitors.exe" "$SELF_DIR/../two-monitors.c" -luser32 -lgdi32 >"$OUT/build.log" 2>&1 ||
    tool_failed two-monitors "$OUT/build.log"
x86_64-w64-mingw32-gcc -municode -o "$TOOLS/shell-setting.exe" "$SELF_DIR/../shell-setting.c" -lshell32 >"$OUT/build.log" 2>&1 ||
    tool_failed shell-setting "$OUT/build.log"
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
if [[ " ${PARTS:-} " = *" composition "* ]]; then
    for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects AltTabThumbnails TaskbarThumbnails; do
        lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
    done
fi
for d in "$C"/users/*/Desktop; do [ ! -d "$d" ] || echo "a file on the desktop" >"$d/probe.txt"; done
timeout 30 ./server/wineserver -w
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
same() { if [ "$2" = "$3" ]; then ok "$1 ($2)"; else bad "$1: $2, expected $3"; fi; }
tell() { echo "$*" >"$C/cmd.new"; mv "$C/cmd.new" "$C/cmd.txt"; till 20 '[ ! -e "$C/cmd.txt" ]' || bad "the test window does not answer ($*)"; sleep 1; }
ask() { rm -f "$C/answer.txt"; tell report; till 20 '[ -s "$C/answer.txt" ]' || bad "no answer"; tr -d '\r' <"$C/answer.txt" >"$OUT/answer-$tag.txt"; }
get() { sed -n "s/^$1 //p" "$OUT/answer-$tag.txt" | head -1; }
# the colour of the screen at a Win32 point; the X screen starts at the upper left corner of all monitors
pixel() { import -window root -crop 1x1+$(($1 - ox))+$(($2 - oy)) -depth 8 txt:- 2>/dev/null | grep -io '#[0-9a-f]\{6\}' | head -1; }
picture() { import -window root "$OUT/$tag.png"; }
session() { (timeout 1500 ./wine explorer.exe /desktop=Default,${DESK:-2304x800} ${SHELL_ARGS:-/shell /monitors} >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* ${WIDE:-1280}x[2-9][0-9]+"' || bad "no taskbar"; sleep 4; }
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
    [ "$(pixel 640 795)" != "$(pixel 640 700)" ] && ok "$tag: and seen there" || bad "$tag: the taskbar is not seen on the primary one"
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
    # the primary's pixels next to the second monitor, on the left or the right: nothing of a window that covers the second,
    # nor of a maximized one, whose frame reaches over the edge (BINT-82), with composition and without.
    beside=; [ $l = 1280 ] && beside=40x500+1240+100; [ $r = 0 ] && beside=40x500+$((0 - ox))+100
    strip() { import -window root -crop $beside +repage -depth 8 rgb:- | sha256sum; }
    tell move $((l + 300)) $((t + 200)) 300 200; [ ! "$beside" ] || clean=$(strip)
    tell max; ask
    [ ! "$beside" ] || same "$tag: maximized, nothing of it on the primary" "$(strip)" "$clean"
    same "$tag: maximized" "$(get zoomed)" 1
    # a maximized window's frame lies outside the work area, equally on each side
    same "$tag: over the second monitor's work area" "$(get window | awk -F, -v l=$l -v t=$t -v r=$r -v b=$b \
        '{ f = l - $1; print (f >= 0 && f <= 8 && $2 == t - f && $3 == r + f && $4 == b + f) ? "ok" : $0 }')" ok
    same "$tag: the primary's middle is still the desktop" "$(pixel 640 400)" '#00FF00'
    tell normal; tell full; ask
    same "$tag: full screen" "$(get window)" "$l,$t,$r,$b"
    same "$tag: its last pixel" "$(pixel $((r - 1)) $((b - 1)))" '#FF00FF'
    [ ! "$beside" ] || same "$tag: full screen, nothing of it on the primary" "$(strip)" "$clean"
    import -window root "$OUT/$tag-full.png"
    tell normal; tell move $((l + 60)) $((t + 60)) 300 200
}
PARTS=${PARTS:-layouts place metrics plug icons restart start settings one dock dark}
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
if [[ " $PARTS " = *" composition "* ]]; then
    ps -C dwm.exe >/dev/null 2>&1 && ok "composition: the DWM runs" || bad "composition: no dwm.exe"
    layout 1024x0 big2 0x0; check composition-left -1024 0 0 768
    # Alt+Tab and the taskbar's preview, for the eye (previews-*.png): the window is on the second monitor
    (timeout 60 ./wine notepad.exe >/dev/null 2>&1 &); sleep 4
    for i in 1 2; do # the first one of a session can come up empty (cured by claude/dwm-early-effects)
        xdotool keydown Alt_L key Tab; sleep 3; tag=previews-alttab$i; picture; xdotool keyup Alt_L; sleep 1
    done
    xdotool mousemove $((160 - ox)) $((785 - oy)); sleep 2.5; tag=previews-taskbar; picture; xdotool mousemove $((640 - ox)) $((400 - oy))
    timeout 30 ./wine taskkill /f /im notepad.exe >/dev/null 2>&1; sleep 1
    layout 0x0 off; tag=composition-unplugged; ask; picture; same "$tag: the window is on the one that is left" "$(get window)" 60,60,360,260
    layout 0x0 big2 1280x0; check composition-right 1280 0 2304 768
fi
if [[ " $PARTS " = *" place "* ]]; then
    # GetWindowPlacement and SetWindowPlacement on each monitor, with bars that take a part of the left or the top (B385), as on Windows
    $CC -O2 -municode -o "$C/place.exe" "$SELF_DIR/../placement-monitors-probe.c" -lshell32 -luser32 || tool_failed placement-monitors
    for l in "right 1280x0 pS" "left -1024x100 sP"; do
        set -- $l; case $1 in right) layout 0x0 big2 1280x0;; left) layout 1024x0 big2 0x100;; esac
        timeout 200 ./wine 'C:\place.exe' "C:\\place-$1.txt" $3 >/dev/null 2>&1; cp "$C/place-$1.txt" "$OUT/"
        python3 "$SELF_DIR/../check-placement-monitors.py" "$OUT/place-$1.txt" || RC=1
    done
    layout 0x0 big2 1280x0
fi
if [[ " $PARTS " = *" metrics "* ]]; then
    for x in left right; do
        if [ $x = left ]; then layout 1024x0 big2 0x0; ox=-1024; else layout 0x0 big2 1280x0; ox=0; fi; oy=0
        [ $x = left ] && l=-1024 || l=1280
        tag=span-$x; tell span; ask; picture
        same "$tag: a window over the virtual screen" "$(get window)" "$ox,0,$((ox + 2304)),800"
        same "$tag: seen on the primary" "$(pixel 640 400)" '#FF00FF'
        same "$tag: seen on the second" "$(pixel $((l + 500)) 400)" '#FF00FF'
        tag=primary-$x; tell primary; ask; picture
        same "$tag: a full-screen window that knows only the primary" "$(get window)" 0,0,1280,800
        same "$tag: over the taskbar" "$(pixel 640 790)" '#FF00FF'
        [ "$(pixel $((l + 500)) 300)" != '#FF00FF' ] && ok "$tag: not on the second" || bad "$tag: it is on the second"
        tell normal; tell move 100 100 300 200
    done
fi
if [[ " $PARTS " = *" plug "* ]]; then
    # from one monitor to two and back, while a window is maximized or full screen on the first
    # colours in the 40 pixels from that Win32 x on: one where there is only the desktop
    edge() { import -window root -crop 40x500+$(($1 - ox))+100 +repage -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | sort -u | wc -l; }
    for x in max full; do
        layout 0x0 off; ox=0; oy=0; tell normal; tell move 100 100 300 200; tell $x; tag=plug-$x; ask; before=$(get window)
        layout 0x0 big2 1280x0; ask; picture
        same "$tag: two monitors, the window as before" "$(get monitors) $(get window)" "2 $before"
        same "$tag: the second shows the desktop" "$(pixel 1792 384)" '#00FF00'
        same "$tag: and at its edge too, nothing of the window" "$(edge 1280)" 1
        layout 1024x0 big2 0x0; ox=-1024; ask
        same "$tag: the second one on the left, the window as before" "$(get window)" "$before"
        same "$tag: seen in its middle" "$(pixel 640 400)" '#FF00FF'
        same "$tag: the second shows the desktop there" "$(pixel -512 384)" '#00FF00'
        same "$tag: and at its edge too, nothing of the window" "$(edge -40)" 1
        layout 0x0 off; ox=0; ask; same "$tag: one monitor again" "$(get monitors) $(get window)" "1 $before"
        tell normal; tell move 100 100 300 200
    done
    # a program that asks to be maximized over both monitors (WM_GETMINMAXINFO) is seen on both
    layout 0x0 big2 1280x0; tag=max-both; tell both; ask; picture
    same "$tag: maximized" "$(get zoomed)" 1
    get window | awk -F, '{ exit !($1 <= 0 && $3 >= 2304) }' && ok "$tag: over both ($(get window))" || bad "$tag: not over both ($(get window))"
    same "$tag: seen on the primary" "$(pixel 640 400)" '#FF00FF'
    same "$tag: seen on the second" "$(pixel 1792 384)" '#FF00FF'
    tell normal; tell move 100 100 300 200
fi
if [[ " $PARTS " = *" icons "* ]]; then
    layout 1024x0 big2 0x0; ox=-1024; oy=0; tell normal; tell move 700 500 300 200; tag=icons; picture
    # colours in a cell of 81 x 81: one where there is only the desktop
    colours() { import -window root -crop 81x81+$(($1 - ox))+$(($2 - oy)) +repage -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | sort -u | wc -l; }
    [ "$(colours 0 0)" -gt 5 ] && ok "$tag: an icon in the primary's first cell" || bad "$tag: no icon in the primary's first cell"
    same "$tag: none on the second" "$(colours -619 162)" 1
    xdotool mousemove $((40 - ox)) $((30 - oy)) mousedown 1; sleep 0.3
    for p in "20 60" "-100 100" "-400 150" "-579 192"; do set -- $p; xdotool mousemove $(($1 - ox)) $(($2 - oy)); sleep 0.2; done
    xdotool mouseup 1; sleep 1; xdotool mousemove $((640 - ox)) $((700 - oy)) click 1; sleep 1; tag=icons-dragged; picture
    same "$tag: its cell is empty" "$(colours 0 0)" 1
    n=$(import -window root -crop 200x200+$((-680 - ox))+$((100 - oy)) +repage -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | sort -u | wc -l)
    [ "$n" -gt 5 ] && ok "$tag: it is on the second" || bad "$tag: it is not on the second"
    # a folder option changes and the desktop makes its icons anew: the one on the second monitor stays there
    around() { import -window root -crop 200x200+$(($1 - ox))+$(($2 - oy)) +repage -depth 8 rgb:- | sha256sum; }
    option() { lab_step "option-$1-$2" ./wine "Z:$TOOLS/shell-setting.exe" $1 $2; sleep 2; }
    before=$(around -680 100); label=$(around 0 0; around 0 200; around 0 400); option extensions 1; tag=icons-option-left; picture
    same "$tag: the icon on the second, left of the primary, stays" "$(around -680 100)" "$before"
    same "$tag: its old cell stays empty" "$(colours 0 0)" 1
    [ "$(around 0 0; around 0 200; around 0 400)" != "$label" ] && ok "$tag: the option took effect (a name has its extension)" || bad "$tag: the option changed nothing"
    layout 0x0 off; ox=0; tag=icons-unplugged; picture
    n=$(import -window root -crop 243x700+0+0 +repage -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | sort -u | wc -l)
    [ "$n" -gt 5 ] && ok "$tag: it is back on the monitor that is left" || bad "$tag: it is gone with its monitor"
    layout 0x0 big2 1280x0
    # the same on the right, where the places are beyond the primary's width
    xdotool mousemove 40 30 mousedown 1; sleep 0.3
    for p in "60 60" "700 100" "1500 150" "1741 192"; do set -- $p; xdotool mousemove $1 $2; sleep 0.2; done
    xdotool mouseup 1; sleep 1; xdotool mousemove 640 700 click 1; sleep 1; tag=icons-dragged-right; picture
    n=$(import -window root -crop 200x200+1640+100 +repage -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | sort -u | wc -l)
    [ "$n" -gt 5 ] && ok "$tag: it is on the second" || bad "$tag: it is not on the second"
    before=$(around 1640 100); option extensions 0; tag=icons-option-right; picture
    same "$tag: the icon on the second, right of the primary, stays" "$(around 1640 100)" "$before"
fi
if [[ " $PARTS " = *" restart "* ]]; then
    # the shell ends and starts again; the programs of the desktop stay
    layout 1024x0 big2 0x0; ox=-1024; oy=0; tell normal; tell move -900 60 300 200
    timeout 30 ./wine taskkill /f /im explorer.exe >/dev/null 2>&1; sleep 3
    session; tag=restart; ask
    same "$tag: the window is where it was" "$(get window)" -900,60,-600,260
    check restarted -1024 0 0 768
fi
if [[ " $PARTS " = *" start "* ]]; then
layout 1024x0 big2 0x0
timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
session; probe
check start-left -1024 0 0 768
fi
# Display Properties with both monitors: choose one, change its mode, say no and yes, unplug it with the dialog open
dsettings() {   # the Settings page: open it, ask it
    dask() { rm -f "$C/answer.txt"; tell settings-report; till 20 'grep -q "^end" "$C/answer.txt" 2>/dev/null' || bad "no answer"
        tr -d '\r' <"$C/answer.txt" >"$OUT/answer-$tag.txt"; }
    question() { till 40 'dask; [ "$(get question)" = '$1' ]' || bad "$tag: the question is $(get question), expected $1"; }
}
if [[ " $PARTS " = *" settings "* ]]; then
    dsettings; layout 0x0 big2 1280x0; ox=0; oy=0; tag=settings
    tell move 1340 60 300 200
    (timeout 600 ./wine rundll32 shell32.dll,Control_RunDLL desk.cpl desk,@Settings /open >/dev/null 2>&1 &)
    till 40 'dask; [ -n "$(get list)" ]' || { bad "$tag: the Settings page does not open"; picture; exit 1; }
    sleep 1; dask; picture
    same "$tag: the list of monitors is shown, the single name not" "$(get list),$(get label)" 1,0
    same "$tag: monitors in it" "$(get count)" 2
    same "$tag: the primary one is chosen" "$(get chosen),$(get resolution)" "1,1280 by 800 pixels"
    same "$tag: nothing to apply" "$(get apply)" 0
    # the picture: the second monitor is in its right part, the primary in the left one
    pick() { local r; IFS=, read -ra r <<<"$(get picture)"
        xdotool mousemove $((r[0] + (r[2] - r[0]) * $1 / 100 - ox)) $(((r[1] + r[3]) / 2 - oy)) click 1; sleep 1; dask; }
    tag=settings-click; dask; pick 80; same "$tag: a click on the second one chooses it" "$(get chosen),$(get resolution)" "2,1024 by 768 pixels"
    pick 25; same "$tag: and on the primary one that" "$(get chosen),$(get resolution)" "1,1280 by 800 pixels"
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
    same "$tag: with their rotation" "$(cut -d' ' -f6 "$OUT/layout.txt" | tr '\n' ';')" "normal;normal;"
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
    # a turned one, if this X server can turn them
    layout 0x0 big2 1280x0
    if xrandr --output DUMMY1 --rotate left --pos 1280x0 2>/dev/null && xrandr --current | grep -q '^DUMMY1 connected 768x1024'; then
        printf 'DUMMY0 0 0 59810 1 normal 1280x800\nDUMMY1 1280 0 60000 0 left big2\n' >"$XDG_CONFIG_HOME/wineexplorer/display-layout"
        xrandr --output DUMMY1 --rotate normal
        same "logon with a turned one" "$(restore turned)" "DUMMY0 connected primary 1280x800+0+0;DUMMY1 connected 768x1024+1280+0;"
        xrandr --output DUMMY1 --rotate normal
    else echo "INFO this X server does not turn a monitor"; fi
fi
if [[ " $PARTS " = *" one "* ]]; then
    # a session with one monitor, as most have it: /monitors must not change anything
    dsettings; layout 0x0 off; ox=0; oy=0; rm -f "$XDG_CONFIG_HOME/wineexplorer/display-layout"
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    : >"$OUT/shell.log"; WINEDEBUG=err+explorer DESK=1280x800 session; probe; tag=one; ask
    same "$tag: one monitor" "$(get monitors),$(get primary)" 1,0,0,1280,800
    same "$tag: no error of explorer's at the start" "$(grep -c 'err:explorer' "$OUT/shell.log")" 0
    for m in "800 600" "640 480" "1280 800"; do set -- $m; tag=one-$1; tell mode $1 $2; sleep 2; ask; picture
        same "$tag: a program changes the mode" "$(get change),$(get monitors),$(get primary)" "0,1,0,0,$1,$2"
        same "$tag: the desktop and the taskbar follow" "$(get view) $(get tray | cut -d, -f3,4)" "0,0,$1,$2 $1,$2"
    done
    # the only monitor off for a while: nothing moves, and the screen has a size all the time
    for x in normal max mode; do
        tell normal; tell move 100 100 300 200
        case $x in max) tell max ;; mode) tell mode 800 600; sleep 2 ;; esac
        tag=one-$x-before; ask; before="$(get window) $(get primary) $(get view)"
        for i in "off --off" "on --mode 1280x800 --pos 0x0 --primary"; do set -- $i; tag=one-$x-$1; shift
            xrandr --output DUMMY0 "$@"; xrandr -q >/dev/null; sleep 3; ask
            same "$tag" "$(get window) $(get primary) $(get view)" "$before"
        done
        [ $x != mode ] || { tell mode 1280 800; sleep 2; }
    done
    tell normal
    tag=one-settings
    (timeout 600 ./wine rundll32 shell32.dll,Control_RunDLL desk.cpl desk,@Settings /open >/dev/null 2>&1 &)
    till 40 'dask; [ -n "$(get list)" ]' || bad "$tag: the Settings page does not open"
    same "$tag: a name, no list" "$(get list),$(get label)" 0,1
    tag=one-no; tell settings-resolution 1024 by 768; tell settings-apply; question 1; ask; same "$tag: the new mode" "$(get primary)" 0,0,1024,768
    tell answer-no; question 0; sleep 1; xrandr -q >/dev/null; sleep 3; ask; same "$tag: the one before is back" "$(get primary)" 0,0,1280,800
    tag=one-yes; tell settings-resolution 1024 by 768; tell settings-apply; question 1; tell answer-yes; question 0; sleep 2; ask; picture
    same "$tag: the new mode stays" "$(get primary) $(get tray | cut -d, -f3,4)" "0,0,1024,768 1024,768"
    tell settings-close
fi
if [[ " $PARTS " = *" dark "* ]]; then
    # the session starts while its only monitor is off (B321): programs have a screen all the same, and get the monitor's size
    # when it comes on. The display's state is kept while the server runs, so this starts with a new one.
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    xrandr --output DUMMY1 --off --output DUMMY0 --off; xrandr -q >/dev/null; sleep 1; ox=0; oy=0
    DESK=1280x800 WIDE='[1-9][0-9]*' session; probe
    tag=dark-off; ask
    same "$tag: a screen" "$(get monitors) $(get primary | sed 's/^0,0,[1-9][0-9]*,[1-9][0-9]*$/ok/')" "1 ok"
    same "$tag: a work area" "$(get primarywork | sed 's/^0,0,[1-9][0-9]*,[1-9][0-9]*$/ok/')" ok
    echo "INFO the screen is $(get primary), the work area $(get primarywork)"
    tell move 100 100 300 200; layout 0x0 off; tag=dark-on; ask; picture
    same "$tag: the monitor's size" "$(get monitors) $(get primary) $(get view)" "1 0,0,1280,800 0,0,1280,800"
    same "$tag: the taskbar" "$(get tray | cut -d, -f3,4)" "1280,800"
    same "$tag: the window as before" "$(get window)" 100,100,400,300
fi
if [[ " $PARTS " = *" dock "* ]]; then
    # a laptop: starts with its panel alone, gets a second, other monitor, goes on with that one, and comes back
    layout 0x0 off; ox=0; oy=0
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    DESK=1280x800 session; probe
    layout 0x0 big2 1280x0; tag=dock-both; ask; same "$tag" "$(get monitors) $(get primary) $(get monitor)" "2 0,0,1280,800 1280,0,2304,768"
    for r in closed again; do
        xrandr --output DUMMY0 --off --output DUMMY1 --mode big2 --pos 0x0 --primary; xrandr -q >/dev/null; sleep 3
        tag=dock-$r; ask; picture
        same "$tag: the other monitor alone" "$(get monitors) $(get primary)" "1 0,0,1024,768"
        same "$tag: desktop and taskbar" "$(get view) $(get tray | cut -d, -f3,4)" "0,0,1024,768 1024,768"
        same "$tag: the work area" "$(get primarywork)" "0,0,1024,$(get tray | cut -d, -f2)"
        layout 0x0 off; tag=dock-$r-back; ask; picture
        same "$tag: the first one alone" "$(get monitors) $(get primary) $(get view)" "1 0,0,1280,800 0,0,1280,800"
        layout 0x0 big2 1280x0
    done
    # two, both off, the first one on again
    tell move 100 100 300 200; xrandr --output DUMMY0 --off --output DUMMY1 --off; xrandr -q >/dev/null; sleep 3
    tag=dock-all-off; ask; same "$tag" "$(get monitors) $(get primary) $(get window)" "1 0,0,1280,800 100,100,400,300"
    layout 0x0 off; tag=dock-one-on; ask; same "$tag" "$(get monitors) $(get primary) $(get window)" "1 0,0,1280,800 100,100,400,300"
fi
[ "$RC" = 0 ] && echo "PASS x11 two monitors" || echo "FAIL x11 two monitors"
exit $RC
