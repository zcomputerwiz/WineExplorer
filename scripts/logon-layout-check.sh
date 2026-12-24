#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# logon-layout-check.sh: keyboard layout indicator and reset to group 0 in msgina's classic logon dialog (B344).
# Drives msgina.dll's logon_show_dialog under Xvfb with logon-layout-test.exe (64 and 32 bit), reading IDC_LOGON_LANG's
# window text directly. The layout is changed with XkbLockGroup; xdotool's keyboard has one layout only, so Alt+Shift itself is
# tested by wexbuild-root/altgr-layout.sh (row "toggle") and by hand.
# Not covered: logonui.exe itself (its user list comes from org.freedesktop.Accounts over system D-Bus, not LightDM's pipes).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL logon-layout-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/logon-layout-out}
export WINEPREFIX=${WINEPREFIX:-/root/logon-layout-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool setxkbmap python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/state*
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -O2 -Wall -I"$SELF_DIR/../src/include" -o "$OUT/test${a#*:}.exe" "$SELF_DIR/logon-layout-test.c" -luser32 \
        >"$OUT/build.log" 2>&1 || tool_failed "logon-layout-test (${a#*:} bit)" "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
# without -noreset the second layout is gone as soon as setxkbmap, the only client, has ended
Xvfb -noreset -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { "$W/server/wineserver" -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot "$W/wine" wineboot -i; timeout 60 "$W/server/wineserver" -w
FAIL=0

set_xkb_group() {
    python3 - "$1" <<'PY'
import ctypes, sys
lib = ctypes.CDLL("libX11.so.6")
lib.XOpenDisplay.restype = ctypes.c_void_p
lib.XOpenDisplay.argtypes = [ctypes.c_char_p]
lib.XkbLockGroup.restype = ctypes.c_int
lib.XkbLockGroup.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint]
lib.XFlush.argtypes = [ctypes.c_void_p]
lib.XCloseDisplay.argtypes = [ctypes.c_void_p]
dpy = lib.XOpenDisplay(None)
if not dpy:
    sys.exit("XOpenDisplay failed")
ok = lib.XkbLockGroup(dpy, 0x0100, int(sys.argv[1]))
lib.XFlush(dpy)
lib.XCloseDisplay(dpy)
sys.exit(0 if ok else 1)
PY
}

open_dlg() {
    local b=$1
    unset P
    rm -f "$OUT/state" "$OUT/state.tmp"
    "$W/wine" "$OUT/test$b.exe" "Z:$OUT/state" >/dev/null 2>&1 & P=$!
    till 80 'WIN=$(xdotool search --onlyvisible --name "^Log On to Windows$" 2>/dev/null | head -1); [ -n "$WIN" ]' || return 1
    till 40 '[ -s "$OUT/state" ]' || return 1
    xdotool windowfocus "$WIN"
}

close_dlg() {
    [ -n "${P:-}" ] || return 0
    xdotool key Escape
    till 40 '! kill -0 $P 2>/dev/null' || { "$W/server/wineserver" -k; }
    unset P
}

for b in 64 32; do
    setxkbmap -layout us,ru -option -option grp:alt_shift_toggle
    if ! open_dlg "$b"; then
        echo "FAIL $b bit: no dialog"; FAIL=1; close_dlg; continue
    fi
    till 24 '[ "$(cat "$OUT/state" 2>/dev/null)" = "EN" ]'   # the first state can be older than the window
    GOT=$(cat "$OUT/state" 2>/dev/null)
    [ "$GOT" = "EN" ] && echo "PASS $b bit: initial layout EN" || { echo "FAIL $b bit: initial layout got '$GOT' (want EN)"; FAIL=1; }

    # Main case: switch directly with XkbLockGroup
    if set_xkb_group 1; then
        till 24 '[ "$(cat "$OUT/state" 2>/dev/null)" = "RU" ]'
        GOT=$(cat "$OUT/state" 2>/dev/null)
        [ "$GOT" = "RU" ] && echo "PASS $b bit: XkbLockGroup(1) -> RU" || { echo "FAIL $b bit: XkbLockGroup(1) got '$GOT' (want RU)"; FAIL=1; }
    else
        echo "FAIL $b bit: XkbLockGroup(1) call failed"; FAIL=1
    fi

    close_dlg
    if ! open_dlg "$b"; then
        echo "FAIL $b bit: reopen failed"; FAIL=1; close_dlg; continue
    fi
    till 24 '[ "$(cat "$OUT/state" 2>/dev/null)" = "EN" ]'
    GOT=$(cat "$OUT/state" 2>/dev/null)
    [ "$GOT" = "EN" ] && echo "PASS $b bit: reopened layout reset to EN" || { echo "FAIL $b bit: reopened layout got '$GOT' (want EN)"; FAIL=1; }

    close_dlg

    setxkbmap -layout us -option
    if ! open_dlg "$b"; then
        echo "FAIL $b bit: single-layout dialog failed"; FAIL=1; close_dlg; continue
    fi
    sleep 1.5   # time for the box to appear, which it must not
    GOT=$(cat "$OUT/state" 2>/dev/null)
    [ "$GOT" = "NONE" ] && echo "PASS $b bit: single layout hides indicator" || { echo "FAIL $b bit: single layout got '$GOT' (want NONE)"; FAIL=1; }
    # a second layout that comes while the dialog is open, as with the first key of a real keyboard
    setxkbmap -layout us,ru -option -option grp:alt_shift_toggle
    till 24 '[ "$(cat "$OUT/state" 2>/dev/null)" = "EN" ]'
    GOT=$(cat "$OUT/state" 2>/dev/null)
    [ "$GOT" = "EN" ] && echo "PASS $b bit: a second layout shows the indicator" || { echo "FAIL $b bit: second layout got '$GOT' (want EN)"; FAIL=1; }
    close_dlg
done
[ $FAIL = 0 ] && { echo "PASS logon-layout-check"; exit 0; }
echo "FAIL logon-layout-check"; exit 1
