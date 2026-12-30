#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dwm-flush-clock.sh: the frame clock of DwmFlush on either backend (docs/FRAME_CLOCK_NOTE.md; wexhost clock.c).
# BACKEND=wayland (default): headless wexcomp (pixman), explorer /shell with WEX_WAYLAND_NATIVE_WINDOWS=1, composition on.
# BACKEND=x11: Xvfb with Composite, Damage and Render, explorer /desktop=Default,1280x800 /shell, composition on.
# Then scripts/dwm-flush-probe.c twice, idle (nothing drawn: the compositor sends no frames, DwmFlush must still return,
# at the next refresh, as Windows 11 does: idle calls take one refresh period) and busy (a window repainted before each call). The probe checks that no call
# hangs, the frame counter and qpcCompose never go back, qpcCompose is never ahead of the clock, and (busy) the counter
# advances. Run the Wayland case through `unshare -m` with a tmpfs on /tmp/.X11-unix (see wayland-scale-cycle.sh).
# COMP, W, PROBE, OUT, CALLS name the compositor, the build, the probe, the output directory and the number of calls.
RC=0
BACKEND=${BACKEND:-wayland}
COMP=${COMP:-/root/wexcomp-dev/build/labwc}
W=${W:-/root/WE-prefetch/build/wow64}
WINEPREFIX=${WINEPREFIX:-/root/fc-pfx-$BACKEND}
PROBE=${PROBE:-/root/dwm-flush-probe.exe}
OUT=${OUT:-/root/fc-out-$BACKEND}
CALLS=${CALLS:-120}
mkdir -p "$OUT"
. "$(dirname "$0")/lib-stop-mine.sh"
export WINEPREFIX WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
unset DISPLAY WAYLAND_DISPLAY
if [ "$BACKEND" = x11 ]; then
    export DISPLAY=:98
    XVFB_DISPLAY=:98; stop_mine; sleep 1
    Xvfb :98 -screen 0 1280x800x24 +extension Composite +extension DAMAGE +extension RENDER >"$OUT/xvfb.log" 2>&1 &
    XPID=$!; sleep 2
    GRAPHICS=x11
    SHELL_CMD=(./wine explorer.exe /desktop=Default,1280x800 /shell)
else
    R=$(mktemp -d /tmp/wex-fc-XXXXXX); chmod 700 "$R"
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
    "$COMP" -C "$R/cfg" > "$OUT/comp.log" 2>&1 &
    CPID=$!
    for i in $(seq 1 60); do [ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ] && break; sleep 0.2; done
    [ -S "$R/wex-shell-0" ] || { echo "compositor socket missing"; head "$OUT/comp.log"; kill $CPID; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
    GRAPHICS=wayland
    SHELL_CMD=(./wine explorer.exe /shell)
fi
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    timeout 150 ./wine wineboot -i >"$OUT/boot.log" 2>&1
    timeout 30 ./server/wineserver -w
fi
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f >/dev/null 2>&1
done
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $GRAPHICS /f >/dev/null 2>&1
[ "$BACKEND" != x11 ] || ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -w
("${SHELL_CMD[@]}" >"$OUT/shell.log" 2>&1 &)
sleep 15
for mode in idle busy; do
    DWM_FLUSH_OUT="$(winepath -w "$OUT/$mode.txt" 2>/dev/null || echo "Z:$OUT/$mode.txt")" timeout 120 ./wine "Z:$PROBE" $mode "$CALLS" >"$OUT/$mode.log" 2>&1
    echo "$BACKEND $mode: $(cat "$OUT/$mode.txt" 2>/dev/null | tr '\n' ' ')"
    grep -q '^PASS' "$OUT/$mode.txt" 2>/dev/null || RC=1
done
stop_mine
[ "$BACKEND" != x11 ] || kill $XPID 2>/dev/null
[ "$BACKEND" != wayland ] || { kill $CPID 2>/dev/null; wait $CPID 2>/dev/null; rm -rf "$R"; }
[ "$RC" = 0 ] && echo "PASS the frame clock on $BACKEND: DwmFlush returns when idle and follows the frames when busy" \
              || echo "FAIL the frame clock on $BACKEND (see $OUT)"
exit $RC
