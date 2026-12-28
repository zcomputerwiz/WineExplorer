#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-power-requests.sh: Windows programs and services that keep the monitor or the computer awake (SetThreadExecutionState,
# PowerSetRequest): what the shell and the service "Power" tell the X server and logind. X server without a VM; logind is
# power-fake-bus.py on a system bus of the test's own. A minute and a half; part "sleep" takes seven minutes more.
#   service  the service Power holds logind's lock for a service, and gives it back; killed, it is given back too
#   shell    the same for programs; the monitor (the X server's screen saver stands for DPMS, which Xvfb lacks)
#   sleep    no standby while a program asks, one afterwards; Stand by by hand works meanwhile
# Not covered: a real logind, DPMS, Wayland. A session 0 of its own: section s0_power of ../test_sysrun_server.sh.
# W: the Wine build. BITS=32: 32-bit programs ask. PARTS (default "service shell"). OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11powerrequests-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11powerrequests-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
cc=x86_64-w64-mingw32-gcc; [ "$BITS" != 32 ] || cc=i686-w64-mingw32-gcc
need_tools Xvfb import xset xdotool dbus-daemon dbus-send python3 x86_64-w64-mingw32-gcc $cc
PARTS=${PARTS:-service shell}
mkdir -p "$OUT/run"; rm -f "${OUT:?}/display" "${OUT:?}"/*.log "${OUT:?}/run"/*
$cc -O2 -o "$OUT/ask.exe" "$SELF_DIR/power-requests-probe.c" -ladvapi32 || exit 2
x86_64-w64-mingw32-gcc -municode -o "$OUT/hand.exe" "$SELF_DIR/../audio-power-check.c" -luser32 >"$OUT/build.log" 2>&1 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$OUT/run/system-bus XDG_SEAT_PATH=/org/freedesktop/DisplayManager/Seat0 XDG_SESSION_ID=test
unset WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
PIDS=$!
finish() { ./server/wineserver -k; kill $PIDS 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
fails=0
ok() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1 ($(tail -3 "$LOG" | paste -sd ,); X server: $(x_idle))"; fails=$((fails + 1)); fi; }
end() { if [ $fails = 0 ]; then echo "PASS x11 power-requests"; exit 0; else echo "FAIL x11 power-requests: $fails"; exit 1; fi; }
x_idle() { python3 "$SELF_DIR/x-idle.py"; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display") LOG=$OUT/calls.log
dbus-daemon --session --nofork --address="$DBUS_SYSTEM_BUS_ADDRESS" >"$OUT/bus.log" 2>&1 &
PIDS="$PIDS $!"
till 40 '[ -S "$OUT/run/system-bus" ]' || { echo "FAIL no system bus"; exit 1; }
: >"$LOG"
python3 "$SELF_DIR/../power-fake-bus.py" "$DBUS_SYSTEM_BUS_ADDRESS" "$LOG" >"$OUT/fake.log" 2>&1 &
PIDS="$PIDS $!"
till 40 'grep -q READY "$OUT/fake.log"' || { echo "FAIL the stand-in for logind does not start"; exit 1; }
held() { echo $(($(grep -c "^inhibit idle block" "$LOG") - $(grep -c "^released idle block" "$LOG"))); }
taken() { grep -c "^inhibit idle block" "$LOG"; }
ask() { ./wine "$OUT/ask.exe" "$@" >"$OUT/ask.log" 2>&1 & asker=$!; till 60 'grep -q asking "$OUT/ask.log"'; }
# only programs of this prefix: other tests may run beside this one
kill_ours() { local p; for p in $(pgrep -f "$1"); do grep -qzx "WINEPREFIX=$WINEPREFIX" "/proc/$p/environ" 2>/dev/null && [ "$p" != $$ ] && kill -KILL "$p"; done; }
hand() { timeout 60 ./wine "$OUT/hand.exe" "$@" 2>/dev/null | tr -d '\r'; }
lab_step boot ./wine wineboot -i

if [[ " $PARTS " = *" service "* ]]; then
    ok "Power does not start by itself outside of session 0" '! ./wine sc query Power | grep -q RUNNING'
    timeout 30 ./wine net start Power >"$OUT/net.log" 2>&1
    ok "the service Power runs" './wine sc query Power | grep -q RUNNING'
    sleep 2; ok "no lock while nobody asks" '[ $(taken) = 0 ]'
    ask service 1 6; ok "a service asks: locked" 'till 16 "[ \$(held) = 1 ]"'
    wait $asker; ok "it ends: given back" 'till 16 "[ \$(held) = 0 ]"'
    ask service 2 4; sleep 3; ok "a service that wants a display: no lock" '[ $(taken) = 1 ]'; wait $asker; sleep 1
    ask service-once 1 3; ok "a service calls once: locked" 'till 16 "[ \$(held) = 1 ]"'
    wait $asker; sleep 2; ok "and it stays for a while" '[ $(held) = 1 ]'
    kill_ours "[w]expower.exe"; ok "Power is killed: given back" 'till 16 "[ \$(held) = 0 ]"'
fi

if [[ " $PARTS " = *" shell "* || " $PARTS " = *" sleep "* ]]; then
    lab_step reg ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
    timeout 60 ./server/wineserver -w    # a desktop without a shell must not be left over
    : >"$LOG"; xset s off
    (./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
    till 120 'grep -q "^set ActiveProfile" "$LOG"' || { import -window root "$OUT/fail.png"; echo "FAIL the shell applies no power scheme"; exit 1; }
    sleep 3
fi
if [[ " $PARTS " = *" shell "* ]]; then
    ok "no lock while nobody asks (shell)" '[ $(taken) = 0 ]'
    ask hold 1 4; ok "a program asks for the computer: locked" 'till 12 "[ \$(held) = 1 ]"'
    wait $asker; ok "it ends: given back" 'till 16 "[ \$(held) = 0 ]"'
    ask request 1 60; ok "PowerSetRequest: locked" 'till 12 "[ \$(held) = 1 ]"'
    kill_ours "[a]sk.exe request"; wait $asker 2>/dev/null; ok "killed: given back" 'till 16 "[ \$(held) = 0 ]"'
    before=$(taken); ./wine "$OUT/ask.exe" once 1 1 0; sleep 2
    ok "one call: no lock" '[ $(taken) = $before ]'
    before=$(taken); for i in 1 2 3 4 5 6 7 8 9 10 11 12; do ./wine "$OUT/ask.exe" hold 1 0 >/dev/null; done
    ok "twelve short requests: not twelve locks ($(($(taken) - before)))" '[ $(($(taken) - before)) -le 6 ]'
    ok "and none left" 'till 16 "[ \$(held) = 0 ]"'
    # the monitor
    xset s 3 3; xdotool mousemove 400 400; sleep 6
    ok "nobody asks: the screen saver starts" '[[ "$(x_idle)" = on* ]]'
    xdotool mousemove 410 410; ask hold 2 9; sleep 6
    ok "a program asks for the monitor: it does not" '[[ "$(x_idle)" = off* ]]'
    ok "the computer stays awake too" '[ $(held) = 1 ]'
    wait $asker; sleep 6
    ok "afterwards it starts again" '[[ "$(x_idle)" = on* ]]'
    ok "and the lock is given back" '[ $(held) = 0 ]'
    xdotool mousemove 420 420; ./wine "$OUT/ask.exe" once 2 300 20 & asker=$!; sleep 5.5
    ok "a call with every picture: the monitor stays on" '[[ "$(x_idle)" = off* ]]'; wait $asker
    ask hold 3 60; till 12 '[ $(held) = 1 ]'; kill_ours "[e]xplorer.exe /desktop"
    ok "the shell is killed: given back" 'till 16 "[ \$(held) = 0 ]"'
    xdotool mousemove 430 430; sleep 5; ok "and the screen saver works" '[[ "$(x_idle)" = on* ]]'
    kill_ours "[a]sk.exe"; wait $asker 2>/dev/null
fi
[[ " $PARTS " = *" sleep "* ]] || end

[[ " $PARTS " != *" shell "* ]] || { timeout 60 ./server/wineserver -w; : >"$LOG"; (./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &); till 120 'grep -q "^set ActiveProfile" "$LOG"'; sleep 3; }
xset s off; SHEET='Power Options Properties'
(./wine control.exe powercfg.cpl >/dev/null 2>&1 &); till 80 '[ "$(hand window "$SHEET")" = 1 ]' || { echo "FAIL no Power Options"; exit 1; }
sleep 1; hand choose "$SHEET" 1001 Presentation; hand choose "$SHEET" 1008 "After 1 min"
: >"$LOG"; hand click "$SHEET" 1; ask hold 1 110; xdotool mousemove 440 440; sleep 105
ok "no standby while a program asks" '! grep -q "^suspend" "$LOG"'
wait $asker; ok "a standby afterwards" 'till 600 "grep -q ^awake \"\$LOG\""'
# a service that called once, in the middle of the minute; the lock is gone at its end
sleep 2; : >"$LOG"; xdotool mousemove 450 450; sleep 15
fake() { dbus-send --bus="$DBUS_SYSTEM_BUS_ADDRESS" --print-reply --dest=org.wineexplorer.Test1 /test "org.wineexplorer.Test1.$@" >/dev/null; }
fake Blocked string:idle; sleep 46; fake Blocked string:; sleep 27
ok "a lock in the middle of the time: no standby at its end" '! grep -q "^suspend" "$LOG"'
ok "but after the full time" 'till 600 "grep -q ^suspend \"\$LOG\""'
end
