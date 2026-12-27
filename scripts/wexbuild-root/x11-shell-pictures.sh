#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-shell-pictures.sh: is the taskbar and the Start menu the same, to the pixel, in two builds? For changes that must not show
# (OS-41, step 1). X11 session, without a VM. Run it once with the build before, once with the build after and BEFORE=OUT of the first.
#   one     one row, locked, Quick Launch, three programs
#   many    one row, unlocked, twelve programs of one kind, so that the buttons get narrow or are grouped
#   three   three rows, unlocked, all toolbars, five programs, the clock with day and date
#   classic one row, locked, three programs, the classic Start menu chosen by the user
# Each case in each style: the bar, a button under the mouse, a button held down, the Start menu, the mouse on All Programs. The
# clock shows a fixed text, but the day of the week in "three" is today's: both runs on the same day. A case takes about three
# minutes, so spread CASES over several runs at once, each with its own OUT and WINEPREFIX.
# W: the Wine build. CASES (default all four). THEMES (default "Classic Luna AeroOpen Fluent HighContrastBlack"). DPI (default 96).
# BEFORE: the OUT of an earlier run with the same CASES, THEMES and DPI; without it only pictures are made. OUT, WINEPREFIX (made
# new, removed at the end). Pictures that differ get a NAME-diff.png. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11shellpics-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11shellpics-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
[ -z "$BEFORE" ] || [ -d "$BEFORE" ] || { echo "refusing to run: BEFORE=$BEFORE is not a folder"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import compare convert xdotool python3 rsvg-convert x86_64-w64-mingw32-gcc
CASES=${CASES:-one many three classic}
THEMES=${THEMES:-Classic Luna AeroOpen Fluent HighContrastBlack}
DPI=${DPI:-96}
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
x86_64-w64-mingw32-gcc -O2 -municode -o "$OUT/ctl.exe" "$SELF_DIR/../wex-winctl.c" -lgdi32 -luser32 || exit 2
date +%u >"$OUT/day"
[ -z "$BEFORE" ] || cmp -s "$OUT/day" "$BEFORE/day" || case " $CASES " in *" three "*) echo "refusing to run: BEFORE is of another day of the week"; exit 2;; esac
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
w=1280 h=800
Xvfb -noreset -displayfd 3 -screen 0 ${w}x${h}x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0 count=0
fail() { echo "FAIL $1"; fails=$((fails + 1)); }
reg() { lab_step "reg-$2" ./wine reg add "$1" /v "$2" /t "$3" /d "$4" /f; }
explorer='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer'
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg 'HKCU\Software\Wine\Drivers' Graphics REG_SZ x11
reg 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
reg 'HKCU\Control Panel\Desktop' LogPixels REG_DWORD "$DPI"
# nothing that depends on the time of the run: the clock, a caret
reg 'HKCU\Control Panel\International' sTimeFormat REG_SZ "'12:34 PM'"
reg 'HKCU\Control Panel\International' sShortTime REG_SZ "'12:34 PM'"
reg 'HKCU\Control Panel\International' sShortDate REG_SZ "'12/27/2026'"
reg 'HKCU\Control Panel\Desktop' CursorBlinkRate REG_SZ -1
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes
# Aero not into the folder "aero" of Wine's own style: names differ in case only
for t in luna:Luna:Luna aero:AeroOpen:Aero fluent:Fluent:Fluent; do
    IFS=: read -r src folder name <<<"$t"; mkdir -p "$dir/$folder"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/$src-open" "$dir/$folder/$name.msstyles" >"$OUT/build-$src.log" 2>&1 ||
        { echo "FAIL the $name style does not build"; exit 1; }
done
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$themes/Luna.theme" "$themes/HighContrastBlack.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
for i in $(seq 12); do echo "$i" >"$WINEPREFIX/drive_c/Text $i.txt"; done
theme() { timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1; sleep 5; }
place() { xdotool search --onlyvisible --class "$1" 2>/dev/null | head -1; }
rest() { xdotool mousemove 1000 200; sleep 1; }          # the mouse away from everything that reacts to it
shot()      # NAME: waits until two pictures in a row are the same, so that nothing is taken half drawn
{
    local i; import -window root "$OUT/$1.png"
    for i in 1 2 3 4 5 6 7 8; do
        sleep 0.7; import -window root "$OUT/again.png"
        [ "$(compare -metric AE "$OUT/$1.png" "$OUT/again.png" null: 2>&1 | cut -d' ' -f1)" = 0 ] && break
        mv "$OUT/again.png" "$OUT/$1.png"
    done
    rm -f "$OUT/again.png"; count=$((count + 1))
    [ -n "$BEFORE" ] || return 0
    [ -e "$BEFORE/$1.png" ] || { fail "$1: no picture from before"; return; }
    n=$(compare -metric AE "$BEFORE/$1.png" "$OUT/$1.png" "$OUT/$1-diff.png" 2>&1 | cut -d' ' -f1)
    if [ "$n" = 0 ]; then echo "PASS $1"; rm -f "$OUT/$1-diff.png"; else fail "$1: $n pixels differ"; fi
}
bar()       # upper edge of the bar; the program may count in units of 96 DPI
{
    local left top right; read -r left top right _ <<<"$(timeout 60 ./wine "$OUT/ctl.exe" tray-rect 2>/dev/null | tr -d '\r' | grep -o -- '-\?[0-9]\+' | tr '\n' ' ')"
    [ -n "$right" ] && [ "$right" -gt "$left" ] || { fail "$c: no taskbar"; top=770 left=0 right=$w; }
    y=$((top * w / (right - left)))
}
# a key in the classic menu shows the underlines, which are there or not otherwise
start() { xdotool mousemove 20 $((y + 14)) click 1; sleep 1; [ "$c" != classic ] || xdotool key Shift_L; sleep 1; }
closed() { local i; for i in 1 2 3 4; do xdotool key Escape; sleep 0.4; done; }
for c in $CASES; do
    rows=1 free=0 programs=3 bars=QuickLaunch style=
    case $c in one) ;; many) free=1 programs=12;; three) rows=3 free=1 programs=5 bars="QuickLaunch AddressToolbar LinksToolbar DesktopToolbar";; classic) style=0;;
        *) echo "refusing to run: no case $c"; exit 2;; esac
    reg 'HKCU\Software\WineExplorer\Taskbar' Rows REG_DWORD $rows
    reg "$explorer\\Advanced" TaskbarSizeMove REG_DWORD $free
    reg "$explorer\\Advanced" TaskbarGlomming REG_DWORD 1
    for b in QuickLaunch AddressToolbar LinksToolbar DesktopToolbar; do
        case " $bars " in *" $b "*) reg "$explorer\\Taskbar" $b REG_DWORD 1;; *) reg "$explorer\\Taskbar" $b REG_DWORD 0;; esac
    done
    [ -z "$style" ] || reg "$explorer\\Advanced" Start_Style REG_DWORD $style
    timeout 30 ./server/wineserver -w || ./server/wineserver -k
    (timeout 1500 ./wine explorer.exe /desktop=Default,${w}x$h /shell >>"$OUT/shell.log" 2>&1 &)
    sleep 12
    for i in $(seq $programs); do (timeout 1500 ./wine notepad.exe "C:\\Text $i.txt" >/dev/null 2>&1 &); sleep 1; done; sleep 3
    for t in $THEMES; do
        theme "$t"; bar; rest; shot "$c-$t-bar"
        xdotool mousemove 260 $((y + 14)); sleep 2; shot "$c-$t-hot"
        xdotool mousedown 1; sleep 1; shot "$c-$t-down"; rest; xdotool mouseup 1; sleep 1
        start; shot "$c-$t-start"
        xdotool mousemove 60 $((y - 55 * DPI / 96)); sleep 3; shot "$c-$t-programs"; closed
    done
    timeout 20 ./server/wineserver -k; timeout 20 ./server/wineserver -w
done
want=$(($(wc -w <<<"$CASES") * $(wc -w <<<"$THEMES") * 5))
[ $count = $want ] || fail "$count pictures of $want"
# a test that photographs an empty screen would call two of them equal
for c in $CASES; do
    n=$(for t in $THEMES; do convert "$OUT/$c-$t-bar.png" -format '%#\n' info:; done | sort -u | wc -l)
    [ "$n" = "$(wc -w <<<"$THEMES")" ] && echo "PASS $c: the bar is different in each style" || fail "$c: $n different bars in $(wc -w <<<"$THEMES") styles"
    for t in $THEMES; do
        cmp -s <(convert "$OUT/$c-$t-bar.png" rgb:-) <(convert "$OUT/$c-$t-start.png" rgb:-) && fail "$c-$t: the Start menu did not open"
    done
done
[ -n "$BEFORE" ] || echo "NOTE no BEFORE: $count pictures made, nothing compared"
if [ $fails = 0 ]; then echo "PASS x11 shell-pictures"; else echo "FAIL x11 shell-pictures: $fails (pictures in $OUT)"; exit 1; fi
