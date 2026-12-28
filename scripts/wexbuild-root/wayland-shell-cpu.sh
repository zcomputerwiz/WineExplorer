#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-shell-cpu.sh: G0 baseline of the shell on Wayland (streamlining track): the CPU time the compositor, the Wine
# processes and the whole machine take while explorer /shell does a fixed scenario, and the wall time of each step.
# The setup is the one of wayland-placement-cases.sh (headless wexcomp, pixman, explorer /shell, the plain probe window)
# up to its monitor listing; run with OUTPUTS=1. Steps (STEPS rounds of each, default 5): DRAG (the plain window dragged
# across the screen with the virtual pointer and back) and START (a click on the Start button, SETTLE_S later a click
# on the desktop). The CPU figures come from /proc/PID/stat (utime+stime, clock ticks) of every process whose command
# line names the compositor, wine, wineserver or explorer, before and after each step; also the 1-minute load average.
# A DComp-free scenario: wined3d's dcomp counters are zero here (see the streamlining notes).
#             stays maximized and fills the output's width; restore at 150%: the restored window is at its 100% top
# no defaults for the build and compositor to measure: an old tree gives old numbers (the BINT-8 and BINT-10 mix-up); the
# build is printed, with its Wine commit, so that the log says what was measured
for v in W COMP; do
    [ -n "${!v}" ] || { echo "refusing to run: $v is not set (W: the build under test, COMP: the compositor)"; exit 2; }
done
[ -x "$W/wine" ] || { echo "no Wine build at W=$W (set W to the build directory that has ./wine)"; exit 1; }
echo "measuring Wine build $W ($(git -c safe.directory='*' -C "$W/../../wine" log --oneline -1 2>/dev/null | cut -c1-70))"
WINEPREFIX=${WINEPREFIX:-/root/pc-pfx}
OUT=${OUT:-/root/pc-out}
CASE=${CASE:-max}
NAMES=${NAMES:-plain foot}
# SYSCMD=1: maximize and restore with WM_SYSCOMMAND, as the caption buttons do (a hosted frame's controller negotiates the native size on them), instead of ShowWindow from another process
MAXCMD=max; RESTORECMD=restore; [ "${SYSCMD:-0}" = 1 ] && { MAXCMD=smax; RESTORECMD=srestore; }
SETTLE=${SETTLE:-10}
TOL=${TOL:-10}
FOOT_TITLE="Wex real native client"; PLAIN_TITLE="scale probe"
mkdir -p "$OUT"; rm -f "$OUT"/*.png
unset DISPLAY
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # the script changes directory later
[ -f "$SELF_DIR/lib-stop-mine.sh" ] || { echo "lib-stop-mine.sh is not beside this script ($SELF_DIR): run the script from scripts/wexbuild-root, or copy both files together"; exit 1; }
TOOLS=${TOOLS:-$OUT/tools}
. "$SELF_DIR/lib-lab-tools.sh"   # builds the helper programs from this checkout, unless named by the caller
own_x11_dir "$@"
R=$(mktemp -d /tmp/wex-pc-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=${OUTPUTS:-2} WEX_SHELL_SOCKET=wex-shell-0
need_tools gcc x86_64-w64-mingw32-gcc wayland-scanner wlr-randr grim foot
[ -n "$PROBE" ] || { build_pe scale-window-probe -mwindows; PROBE=$TOOLS/scale-window-probe.exe; }
[ -n "$CTL" ] || { build_pe wex-winctl; CTL=$TOOLS/wex-winctl.exe; }
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
export WINEPREFIX   # the compositor has it too, so that stop_mine finds one left behind
. "$SELF_DIR/lib-stop-mine.sh"; stop_mine; sleep 1
mkdir -p "$WINEPREFIX"   # the traced wineserver below changes into it before the prefix is created
# WINESERVER_TRACE=FILE: the wineserver of the run is started here with request tracing (-d1) into FILE (the stop above would kill an earlier one)
[ -n "${WINESERVER_TRACE:-}" ] && { (cd "$W" && WINEPREFIX=$WINEPREFIX ./server/wineserver -f -d1 -p 2>"$WINESERVER_TRACE" &); sleep 2; }
mkdir -p "$R/cfg"
cat > "$R/cfg/rc.xml" <<'EOF'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <placement><policy>center</policy></placement>
</labwc_config>
EOF
"$COMP" ${COMP_ARGS:-} -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
for i in $(seq 1 60); do [ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ] && break; sleep 0.2; done
[ -S "$R/wex-shell-0" ] || { echo "compositor socket missing"; head "$OUT/comp.log"; kill $CPID; exit 1; }
randr() { WAYLAND_DISPLAY=wex-shell-0 wlr-randr "$@"; }
randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 >/dev/null 2>&1
[ "${OUTPUTS:-2}" = 1 ] || randr --output HEADLESS-2 --custom-mode 1280x800 --pos ${OUT2POS:-1280,0} --scale 1.5 >/dev/null 2>&1
randr > "$OUT/outputs.txt" 2>&1
export WINEPREFIX=${WINEPREFIX:-/root/pc-pfx} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
L=$OUT/wine.log; rm -f "$L"
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    WAYLAND_DISPLAY=wex-shell-0 timeout 150 ./wine wineboot -i >>"$L" 2>&1
    WAYLAND_DISPLAY=wex-shell-0 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f >>"$L" 2>&1
    timeout 30 ./server/wineserver -w
fi
rm -f "$WINEPREFIX/drive_c/scale.stop"
(WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1 timeout 900 ./wine explorer.exe /shell >>"$L" 2>&1 &)
sleep 15
(WAYLAND_DISPLAY=wex-shell-0 timeout 900 ./wine "Z:$PROBE" >>"$L" 2>&1 &)
sleep 3
sleep 5
ctl() { WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$CTL" "$@" 2>>"$OUT/ctl.err" | tr -d '\r'; }
STEPS=${STEPS:-5}
SETTLE_S=${SETTLE_S:-2}
WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 "$OUT/desktop.png"

# the processes that count: the compositor and everything Wine runs (explorer, wineserver, the probe and the services)
cpu_ticks() { local t=0 pid f; for pid in $(pgrep -f "$COMP|wineserver|explorer.exe|scale-window-probe|services.exe|winedevice|svchost|plugplay|rpcss" 2>/dev/null); do
    f=$(awk '{print $14 + $15}' /proc/$pid/stat 2>/dev/null) && t=$((t + ${f:-0})); done; echo $t; }
comp_ticks() { awk '{print $14 + $15}' /proc/$CPID/stat 2>/dev/null; }
HZ=$(getconf CLK_TCK)
# BREAKDOWN=1: per process and thread, the CPU ticks each took during a step ("pid/tid process thread-name ticks"), so
# that the load can be pinned on a thread; wine threads are named by the process (explorer.exe, services.exe, ...)
thread_ticks() { local pid t; for pid in $(pgrep -f "$COMP|wineserver|explorer.exe|scale-window-probe|services.exe|winedevice|svchost|plugplay|rpcss" 2>/dev/null); do
    for t in /proc/$pid/task/*; do
        echo "$pid/${t##*/} $(tr '\0' ' ' < /proc/$pid/cmdline 2>/dev/null | awk '{n=split($1,a,"/"); print a[n]}') $(cat $t/comm 2>/dev/null | tr ' ' _) $(awk '{print $14 + $15}' $t/stat 2>/dev/null)"
    done; done; }
step() {   # step NAME COMMAND...: runs the command STEPS times; wall ms, compositor CPU ms and total CPU ms per round
    local name=$1; shift
    local c0 a0 t0 i
    [ "${BREAKDOWN:-0}" = 1 ] && thread_ticks > "$OUT/threads0.txt"
    c0=$(comp_ticks); a0=$(cpu_ticks); t0=$(date +%s%N)
    for i in $(seq 1 $STEPS); do "$@"; done
    local c1 a1 t1
    c1=$(comp_ticks); a1=$(cpu_ticks); t1=$(date +%s%N)
    if [ "${BREAKDOWN:-0}" = 1 ]; then
        thread_ticks > "$OUT/threads1.txt"
        awk -v hz=$HZ 'NR==FNR { b[$1] = $4; next } ($4 - b[$1]) > 0 { printf "  %-6s %-10s %-18s %5d ms\n", $1, $2, $3, ($4 - b[$1]) * 1000 / hz }' \
            "$OUT/threads0.txt" "$OUT/threads1.txt" | sort -k4 -n -r | head -${TOPN:-12} | sed "s/^/BREAKDOWN $name/"
    fi
    echo "STEP $name rounds=$STEPS wall_ms=$(( (t1 - t0) / 1000000 )) compositor_cpu_ms=$(( (c1 - c0) * 1000 / HZ )) all_cpu_ms=$(( (a1 - a0) * 1000 / HZ )) load1=$(cut -d' ' -f1 /proc/loadavg)"
}
drag() {   # the plain window across the screen and back
    WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move 260 115 down sleep 100 move 400 200 sleep 100 move 700 500 sleep 100 \
        move 700 500 up sleep 200 move 700 500 down sleep 100 move 400 200 sleep 100 move 260 115 sleep 100 up sleep 200 > "$OUT/pointer.log" 2>&1
}
click() { WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move $1 $2 sleep 100 down sleep 80 up sleep 100 > "$OUT/pointer.log" 2>&1; }
startmenu() {
    click ${START_X:-30} ${START_Y:-785}; sleep $SETTLE_S
    [ -f "$OUT/start-open.png" ] || WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 "$OUT/start-open.png"
    click 640 300; sleep 1
}
idle() { sleep 5; }
t=$(ctl "scale probe" state); echo "  plain at the start: $t"
echo "load before: $(cat /proc/loadavg)"
want() { case " ${STEPLIST:-IDLE DRAG START} " in *" $1 "*) return 0;; esac; return 1; }
want IDLE && step IDLE idle
want DRAG && step DRAG drag
WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 "$OUT/before-start.png"
want START && step START startmenu
WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-1 "$OUT/after-start.png"
touch "$WINEPREFIX/drive_c/scale.stop"
stop_mine
watch_lines "$OUT/comp.log"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
rm -rf "$R"
echo "DONE"
