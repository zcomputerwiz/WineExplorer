#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-shell-kill.sh: the shell, and programs with the front, killed in the X11 session, without a VM: the same wineserver
# afterwards, and a window in front that takes keys (lib-shell-kill.sh has the rounds; the Wayland session's are
# CASE=shell-kill of wayland-placement-cases.sh). Set up as x11-fullscreen-taskbar.sh.
# W: the Wine build under test. BITS=32: the 32-bit shell. ROUNDS (default 5) for the shell, PROGRAM_ROUNDS (default 3) for each kind of program end.
# OUT, WINEPREFIX (made new, removed at the end), KEEP=1 keeps the prefix. The last line is PASS or FAIL. A setup step that
# hangs leaves OUT/slow-STEP.txt (lab_step in lib-lab-tools.sh).
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11sk-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11sk-pfx}
SHELL_EXE=explorer.exe; [ "${BITS:-64}" != 32 ] || SHELL_EXE='C:\windows\syswow64\explorer.exe'
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc Xvfb xdotool
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/slow-*.txt
build_pe fs-twowin -mconsole; build_pe wex-winctl; TWOWIN=$TOOLS/fs-twowin.exe
. "$SELF_DIR/lib-shell-kill.sh"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
export WINE_X11_RETAIN_DESKTOP=1   # as the session scripts: the programs' windows outlive the shell
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; [ "${KEEP:-0}" = 1 ] || rm -rf "$WINEPREFIX"; }
trap finish EXIT
sk_till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
ctl() { ./wine "Z:$TOOLS/wex-winctl.exe" "$@" 2>>"$OUT/ctl.err" | tr -d '\r'; }
sk_wine() { ./wine "$@"; }
sk_shell() { (timeout 3000 ./wine "$SHELL_EXE" /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); }
sk_key() { xdotool key a; }
sk_click() { xdotool mousemove 800 450 sleep 0.2 click 1; }
sk_shell
# the first Windows program in a new session gets the desktop: it has to be the shell, not ctl (BINT-52)
sk_till 240 'xdotool search --name "Wine Desktop" >/dev/null 2>&1' || { lab_evidence desktop "no desktop"; echo "FAIL the shell did not open the desktop"; exit 1; }
sk_till 120 '[ "$(sk_topmost)" = topmost ]' || { lab_evidence taskbar "no taskbar"; echo "FAIL no taskbar"; exit 1; }
sleep 3
shell_kill_rounds "${ROUNDS:-5}" "${PROGRAM_ROUNDS:-3}"; RC=$?
[ $RC = 0 ] && echo "PASS x11 shell-kill" || { import -window root "$OUT/end.png" 2>/dev/null; echo "FAIL x11 shell-kill"; }
exit $RC
