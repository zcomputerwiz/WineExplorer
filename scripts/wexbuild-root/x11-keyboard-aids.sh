#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Usage: bash x11-keyboard-aids.sh WINE_BUILD FIXTURE_PARENT [x86_64|i386]
# Needs root for a private X11 socket mount, Xvfb, xdotool, xev, libX11 headers and MinGW.
set -euo pipefail

script=$(realpath "$0")
if [[ ${1:-} != --isolated ]]; then
    if [[ $# -lt 2 || $# -gt 3 ]]; then
        echo "Usage: $0 WINE_BUILD FIXTURE_PARENT [x86_64|i386]" >&2
        exit 2
    fi
    exec unshare -nm --propagation private bash "$script" --isolated "$@"
fi
shift
build=$(realpath "$1")
work=$(mktemp -d "$2/keyboard-aids.XXXXXX")
echo "Artifacts: $work"
arch=${3:-x86_64}
case $arch in
    x86_64) cc=x86_64-w64-mingw32-gcc ;;
    i386) cc=i686-w64-mingw32-gcc ;;
    *) echo "Invalid architecture: $arch" >&2; exit 2 ;;
esac

export WINEPREFIX="$work/prefix" WINEDLLOVERRIDES=mscoree,mshtml= WINEDEBUG=${WINEDEBUG:--all}
export LC_ALL=C
unset WAYLAND_DISPLAY

xp= server= probe= native= bells=
cleanup()
{
    local pid
    for pid in "$probe" "$server" "$native" "$bells" "$xp"; do
        if [[ -n $pid ]]; then kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; fi
    done
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
fail() { echo "FAIL: $*" >&2; exit 1; }

mkdir -m 700 "$WINEPREFIX"
mkdir -m 1777 "$work/sockets"
mount --bind "$work/sockets" /tmp/.X11-unix
Xvfb -displayfd 3 -screen 0 1024x768x24 -noreset -nolisten tcp \
    3>"$work/display" >"$work/xserver.log" 2>&1 &
xp=$!
for i in {1..100}; do [[ ! -s $work/display ]] || break; sleep .05; done
[[ -s $work/display ]] || fail "Xvfb did not start"
export DISPLAY=:$(cat "$work/display")

exe=$work/probe.exe
xkb=$work/xkb-probe
flock -s /mnt/wsl/wex-timing.lock nice -n 19 "$cc" -Wall -O2 -o "$exe" "${script%.sh}.c" -luser32
flock -s /mnt/wsl/wex-timing.lock nice -n 19 cc -Wall -O2 -o "$xkb" "${script%.sh}-xkb.c" -lX11
"$xkb" host-repeat
host_repeat=$("$xkb" repeat)
host_controls=$("$xkb" snapshot)
run() { timeout 15 "$build/wine" "$exe" "$@"; }

start_server()
{
    "$build/server/wineserver" -f -p &
    server=$!
    # Wait until the owned server is advertising itself before starting wineboot.
    sleep .2
    kill -0 "$server" || fail "wineserver did not start"
}

start_probe()
{
    local log=$1
    "$build/wine" "$exe" listen >"$log" 2>&1 &
    probe=$!
    win=$(timeout 15 xdotool search --limit 1 --sync --onlyvisible --name '^Wine keyboard aids probe$')
    [[ -n $win ]] || fail "Wine probe window did not open"
}

state()
{
    local expect=$1 actual
    for i in {1..15}; do
        actual=$(run state | tr -d '\r')
        [[ $actual != "$expect" ]] || return 0
        sleep .1
    done
    fail "expected '$expect', got '$actual'"
}

keys()
{
    local id=$1 log=$2 sequence=$3 expect=$4 before suffix actual
    shift 4
    before=$(wc -l <"$log")
    xdotool windowfocus --sync "$id"
    "$sequence" "$@"
    sleep .15
    suffix=$(tail -n "+$((before + 1))" "$log")
    if [[ $id == "$win" ]]; then
        actual=$(awk '/^char / { printf "%c", $2 + 0 }' <<<"$suffix")
    else
        actual=$(awk '/^KeyPress event/ { key=1; next }
            /keycode .*keysym/ && key { sub(/^.*keysym [^,]+, /, ""); sub(/\).*/, "");
                if (length($0)==1) printf "%s", $0; key=0 }' <<<"$suffix")
    fi
    [[ $actual == "$expect" ]] || fail "$sequence on $log: expected '$expect', got '$actual'"
}

shift_a() { xdotool key Shift_L a; }
shift_lock() { xdotool key Shift_L Shift_L a a Shift_L; }
twice() { xdotool key --delay 60 a a; }
short_long()
{
    xdotool key a
    sleep .1
    xdotool keydown b; sleep .55; xdotool keyup b
}
five_shifts() { xdotool key --delay 100 Shift_L Shift_L Shift_L Shift_L Shift_L; }
settle() { sleep .35; }
cursor() { xdotool getmouselocation --shell | grep -E '^[XY]='; }
keypad() { xdotool keydown KP_Right; sleep .4; xdotool keyup KP_Right; }
repeat_is_host()
{
    [[ $("$xkb" repeat) == "$host_repeat" ]] ||
        fail "host repeat state/delay/rate not restored"
}

start_server
timeout 300 "$build/wine" wineboot -i >"$work/wineboot.log" 2>&1
start_probe "$work/windows.log"
stdbuf -oL xev -geometry 240x160+32+40 -name 'Native keyboard aids probe' -event keyboard >"$work/native.log" 2>&1 &
native=$!
xwin=$(timeout 15 xdotool search --limit 1 --sync --onlyvisible --name '^Native keyboard aids probe$')
[[ -n $xwin ]] || fail "xev window did not open"

run off
settle
keys "$win" "$work/windows.log" shift_a a
keys "$xwin" "$work/native.log" shift_a a
run sticky
settle
for target in native windows; do
    id=$win; [[ $target == windows ]] || id=$xwin
    keys "$id" "$work/$target.log" shift_a A
    keys "$id" "$work/$target.log" shift_lock AA
    keys "$id" "$work/$target.log" shift_a A
done
echo "PASS: Sticky Keys latches, locks, and releases Shift in Wine and xev"

run off
run bounce
settle
keys "$win" "$work/windows.log" twice a
sleep .55
keys "$xwin" "$work/native.log" twice a
run off
run slow
settle
[[ $("$xkb" repeat) == '1 900 80' ]] || fail "Filter Keys repeat delay/rate was not applied"
keys "$win" "$work/windows.log" short_long b
keys "$xwin" "$work/native.log" short_long b
echo "PASS: Filter Keys drops bounces and rejects short presses in Wine and xev"

run off
run mouse
settle
xdotool mousemove 500 400
before=$(cursor)
keypad
[[ $(cursor) != "$before" ]] || fail "numeric keypad did not move the pointer"
run off
settle
before=$(cursor)
keypad
[[ $(cursor) == "$before" ]] || fail "numeric keypad still moves the pointer"
echo "PASS: Mouse Keys moves the pointer only while enabled"

keys "$win" "$work/windows.log" shift_a a
keys "$xwin" "$work/native.log" shift_a a
keys "$win" "$work/windows.log" twice aa
keys "$xwin" "$work/native.log" twice aa
repeat_is_host
echo "PASS: disabling the aids restores ordinary keys and the host repeat settings"

run toggle
settle
"$xkb" bells >"$work/bells.log" &
bells=$!
for i in {1..40}; do grep -q '^ready$' "$work/bells.log" && break; sleep .05; done
grep -q '^ready$' "$work/bells.log" || fail "XKB bell listener did not start"
xdotool windowfocus --sync "$xwin"
for lock in Caps_Lock Num_Lock Scroll_Lock; do
    before=$(wc -l <"$work/bells.log")
    xdotool key "$lock"
    settle
    [[ $(wc -l <"$work/bells.log") -gt $before ]] || fail "no Toggle Keys bell for $lock"
    xdotool key "$lock"
    settle
done
run off
settle
before=$(wc -l <"$work/bells.log")
xdotool key Caps_Lock Caps_Lock
settle
[[ $(wc -l <"$work/bells.log") -eq $before ]] || fail "bell still rings after disabling Toggle Keys"
echo "PASS: Toggle Keys rings for Caps, Num and Scroll Lock only while enabled"

run hotkey persist
settle
five_shifts
state 'sticky=1 filter=0 toggle=0 mouse=0'
grep -q '^change 0x3b[[:space:]]*$' "$work/windows.log" || fail "no Sticky Keys setting notification"
five_shifts
state 'sticky=0 filter=0 toggle=0 mouse=0'
run confirm persist
settle
five_shifts
timeout 15 xdotool search --sync --onlyvisible --name '^Accessibility Options$' >/dev/null
state 'sticky=1 filter=0 toggle=0 mouse=0'
run no
state 'sticky=0 filter=0 toggle=0 mouse=0'
settle
keys "$xwin" "$work/native.log" shift_a a
echo "PASS: native five-Shift hotkey updates the registry/API and broadcasts; No disables it again"

run sticky persist
run slow
settle
run close-desktop
# Check restoration before stopping the server: the desktop must have exited normally.
for i in {1..40}; do
    [[ $("$xkb" snapshot) != "$host_controls" ]] || break
    sleep .1
done
[[ $("$xkb" snapshot) == "$host_controls" ]] || fail "desktop did not restore the host's XKB controls"
keys "$xwin" "$work/native.log" shift_a a
kill "$probe"; wait "$probe" 2>/dev/null || :; probe=
kill "$server"; wait "$server" 2>/dev/null || :; server=

start_server
start_probe "$work/restart.log"
state 'sticky=1 filter=0 toggle=0 mouse=0'
keys "$win" "$work/restart.log" shift_a A
keys "$xwin" "$work/native.log" shift_a A
run off persist
settle
echo "PASS: normal desktop exit restores XKB controls; a new session re-applies persistent Sticky Keys"
