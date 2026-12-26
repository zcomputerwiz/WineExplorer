#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-font-smoothing.sh: the font smoothing setting in a running shell (B320), without a VM: the setting changes as Display
# Properties changes it, and the names under the desktop's icons, the Start button and the clock have to follow without a new
# logon. The default again gives the desktop as it was.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11smooth-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11smooth-pfx} OUT
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc xvfb-run xwininfo import compare
mkdir -p "$OUT"; rm -f "$OUT"/*.png; rm -rf "$OUT/data" "$OUT/config"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" XDG_DATA_HOME=$OUT/data XDG_CONFIG_HOME=$OUT/config
unset WAYLAND_DISPLAY DISPLAY
cat >"$OUT/setsmooth.c" <<'EOC'
#include <windows.h>
#include <stdlib.h>
int main( int argc, char **argv )
{
    UINT how = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;

    if (argc < 3) return 2;
    return !SystemParametersInfoW( SPI_SETFONTSMOOTHINGTYPE, 0, (void *)(UINT_PTR)atoi( argv[2] ), how ) ||
           !SystemParametersInfoW( SPI_SETFONTSMOOTHING, atoi( argv[1] ), NULL, how );
}
EOC
x86_64-w64-mingw32-gcc -o "$OUT/setsmooth.exe" "$OUT/setsmooth.c" -luser32 >"$OUT/build.log" 2>&1 || tool_failed setsmooth "$OUT/build.log"
cd "$W" || exit 2
trap './server/wineserver -k; rm -rf "${WINEPREFIX:?}"' EXIT
cat >"$OUT/inside.sh" <<'EOS'
./wine wineboot -i; timeout 30 ./server/wineserver -w
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell /monitors &)
for i in $(seq 90); do xwininfo -root -tree | grep -q '"explorer.exe".* 1280x[2-9][0-9]+' && break; sleep 1; done; sleep 6
import -window root "$OUT/start.png"
for s in "cleartype 1 2" "off 0 2" "default 1 1"; do
    set -- $s; ./wine "$OUT/setsmooth.exe" $2 $3; echo "$1 $?" >>"$OUT/set.txt"; sleep 5; import -window root "$OUT/$1.png"
done
EOS
rm -f "$OUT/set.txt"
xvfb-run -a -s '-screen 0 1280x800x24' bash "$OUT/inside.sh" >"$OUT/inside.log" 2>&1
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
# the pixels that differ in WxH+X+Y of two pictures; -1 when they cannot be compared
differ() { local n; n=$(compare -metric AE "$OUT/$1.png[$3]" "$OUT/$2.png[$3]" null: 2>&1); n=${n%% *}; [[ $n =~ ^[0-9]+$ ]] && echo "$n" || echo -1; }
[ "$(cut -d' ' -f2 "$OUT/set.txt" 2>/dev/null | tr -d '\n')" = 000 ] && ok "the setting was changed three times" || bad "the setting: $(tr '\n' ';' <"$OUT/set.txt")"
for area in "the icons' names 80x400+0+0" "the Start button 60x30+0+770" ; do
    a=${area##* }; name=${area% *}
    n=$(differ start cleartype "$a"); [ "$n" -gt 0 ] && ok "$name: ClearType changes them ($n)" || bad "$name: ClearType changes nothing ($n)"
    n=$(differ cleartype off "$a"); [ "$n" -gt 0 ] && ok "$name: and off again ($n)" || bad "$name: off changes nothing ($n)"
    n=$(differ start default "$a"); [ "$n" = 0 ] && ok "$name: the default is as at the start" || bad "$name: the default differs from the start ($n)"
done
[ $RC = 0 ] && echo "PASS x11 font smoothing" || echo "FAIL x11 font smoothing (pictures in $OUT)"
exit $RC
