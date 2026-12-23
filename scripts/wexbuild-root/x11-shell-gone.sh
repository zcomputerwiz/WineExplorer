#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-shell-gone.sh: programs that run while the X11 session's shell is killed and started again must not end (BINT-63),
# without a VM and in three ways: with WINE_X11_RETAIN_DESKTOP=1, as the session scripts have it (the X server keeps the dead
# shell's desktop window), without (a shell started by hand: the desktop window goes, and the programs' X windows with it), and
# "refuse": with it, but the new shell cannot take the old window over and destroys it (WINE_X11_RETAIN_TEST_REFUSE).
# scripts/dwm-survivor-probe.c runs in 64 and 32 bit; it makes new windows when the new shell is up.
# W: the Wine build under test. WAYS (default "1 0 refuse"). COMPOSITION=1: the shell composes the desktop. ROUNDS (default 3) kills per way. OUT, WINEPREFIX
# SAME_ID=1 (with WAYS=0): the new shell's desktop window gets the X id of the dead one's (a client before it leaves with it).
# (made new, removed at the end). SURVIVOR_DEBUG: WINEDEBUG of the programs, into OUT/survivor-*.err. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11gone-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11gone-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools xprop x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb xdotool xwininfo import
mkdir -p "$OUT" "$TOOLS"; rm -f "$OUT/display" "$OUT"/slow-*.txt
for a in x86_64:64 i686:32; do
    ${a%%:*}-w64-mingw32-gcc -municode -mwindows -o "$TOOLS/survivor${a##*:}.exe" "$SELF_DIR/../dwm-survivor-probe.c" -luser32 -lshell32 ||
        { echo "refusing to run: the survivor probe does not build"; exit 2; }
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY WINE_X11_RETAIN_DESKTOP
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
[ "${COMPOSITION:-0}" = 0 ] || for v in Composition DwmService; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f; done
timeout 30 ./server/wineserver -w
C=$WINEPREFIX/drive_c; RC=0
shell() { (case $way in refuse) export WINE_X11_RETAIN_DESKTOP=1 WINE_X11_RETAIN_TEST_REFUSE=1 ;; *) export WINE_X11_RETAIN_DESKTOP=$way ;; esac; timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell-$way.log" 2>&1 &); }
# the shell of this prefix: a program of another run is not ours to kill
shell_pids() { local p; for p in $(pgrep -f 'C:.windows.system32.explorer.exe /desktop=Default'); do
    tr '\0' '\n' </proc/$p/environ 2>/dev/null | grep -qx "WINEPREFIX=$WINEPREFIX" && echo $p; done; }
# taskbars: windows of the shell across the bottom of the desktop (they have no name)
bars() { xwininfo -root -tree 2>/dev/null | grep -c '"explorer.exe".* 1280x[2-9][0-9]+0+7[0-9][0-9] '; }
shown() { local id; for id in $(xdotool search --name '^Survivor A$' 2>/dev/null); do xwininfo -id $id 2>/dev/null | grep -q IsViewable && echo $id; done | wc -l; }
# the client area of the programs' windows (both at the same place) as the screen shows it: the probe's is white
content() { import -window root -crop 1x1+420+320 -depth 8 txt:- 2>/dev/null | grep -io '#[0-9a-f]\{6\}' | head -1; }
desktop_id() { xwininfo -root -tree 2>/dev/null | sed -n 's/^ *\(0x[0-9a-f]*\) "Wine Desktop".*/\1/p' | head -1; }
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
for way in ${WAYS:-1 0 refuse}; do for round in $(seq "${ROUNDS:-3}"); do
    n="retain $way, round $round"
    rm -f "$C"/survivor*; holder=; [ -z "$SAME_ID" ] || { xprop -root -spy >/dev/null 2>&1 & holder=$!; sleep 1; }
    shell
    till 240 '[ "$(bars)" -ge 1 ]' || { bad "$n: no shell"; break; }
    sleep 3
    for a in 64 32; do
        (WINEDEBUG=${SURVIVOR_DEBUG:--all} timeout 150 ./wine "Z:$TOOLS/survivor$a.exe" >"$OUT/survivor$a-$way-$round.err" 2>&1; echo "ended $?" >"$C/survivor$a.end") &
    done
    till 60 'grep -qs "survivor ready" "$C/survivor-64.log" && grep -qs "survivor ready" "$C/survivor-32.log"' || { bad "$n: the programs did not start"; break; }
    sleep 1; before=$(shown); before="$before $(content)"
    old_id=$(desktop_id); kill -9 $(shell_pids) $holder; sleep 4
    for a in 64 32; do
        if [ -e "$C/survivor$a.end" ]; then bad "$n: the $a-bit program ended with the shell: $(grep -a "X Error\|Major opcode\|Resource id" "$OUT/survivor$a-$way-$round.err" | tr -s ' \n' ' ')"
        else ok "$n: the $a-bit program runs on after the shell was killed"; fi
    done
    shell; till 240 '[ -n "$(shell_pids)" ] && [ "$(bars)" -ge 1 ]' || bad "$n: no new shell"
    sleep 6; new_id=$(desktop_id); [ -z "$SAME_ID" ] || [ "$old_id" = "$new_id" ] || bad "$n: SAME_ID, but the desktop window was $old_id and is $new_id"
    touch "$C/survivor.go"
    till 80 '{ [ -e "$C/survivor64.end" ] || grep -qs "survivor done" "$C/survivor-64.log"; } && { [ -e "$C/survivor32.end" ] || grep -qs "survivor done" "$C/survivor-32.log"; }'
    for a in 64 32; do
        miss=; for want in 'iswindow ok' 'findwindow ok' 'newwin ok' 'owned ok' 'taskbarcreated ok' 'trayicon ok' 'survivor done'; do
            grep -qs "^$want" "$C/survivor-$a.log" || miss="$miss '$want'"; done
        if [ -z "$miss" ]; then ok "$n: the $a-bit program goes on with the new shell and makes new windows"
        else bad "$n: the $a-bit program, with the new shell: no$miss; $(cat "$C/survivor$a.end" 2>/dev/null)"; fi
    done
    after=$(shown); after="$after $(content)"
    if [ "$before" = "2 #FFFFFF" ] && [ "$after" = "$before" ]; then ok "$n: both programs' windows are on the screen and drawn"
    else bad "$n: program windows on the screen and the colour in them (want 2 #FFFFFF): '$before' before the kill, '$after' with the new shell"; import -window root "$OUT/shown-$way-$round.png" 2>/dev/null; fi
    touch "$C/survivor.stop"; till 40 '[ -e "$C/survivor64.end" ] && [ -e "$C/survivor32.end" ]'
    kill -9 $(shell_pids) 2>/dev/null; ./server/wineserver -k; timeout 30 ./server/wineserver -w
done; done
[ $RC = 0 ] && echo "PASS x11 shell-gone" || echo "FAIL x11 shell-gone"
exit $RC
