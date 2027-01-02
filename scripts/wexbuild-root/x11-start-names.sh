#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-start-names.sh: the Start menu with two columns for programs that read the screen, in the X11 session, without a VM: every entry
# with its name, kind, place and state against the settings, the events, the default action, and mouse and keyboard as two things.
# W: the Wine build under test. BITS=32: the probe is a 32-bit program. DPI (default 96). OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11startnames-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11startnames-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import xdotool $CC
DPI=${DPI:-96}
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$CC -O2 -Wall -municode -o "$OUT/names.exe" "$SELF_DIR/../start-menu-probe.c" -loleacc -lole32 -loleaut32 -luuid -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x1000x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
probe() { timeout 60 ./wine "$OUT/names.exe" "$@" 2>/dev/null | tr -d '\r'; }
reg() { lab_step "reg-$2" ./wine reg add "$1" /v "$2" /t "$3" /d "$4" /f; }
explorer='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer'
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg 'HKCU\Software\Wine\Drivers' Graphics REG_SZ x11
reg 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
reg 'HKCU\Control Panel\Desktop' LogPixels REG_DWORD "$DPI"
timeout 30 ./server/wineserver -w || ./server/wineserver -k
shell() { (timeout 900 ./wine explorer.exe /desktop=Default,1280x1000 /shell >>"$OUT/shell.log" 2>&1 &); sleep 12; }
restart() { timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w; }
away() { xdotool mousemove 1200 300; sleep 0.5; }           # the mouse on the desktop
visible() { probe place Search | grep -q '^[0-9]'; }
opened()        # opened by the mouse, which then leaves
{
    local i; for i in 1 2 3; do visible && return; xdotool mousemove 20 $((1000 - 14 * DPI / 96)) click 1; sleep 1; away; done
    echo "FAIL the menu does not open"; fails=$((fails + 1))
}
closed() { local i; for i in 1 2 3 4; do visible || return; xdotool key Escape; sleep 0.7; done; }
at() { local x y; read -r x y <<<"$(probe place "$1")"; xdotool mousemove "$x" "$y"; sleep 0.7; }
marks() { probe list | grep -o '".*" .*\(focus\|mouse\).*' | sed 's/ = .*//' | grep -v '^"Start menu"' | tr '\n' ';'; }
entries() { probe list | sed 1d | cut -d' ' -f2- | sed 's/ focus//; s/ mouse//; s/ = .*//'; }

shell; opened
import -window root "$OUT/menu.png"
cat >"$OUT/want.txt" <<'EOF'
item "Internet"
item "E-mail"
separator ""
item "Windows Media Player"
item "Notepad"
item "Calculator"
item "Paint"
item "Command Prompt"
item "All Programs" submenu
item "My Documents"
item "My Recent Documents" submenu
item "My Pictures"
item "My Music"
item "My Computer"
item "My Network Places"
separator ""
item "Control Panel"
item "Set Program Access and Defaults" gray
item "Connect To" submenu
item "Printers and Faxes"
separator ""
item "Help and Support" gray
item "Search"
item "Run..."
item "Turn Off Computer"
item "Log Off"
EOF
entries >"$OUT/got.txt"
check "every entry with name, kind and state" "$(diff "$OUT/want.txt" "$OUT/got.txt" | tr '\n' ';')" ""
check "the second line of Internet" "$(probe list | grep '"Internet"' | sed 's/.* = //')" "Web Browser"
probe check >"$OUT/check.txt"; cat "$OUT/check.txt"
[ "$(grep -c "^PASS\|^FAIL" "$OUT/check.txt")" = 12 ]; check "all questions were answered" $? 0
fails=$((fails + $(grep -c ^FAIL "$OUT/check.txt")))
# UI Automation: the same entries, without what it does not know
probe uia >"$OUT/uia.txt"
check "UI Automation sees the same" "$(sed 's/ submenu//' "$OUT/want.txt" | diff - "$OUT/uia.txt" | tr '\n' ';')" ""

# mouse and keyboard
check "nothing is marked at first" "$(marks)" ""
at Calculator; check "the mouse takes the focus along" "$(marks)" '"Calculator" focus mouse;'
xdotool key Down; sleep 0.7
check "the keyboard moves the focus, the mouse stays" "$(marks)" '"Calculator" mouse;"Paint" focus;'
probe focus "My Music" >"$OUT/focus.txt"; check "a program can give the focus" "$(cat "$OUT/focus.txt") $(marks)" 'ok "Calculator" mouse;"My Music" focus;'
check "but not to a gray entry" "$(probe focus "Help and Support") $(probe run "Help and Support")" "refused refused"
xdotool mousemove_relative 1 0; sleep 0.7; check "a mouse that moves takes the focus back" "$(marks)" '"Calculator" focus mouse;'
away; check "nothing is marked when it leaves" "$(marks)" ""

# a submenu: the call comes back although the menu waits for the user
check "a submenu is opened" "$(probe run "My Recent Documents")" ok; sleep 1
check "the entry says so" "$(probe list | grep -c '"My Recent Documents" submenu open focus')" 1
xdotool key Escape; sleep 0.7; check "and closed again" "$(probe list | grep -c '"My Recent Documents" submenu focus')" 1
closed

# events in their order; then the entry taken out of the list by the user
opened; closed; away
(timeout 60 ./wine "$OUT/names.exe" events 30 >"$OUT/events-raw.txt" 2>/dev/null &)     # no pipe: it would hold the lines back
till 30 'grep -q ^ready "$OUT/events-raw.txt"' || echo "NOTE the events probe is not ready"
xdotool mousemove 20 $((1000 - 14 * DPI / 96)) click 1; sleep 2; xdotool key Down; sleep 1; xdotool key Down; sleep 1; at Notepad
xdotool click 3; sleep 1; xdotool key f; sleep 2; away
entries >"$OUT/less.txt"; check "an entry taken out is gone" "$(diff "$OUT/got.txt" "$OUT/less.txt" | grep '^[<>]' | tr '\n' ';')" '< item "Notepad";'
xdotool key Escape; till 40 'grep -q ^closed "$OUT/events-raw.txt"'; sleep 1; tr -d '\r' <"$OUT/events-raw.txt" >"$OUT/events.txt"
check "events, MSAA" "$(grep -v '^uia\|^ready' "$OUT/events.txt" | uniq | tr '\n' ';')" \
    'open;focus "Start menu";focus "Internet";focus "E-mail";focus "Notepad";changed;focus "Calculator";closed;'
for n in Internet E-mail Notepad; do check "UI Automation's focus event, $n" "$(grep -c "^uia focus \"$n\"" "$OUT/events.txt")" 1; done

# a program that keeps the object
opened
(timeout 60 ./wine "$OUT/names.exe" hold >"$OUT/hold.txt" 2>/dev/null &)
till 30 'grep -q ^ready "$OUT/hold.txt"'; check "Run is started" "$(probe run "Run...")" ok
till 30 'grep -q ^before "$OUT/hold.txt"'
check "the closed menu has nothing and does nothing" "$(tail -1 "$OUT/hold.txt" | tr -d '\r')" \
    "before 25 entries, first there; closed: 0 entries, name refused, action refused, invisible"
till 20 'xdotool search --onlyvisible --name "^Run$" >/dev/null 2>&1'; check "its window is there" $? 0
restart

# other settings, a pinned program and a restriction
reg "$explorer\\Advanced" Start_ShowMyMusic REG_DWORD 0
reg "$explorer\\Advanced" Start_ShowNetConn REG_DWORD 1
reg 'HKCU\Software\WineExplorer\StartMenu' ShowInternet REG_DWORD 0
reg 'HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer' NoRun REG_DWORD 1
reg 'HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer' NoLogoff REG_DWORD 1
shell; opened
sed '/"Internet"/d; /"My Music"/d; /"Run..."/d; /"Log Off"/d; s/"Connect To" submenu/"Connect To"/; /"Notepad"/d' "$OUT/want.txt" >"$OUT/want2.txt"
entries >"$OUT/got2.txt"; check "other settings and restrictions" "$(diff "$OUT/want2.txt" "$OUT/got2.txt" | tr '\n' ';')" ""
probe check >"$OUT/check2.txt"; check "the questions again" "$(grep -c ^PASS "$OUT/check2.txt") $(grep ^FAIL "$OUT/check2.txt")" "12 "
if [ $fails = 0 ]; then echo "PASS x11 start names"; else echo "FAIL x11 start names: $fails (files in $OUT)"; exit 1; fi
