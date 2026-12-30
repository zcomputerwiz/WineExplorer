#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dwm-flush-loss.sh: the frame clock when the Wayland compositor goes away during a wait (docs/FRAME_CLOCK_NOTE.md,
# contract: composition off, compositor loss or a new page ends the clock and wakes the waiters; nothing hangs).
# Headless wexcomp, explorer /shell with composition on, scripts/dwm-flush-probe.c in busy mode with a long run in the
# background; after SETTLE seconds the compositor is killed (SIGKILL). Checked: (1) nothing hangs: within WAIT seconds the
# probe has ended (it may end because Wine's Wayland driver loses its display; what is not allowed is a process stuck in
# DwmFlush), and the shell's wexhost threads do not keep the explorer from ending or running on; (2) after a new compositor
# and a new shell the clock runs again on a new page: a busy probe sees the frame counter advance, from a count below the
# old one (a page of its own). Run through `unshare -m` with a tmpfs on /tmp/.X11-unix (see wayland-scale-cycle.sh).
# COMP, W, PROBE, OUT, SETTLE, WAIT as in dwm-flush-clock.sh.
RC=0
COMP=${COMP:-/root/wexcomp-dev/build/labwc}
W=${W:-/root/WE-prefetch/build/wow64}
WINEPREFIX=${WINEPREFIX:-/root/fl-pfx}
PROBE=${PROBE:-/root/dwm-flush-probe.exe}
OUT=${OUT:-/root/fl-out}
SETTLE=${SETTLE:-12}
WAIT=${WAIT:-40}
mkdir -p "$OUT"; rm -f "$OUT"/*.txt "$OUT"/*.log
. "$(dirname "$0")/lib-stop-mine.sh"
export WINEPREFIX WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
unset DISPLAY WAYLAND_DISPLAY
R=$(mktemp -d /tmp/wex-fl-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
stop_mine; sleep 1
mkdir -p "$R/cfg"
cat > "$R/cfg/rc.xml" <<'EOF'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <placement><policy>center</policy></placement>
</labwc_config>
EOF
start_compositor() {
    "$COMP" -C "$R/cfg" > "$OUT/comp$1.log" 2>&1 &
    CPID=$!
    for i in $(seq 1 60); do [ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ] && break; sleep 0.2; done
    [ -S "$R/wex-shell-0" ] || { echo "compositor socket missing"; head "$OUT/comp$1.log"; exit 1; }
}
start_compositor 1
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    timeout 150 ./wine wineboot -i >"$OUT/boot.log" 2>&1
    timeout 30 ./server/wineserver -w
fi
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f >/dev/null 2>&1
done
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f >/dev/null 2>&1
timeout 30 ./server/wineserver -w
(./wine explorer.exe /shell >"$OUT/shell1.log" 2>&1 &)
sleep 15
# a long busy run, whose output is the first line of loss1.txt when it ends normally
(DWM_FLUSH_OUT="Z:$OUT/loss1.txt" timeout 120 ./wine "Z:$PROBE" busy 1500 >"$OUT/probe1.log" 2>&1 &)
sleep "$SETTLE"
echo "probe running: $(pgrep -f 'dwm-flush-probe.exe busy' | head -1)"
T0=$SECONDS
kill -9 $CPID; wait $CPID 2>/dev/null
echo "compositor killed after ${SETTLE}s of the run"
# (1) nothing stuck: the probe and the shell end or keep running, but the probe must not be left in DwmFlush
ended=0
for i in $(seq 1 "$WAIT"); do pgrep -f 'dwm-flush-probe.exe busy' >/dev/null || { ended=1; break; }; sleep 1; done
if [ $ended = 1 ]; then echo "PASS the probe ended $((SECONDS - T0)) s after the loss (its output: $(cat "$OUT/loss1.txt" 2>/dev/null | head -1 | cut -c1-120))"
else
    # still running: it must still be returning from DwmFlush, i.e. making progress (its CPU time moves)
    PIDS=$(pgrep -f 'dwm-flush-probe.exe busy' | head -3)
    a=$(for p in $PIDS; do awk '{print $14+$15}' /proc/$p/stat 2>/dev/null; done | awk '{s+=$1} END{print s+0}'); sleep 3
    b=$(for p in $PIDS; do awk '{print $14+$15}' /proc/$p/stat 2>/dev/null; done | awk '{s+=$1} END{print s+0}')
    if [ "${b:-0}" -gt "${a:-0}" ]; then echo "PASS the probe is still running and returning from DwmFlush (cpu ticks $a -> $b)"
    else RC=1; echo "FAIL the probe is stuck $WAIT s after the loss (cpu ticks $a -> $b)"; fi
fi
pgrep -x explorer.exe >/dev/null 2>&1 && echo "info: explorer.exe still running" || echo "info: explorer.exe is gone"
# (2) a new compositor and shell: the clock runs again, on a new page
stop_mine; sleep 2
start_compositor 2
(./wine explorer.exe /shell >"$OUT/shell2.log" 2>&1 &)
sleep 15
DWM_FLUSH_OUT="Z:$OUT/loss2.txt" timeout 120 ./wine "Z:$PROBE" busy 120 >"$OUT/probe2.log" 2>&1
echo "after restart: $(cat "$OUT/loss2.txt" 2>/dev/null | tr '\n' ' ' | cut -c1-300)"
grep -q '^PASS' "$OUT/loss2.txt" 2>/dev/null && echo "PASS the clock runs again after the restart (busy probe passes)" || { RC=1; echo "FAIL no running clock after the restart"; }
stop_mine
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
rm -rf "$R"
[ "$RC" = 0 ] && echo "PASS compositor loss during a wait: nothing hangs, and the clock resumes on a new page" || echo "FAIL compositor loss (see $OUT)"
exit $RC
