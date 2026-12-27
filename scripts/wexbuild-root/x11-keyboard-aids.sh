#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Usage: bash x11-keyboard-aids.sh WINE_BUILD FIXTURE_PARENT [x86_64|i386] [ONLY]
# Needs root for a private X11 socket mount, Xvfb, xdotool, xev, setxkbmap, libX11 headers and MinGW.
set -euo pipefail

script=$(realpath "$0")
if [[ ${1:-} != --isolated ]]; then
    if [[ $# -lt 2 || $# -gt 4 ]]; then
        echo "Usage: $0 WINE_BUILD FIXTURE_PARENT [x86_64|i386] [all|c1|c2|s1|s2|s3|s4|r1|r2|r3|refresh|altgr|altgr-usde]" >&2
        exit 2
    fi
    exec unshare -nm --propagation private bash "$script" --isolated "$@"
fi
shift
build=$(realpath "$1")
work=$(mktemp -d "$2/keyboard-aids.XXXXXX")
echo "Artifacts: $work"
arch=${3:-x86_64}
only=${4:-all}
case $arch in
    x86_64) cc=x86_64-w64-mingw32-gcc ;;
    i386) cc=i686-w64-mingw32-gcc ;;
    *) echo "Invalid architecture: $arch" >&2; exit 2 ;;
esac

export WINEPREFIX="$work/prefix" WINEDLLOVERRIDES=mscoree,mshtml= WINEDEBUG=${WINEDEBUG:--all}
export LC_ALL=C
unset WAYLAND_DISPLAY

xp= server= server2= probe= probe2= hangp= notepad= native= bells=
cleanup()
{
    local pid
    "$build/server/wineserver" -k 2>/dev/null || :
    for pid in "$probe" "$probe2" "$hangp" "$notepad" "$server" "$server2" "$native" "$bells" "$xp"; do
        if [[ -n $pid ]]; then kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; fi
    done
    rm -rf "$work"/prefix*
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
fail() { echo "FAIL: $*" >&2; exit 1; }
want() { [[ $only == all || $only == "$1" ]]; }
find_explorer_pid()
{
    local pid
    for pid in $(pgrep -f 'explorer\.exe' || true); do
        if [[ -r /proc/$pid/environ ]] && tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null | grep -Fx "WINEPREFIX=$WINEPREFIX" >/dev/null; then
            echo "$pid"
            return 0
        fi
    done 2>/dev/null
    return 1
}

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

mods_are()
{
    local expect=$1 actual
    for i in {1..15}; do
        actual=$(run mods | tr -d '\r')
        [[ $actual != "$expect" ]] || return 0
        sleep .1
    done
    fail "expected mods '$expect', got '$actual'"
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
    if [[ $id == "$xwin" ]]; then
        actual=$(awk '/^KeyPress event/ { key=1; next }
            /keycode .*keysym/ && key { sub(/^.*keysym [^,]+, /, ""); sub(/\).*/, "");
                if (length($0)==1) printf "%s", $0;
                else if ($0=="at") printf "@";
                key=0 }' <<<"$suffix")
    else
        actual=$(awk '/^char / { printf "%c", $2 + 0 }' <<<"$suffix")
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
shift_overlap()
{
    xdotool key Shift_L
    sleep .08
    xdotool keydown a
    sleep .05
    xdotool keydown b
    sleep .05
    xdotool keyup a
    sleep .05
    xdotool keyup b
}
shift_repeat_a()
{
    xdotool key Shift_L
    sleep .08
    xdotool keydown a
    sleep 1.0
    xdotool keyup a
}
altgr_q() { xdotool key ISO_Level3_Shift; sleep .08; xdotool key q; }
settle() { sleep .35; }
cursor() { xdotool getmouselocation --shell | grep -E '^[XY]='; }
keypad() { xdotool keydown KP_Right; sleep .4; xdotool keyup KP_Right; }
repeat_is_host()
{
    [[ $("$xkb" repeat) == "$host_repeat" ]] ||
        fail "host repeat state/delay/rate not restored"
}

wait_dialog_gone()
{
    for i in {1..30}; do
        xdotool search --onlyvisible --name '^Accessibility Options$' >/dev/null 2>&1 || return 0
        sleep .1
    done
    fail "confirmation dialog did not close"
}

start_server
timeout 300 "$build/wine" wineboot -i >"$work/wineboot.log" 2>&1
start_probe "$work/windows.log"
stdbuf -oL xev -geometry 240x160+32+40 -name 'Native keyboard aids probe' -event keyboard >"$work/native.log" 2>&1 &
native=$!
xwin=$(timeout 15 xdotool search --limit 1 --sync --onlyvisible --name '^Native keyboard aids probe$')
[[ -n $xwin ]] || fail "xev window did not open"

if want core; then
    :
fi

if [[ $only == all ]]; then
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
    wait_dialog_gone
    state 'sticky=0 filter=0 toggle=0 mouse=0'
    settle
    keys "$xwin" "$work/native.log" shift_a a
    echo "PASS: native five-Shift hotkey updates the registry/API and broadcasts; No disables it again"
fi

if want c1; then
    run sticky persist
    settle
    owner1=$("$xkb" owner)
    [[ $owner1 != 0x0 ]] || fail "C1: desktop did not take _WINE_KEYBOARD_AIDS selection"
    [[ $("$xkb" has-saved) == 1 ]] || fail "C1: desktop did not save _WINE_KEYBOARD_AIDS_SAVED on root"

    # Second desktop in a separate prefix whose own settings are OFF.
    pfx2="$work/prefix2"
    mkdir -m 700 "$pfx2"
    (
        export WINEPREFIX="$pfx2"
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        trap '"$build/server/wineserver" -k 2>/dev/null || :; kill "$s2" 2>/dev/null || :; wait "$s2" 2>/dev/null || :' EXIT
        timeout 300 "$build/wine" wineboot -i >"$work/wineboot2.log" 2>&1
        "$build/server/wineserver" -k 2>/dev/null || :
        wait "$s2" 2>/dev/null || :
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        timeout 15 "$build/wine" "$exe" off persist
        "$build/wine" explorer /desktop=second,640x480 "$exe" listen >"$work/second.log" 2>&1 &
        p2=$!
        sleep 1.2
        owner2=$("$xkb" owner)
        [[ $owner2 == "$owner1" ]] || { echo "FAIL: C1: second desktop stole _WINE_KEYBOARD_AIDS ($owner1 -> $owner2)" >&2; exit 1; }
        [[ $("$xkb" sticky-enabled) == 1 ]] || { echo "FAIL: C1: second desktop turned Sticky Keys off" >&2; exit 1; }
        # Check latched Shift still works in xev while second desktop is open.
        xdotool windowfocus --sync "$xwin"
        before=$(wc -l <"$work/native.log")
        xdotool key Shift_L a
        sleep .15
        actual=$(tail -n "+$((before + 1))" "$work/native.log" | awk '/^KeyPress event/ { key=1; next }
            /keycode .*keysym/ && key { sub(/^.*keysym [^,]+, /, ""); sub(/\).*/, ""); if (length($0)==1) printf "%s", $0; key=0 }')
        [[ $actual == A ]] || { echo "FAIL: C1: latched Shift failed with second desktop (got '$actual')" >&2; exit 1; }
        kill "$p2" 2>/dev/null || :; wait "$p2" 2>/dev/null || :
    )
    [[ $("$xkb" owner) == "$owner1" ]] || fail "C1: owner changed after second desktop exited"
    [[ $("$xkb" has-saved) == 1 ]] || fail "C1: saved property deleted by second desktop exit"
    keys "$win" "$work/windows.log" shift_a A

    # Kill -9 the desktop explorer, then start a new desktop and exit it cleanly.
    exp_pid=$(find_explorer_pid) || fail "C1: could not find desktop explorer PID"
    kill -9 "$exp_pid"
    for i in {1..40}; do
        [[ $("$xkb" owner) == 0x0 ]] && break
        sleep .1
    done
    [[ $("$xkb" owner) == 0x0 ]] || fail "C1: selection still owned after kill -9"
    [[ $("$xkb" has-saved) == 1 ]] || fail "C1: saved property missing after kill -9"
    kill "$probe"; wait "$probe" 2>/dev/null || :; probe=
    kill "$server"; wait "$server" 2>/dev/null || :; server=

    start_server
    start_probe "$work/c1-restart.log"
    settle
    [[ $("$xkb" owner) != 0x0 ]] || fail "C1: new desktop did not reclaim selection"
    run close-desktop
    for i in {1..40}; do
        [[ $("$xkb" snapshot) == "$host_controls" ]] && break
        sleep .1
    done
    [[ $("$xkb" snapshot) == "$host_controls" ]] || fail "C1: controls after kill -9 + new desktop + exit differ from original host controls"
    [[ $("$xkb" has-saved) == 0 ]] || fail "C1: saved property not deleted on STOP"
    [[ $("$xkb" owner) == 0x0 ]] || fail "C1: selection not released on STOP"
    kill "$probe"; wait "$probe" 2>/dev/null || :; probe=
    kill "$server"; wait "$server" 2>/dev/null || :; server=

    # Corrupt root property must be ignored safely.
    "$xkb" corrupt-saved
    start_server
    start_probe "$work/c1-corrupt.log"
    settle
    run close-desktop
    for i in {1..40}; do
        [[ $("$xkb" snapshot) == "$host_controls" ]] && break
        sleep .1
    done
    [[ $("$xkb" snapshot) == "$host_controls" ]] || fail "C1: corrupt root property poisoned restored controls"
    kill "$probe"; wait "$probe" 2>/dev/null || :; probe=
    kill "$server"; wait "$server" 2>/dev/null || :; server=

    # Restart cleanly for subsequent tests.
    start_server
    start_probe "$work/windows.log"
    echo "PASS: C1 single owner, passive second desktop, kill -9 recovery, and corrupt-property guard"
fi

if want c2; then
    run off
    run filter-confirm
    settle
    xdotool windowfocus --sync "$win"
    xdotool keydown Shift_L
    sleep 9
    xdotool keyup Shift_L
    settle
    [[ $("$xkb" slow-enabled) == 0 ]] || fail "C2: Shift_L enabled Slow Keys"
    state 'sticky=0 filter=0 toggle=0 mouse=0'
    if xdotool search --onlyvisible --name '^Accessibility Options$' >/dev/null 2>&1; then
        fail "C2: Shift_L opened the confirmation dialog"
    fi
    xdotool keydown Shift_R
    sleep 9
    xdotool keyup Shift_R
    timeout 15 xdotool search --sync --onlyvisible --name '^Accessibility Options$' >/dev/null ||
        fail "C2: Shift_R did not open confirmation dialog"
    state 'sticky=0 filter=1 toggle=0 mouse=0'
    run no
    wait_dialog_gone
    state 'sticky=0 filter=0 toggle=0 mouse=0'
    settle
    [[ $("$xkb" slow-enabled) == 0 ]] || fail "C2: Slow Keys still on after No"
    echo "PASS: C2 left Shift does not enable Filter Keys; right Shift prompts"
fi

if want s1; then
    run off
    run sticky
    settle
    xdotool windowfocus --sync "$win"

    # 1. Alt then F: Alt stays down across F down/up and releases afterwards.
    before=$(wc -l <"$work/windows.log")
    xdotool key Alt_L; sleep .08; xdotool key f; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^sysdown 0x46 .*alt=1' <<<"$suffix" || fail "S1: Alt was not held down during F keydown: $suffix"
    if grep -q '^sysup 0xa4 \|^up 0xa4 ' <<<"$(echo "$suffix" | sed -n '1,/^sysdown 0x46 /p')"; then
        fail "S1: Alt was released BEFORE F keydown: $suffix"
    fi
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 2. Win then E: Win stays down across E down/up and releases afterwards.
    before=$(wc -l <"$work/windows.log")
    xdotool key Super_L; sleep .08; xdotool key e; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^down 0x45 .*win=1' <<<"$suffix" || fail "S1: Win was not held down during E keydown: $suffix"
    if grep -q '^up 0x5b ' <<<"$(echo "$suffix" | sed -n '1,/^down 0x45 /p')"; then
        fail "S1: Win was released BEFORE E keydown: $suffix"
    fi
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 3. Ctrl then C: Ctrl stays down across C down/up and releases afterwards.
    before=$(wc -l <"$work/windows.log")
    xdotool key Control_L; sleep .08; xdotool key c; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^down 0x43 .*ctrl=1' <<<"$suffix" || fail "S1: Ctrl was not held down during C keydown: $suffix"
    if grep -q '^up 0x11 \|^up 0xa2 ' <<<"$(echo "$suffix" | sed -n '1,/^down 0x43 /p')"; then
        fail "S1: Ctrl was released BEFORE C keydown: $suffix"
    fi
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 4. Shift then a: gives 'A', Shift stays down across 'a', then releases.
    before=$(wc -l <"$work/windows.log")
    xdotool key Shift_L; sleep .08; xdotool key a; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^char 65' <<<"$suffix" || fail "S1: Shift+a did not produce 'A': $suffix"
    grep -q '^down 0x41 .*shift=1' <<<"$suffix" || fail "S1: Shift was not held down during 'a': $suffix"
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 5. Lock then unlock (press Shift 3x): releases on unlock.
    xdotool key Shift_L Shift_L; sleep .1
    mods_are 'shift=1 ctrl=0 alt=0 win=0'
    xdotool key Shift_L; sleep .1
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 6. Focus lost releases held modifier.
    xdotool key Control_L; sleep .1
    mods_are 'shift=0 ctrl=1 alt=0 win=0'
    xdotool windowfocus --sync "$xwin"; sleep .15
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 7. Turning Sticky Keys off releases held modifier.
    xdotool windowfocus --sync "$win"
    xdotool key Control_L; sleep .1
    mods_are 'shift=0 ctrl=1 alt=0 win=0'
    run off; settle
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 8. Alt then F4 closes a probe window and leaves Alt released.
    run sticky; settle
    "$build/wine" "$exe" listen-alt >"$work/alt.log" 2>&1 &
    probe2=$!
    altwin=$(timeout 15 xdotool search --limit 1 --sync --onlyvisible --name '^Wine keyboard aids alt$')
    xdotool windowfocus --sync "$altwin"
    xdotool key Alt_L; sleep .08; xdotool key F4
    for i in {1..30}; do kill -0 "$probe2" 2>/dev/null || break; sleep .1; done
    kill -0 "$probe2" 2>/dev/null && fail "S1: Alt then F4 did not close window"
    wait "$probe2" 2>/dev/null || :; probe2=
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    # 9. Alt then F in Notepad opens the File menu.
    "$build/wine" notepad.exe >"$work/notepad.log" 2>&1 &
    notepad=$!
    npwin=$(timeout 15 xdotool search --limit 1 --sync --onlyvisible --name 'Notepad$')
    xdotool windowfocus --sync "$npwin"; sleep .2
    xdotool key Alt_L; sleep .08; xdotool key f; sleep .3
    menu_open=
    for i in {1..15}; do
        if run menu-open >/dev/null 2>&1; then menu_open=1; break; fi
        sleep .1
    done
    [[ -n $menu_open ]] || fail "S1: Alt then F did not open Notepad's File menu"
    xdotool key Escape Escape; sleep .1
    kill "$notepad" 2>/dev/null || :; wait "$notepad" 2>/dev/null || :; notepad=
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    echo "PASS: S1 held-back modifiers work for Alt+F/Notepad, Alt+F4, Win+E, Ctrl+C, Shift+a, and all exit paths"
fi

if want s2; then
    run off
    run sticky
    settle
    xdotool windowfocus --sync "$win"
    before=$(wc -l <"$work/windows.log")
    xdotool key Control_L; sleep .1
    xdotool mousemove --window "$win" 100 80 click 1; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^lbuttondown .*ctrl=1' <<<"$suffix" || fail "S2: latched Ctrl was not down on mouse click: $suffix"
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    echo "PASS: S2 latched Ctrl applies to mouse click and releases after ButtonRelease"
fi

if want s3; then
    run off
    run confirm
    settle
    "$build/wine" "$exe" hang >"$work/hang.log" 2>&1 &
    hangp=$!
    for i in {1..50}; do grep -q '^hanging[[:space:]]*$' "$work/hang.log" && break; sleep .1; done
    grep -q '^hanging[[:space:]]*$' "$work/hang.log" || fail "S3: hung window did not start"
    xdotool windowfocus --sync "$win"
    t0=$(date +%s%3N)
    five_shifts
    t_sent=$(date +%s%3N)
    timeout 5 xdotool search --sync --onlyvisible --name '^Accessibility Options$' >/dev/null ||
        fail "S3: confirmation dialog did not appear"
    t1=$(date +%s%3N)
    elapsed=$((t1 - t_sent))
    total=$((t1 - t0))
    echo "S3 dialog latency: ${elapsed} ms after 5th Shift (${total} ms total including key sequence)"
    # the hung window sleeps 10 s; a busy host may take half a second by itself
    [[ $elapsed -lt 2000 ]] || fail "S3: hung window blocked prompt (${elapsed} ms)"
    run no
    wait_dialog_gone
    kill "$hangp" 2>/dev/null || :; wait "$hangp" 2>/dev/null || :; hangp=
    echo "PASS: S3 non-blocking broadcast shows confirmation promptly despite hung window"
fi

if want s4; then
    run off
    run both-confirm
    settle
    xdotool windowfocus --sync "$win"
    five_shifts
    d1=$(timeout 15 xdotool search --sync --onlyvisible --name '^Accessibility Options$' 2>/dev/null) ||
        fail "S4: first confirmation (Sticky Keys) did not open"
    run dialog-text | grep -i 'Sticky Keys' >/dev/null || fail "S4: first prompt was not Sticky Keys"
    # While Sticky Keys prompt is open, hold Shift_R for 9 s to trigger Filter Keys.
    xdotool keydown Shift_R; sleep 9; xdotool keyup Shift_R
    sleep .3
    run no
    d2=
    for i in {1..50}; do
        cur=$(xdotool search --onlyvisible --name '^Accessibility Options$' 2>/dev/null | head -n 1 || true)
        if [[ -n $cur && $cur != "$d1" ]]; then d2=$cur; break; fi
        sleep .1
    done
    [[ -n $d2 ]] || fail "S4: second confirmation (Filter Keys) did not appear after first closed"
    run dialog-text | grep -i 'Filter Keys' >/dev/null || fail "S4: second prompt was not Filter Keys"
    run no
    wait_dialog_gone
    state 'sticky=0 filter=0 toggle=0 mouse=0'
    echo "PASS: S4 second aid triggered during first confirmation is queued and asked afterwards"
fi

if want r1; then
    run off
    run sticky
    settle
    keys "$xwin" "$work/native.log" shift_overlap Ab
    keys "$win" "$work/windows.log" shift_overlap Ab
    mods_are 'shift=0 ctrl=0 alt=0 win=0'

    before=$(wc -l <"$work/windows.log")
    xdotool windowfocus --sync "$win"
    shift_repeat_a
    sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    actual=$(awk '/^char / { printf "%c", $2 + 0 }' <<<"$suffix")
    [[ $actual =~ ^Aa+$ ]] || fail "R1: held 'a' after latched Shift expected 'Aa+', got '$actual'"
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    echo "PASS: R1 overlapping keys gave 'Ab' and held 'a' gave '$actual'"
fi

if want r2; then
    run off
    run sticky
    settle
    xdotool windowfocus --sync "$win"
    xdotool mousemove --window "$win" 100 80 click 4
    sleep .1
    before=$(wc -l <"$work/windows.log")
    xdotool key Control_L; sleep .1
    xdotool mousemove --window "$win" 100 80 click 1; sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    grep -q '^lbuttondown .*ctrl=1' <<<"$suffix" || fail "R2: latched Ctrl was not down on mouse click after wheel: $suffix"
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    echo "PASS: R2 mouse wheel does not keep latched Ctrl stuck after click"
fi

if want r3; then
    run off
    settle
    xdotool windowfocus --sync "$xwin"
    sleep .2
    probe_pid=$probe
    if [[ ! -d /proc/$probe_pid ]]; then fail "R3: probe process missing"; fi
    # Count successful recvmsg/recvfrom calls on the idle probe while pressing modifiers in xev.
    strace -e trace=recvmsg,recvfrom -e status=successful -o "$work/r3.strace" -p "$probe_pid" >/dev/null 2>&1 &
    spid=$!
    sleep .2
    for k in Shift_L Control_L Alt_L Super_L; do
        xdotool key "$k"
        sleep .05
    done
    sleep .2
    kill -INT "$spid" 2>/dev/null || :; wait "$spid" 2>/dev/null || :
    r3_count=$(grep -cE "recv(msg|from)\(" "$work/r3.strace" || true)
    echo "R3 idle probe X11 socket reads (aids off): $r3_count"
    [[ $r3_count -eq 0 ]] || fail "R3: idle probe woke $r3_count times on modifier presses with aids off"
    # Also verify that toggling Sticky Keys on then off unsubscribes again.
    run sticky; settle
    run off; settle
    xdotool windowfocus --sync "$xwin"
    sleep .2
    strace -e trace=recvmsg,recvfrom -e status=successful -o "$work/r3-toggle.strace" -p "$probe_pid" >/dev/null 2>&1 &
    spid=$!
    sleep .2
    for k in Shift_L Control_L Alt_L Super_L; do
        xdotool key "$k"
        sleep .05
    done
    sleep .2
    kill -INT "$spid" 2>/dev/null || :; wait "$spid" 2>/dev/null || :
    r3_count2=$(grep -cE "recv(msg|from)\(" "$work/r3-toggle.strace" || true)
    echo "R3 idle probe X11 socket reads (after on->off): $r3_count2"
    [[ $r3_count2 -eq 0 ]] || fail "R3: idle probe woke $r3_count2 times after toggling Sticky Keys on->off"
    echo "PASS: R3 idle probe receives 0 modifier events with aids off and after on->off"
fi

if want refresh; then
    # First owner holds selection, then is killed so owner becomes 0x0.
    run sticky persist
    settle
    owner1=$("$xkb" owner)
    [[ $owner1 != 0x0 ]] || fail "REFRESH: initial desktop did not take selection"
    exp_pid=$(find_explorer_pid) || fail "REFRESH: could not find desktop explorer PID"

    # A) Non-shell secondary desktop must NOT take over on REFRESH after owner dies.
    pfx_sec="$work/prefix-sec"
    mkdir -m 700 "$pfx_sec"
    (
        export WINEPREFIX="$pfx_sec"
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        trap '"$build/server/wineserver" -k 2>/dev/null || :; kill "$s2" 2>/dev/null || :; wait "$s2" 2>/dev/null || :' EXIT
        timeout 300 "$build/wine" wineboot -i >"$work/wineboot-sec.log" 2>&1
        "$build/server/wineserver" -k 2>/dev/null || :
        wait "$s2" 2>/dev/null || :
        for i in {1..40}; do [[ $("$xkb" owner) == "$owner1" ]] && break; sleep .1; done
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        exe_win="Z:${exe//\//\\}"
        trig_sec="$work/go-sec"
        trig_sec_win="Z:${trig_sec//\//\\}"
        "$build/wine" explorer /desktop=second,640x480 "$exe_win" trigger-refresh "$trig_sec_win" >"$work/sec-desk.log" 2>&1 &
        p2=$!
        for i in {1..100}; do [[ -e $trig_sec.ready ]] && break; sleep .05; done
        [[ -e $trig_sec.ready ]] || { echo "FAIL: REFRESH-A: second desktop probe did not start" >&2; cat "$work/sec-desk.log" >&2 || :; exit 1; }
        [[ $("$xkb" owner) == "$owner1" ]] || { echo "FAIL: REFRESH-A: second desktop stole selection" >&2; exit 1; }
        # its probe first: a program that still runs there gets a new desktop, which takes the aids at its start
        kill "$probe" 2>/dev/null || :; sleep .2
        kill -9 "$exp_pid"
        for i in {1..40}; do [[ $("$xkb" owner) == 0x0 ]] && break; sleep .1; done
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-A: owner not cleared after kill -9" >&2; exit 1; }
        touch "$trig_sec"
        for i in {1..100}; do [[ -e $trig_sec.done ]] && break; sleep .1; done
        [[ -e $trig_sec.done ]] || { echo "FAIL: REFRESH-A: trigger-refresh did not fire" >&2; cat "$work/sec-desk.log" >&2 || :; exit 1; }
        sleep .5
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-A: non-shell desktop took over selection on REFRESH" >&2; exit 1; }
        kill "$p2" 2>/dev/null || :; wait "$p2" 2>/dev/null || :
    )
    kill "$probe" 2>/dev/null || :; wait "$probe" 2>/dev/null || :; probe=
    kill "$server"; wait "$server" 2>/dev/null || :; server=

    # B) Consent prompt's Winlogon desktop must NOT take over on START or REFRESH when nobody owns selection.
    pfx_wl="$work/prefix-wl"
    mkdir -m 700 "$pfx_wl"
    (
        export WINEPREFIX="$pfx_wl"
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        trap '"$build/server/wineserver" -k 2>/dev/null || :; kill "$s2" 2>/dev/null || :; wait "$s2" 2>/dev/null || :' EXIT
        timeout 300 "$build/wine" wineboot -i >"$work/wineboot-wl.log" 2>&1
        "$build/server/wineserver" -k 2>/dev/null || :
        wait "$s2" 2>/dev/null || :
        for i in {1..40}; do [[ $("$xkb" owner) == 0x0 ]] && break; sleep .1; done
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-B: owner not empty before Winlogon start" >&2; exit 1; }
        exe_win="Z:${exe//\//\\}"
        trig_wl="$work/go-wl"
        trig_wl_win="Z:${trig_wl//\//\\}"
        "$build/wine" explorer /desktop=Winlogon,640x480 "$exe_win" trigger-refresh "$trig_wl_win" >"$work/wl-desk.log" 2>&1 &
        p2=$!
        for i in {1..150}; do [[ -e $trig_wl.ready ]] && break; sleep .1; done
        [[ -e $trig_wl.ready ]] || { echo "FAIL: REFRESH-B: Winlogon probe did not start" >&2; cat "$work/wl-desk.log" >&2 || :; exit 1; }
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-B: Winlogon desktop acquired selection on START" >&2; exit 1; }
        touch "$trig_wl"
        for i in {1..100}; do [[ -e $trig_wl.done ]] && break; sleep .1; done
        [[ -e $trig_wl.done ]] || { echo "FAIL: REFRESH-B: trigger-refresh did not fire" >&2; cat "$work/wl-desk.log" >&2 || :; exit 1; }
        sleep .5
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-B: Winlogon desktop took over selection on REFRESH" >&2; exit 1; }
        kill "$p2" 2>/dev/null || :; wait "$p2" 2>/dev/null || :
    )

    # C) Passive shell (Default) desktop DOES take over on REFRESH once owner is gone.
    start_server
    start_probe "$work/refresh-owner.log"
    run sticky persist
    settle
    owner1=$("$xkb" owner)
    [[ $owner1 != 0x0 ]] || fail "REFRESH-C: initial desktop did not take selection"
    exp_pid=$(find_explorer_pid) || fail "REFRESH-C: could not find desktop explorer PID"
    pfx_sh="$work/prefix-shell"
    mkdir -m 700 "$pfx_sh"
    (
        export WINEPREFIX="$pfx_sh"
        "$build/server/wineserver" -f -p &
        s2=$!
        sleep .2
        trap '"$build/server/wineserver" -k 2>/dev/null || :; kill "$s2" 2>/dev/null || :; wait "$s2" 2>/dev/null || :' EXIT
        timeout 300 "$build/wine" wineboot -i >"$work/wineboot-sh.log" 2>&1
        "$build/wine" "$exe" listen >"$work/sh-desk.log" 2>&1 &
        p2=$!
        timeout 15 xdotool search --limit 1 --sync --onlyvisible --name '^Wine keyboard aids probe$' >/dev/null || true
        sleep 1.0
        [[ $("$xkb" owner) == "$owner1" ]] || { echo "FAIL: REFRESH-C: shell desktop stole selection while owner alive" >&2; exit 1; }
        # its probe first: a program that still runs there gets a new desktop, which takes the aids at its start
        kill "$probe" 2>/dev/null || :; sleep .2
        kill -9 "$exp_pid"
        for i in {1..40}; do [[ $("$xkb" owner) == 0x0 ]] && break; sleep .1; done
        [[ $("$xkb" owner) == 0x0 ]] || { echo "FAIL: REFRESH-C: owner not cleared after kill -9" >&2; exit 1; }
        timeout 15 "$build/wine" "$exe" off
        sleep .6
        [[ $("$xkb" owner) != 0x0 ]] || { echo "FAIL: REFRESH-C: passive shell desktop did not take over on REFRESH" >&2; exit 1; }
        [[ $("$xkb" sticky-enabled) == 0 ]] || { echo "FAIL: REFRESH-C: passive shell desktop did not apply its own OFF setting" >&2; exit 1; }
        timeout 15 "$build/wine" "$exe" close-desktop
        for i in {1..40}; do [[ $("$xkb" snapshot) == "$host_controls" ]] && break; sleep .1; done
        kill "$p2" 2>/dev/null || :; wait "$p2" 2>/dev/null || :
    )
    kill "$probe" 2>/dev/null || :; wait "$probe" 2>/dev/null || :; probe=
    kill "$server"; wait "$server" 2>/dev/null || :; server=
    start_server
    start_probe "$work/windows.log"
    echo "PASS: REFRESH takeover only in shell/first desktop, never in non-shell or Winlogon desktop"
fi

if want altgr; then
    run off
    run sticky
    setxkbmap de
    settle
    keys "$xwin" "$work/native.log" altgr_q '@'
    keys "$win" "$work/windows.log" altgr_q '@'
    setxkbmap us
    settle
    echo "PASS: German layout latched AltGr+Q gives '@' in xev and Wine"
fi

if want altgr-usde; then
    run off
    run sticky
    setxkbmap -layout us,de
    "$xkb" group1
    settle
    # In us,de, keycode 108 (<RALT>) is Alt_R in group 0 and ISO_Level3_Shift in group 1.
    # Use raw XTest keycodes so xdotool does not reset the active XKB group back to 0.
    altgr_usde_q() { "$xkb" tap 108; sleep .08; "$xkb" tap 24; }
    keys "$xwin" "$work/native.log" altgr_usde_q '@'
    keys "$win" "$work/windows.log" altgr_usde_q '@'
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    # Verify overlapping q then a after latched AltGr doesn't keep AltGr held.
    before=$(wc -l <"$work/windows.log")
    xdotool windowfocus --sync "$win"
    "$xkb" tap 108
    sleep .08
    "$xkb" down 24
    sleep .05
    "$xkb" down 38
    sleep .05
    "$xkb" up 24
    sleep .05
    "$xkb" up 38
    sleep .15
    suffix=$(tail -n "+$((before + 1))" "$work/windows.log")
    actual=$(awk '/^char / { printf "%c", $2 + 0 }' <<<"$suffix")
    [[ $actual == '@a' ]] || fail "altgr-usde: overlapping AltGr+q,a expected '@a', got '$actual'"
    mods_are 'shift=0 ctrl=0 alt=0 win=0'
    "$xkb" group0
    setxkbmap us
    settle
    echo "PASS: us,de layout with German active handles latched AltGr+Q and releases AltGr"
fi

if [[ $only == all ]]; then
    run sticky persist
    run slow
    settle
    run close-desktop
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
fi
