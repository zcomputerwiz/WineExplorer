#!/bin/bash
# pictures of Task Manager's and Display Properties' pages at DPIS, themes STYLES
SELF_DIR=$(cd "$(dirname "$0")" && pwd); . "$SELF_DIR/lib-lab-tools.sh"; own_x11_dir "$@"; mkdir -p "$OUT/w"
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1; unset WAYLAND_DISPLAY; cd "$W"
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >/dev/null 2>&1 & X=$!; sleep 3; export DISPLAY=:$(cat "$OUT/display")
trap 'cd $W; ./server/wineserver -k; kill $X; rm -rf "${WINEPREFIX:?}"' EXIT
./wine wineboot -i >/dev/null 2>&1; ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null; ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1); mkdir -p $dir/Luna; s=$SELF_DIR/../../src/resources/themes; cp $s/*.theme $dir/; python3 $SELF_DIR/../build_msstyles.py $s/luna-open $dir/Luna/Luna.msstyles >/dev/null
sys32=$WINEPREFIX/drive_c/windows/system32
for d in ${DPIS:-96 144}; do ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $d /f >/dev/null; ./server/wineserver -k; sleep 1
 (timeout 100 ./wine explorer.exe /desktop=Default,1280x800 /shell >/dev/null 2>&1 &); sleep 8; ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\${STYLE:-Luna}.theme"; sleep 3
 for b in 64 32; do (./wine "C:\\windows\\$([ $b = 32 ] && echo syswow64 || echo system32)\\taskmgr.exe" >/dev/null 2>&1 &); sleep 4
 g=$(xdotool search --name "Task Manager" getwindowgeometry --shell 2>/dev/null | grep "^[XY]=" | tail -2 | tr "\n" " "); echo "$b $d $g"
 xdotool mousemove $([ $d = 96 ] && echo 487 227 || echo 403 144) click 1; sleep 1; import -window root $OUT/tm$b-$d-1.png
 for p in 2 3 4 5; do set -- $([ $d = 96 ] && echo 487 543 610 680 735 227 || echo 403 491 581 678 750 144); xdotool mousemove ${!p} $6 click 1; sleep 3; [ $p != 3 ] || { xdotool key alt+v; sleep 0.5; xdotool key k; sleep 4; }; import -window root $OUT/tm$b-$d-$p.png; done
 ./wine taskkill /f /im taskmgr.exe >/dev/null 2>&1; sleep 1; done
 (./wine control.exe desk.cpl >/dev/null 2>&1 &); sleep 5
 for p in 1 2 3 4; do import -window root $OUT/dp-$d-$p.png; xdotool key ctrl+Tab; sleep 1.5; done; ./server/wineserver -k; sleep 1
done
echo "PASS pictures"
