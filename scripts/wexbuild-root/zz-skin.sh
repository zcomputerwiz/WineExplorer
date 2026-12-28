#!/bin/bash
# pictures of the Start menu with each shipped skin at DPIS
SELF_DIR=$(cd "$(dirname "$0")" && pwd); . "$SELF_DIR/lib-lab-tools.sh"; own_x11_dir "$@"; mkdir -p "$OUT/w"
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1; unset WAYLAND_DISPLAY; cd "$W"
Xvfb -noreset -displayfd 3 -screen 0 1600x1000x24 3>"$OUT/display" >/dev/null 2>&1 & X=$!; sleep 3; export DISPLAY=:$(cat "$OUT/display")
trap 'cd $W; ./server/wineserver -k; kill $X; rm -rf "${WINEPREFIX:?}"' EXIT
./wine wineboot -i >/dev/null 2>&1; ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null; ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null
u=$(./wine winepath -u "$(./wine cmd /c echo %APPDATA% 2>/dev/null | tr -d "\r")" 2>/dev/null | tr -d "\r"); ls -d "$WINEPREFIX"/drive_c/users/*/AppData/Roaming; echo "appdata: $u"; mkdir -p "$u/WineExplorer/StartSkins"; cp /root/skins/*.skin* "$u/WineExplorer/StartSkins/" || { echo "FAIL no skins"; exit 1; }; ls "$u/WineExplorer/StartSkins"
for d in ${DPIS:-96 120 144}; do for st in 1 0; do
 ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $d /f >/dev/null
 ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v Start_Style /t REG_DWORD /d $st /f >/dev/null; ./server/wineserver -k; sleep 1
 (timeout 120 ./wine explorer.exe /desktop=Default,1600x1000 /shell >/dev/null 2>&1 &); sleep 9
 [ $st = 1 ] && list="None Metallic7 Midnight7 ClassicSkin7" || list="None ClassicSkin Metro"
 for s in $list; do
  ./wine reg add 'HKCU\Software\WineExplorer\StartMenu' /v Skin /t REG_SZ /d $s /f >/dev/null
  xdotool mousemove 25 988 click 1; sleep 2.5; [ $st = 1 ] && { xdotool mousemove 100 700; sleep 0.5; }
  import -window root $OUT/s-$d-$st-$s.png; xdotool key Escape; sleep 0.5; xdotool key Escape; sleep 1
 done; ./server/wineserver -k; sleep 1
done; done
echo "PASS pictures"
