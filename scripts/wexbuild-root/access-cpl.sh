#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Usage: bash access-cpl.sh WINE_BUILD FIXTURE_PARENT x86_64|i386 96|120
# Capture all five property pages and exercise Apply, Cancel and disabled controls.
set -euo pipefail
trap 'printf "FAIL: %s (status %s)\n" "$BASH_COMMAND" "$?" >&2' ERR
script=$(realpath "$0")
if [[ ${1:-} != --isolated ]]; then
    if [[ $# -ne 4 ]]; then
        echo "Usage: $0 WINE_BUILD FIXTURE_PARENT x86_64|i386 96|120" >&2
        exit 2
    fi
    exec unshare -nm --propagation private bash "$script" --isolated "$@"
fi
shift
build=$(realpath "$1")
arch=$3 dpi=$4
case $arch in
    x86_64) cc=x86_64-w64-mingw32-gcc ;;
    i386) cc=i686-w64-mingw32-gcc ;;
    *) exit 2 ;;
esac
[[ $dpi == 96 || $dpi == 120 ]] || exit 2
cpl=$build/dlls/access.cpl/$arch-windows/access.cpl
[[ -f $cpl ]] || { echo "$cpl is not built" >&2; exit 1; }
work=$(mktemp -d "$2/access-$arch-$dpi.XXXXXX")
echo "Artifacts: $work"
root=$(dirname "$(dirname "$(dirname "$script")")")

export WINEPREFIX="$work/prefix" WINEDLLOVERRIDES=mscoree,mshtml= WINEDEBUG=-all LC_ALL=C
unset WAYLAND_DISPLAY
xp= server= probe=
cleanup()
{
    local pid
    for pid in "$probe" "$server" "$xp"; do
        if [[ -n $pid ]]; then kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; fi
    done
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

mkdir -m 700 "$WINEPREFIX"
mkdir -m 1777 "$work/sockets"
mount --bind "$work/sockets" /tmp/.X11-unix
Xvfb -displayfd 3 -screen 0 1024x768x24 -dpi "$dpi" -noreset -nolisten tcp \
    3>"$work/display" >"$work/xserver.log" 2>&1 &
xp=$!
for i in {1..100}; do [[ ! -s $work/display ]] || break; sleep .05; done
[[ -s $work/display ]] || { echo "Xvfb did not start" >&2; exit 1; }
export DISPLAY=:$(cat "$work/display")

exe=$work/probe.exe
flock -s /mnt/wsl/wex-timing.lock nice -n 19 "$cc" -Wall -O2 -municode \
    -o "$exe" "${script%.sh}-probe.c" -lcomctl32 -luser32 -lgdi32
run() { timeout 30 "$build/wine" "$exe" "$@" || { local rc=$?; echo "Probe $*: status $rc" >&2; return "$rc"; }; }

"$build/server/wineserver" -f -p &
server=$!
sleep .2
kill -0 "$server"
timeout 300 "$build/wine" wineboot -i >"$work/wineboot.log" 2>&1
timeout 30 "$build/wine" reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$dpi" /f
run dpi "$dpi"
run state off

cpl_win="Z:${cpl//\//\\}"
WINEDEBUG=${ACCESS_CPL_DEBUG:--all} "$build/wine" "$exe" show "$cpl_win" >"$work/applet.log" 2>&1 &
probe=$!
window=$(timeout 30 xdotool search --limit 1 --sync --onlyvisible --name '^Accessibility Options$')
timeout 10 xdotool windowfocus --sync "$window"
names=(keyboard sound display mouse general)
for i in "${!names[@]}"; do
    run page "$i"
    sleep .2
    python3 "${script%.sh}-capture.py" "$window" "$work/${names[i]}.png"
done

id()
{
    awk -v name="$1" '$1=="#define" && $2==name {print $3}' "$root/src/dlls/access.cpl/resource.h"
}
click() { run click "$(id "$1")"; }
disabled() { run disabled "$(id "$1")"; }

disabled IDC_SERIAL_BOX
disabled IDC_SERIAL_BUTTON
run page 1
disabled IDC_SENTRY_BOX
disabled IDC_SENTRY_COMBO

modal()
{
    local name=$1 window
    click "$2"
    window=$(timeout 30 xdotool search --limit 1 --sync --onlyvisible --name "^$name$")
    python3 "${script%.sh}-capture.py" "$window" "$work/$3.png"
    run close "$name"
    sleep .15
}
run page 0
modal 'Settings for StickyKeys' IDC_STICKY_BUTTON sticky-settings
modal 'Settings for FilterKeys' IDC_FILTER_BUTTON filter-settings
modal 'Settings for ToggleKeys' IDC_TOGGLE_BUTTON toggle-settings
run page 2
modal 'Settings for High Contrast' IDC_CONTRAST_BUTTON contrast-settings
run page 3
modal 'Settings for MouseKeys' IDC_MOUSE_BUTTON mouse-settings

click IDC_MOUSE_BOX
run page 1
click IDC_SSHOW_BOX
run page 2
click IDC_CONTRAST_BOX
run page 0
click IDC_STICKY_BOX
click IDC_FILTER_BOX
click IDC_TOGGLE_BOX
run apply 0
done_apply=
for i in {1..20}; do
    if timeout 5 "$build/wine" "$exe" applied 0 >/dev/null 2>&1; then done_apply=yes; break; fi
    sleep .5
done
if [[ -z $done_apply ]]; then
    xwininfo -root -tree >&2
    tail -35 "$work/applet.log" >&2
    echo "Apply did not finish; see $work/applet.log" >&2
    exit 1
fi
run state on
run visual-settings on
click IDC_STICKY_BOX
run close 'Accessibility Options'
wait "$probe"; probe=
run state on
echo "PASS: $arch at $dpi DPI, five pages and settings captured; Apply persists, Cancel discards"
