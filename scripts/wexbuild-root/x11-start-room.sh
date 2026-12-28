#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-start-room.sh: the Start menu with two columns when there is little room, in the X11 session, without a VM: many pinned programs
# on small screens, the most used ones give way first, the rest scrolls (wheel, scroll bar, keyboard); Home, End, the menu key and letters.
# W: the Wine build under test. BITS=32: the probe is a 32-bit program. OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11startroom-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11startroom-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import xdotool $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$CC -O2 -Wall -municode -o "$OUT/names.exe" "$SELF_DIR/../start-menu-probe.c" -loleacc -lole32 -loleaut32 -luuid -luser32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: '$2', expected '$3'"; fails=$((fails + 1)); fi; }
is() { local what=$1; shift; if [ "$@" ]; then echo "PASS $what"; else echo "FAIL $what: $*"; fails=$((fails + 1)); fi; }
probe() { timeout 60 ./wine "$OUT/names.exe" "$@" 2>/dev/null | tr -d '\r'; }
reg() { lab_step "reg-$2" ./wine reg add "$1" /v "$2" /t "$3" /d "$4" /f; }
pinned_key='HKEY_CURRENT_USER\Software\WineExplorer\StartMenu\Pinned'
pin()           # COUNT: Calculator under the names P01, P02 ...; the last is another program, to unpin it alone
{
    local i exe=calc
    { printf 'REGEDIT4\n\n[-%s]\n\n[%s]\n' "$pinned_key" "$pinned_key"
      for i in $(seq "$1"); do [ "$i" = "$1" ] && exe=winver; printf '"%04d"="C:\\\\windows\\\\system32\\\\%s.exe|P%02d"\n' $((i - 1)) $exe "$i"; done; } >"$OUT/pin.reg"
    lab_step pin ./wine regedit /S "$OUT/pin.reg"
}
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg 'HKCU\Software\Wine\Drivers' Graphics REG_SZ x11
reg 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
timeout 30 ./server/wineserver -w || ./server/wineserver -k
shell()         # WIDTH HEIGHT DPI
{
    SW=$1 SH=$2 DPI=$3
    timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w
    reg 'HKCU\Control Panel\Desktop' LogPixels REG_DWORD "$DPI"; timeout 30 ./server/wineserver -w
    (timeout 900 ./wine explorer.exe /desktop=Default,$1x$2 /shell >>"$OUT/shell.log" 2>&1 &); sleep 12
}
away() { xdotool mousemove $((SW - 40)) 40; sleep 0.5; }
visible() { probe size | grep -q '^[-0-9]'; }
opened()
{
    local i; for i in 1 2 3; do visible && return; xdotool mousemove 20 $((SH - 14 * DPI / 96)) click 1; sleep 1; away; done
    echo "FAIL the menu does not open"; fails=$((fails + 1))
}
closed() { local i; for i in 1 2 3 4; do visible || return; xdotool key Escape; sleep 0.7; done; }
key() { xdotool key --delay 80 "$@"; sleep 0.8; }
at() { local x y; read -r x y <<<"$(probe place "$1")"; xdotool mousemove "$x" "$y"; sleep 0.7; }
list() { probe list >"$OUT/list.txt"; }
focus() { probe list | grep ' focus' | grep -v '"Start menu"' | sed 's/^[0-9]* [a-z]* //; s/ = .*//' | tr '\n' ';'; }
shot() { import -window root "$OUT/$1.png"; }
top() { probe size | cut -d' ' -f2; }
bottom() { local x y w h; read -r x y w h <<<"$(probe size)"; echo $((y + h)); }
used() { grep -c '"\(Windows Media Player\|Notepad\|Calculator\|Paint\|Command Prompt\)"' "$OUT/list.txt"; }

# room enough: the menu grows, nothing gives way
pin 0; shell 1024 768 96; opened; t0=$(top) b0=$(bottom); list; u0=$(used)
check "nothing pinned: nothing is out" "$(grep -c ' out' "$OUT/list.txt")" 0; closed
pin 4; opened; list; shot four
is "four pinned: the menu is higher" "$(top)" -lt "$t0"
check "and stands on the taskbar" "$(bottom)" "$b0"
tip() { at "$1"; xdotool mousemove_relative 2 0; sleep 0.2; xdotool mousemove_relative 1 0; sleep 2; probe tip; }    # a hand never moves once only
check "Run has its info tip in the higher menu" "$(tip Run...)" tip; shot tip; check "My Computer too" "$(tip "My Computer")" tip; shot tip-long; away
check "all the most used programs are there" "$(used)" $((u0 - 1))     # Calculator is above now
check "and nothing is out" "$(grep -c ' out' "$OUT/list.txt")" 0; closed

# letters
pin 0; opened
for n in Calculator "Command Prompt" "Control Panel" "Connect To" Calculator; do
    key c; check "C goes round both columns: $n" "$(focus | sed 's/ submenu//')" "\"$n\" focus;"
done
key m; check "M goes past My Recent Documents: 1" "$(focus)" '"My Documents" focus;'
key m; check "M: 2" "$(focus)" '"My Pictures" focus;'
key d; check "D is My Recent Documents, opened" "$(probe list | grep -c '"My Recent Documents" submenu open focus')" 1
key Escape; key x; check "a letter without an entry changes nothing" "$(focus)" '"My Recent Documents" submenu focus;'
key r; check "R starts Run at once" "$(visible && echo open)" ""
till 20 'xdotool search --onlyvisible --name "^Run$" >/dev/null 2>&1'; check "its window is there" $? 0
key Escape

# Home, End and the menu key
opened; key Down; key End; check "End: All Programs" "$(focus)" '"All Programs" submenu focus;'
key Home; check "Home: the first" "$(focus)" '"Internet" focus;'
key Right; key End; check "End in the right column" "$(focus)" '"Run..." focus;'
probe focus Notepad >/dev/null; key shift+F10; shot menukey
key f; list; check "Shift+F10, Remove from This List" "$(grep -c '"Notepad"' "$OUT/list.txt")" 0
is "the focus stays in the menu" -n "$(focus)"; closed

# 800x600: the most used ones give way
pin 6; shell 800 600 96; opened; list; shot six
is "six pinned on 800x600: some of the most used are left" "$(used)" -gt 0
is "but not all" "$(used)" -lt $((u0 - 1))
check "nothing is out" "$(grep -c ' out' "$OUT/list.txt")" 0
is "the menu is on the screen" "$(top)" -ge 0; closed

# thirty: they scroll
pin 30; opened; list; shot thirty
check "thirty pinned: none of the most used" "$(used)" 0
check "all thirty are in the list" "$(grep -c '"P[0-9][0-9]"' "$OUT/list.txt")" 30
is "some are out" "$(grep -c ' out' "$OUT/list.txt")" -gt 10
is "the menu is on the screen" "$(top)" -ge 0
check "the right column is all there" "$(sed -n '/"My Documents"/,$p' "$OUT/list.txt" | grep -c ' out')" 0
probe check >"$OUT/check.txt"; check "the menu's answers fit" "$(grep ^FAIL "$OUT/check.txt")" ""
key Down End Up; list; check "the keyboard gets to the last one and it is seen" "$(focus)" '"P30" focus;'; shot last
key Home; check "and back to the first" "$(focus)" '"Internet" focus;'
key $(yes Down | head -31); check "every step is seen" "$(focus)" '"P30" focus;'
key Home; at P03; xdotool click 5; sleep 0.8; list
check "the wheel scrolls" "$(grep '"Internet"' "$OUT/list.txt" | grep -c ' out')" 1
is "the focus is under the mouse" -n "$(grep '"P[0-9]*" focus mouse' "$OUT/list.txt")"
xdotool click --repeat 12 --delay 60 5; sleep 0.8; list; check "down to the last" "$(grep '"P30"' "$OUT/list.txt" | grep -c ' out')" 0
xdotool click --repeat 15 --delay 60 4; sleep 0.8; list; check "and up again" "$(grep '"Internet"' "$OUT/list.txt" | grep -c ' out')" 0
read -r x y <<<"$(probe bar)"; xdotool mousemove "$x" $((y + 60)) click 1; sleep 0.8; list
check "a click in the scroll bar scrolls" "$(grep '"Internet"' "$OUT/list.txt" | grep -c ' out')" 1
check "and the menu stays open" "$(visible && echo open)" open; shot bar
at P20; xdotool click 1
till 20 'xdotool search --onlyvisible --name "^Calculator$" >/dev/null 2>&1'; check "a click on a scrolled one starts it" $? 0
check "and closes the menu" "$(visible && echo open)" ""
opened; list; check "it opens at the top again" "$(grep '"Internet"' "$OUT/list.txt" | grep -c ' out')" 0; closed

# as many as can be kept
pin 100; opened; list; check "a hundred pinned" "$(grep -c '"P[0-9]*"' "$OUT/list.txt")" 100
key Down End Up; check "the hundredth is reached" "$(focus)" '"P100" focus;'
key shift+F10; shot unpin; key Down Return; list; check "one unpinned, 99 are left" "$(grep -c '"P[0-9]*"' "$OUT/list.txt")" 99
check "the last one has the focus and is seen" "$(focus)" '"P99" focus;'; closed

# 144 DPI on 800x600: the right column is too long too
pin 0; shell 800 600 144; opened; list; shot high
is "the menu is on the screen" "$(top)" -ge 0
is "something of the right column is out" "$(sed -n '/"My Documents"/,$p' "$OUT/list.txt" | grep -c ' out')" -gt 0
probe focus "My Documents" >/dev/null; key End; check "Run is reached and seen" "$(focus)" '"Run..." focus;'; shot high-run
if [ $fails = 0 ]; then echo "PASS x11 start room"; else echo "FAIL x11 start room: $fails (files in $OUT)"; exit 1; fi
