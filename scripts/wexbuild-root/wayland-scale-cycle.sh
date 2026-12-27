#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-scale-cycle.sh: live output scale changes of two Wine windows, without a VM (docs/WAYLAND_DEFAULT.md,
# "Restored live scaling"). Headless wexcomp (server-side decoration), explorer /shell with WEX_WAYLAND_NATIVE_WINDOWS=1,
# a real restored foot (needs the foot package) that Explorer hosts in a Wine frame, and a plain Wine window
# (scripts/scale-window-probe.c, pure blue client area). The output scale goes 100% -> 150% -> 100% CYCLES times; after
# each change (SETTLE seconds, default 10: the first seconds are transient) the physical bounding box of each window's
# colour is read from a screenshot. The rule (Windows' Per-Monitor-V2 model, owned by the shell: wex_scale_changed in
# wexshell/linux_windows.c): a window keeps its TOP LEFT and its device-independent size, so its physical size follows
# the scale ratio. Checked in every cycle, both directions, for both windows: the top left within TOL px (default 10) of
# where it was at 100%; the size at 150% 1.5 times the 100% size and back at 100% the original, each within 15% or 24 px
# (foot snaps to its cell grid).
# Run as root through `unshare -m` with a tmpfs on /tmp/.X11-unix (WSLg mounts it read-only): see wayland-class-shadow.sh.
# COMP, W (the wow64 build), OUT, PROBE (the plain window's exe) and CYCLES name the compositor, the build, the output
# directory, the probe and the cycle count.
# no defaults for the build and compositor under test: a run on another branch's tree proves nothing (BINT-37)
for v in W COMP; do
    [ -n "${!v}" ] || { echo "refusing to run: $v is not set (W: the build under test, COMP: the compositor)"; exit 2; }
done
WINEPREFIX=${WINEPREFIX:-/root/sc-pfx}
OUT=${OUT:-/root/sc-out}
CYCLES=${CYCLES:-3}
WITH_FOOT=${WITH_FOOT:-1}   # 0: no hosted foot, the plain window only (the default Wayland session does not host natives)
WINDOWS="foot plain"; [ "$WITH_FOOT" = 0 ] && WINDOWS=plain
SETTLE=${SETTLE:-10}
TOL=${TOL:-10}
mkdir -p "$OUT"
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # the script changes directory later
. "$SELF_DIR/lib-lab-tools.sh"   # builds the helper programs from this checkout, unless named by the caller
own_x11_dir "$@"
R=$(mktemp -d /tmp/wex-sc-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=$([ -n "$SECOND_OUTPUT" ] && echo 2 || echo 1) WEX_SHELL_SOCKET=wex-shell-0
unset DISPLAY
TOOLS=${TOOLS:-$OUT/tools}
need_tools gcc x86_64-w64-mingw32-gcc wlr-randr grim python3
[ -n "$PROBE" ] || { build_pe scale-window-probe -mwindows; PROBE=$TOOLS/scale-window-probe.exe; }
export WINEPREFIX   # the compositor has it too, so that stop_mine finds one left behind
. "$SELF_DIR/lib-stop-mine.sh"; stop_mine; sleep 1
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
WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --custom-mode 1280x800 >/dev/null 2>&1 || true
# SECOND_OUTPUT=1: a second output at 100% (HEADLESS-2 at 1280,0) that keeps its scale while HEADLESS-1 cycles (the laptop and monitor case)
[ -n "$SECOND_OUTPUT" ] && WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --pos 0,0 --output HEADLESS-2 --custom-mode 1280x800 --pos 1280,0 --scale 1 >/dev/null 2>&1
export WINEPREFIX=${WINEPREFIX:-/root/sc-pfx} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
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
if [ "$WITH_FOOT" != 0 ]; then
    # RESNAP=1 (BINT-2): the native client changes its own size, within the shell's snap tolerance, after the shell has
    # placed its frame and before the first scale conversion (a terminal re-snapping to its cell grid: foot did so on
    # its own in some runs, and the frame was then converted from the new size, not the one it was meant to have).
    # Forced here, so the case does not depend on timing: scripts/wayland-resnap-client.c (a solid 338855 toplevel that
    # obeys configures) changes its size by +30,-6 on its own once a flag file appears, after the start boxes are read.
    # The expected sizes stay those of the start boxes, which the check holds to RESNAP_TOL px (foot does not do this on
    # request: it ignores XTWINOPS 4 and has no font escape).
    if [ -n "$RESNAP" ]; then
        rm -f "$R/resnap.go"
        SRC=$SELF_DIR/..
        P=$R/proto; mkdir -p "$P"
        XML=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
        wayland-scanner client-header $XML "$P/xdg-shell-client.h"
        wayland-scanner private-code $XML "$P/xdg-shell-code.c"
        XML=/usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
        wayland-scanner client-header $XML "$P/xdg-decoration-client.h"
        wayland-scanner private-code $XML "$P/xdg-decoration-code.c"
        gcc -I"$P" -o "$R/resnap-client" "$SRC/wayland-resnap-client.c" "$P/xdg-shell-code.c" "$P/xdg-decoration-code.c" -lwayland-client \
            || { echo "FAIL the resnap client does not build"; exit 1; }
        (env WAYLAND_DISPLAY=wayland-0 $RESNAP_ENV "$R/resnap-client" "$R/resnap.go" 240 180 30 -6 >"$OUT/foot.log" 2>&1 &)   # RESNAP_ENV=WAYLAND_DEBUG=client: the wire log
    else
        # FOOT_ENV=WAYLAND_DEBUG=client: foot's wire log in $OUT/foot.log (what it commits, and when, around a scale change)
        (env WAYLAND_DISPLAY=wayland-0 GDK_BACKEND=wayland $FOOT_ENV foot --title="Wex real native client" --app-id=wex-real -w240x180 \
            -o colors.background=338855 /usr/bin/sleep 1500 >"$OUT/foot.log" 2>&1 &)
    fi
fi
sleep 8

bbox() {   # bbox NAME HEXCOLOUR: a screenshot of the output, then the bounding box (x0 y0 x1 y1) of that colour
    WAYLAND_DISPLAY=wex-shell-0 grim "$OUT/$1.png"
    python3 - "$OUT/$1.png" "$2" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); w, h = im.size; px = im.load()
c = tuple(int(sys.argv[2][i:i + 2], 16) for i in (0, 2, 4))
xs = []; ys = []
for y in range(h):
    for x in range(w):
        if px[x, y] == c: xs.append(x); ys.append(y)
print(min(xs), min(ys), max(xs), max(ys)) if xs else print("none")
PY
}
RC=0
declare -A OX0 OY0 OW OH
check() {   # check LABEL NAME "x0 y0 x1 y1" PERCENT: top left kept; size at PERCENT of the 100% size
    local label=$1 name=$2 box=$3 percent=$4 x0 y0 x1 y1 w h ew eh tw th
    read -r x0 y0 x1 y1 <<<"$box"
    if [ "$box" = none ]; then RC=1; echo "FAIL $label ($name): no window on the screen"; return; fi
    w=$((x1 - x0 + 1)); h=$((y1 - y0 + 1))
    ew=$((OW[$name] * percent / 100)); eh=$((OH[$name] * percent / 100))
    tw=$((ew * 15 / 100)); [ $tw -lt 24 ] && tw=24
    th=$((eh * 15 / 100)); [ $th -lt 24 ] && th=24
    # RESNAP: the frame must come from the size foot had when it was placed, not from the one it re-snapped to
    if [ -n "$RESNAP" ] && [ "$name" = foot ]; then tw=${RESNAP_TOL:-14}; th=${RESNAP_TOL:-14}; fi
    local ok=1 why="" ex=${OX0[$name]} ey=${OY0[$name]}
    # WINE_EXPERIMENTAL=waylanddpi: the plain probe is DPI-unaware, so win32u draws it scaled around the output's top
    # left (0,0) and its virtual placement stays (docs/WINDOWS_MONITOR_DPI.md rule 5); the hosted frame is per-monitor
    # aware and keeps its top left (rule 8).
    if [ "$name" = plain ] && [[ ",$WINE_EXPERIMENTAL," == *,waylanddpi,* ]]; then
        ex=$((ex * percent / 100)); ey=$((ey * percent / 100))
    fi
    [ $((x0 > ex ? x0 - ex : ex - x0)) -le "$TOL" ] || { ok=0; why="$why left $x0 (want about $ex)"; }
    [ $((y0 > ey ? y0 - ey : ey - y0)) -le "$TOL" ] || { ok=0; why="$why top $y0 (want about $ey)"; }
    [ $((w > ew ? w - ew : ew - w)) -le $tw ] || { ok=0; why="$why width $w (want about $ew)"; }
    [ $((h > eh ? h - eh : eh - h)) -le $th ] || { ok=0; why="$why height $h (want about $eh)"; }
    if [ "$ok" = 1 ]; then echo "PASS $label ($name): bbox $box"
    else RC=1; echo "FAIL $label ($name): bbox $box;$why"; fi
}
for name in $WINDOWS; do
    [ $name = foot ] && colour=338855 || colour=0000ff
    first=$(bbox start-$name $colour)
    [ "$first" != none ] || { echo "FAIL the $name window is not on the screen at 100%"; RC=1; first="0 0 1 1"; }
    read -r x0 y0 x1 y1 <<<"$first"
    OX0[$name]=$x0; OY0[$name]=$y0; OW[$name]=$((x1 - x0 + 1)); OH[$name]=$((y1 - y0 + 1))
    echo "$name at 100%: bbox $first"
done
if [ -n "$RESNAP" ] && [ "$WITH_FOOT" != 0 ]; then
    touch "$R/resnap.go"; sleep 4
    echo "foot after its own re-snap (the expected sizes stay those above): $(bbox resnap-foot 338855)"
fi
# HANG=1 (KNOWN_BUGS B209 F1): a second probe (red, "hang") stops answering messages before the first change; the
# taskbar must still answer within 1 s after each change, and the plain window is converted as before (the hung one
# is converted once it answers again, at the end).
WINCTL=${WINCTL:-$CTL}
if [ -n "$HANG" ]; then
    (WAYLAND_DISPLAY=wex-shell-0 timeout 900 ./wine "Z:$PROBE" hang >>"$L" 2>&1 &)
    sleep 3
    touch "$WINEPREFIX/drive_c/scale.hang"
    sleep 7   # IsHungAppWindow: no messages for 5 s
fi
tray_check() {   # tray_check LABEL
    [ -n "$HANG" ] || return 0
    local t; t=$(WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$WINCTL" tray 2>/dev/null | tr -d '\r')
    local ms; ms=$(echo "$t" | awk '/answered/ {print $3}')
    if [ -n "$ms" ] && [ "$ms" -lt 1000 ]; then echo "PASS $1: the taskbar answers with a hung program ($t)"
    else RC=1; echo "FAIL $1: the taskbar does not answer with a hung program (${t:-no answer})"; fi
}
for cycle in $(seq 1 "$CYCLES"); do
    WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --scale 1.5
    sleep 2; tray_check "cycle $cycle, 2 s after the change to 150%"
    sleep "$SETTLE"; WAYLAND_DISPLAY=wex-shell-0 wlr-randr > "$OUT/outputs-150-$cycle.txt" 2>&1
    for name in $WINDOWS; do
        [ $name = foot ] && colour=338855 || colour=0000ff
        check "cycle $cycle at 150%" $name "$(bbox c$cycle-150-$name $colour)" 150
    done
    WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --scale 1
    sleep 2; tray_check "cycle $cycle, 2 s after the change back to 100%"
    sleep "$SETTLE"
    for name in $WINDOWS; do
        [ $name = foot ] && colour=338855 || colour=0000ff
        check "cycle $cycle back at 100%" $name "$(bbox c$cycle-100-$name $colour)" 100
    done
done
if [ -n "$HANG" ]; then
    # the hung program answers again: its conversion, put back while it was hung, is made (it ends where the
    # scale now is, 100%: its first size; red, 320x220 window at 900,520 at 100%, clear of the other two at 150%)
    rm -f "$WINEPREFIX/drive_c/scale.hang"; sleep 5
    box=$(bbox hang-end ff0000)
    echo "the hung window after it answers again: $box"
fi
touch "$WINEPREFIX/drive_c/scale.stop"
[ -n "$RESNAP" ] && pkill -9 -f "$R/resnap-client" 2>/dev/null
stop_mine
watch_lines "$OUT/comp.log"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
rm -rf "$R"
[ "$RC" = 0 ] && echo "PASS the windows keep their top left and follow the scale through live scale changes" \
              || echo "FAIL a window moved or kept the wrong size on a live scale change (screenshots in $OUT)"
exit $RC
