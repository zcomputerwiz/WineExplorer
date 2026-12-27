#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# updates-restart-check.sh: "Restart now" of Windows Update asks the programs first, as Turn Off Computer does. Without a VM:
#   updates-fake-bus.c stands in for the update service and for logind, which only writes down that it was asked to restart.
#   A program that refuses keeps the computer on, and Windows Update says that the updates stay staged; so does one that asks
#   its user for longer than the five seconds after which a program counts as hung; one that agrees is told that the session ends.
#   A program that really is hung stops nothing. About one that goes on and does not answer the user is asked after 20 seconds
#   ("End Program"): Cancel keeps the computer on and the question can be asked again, End Now goes on; the box covers no question
#   of the program's own; WM_ENDSESSION is waited for 5 seconds. 64- and 32-bit wupdmgr.exe.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-/root/updrestart-out}
export WINEPREFIX=${WINEPREFIX:-/root/updrestart-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
if [ -z "$WEX_UPDRESTART_NS" ]; then
    WEX_UPDRESTART_NS=1 exec unshare --mount --propagation private bash "$SELF_DIR/$(basename "$0")" "$@"
fi
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import dbus-daemon gcc x86_64-w64-mingw32-gcc pkg-config
rm -rf "$OUT"; mkdir -p "$OUT"
gcc -O2 -Wall "$SELF_DIR/updates-fake-bus.c" -o "$OUT/fake-bus" $(pkg-config --cflags --libs dbus-1) >"$OUT/build.log" 2>&1 ||
    tool_failed updates-fake-bus "$OUT/build.log"
x86_64-w64-mingw32-gcc -O2 -municode "$SELF_DIR/updates-ui-probe.c" -o "$OUT/probe.exe" -I"$SELF_DIR/../src/include" \
    -L"$W/dlls/wexhost/x86_64-windows" -lwexhost -luser32 -lcomctl32 -lshell32 -ladvapi32 >"$OUT/build.log" 2>&1 ||
    tool_failed updates-ui-probe.exe "$OUT/build.log"

export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_SESSION_ID XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; exec 4>&-; kill $XPID $BUSPID $FAKEPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; import -window root "$OUT/fail-$((++SHOT)).png"; }

dbus-daemon --session --nofork --print-address=1 >"$OUT/address" 2>/dev/null & BUSPID=$!
till 40 '[ -s "$OUT/address" ]' || { echo "FAIL no bus"; exit 1; }
export DBUS_SYSTEM_BUS_ADDRESS=$(head -n1 "$OUT/address")
mkfifo "$OUT/fake.in"
"$OUT/fake-bus" "$DBUS_SYSTEM_BUS_ADDRESS" ready "$OUT/fake.log" >"$OUT/fake.out" 2>&1 <"$OUT/fake.in" & FAKEPID=$!
exec 4>"$OUT/fake.in"
till 40 'grep -q READY "$OUT/fake.out"' || { echo "FAIL the bus stand-in does not start"; cat "$OUT/fake.out"; exit 1; }
timeout 300 ./wine wineboot --init >/dev/null 2>&1 || { echo "FAIL no prefix"; exit 1; }

probe() { timeout 60 ./wine "Z:$OUT/probe.exe" "$@" 2>/dev/null | tr -d '\r'; return "${PIPESTATUS[0]}"; }
asked_logind() { grep -q "^login1 Reboot" "$OUT/fake.log"; }

case_start() {   # case_start BITS HOW: the program that is asked, and Windows Update up to "Restart now"
    local arch=x86_64; [ "$1" = 64 ] || arch=i386
    : >"$OUT/fake.log"
    echo "state ready" >&4
    (timeout 300 ./wine "Z:$OUT/probe.exe" hold "$2" 2>/dev/null >"$OUT/hold.txt" &)
    probe inspect "Unsaved text" 15000 >/dev/null || bad "$1 $2: the program does not start"
    (timeout 300 ./wine "programs/wupdmgr/$arch-windows/wupdmgr.exe" >/dev/null 2>&1 &)
    probe inspect "Windows Update" 15000 >/dev/null || bad "$1 $2: no Windows Update"
    till 40 'probe inspect "Windows Update" 100 | grep -q "Ready to install"' || bad "$1 $2: no update is ready"
    probe click "Windows Update" 2014
    probe inspect "Install Updates" 10000 >/dev/null || bad "$1 $2: no question about the restart"
    probe click "Install Updates" 2102
}
case_end() { ./server/wineserver -k; ./server/wineserver -w; }

for bits in 64 32; do
    for how in refuse slow; do
        case_start $bits $how
        probe inspect "Turn Off Computer" 20000 | grep -q "preventing Windows from shutting down" &&
            pass "$bits $how: the user is told that a program prevents it" || bad "$bits $how: no word about the program"
        asked_logind && bad "$bits $how: the computer restarts anyway" || pass "$bits $how: no restart"
        probe click "Turn Off Computer" 2; probe click "Turn Off Computer" 1
        till 40 'probe inspect "Windows Update" 100 | grep -q "Updates remain staged"' &&
            pass "$bits $how: the updates stay staged" || bad "$bits $how: no word about the updates"
        grep -q "hold.end" "$OUT/hold.txt" && bad "$bits $how: the program was told that the session ends"
        case_end
    done
    case_start $bits ready
    till 60 asked_logind && pass "$bits ready: the computer restarts" || bad "$bits ready: no restart"
    tr -d '\r' <"$OUT/hold.txt" | tr '\n' ' ' | grep -q "hold.asked hold.answer=1 hold.end=1" &&
        pass "$bits ready: the program was asked and told" || bad "$bits ready: $(cat "$OUT/hold.txt")"
    case_end
done
case_start 64 hung
till 80 asked_logind && pass "64 hung: the computer restarts" || bad "64 hung: a hung program stops the restart"
case_end

BOX="End Program - Unsaved text"
box_there() { probe inspect "$BOX" 100 | grep -q "win.found=1"; }
restart_now() {   # "Restart now" again in the open Windows Update, whose message about the staged updates is closed first
    echo "state ready" >&4
    probe click "Windows Update" 2; probe click "Windows Update" 1
    till 40 'probe inspect "Windows Update" 100 | grep -q "ctrl\[2014\].*enabled=1"' || bad "$1: Install does not come back"
    probe click "Windows Update" 2014
    probe inspect "Install Updates" 10000 >/dev/null || bad "$1: no second question about the restart"
    probe click "Install Updates" 2102
}
for bits in 64 32; do
    case_start $bits deaf
    sleep 12
    box_there && bad "$bits deaf: the user is asked at once" || pass "$bits deaf: the program is waited for"
    till 60 box_there && pass "$bits deaf: the user is asked about the program" || bad "$bits deaf: nobody is asked"
    [ $bits = 32 ] || import -window root "$OUT/end-program.png"
    probe click "$BOX" 2
    till 40 'probe inspect "Windows Update" 100 | grep -q "Updates remain staged"' &&
        pass "$bits deaf, Cancel: the updates stay staged" || bad "$bits deaf, Cancel: no word about the updates"
    probe inspect "Turn Off Computer" 100 | grep -q "win.found=1" && bad "$bits deaf, Cancel: told again what the user chose"
    asked_logind && bad "$bits deaf, Cancel: the computer restarts anyway"
    restart_now "$bits deaf"
    till 120 box_there && pass "$bits deaf: the next try asks again" || bad "$bits deaf: the next try does not ask"
    probe click "$BOX" 1
    till 60 asked_logind && pass "$bits deaf, End Now: the computer restarts" || bad "$bits deaf, End Now: no restart"
    probe countwin "Unsaved text" | grep -q "win.count=0" && pass "$bits deaf, End Now: the program is ended" || bad "$bits deaf, End Now: the program is still there"
    case_end
done
case_start 64 question
probe inspect "Save changes" 15000 >/dev/null || bad "64 question: the program does not ask"
till 120 box_there || bad "64 question: nobody is asked about the program"
sleep 1
probe apart "Save changes" "$BOX" >"$OUT/apart.txt"
grep -q "apart=1" "$OUT/apart.txt" && pass "64 question: the box does not cover the program's question" || bad "64 question: $(cat "$OUT/apart.txt")"
import -window root "$OUT/end-program-question.png"
probe click "Save changes" 2
probe inspect "Turn Off Computer" 10000 | grep -q "preventing Windows from shutting down" &&
    pass "64 question: the program's own answer counts" || bad "64 question: the program's answer is lost"
box_there && bad "64 question: the box stays after the answer"
asked_logind && bad "64 question: the computer restarts anyway"
case_end
case_start 64 enddeaf
till 60 asked_logind && pass "64 enddeaf: the computer restarts" || bad "64 enddeaf: a program that does not return from WM_ENDSESSION stops the restart"
case_end

[ $FAIL = 0 ] && echo "PASS updates-restart-check" || { echo "FAIL updates-restart-check"; exit 1; }
