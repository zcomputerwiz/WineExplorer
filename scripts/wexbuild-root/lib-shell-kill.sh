#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lib-shell-kill.sh: sourced by x11-shell-kill.sh and by wayland-placement-cases.sh (CASE=shell-kill). Processes that end with
# SIGKILL while they have the front (BINT-57, 2026-12-22):
#   shell   the shell is killed and started again: the same wineserver, the taskbar is back, a program that ran all the time
#           still takes keys. A version of the BINT-57 change crashed the wineserver here, and every program was gone.
#   both    the program in front and the next one are killed together: the third program is in front, with the keyboard
#   hung    the next program is stopped, the one in front killed, then the stopped one killed: the same
# From the second round of both and hung on, no window but the taskbar and its tooltips is topmost (wex-winctl tray-alone, B408).
# A round that could not be set up is a failure, never a skip, and shell_kill_rounds returns 0 only when every round ran.
# The caller sets W (and is there), WINEPREFIX, OUT, TWOWIN (scripts/fs-twowin.c built), and defines
#   ctl ARGS       wex-winctl
#   sk_wine ARGS   runs a program in the session        sk_shell    starts the shell (returns at once)
#   sk_key         types the letter a                   sk_click    clicks on fs-twowin's window "fs-other second" (800,450)

sk_till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }   # sk_till TRIES COMMAND
sk_front() { ctl tray-z | sed 's/^[^"]*//'; }
sk_topmost() { ctl tray-z | awk '{print $2}'; }
# sk_pids NAME ARGUMENT: this prefix's processes whose command line matches NAME and has an argument that matches ARGUMENT in full
sk_pids() {
    local p
    for p in $(pgrep -f "$1"); do
        [ "$p" != $$ ] && tr '\0' '\n' 2>/dev/null </proc/$p/environ | grep -qxF "WINEPREFIX=$WINEPREFIX" &&
            tr '\0' '\n' 2>/dev/null </proc/$p/cmdline | grep -qix "$2" && echo "$p"
    done
}
sk_server() {
    local p
    for p in $(pgrep -x wineserver); do
        tr '\0' '\n' 2>/dev/null </proc/$p/environ | grep -qxF "WINEPREFIX=$WINEPREFIX" && echo "$p"
    done
}
sk_keystats() {   # the keys the program with directory $1 has seen so far, "none" when it does not answer
    # The program takes the file away and writes a new one, and does that again with its own answer every 50 ms until the file is
    # removed. So the file is missing for moments, and that must not read as "no keys": an answer ends with a newline (BINT-58).
    local f=$1/keystats i v
    rm -f "$f"; touch "$f"
    for i in $(seq 200); do
        v=$(tr -d '\r' 2>/dev/null <"$f"; echo .)
        case $v in *$'\n'.) rm -f "$f"; v=${v%$'\n'.}; echo "stats $v"; return;; esac
        sleep 0.05
    done
    rm -f "$f"; echo none
}
sk_keys_arrive() {   # sk_keys_arrive DIR [COMMAND]: the program with directory DIR gets a typed key; COMMAND goes before each try
    # three tries: the window is in front a moment before the display server gives it the keyboard, and a new shell may still
    # be opening its windows. Later tries are printed and counted in the last line: after "both" and "hung" one is a finding.
    # A key that is not there after 0.8 s may only be slow: when the program has it before the next try, the line says so (BINT-58).
    local a b n last="" fate=""
    for n in 1 2 3; do
        [ -z "$2" ] || { $2; sleep 1; }
        a=$(sk_keystats "$1")
        [ -z "$last" ] || [ "$last" = none ] || [ "$a" = none ] || if [ "$a" = "$last" ]; then fate="$fate, key $((n - 1)) was lost"; else fate="$fate, key $((n - 1)) came late"; fi
        sk_key; sleep 0.8; b=$(sk_keystats "$1"); last=$b
        [ "$a" != none ] && [ "$b" != none ] && [ "$a" != "$b" ] && {
            [ $n = 1 ] || { SK_LATE=$((SK_LATE + 1)); echo "NOTE $SK_ROUND: keys arrived at try $n, in front before the first: $SK_WAS$fate"; }
            return 0; }
        echo "INFO try $n: before '$a' after '$b', in front $(sk_front)$fate"
        sleep 1
    done
    return 1
}
sk_result() {   # sk_result LABEL WHY: a pass when WHY is empty
    if [ -z "$2" ]; then echo "PASS $1"; SK_PASS=$((SK_PASS + 1)); else echo "FAIL $1:$2"; fi
}
sk_tray_back() {   # sk_tray_back LABEL: the taskbar is topmost again within 3 s; else its state, its last decisions and the X windows are written
    local n
    for n in 1 2 3 4 5 6 7 8 9 10; do
        [ "$(sk_topmost)" = topmost ] && { [ $n -le 2 ] || echo "NOTE $1: the taskbar came back at look $n"; return 0; }
        sleep 0.3
    done
    echo "INFO $1: $(ctl tray-z)"; ctl tray-fsdump | sed 's/^/RING /'; xwininfo -root -tree 2>/dev/null | grep -E '^ +0x' | sed 's/^/XWIN /' | head -30
    return 1
}
sk_open_other() { mkdir -p "$SK_C"; sk_wine "Z:$TWOWIN" "Z:$SK_C" other >/dev/null 2>&1 & sk_till 60 'sk_front | grep -q "fs-other second"'; }

shell_kill_rounds() {   # shell_kill_rounds SHELL_ROUNDS PROGRAM_ROUNDS
    local r way why server now p a b want=$(($1 + 2 * $2))
    SK_PASS=0 SK_LATE=0 SK_C=$OUT/sk-other
    server=$(sk_server)
    [ "$(echo $server | wc -w)" = 1 ] || { echo "FAIL shell-kill: no single wineserver of this prefix at the start ($server)"; return 1; }
    rm -rf "$SK_C"; sk_open_other || { echo "FAIL shell-kill: the program did not open"; return 1; }
    for r in $(seq "$1"); do
        why="" SK_ROUND="shell $r" SK_WAS="not checked"
        p=$(sk_pids explorer.exe /shell)
        [ -n "$p" ] && kill -9 $p || why=" no shell to kill"
        sleep 1.5; now=$(sk_server); [ "$now" = "$server" ] || { why="$why the wineserver is another one ($server, now ${now:-none})"; server=$now; }
        sk_shell; sk_till 120 '[ "$(sk_topmost)" = topmost ]' || why="$why no taskbar after the restart"
        sleep 2; [ -n "$(sk_pids explorer.exe /shell)" ] || why="$why the shell is not running"
        sk_keys_arrive "$SK_C" sk_click || why="$why the running program gets no keys (in front: $(sk_front))"
        sk_result "shell-kill shell $r" "$why"
    done
    touch "$SK_C/quit"; sleep 1.5
    for r in $(seq "$2"); do for way in both hung; do
        why=""; SK_ROUND="$way $r"; a=$OUT/sk-front; rm -rf "$a" "$SK_C"; mkdir -p "$a"
        sk_open_other || why=" the third program did not open"
        sk_wine notepad.exe >/dev/null 2>&1 & sk_till 60 'sk_front | grep -q "Notepad"' || why="$why Notepad did not open"
        sk_wine "Z:$TWOWIN" "Z:$a" >/dev/null 2>&1 & sk_till 60 'sk_front | grep -q "fs-twowin full"' || why="$why the full-screen program did not open"
        [ $r = 1 ] || echo "INFO $way $r: without other topmost windows: $(ctl tray-alone)"
        touch "$a/solo"; sleep 1; touch "$a/full"; sleep 1
        p=$(sk_pids fs-twowin "Z:$a"); b=$(sk_pids notepad.exe '.*notepad\.exe')
        [ -n "$p" ] && [ -n "$b" ] && [ "$(sk_front)" = '"fs-twowin full"' ] || why="$why not set up (in front: $(sk_front))"
        if [ $way = both ]; then kill -9 $p $b; else
            # the next program does not answer: the taskbar comes back without its activation
            kill -STOP $b; sleep 0.3; kill -9 $p; sk_tray_back "$way $r, next one hung" || why="$why the taskbar is not back while the next program hangs"
            kill -9 $b
        fi
        sk_till 12 'SK_WAS=$(sk_front); [ "$SK_WAS" = "\"fs-other second\"" ]' || why="$why in front afterwards: $(sk_front)"
        sk_tray_back "$way $r" || why="$why the taskbar is not back"
        sk_keys_arrive "$SK_C" || why="$why the third program gets no keys"
        now=$(sk_server); [ "$now" = "$server" ] || { why="$why the wineserver is another one ($server, now ${now:-none})"; server=$now; }
        sk_result "shell-kill $way $r" "$why"
        touch "$SK_C/quit"; sleep 1.5
    done; done
    echo "shell-kill: $SK_PASS of $want rounds passed, $SK_LATE with keys at a later try"
    [ "$want" -gt 0 ] && [ $SK_PASS = "$want" ]
}
