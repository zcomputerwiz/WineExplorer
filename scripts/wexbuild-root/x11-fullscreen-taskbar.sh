#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fullscreen-taskbar.sh: does the taskbar come back over a full-screen program in the X11 session (BINT-37), without a
# VM. Set up as the installed session is: an X server (here Xvfb), explorer /shell in Wine's virtual desktop as the window
# manager and no other one. fs-twowin A is full screen, the ordinary window of fs-twowin B lies below it.
#   ROW=below  A, the program in front, gives B the foreground: the taskbar must be topmost again
#   ROW=close  A's full-screen window is destroyed: the taskbar must be topmost again. The window in front is only printed:
#              on the shipped build it is the taskbar in most rounds, not B
#   ROW=mode   A sets a lower display mode and then its window's size, and back: the taskbar must be lowered at the end
# A round whose taskbar was not lowered before the action proves nothing: it is VOID, and a run with no other round fails.
# ROUNDS (default 5, about 8 s each). W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end), KEEP=1
# keeps the prefix. A failed round writes the taskbar's ring (OUT/fsring-N.txt; the shell before BINT-37 has none). Runs
# with other OUT and WINEPREFIX may run at the same time: the X server picks a free display and only that one is stopped.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
ROW=${ROW:-below}; ROUNDS=${ROUNDS:-5}
case $ROW in below|close|mode) ;; *) echo "refusing to run: ROW=$ROW is not below, close or mode"; exit 2 ;; esac
OUT=${OUT:-/root/x11tb-$ROW-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11tb-$ROW-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc Xvfb xdotool
mkdir -p "$OUT"; rm -f "$OUT"/fsring-*.txt "$OUT"/slow-*.txt "$OUT/display"
build_pe fs-twowin -mconsole; build_pe wex-winctl
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; [ "${KEEP:-0}" = 1 ] || rm -rf "$WINEPREFIX"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }   # till TRIES COMMAND
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 3000 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
ctl() { ./wine "Z:$TOOLS/wex-winctl.exe" "$@" 2>>"$OUT/ctl.err" | tr -d '\r'; }
topmost() { ctl tray-z | awk '{print $2}'; }
front() { ctl tray-z | sed 's/^[^"]*//'; }
# the first Windows program in a new session gets the desktop: it has to be the shell, not ctl (BINT-52)
till 240 'xdotool search --name "Wine Desktop" >/dev/null 2>&1' || { lab_evidence desktop "no desktop"; echo "FAIL the shell did not open the desktop"; exit 1; }
till 120 '[ "$(topmost)" = topmost ]' || { lab_evidence taskbar "no taskbar"; echo "FAIL no taskbar"; exit 1; }
sleep 3
A=$OUT/fs-twowin; B=$OUT/fs-other; pass=0; RC=0
for r in $(seq "$ROUNDS"); do
    rm -rf "$A" "$B"; mkdir -p "$A" "$B"
    ./wine "Z:$TOOLS/fs-twowin.exe" "Z:$B" other >/dev/null 2>&1 &
    till 40 'front | grep -q "fs-other second"'; sleep 0.5
    xdotool mousemove 800 450 sleep 0.2 click 1; sleep 0.5
    ./wine "Z:$TOOLS/fs-twowin.exe" "Z:$A" >/dev/null 2>&1 &
    till 40 'front | grep -q "fs-twowin full"'; touch "$A/solo"; sleep 1.5
    before=$(topmost); was=$(front)
    want=topmost; [ $ROW != mode ] || want=notopmost
    if [ $ROW = below ]; then touch "$A/give"; elif [ $ROW = mode ]; then for c in low fit high fit; do touch "$A/$c"; sleep 2; done; else touch "$A/kill"; sleep 0.5; touch "$A/quit"; fi
    sleep 3; after=$(topmost); now=$(front)
    if [ "$before" != notopmost ] || [ "$was" != '"fs-twowin full"' ]; then echo "VOID $ROW $r: before: taskbar $before, in front $was"
    elif [ "$after" != $want ] || { [ $ROW = below ] && [ "$now" != '"fs-other second"' ]; }; then
        RC=1; echo "FAIL $ROW $r: taskbar $after, in front $now"; ctl tray-fsdump >"$OUT/fsring-$r.txt"
    else pass=$((pass + 1)); echo "PASS $ROW $r: taskbar $after, in front $now"; fi
    touch "$A/quit" "$B/quit"; sleep 1
done
[ $pass -gt 0 ] || RC=1
[ $RC = 0 ] && echo "PASS x11 full-screen taskbar $ROW ($pass of $ROUNDS)" || echo "FAIL x11 full-screen taskbar $ROW ($pass of $ROUNDS passed)"
exit $RC
