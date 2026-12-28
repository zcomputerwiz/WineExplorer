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
 (./wine taskmgr >/dev/null 2>&1 &); sleep 5; import -window root $OUT/k-$d-0.png; xdotool mousemove $([ $d = 96 ] && echo 610 227 || echo 581 144) click 1; sleep 2; [ $d = 144 ] || { xdotool mousemove 537 201 click 1; sleep 1; xdotool mousemove 586 281; sleep 0.5; xdotool click 1; sleep 1; }
 for i in 1 2 3 4 5 6; do timeout 9 dd if=/dev/zero of=/dev/null bs=64k 2>/dev/null & done; sleep 3; import -window root $OUT/k-$d-1.png; sleep 8; for i in 1 2 3 4 5 6; do timeout 7 bash -c "while :; do :; done" & done; sleep 5; import -window root $OUT/k-$d-2.png
 xdotool key alt+F4; sleep 2; ./server/wineserver -k; sleep 1
done
echo "PASS pictures"
