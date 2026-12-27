#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-placement-cases.sh: the placement cases around a live scale change that wayland-scale-cycle.sh does not cover
# (docs/WAYLAND_DEFAULT.md, "Restored live scaling"), without a VM. Headless wexcomp with two outputs side by side,
# HEADLESS-1 at 100% and HEADLESS-2 at 150%, explorer /shell with WEX_WAYLAND_NATIVE_WINDOWS=1, a real foot hosted in a
# Wine frame (foot snaps to its cell grid) and a plain Wine window (scale-window-probe.exe, a pure blue client area).
# wex-winctl.exe drives and reports the windows through Win32.
#   CASE=max  (maximize/restore across a scale change, on HEADLESS-1): maximize at 100%; HEADLESS-1 to 150%: the window
#             stays maximized and fills the output's width; restore at 150%: the restored window is at its 100% top
#             left with 1.5 times its 100% size (its device-independent size kept); back to 100%: as at the start. Then
#             the same the other way round: maximize at 150%, back to 100% while maximized, restore at 100%.
#   CASE=shell-kill (OUTPUTS=1): the shell, and programs with the front, are killed: the same wineserver afterwards, and a window
#     in front that takes keys (lib-shell-kill.sh; ROUNDS, default 5, and PROGRAM_ROUNDS, default 3).
#   CASE=fs-monitor: the taskbar when a full-screen window covers another monitor, or the same one in another size (BINT-37).
#     OUTPUTS=1: the display mode changes and the window follows; OUTPUTS=2: the window moves to the other monitor and back.
#   CASE=fs-output: the shell's desktop covers the first output, and a full-screen window (scripts/fs-output.c) the monitor it was
#     made on, then the one it moves to, wherever the pointer is; the desktop also when the shell starts with the pointer on the second.
#   CASE=fullscreen-output (OUTPUTS=2, NATIVE=resnap): the hosted Linux window asks for full screen on a certain output, then on the
#     other one, and gives it up, from the restored and from the maximized window (BINT-125).
#   CASE=unplug-windows STATE=normal|max|full (OUTPUTS=2, needs WEX_LAB_OUTPUT_HOTPLUG=1): a window on HEADLESS-2 whose output goes:
#             it is on the one that is left, at the same place there (or fills it), and stays there when the output returns (BINT-65).
#   CASE=max-monitor (OUTPUTS=2; OUT2POS and OUT2SCALE): the plain window maximized on HEADLESS-2 fills it, in Win32 and on the
#             screen, and a click lands where it is; restored; the same on HEADLESS-1, on HEADLESS-2 again, and full screen (BINT-83).
#             LOGPIXELS=144: the same at a system scale of 150%, where the probe, which is not DPI-aware, has scaled coordinates.
#   CASE=min  (minimize and restore on HEADLESS-1): minimize, restore: as at the start; maximize, minimize, restore: still
#             maximized; restore: as at the start.
#   CASE=dpimove: scripts/dpimove.c under Wine (DM), four awareness variants: completes, and the window is where it was put on monitor 2.
#   CASE=dragback (OUTPUTS=1): the plain window asks for (0,0), is dragged away with a virtual pointer (wex-vpointer, VP) and back to
#             (0,0): both drags must reach Win32; a return to a place the driver once asked for is not an echo to swallow.
#   CASE=grow (RESNAP, foot): a program grows the window by 15x12 px: it must not end at its old size; then moves it by
#             30,20 and grows it by 15x12 in one call: not the old size at the new place (review G1); then by 80x60 px:
#             that size must survive a scale cycle (150% and back).
#   CASE=held (OUTPUTS=1): a mouse button held without a capture (x11-remade-order-probe.c): the window under the mouse is told,
#             not the one where it was pressed (BINT-77). And whether a window that is made layered under the mouse goes below
#             the desktop (BINT-78, a NOTE).
#   In CASE=max every restore and return to 100% must also come back to the size after the first snap (the first
#   restore with no scale change), within 1 px: the intent does not drift by a cell per round (RESNAP review).
#   CASE=move (a move between outputs at different scales): move each window onto HEADLESS-2 (150%): it is on that
#             output only and 1.5 times its HEADLESS-1 size; move it back: its HEADLESS-1 size again.
# Sizes are checked within 15% or 24 px (foot's cells), positions within TOL px (default 10). COMP, W, OUT, PROBE,
# CTL name the compositor, the build, the output directory, the probe and wex-winctl.exe.
# no defaults for the build and compositor under test: a run on another branch's tree proves nothing (BINT-37)
for v in W COMP; do
    [ -n "${!v}" ] || { echo "refusing to run: $v is not set (W: the build under test, COMP: the compositor)"; exit 2; }
done
WINEPREFIX=${WINEPREFIX:-/root/pc-pfx}
OUT=${OUT:-/root/pc-out}
# the helper programs are built from this checkout into TOOLS (lib-lab-tools.sh) unless PROBE, CTL, DM, VP name built ones
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # the script changes directory later
TOOLS=${TOOLS:-$OUT/tools}
CASE=${CASE:-max}
# what a case cannot do without, unless the caller says otherwise
case $CASE in dragback|unplug-last|shell-kill|held) OUTPUTS=${OUTPUTS:-1} ;; esac
case $CASE in unplug*) export WEX_LAB_OUTPUT_HOTPLUG=${WEX_LAB_OUTPUT_HOTPLUG:-1} ;; esac
[ "$CASE" != unplug-cycles ] || COMP_ARGS=${COMP_ARGS:--V}   # it reads the zone counts of the log
NAMES=${NAMES:-plain foot}
# SYSCMD=1: maximize and restore with WM_SYSCOMMAND, as the caption buttons do (a hosted frame's controller negotiates the native size on them), instead of ShowWindow from another process
MAXCMD=max; RESTORECMD=restore; [ "${SYSCMD:-0}" = 1 ] && { MAXCMD=smax; RESTORECMD=srestore; }
SETTLE=${SETTLE:-10}
TOL=${TOL:-10}
FOOT_TITLE="Wex real native client"; PLAIN_TITLE="scale probe"
mkdir -p "$OUT"; rm -f "$OUT"/*.png
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
R=$(mktemp -d /tmp/wex-pc-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=${OUTPUTS:-2} WEX_SHELL_SOCKET=wex-shell-0
unset DISPLAY
need_tools gcc make x86_64-w64-mingw32-gcc wayland-scanner wlr-randr grim foot python3
[ "${NATIVE:-foot}" != resnap ] || [ -r /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml ] ||
    { echo "refusing to run: NATIVE=resnap needs wayland-protocols"; exit 2; }
python3 -c 'import PIL' 2>/dev/null || { echo "refusing to run: python3 has no PIL (python3-pil)"; exit 2; }
[ -n "$PROBE" ] || { build_pe scale-window-probe -mwindows; PROBE=$TOOLS/scale-window-probe.exe; }
[ -n "$CTL" ] || { build_pe wex-winctl; CTL=$TOOLS/wex-winctl.exe; }
case $CASE in
dpimove) [ -n "$DM" ] || { build_pe dpimove -mwindows; DM=$TOOLS/dpimove.exe; } ;;
dragback|fstaskbar|shell-kill|fs-output|held|max-monitor) [ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; } ;;
unplug-cycles) [ -n "$ZONE_CLIENT" ] || { build_wexcomp_client zone-cycles-client; ZONE_CLIENT=$TOOLS/zone-cycles-client; } ;;
unplug-last) [ -n "$ZONE_ORPHAN_CLIENT" ] || { build_wexcomp_client zone-orphan-client; ZONE_ORPHAN_CLIENT=$TOOLS/zone-orphan-client; } ;;
esac
case $CASE in
fs-table|fs-monitor|alttab|alttab-real|desk-click|fstaskbar|shell-kill) build_pe fs-twowin -mconsole; TWOWIN=$TOOLS/fs-twowin.exe ;;
esac
[ "$CASE" != fs-output ] || build_pe fs-output -mwindows
[ "$CASE" != held ] || { x86_64-w64-mingw32-gcc -o "$TOOLS/order.exe" "$SELF_DIR/../x11-remade-order-probe.c" -luser32 -lgdi32 || exit 2; }
case $CASE in alttab-real|shell-kill) build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon ;; esac
export WINEPREFIX   # the compositor has it too, so that stop_mine finds one left behind
. "$SELF_DIR/lib-stop-mine.sh"; stop_mine; sleep 1
mkdir -p "$R/cfg"
cat > "$R/cfg/rc.xml" <<'EOF'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <placement><policy>center</policy></placement>
  <keyboard>
    <!-- as the shipped config does (wayland-session.sh): one inert binding, so labwc's default keybinds are not loaded at all,
         Alt+Tab's among them; wexshell's alttab.c owns Alt+Tab (ADMIN_GUIDE) -->
    <keybind key="A-Tab"><action name="None"/></keybind>
  </keyboard>
</labwc_config>
EOF
"$COMP" ${COMP_ARGS:-} -C "$R/cfg" > "$OUT/comp.log" 2>&1 &
CPID=$!
trap 'kill $CPID 2>/dev/null' EXIT   # a timeout or an error exit must not leave the compositor holding the lab socket
for i in $(seq 1 60); do [ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ] && break; sleep 0.2; done
[ -S "$R/wex-shell-0" ] || { echo "compositor socket missing"; head "$OUT/comp.log"; kill $CPID; exit 1; }
randr() { WAYLAND_DISPLAY=wex-shell-0 wlr-randr "$@"; }
randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 >/dev/null 2>&1
[ "${OUTPUTS:-2}" = 1 ] || randr --output HEADLESS-2 --custom-mode 1280x800 --pos ${OUT2POS:-1280,0} --scale ${OUT2SCALE:-1.5} >/dev/null 2>&1
randr > "$OUT/outputs.txt" 2>&1
export WINEPREFIX=${WINEPREFIX:-/root/pc-pfx} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=${WINEDEBUG:--all}
L=$OUT/wine.log; rm -f "$L"
cd "$W"
if [ ! -d "$WINEPREFIX/drive_c" ]; then
    # a run that ends in here must not leave a prefix that the next one takes for finished; one that was there keeps the rest
    MADE=$WINEPREFIX; [ ! -e "$WINEPREFIX" ] || MADE=$WINEPREFIX/drive_c
    trap 'kill $CPID 2>/dev/null; ./server/wineserver -k; timeout 30 ./server/wineserver -w; rm -rf "${MADE:?}"' EXIT
    WAYLAND_DISPLAY=wex-shell-0 lab_step boot ./wine wineboot -i
    WAYLAND_DISPLAY=wex-shell-0 lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
    timeout 30 ./server/wineserver -w
    trap 'kill $CPID 2>/dev/null' EXIT
fi
if [ -n "$LOGPIXELS" ]; then
    # in a prefix that was there, too (the harness has one for all cases); the scale holds from the next start of its server
    timeout 60 ./server/wineserver -w
    [ -z "$LOGPIXELS" ] || WAYLAND_DISPLAY=wex-shell-0 lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $LOGPIXELS /f
    timeout 30 ./server/wineserver -w
fi
rm -f "$WINEPREFIX/drive_c/scale.stop"
# the pointer on output 1 or 2 (1280x800 at 100 % beside 1280x800 at 150 %: a layout of 2133x800)
pointer_on() { WAYLAND_DISPLAY=wex-shell-0 "$VP" 2133 800 move $(( $1 == 1 ? 400 : 1700 )) 300 sleep 300 >/dev/null 2>&1; }
[ "$CASE" != fs-output ] || pointer_on 2
(WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1 timeout 900 ./wine explorer.exe /shell >>"$L" 2>&1 &)
sleep 15
(WAYLAND_DISPLAY=wex-shell-0 timeout 900 ./wine "Z:$PROBE" >>"$L" 2>&1 &)
sleep 3
# NATIVE=resnap (BINT-3 cases): scripts/wayland-resnap-client.c instead of foot, same title and colour; RESNAP_SNAP and
# RESNAP_NOACK pass through (a client that rounds every size, one that stops answering), its configures in foot.log
if [ "${NATIVE:-foot}" = resnap ]; then
    P=$R/proto; mkdir -p "$P"
    for x in stable/xdg-shell/xdg-shell unstable/xdg-decoration/xdg-decoration-unstable-v1; do
        n=$(basename $x); n=${n%-unstable-v1}
        wayland-scanner client-header /usr/share/wayland-protocols/$x.xml "$P/$n-client.h"
        wayland-scanner private-code /usr/share/wayland-protocols/$x.xml "$P/$n-code.c"
    done
    [ "$CASE" = fullscreen-early ] && touch "$R/fs"   # the client asks for full screen before its first commit
    [ "$CASE" = min-born ] && touch "$R/mn"           # the client asks to be minimized before its first commit
    [ "$CASE" = maximized-early ] && touch "$R/mx"    # the client asks to be maximized before its first commit
    gcc -I"$P" -o "$R/resnap-client" "$SELF_DIR/../wayland-resnap-client.c" "$P/xdg-shell-code.c" "$P/xdg-decoration-code.c" \
        -lwayland-client || { echo "FAIL the resnap client does not build"; exit 1; }
    (WAYLAND_DISPLAY=wayland-0 RESNAP_TITLE="$FOOT_TITLE" RESNAP_FSFILE="$R/fs" RESNAP_MAXFILE="$R/mx" RESNAP_MINFILE="$R/mn" RESNAP_TOGGLEFILE="$R/tg" "$R/resnap-client" "$R/never" 240 169 >"$OUT/foot.log" 2>&1 &)
else
    (WAYLAND_DISPLAY=wayland-0 GDK_BACKEND=wayland foot --title="$FOOT_TITLE" --app-id=wex-real -w240x180 \
        -o colors.background=338855 /usr/bin/sleep 1500 >"$OUT/foot.log" 2>&1 &)
fi
sleep 8
ctl() { WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$CTL" "$@" 2>>"$OUT/ctl.err" | tr -d '\r'; }
ctl monitors > "$OUT/monitors.txt"
echo "outputs (Win32):"; sed 's/^/  /' "$OUT/monitors.txt"

bbox() {   # bbox NAME HEXCOLOUR OUTPUT: a screenshot of one output, then the bounding box (x0 y0 x1 y1) of that colour
    WAYLAND_DISPLAY=wex-shell-0 grim -o "$3" "$OUT/$1.png"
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
near() { local d=$(( $1 > $2 ? $1 - $2 : $2 - $1 )); [ $d -le $3 ]; }
sizetol() { local t=$(( $1 * 15 / 100 )); [ $t -lt 24 ] && t=24; echo $t; }
check() {   # check LABEL NAME "x0 y0 x1 y1" PERCENT [anywhere]: top left kept (unless anywhere); size PERCENT of the start
    local label=$1 name=$2 box=$3 percent=$4 x0 y0 x1 y1 w h ew eh ok=1 why=""
    if [ "$box" = none ]; then RC=1; echo "FAIL $label ($name): not on the output"; return; fi
    read -r x0 y0 x1 y1 <<<"$box"
    w=$((x1 - x0 + 1)); h=$((y1 - y0 + 1))
    ew=$((OW[$name] * percent / 100)); eh=$((OH[$name] * percent / 100))
    local ex=${OX0[$name]} ey=${OY0[$name]}
    # WINE_EXPERIMENTAL=waylanddpi: the plain probe is DPI-unaware; on HEADLESS-1 (top left (0,0)) win32u draws it
    # scaled around the output's top left and its virtual placement stays (docs/WINDOWS_MONITOR_DPI.md rule 5)
    if [ "$name" = plain ] && [[ ",$WINE_EXPERIMENTAL," == *,waylanddpi,* ]]; then
        ex=$((ex * percent / 100)); ey=$((ey * percent / 100))
    fi
    if [ "$5" != anywhere ]; then
        near $x0 $ex $TOL || { ok=0; why="$why left $x0 (want about $ex)"; }
        near $y0 $ey $TOL || { ok=0; why="$why top $y0 (want about $ey)"; }
    fi
    near $w $ew $(sizetol $ew) || { ok=0; why="$why width $w (want about $ew)"; }
    near $h $eh $(sizetol $eh) || { ok=0; why="$why height $h (want about $eh)"; }
    if [ $ok = 1 ]; then echo "PASS $label ($name): bbox $box"; else RC=1; echo "FAIL $label ($name): bbox $box;$why"; fi
}
check_max() {   # check_max LABEL NAME "x0 y0 x1 y1" OUTPUT_WIDTH: maximized, and its client area spans the output
    local label=$1 name=$2 box=$3 ow=$4 x0 y0 x1 y1 state
    state=$(ctl "$(title $name)" state | awk '{print $NF}')
    if [ "$box" = none ]; then RC=1; echo "FAIL $label ($name): not on the output"; return; fi
    read -r x0 y0 x1 y1 <<<"$box"
    if [ "$state" = max ] && [ $((x1 - x0 + 1)) -ge $((ow * 95 / 100)) ]; then echo "PASS $label ($name): maximized, bbox $box"
    else RC=1; echo "FAIL $label ($name): state $state, bbox $box (want maximized, about $ow px wide)"; fi
}
same_size() {   # same_size LABEL NAME "x0 y0 x1 y1": the size after the first snap (R0W x R0H), within 1 px
    local label=$1 name=$2 box=$3 x0 y0 x1 y1 w h
    [ "$box" = none ] && return
    read -r x0 y0 x1 y1 <<<"$box"
    w=$((x1 - x0 + 1)); h=$((y1 - y0 + 1))
    if near $w $R0W 1 && near $h $R0H 1; then echo "PASS $label ($name): the size after the first snap, $w x $h"
    else RC=1; echo "FAIL $label ($name): $w x $h, not the size after the first snap $R0W x $R0H (the intent drifted)"; fi
}
title() { [ $1 = foot ] && echo "$FOOT_TITLE" || echo "$PLAIN_TITLE"; }
colour() { [ $1 = foot ] && echo 338855 || echo 0000ff; }
for name in $NAMES; do
    first=$(bbox start-$name $(colour $name) HEADLESS-1)
    # fs-output starts the session with the pointer on output 2, where the native window then opens; it takes no part in the case
    [ "$first" != none ] || [ "$CASE" = min-born ] || [ "$CASE" = fs-output ] || { echo "FAIL the $name window is not on HEADLESS-1 at the start"; RC=1; first="0 0 1 1"; }
    read -r x0 y0 x1 y1 <<<"$first"
    OX0[$name]=$x0; OY0[$name]=$y0; OW[$name]=$((x1 - x0 + 1)); OH[$name]=$((y1 - y0 + 1))
    echo "$name at the start: bbox $first; $(ctl "$(title $name)" state)"
done

# fs-twowin answers in the file that asks, so it takes its own answer for the next question and writes it again: the
# file is gone for moments. Read until there is a number.
cnt() { local i v; for i in $(seq 1 100); do v=$(tr -d '\r\n' < "$1/stats" 2>/dev/null); [ -n "$v" ] && break; sleep 0.05; done; echo "$v"; }
if [ "$CASE" = shell-kill ]; then
    . "$SELF_DIR/lib-shell-kill.sh"
    sk_wine() { WAYLAND_DISPLAY=wayland-0 ./wine "$@"; }
    sk_shell() { (WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1 timeout 900 ./wine explorer.exe /shell >>"$L" 2>&1 &); }
    sk_key() { WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" d30 u30 s300; }
    sk_click() { WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move 800 450 sleep 200 down sleep 100 up sleep 300 >/dev/null; }
    shell_kill_rounds "${ROUNDS:-5}" "${PROGRAM_ROUNDS:-3}" || RC=1
elif [ "$CASE" = max ]; then
    for name in $NAMES; do
        c=$(colour $name); t=$(title $name)
        # control: maximize and restore with no scale change
        ctl "$t" $MAXCMD >/dev/null; sleep 3
        check_max "maximized (no scale change)" $name "$(bbox $name-max0 $c HEADLESS-1)" 1280
        ctl "$t" $RESTORECMD >/dev/null; sleep 3
        check "restored (no scale change)" $name "$(bbox $name-res0 $c HEADLESS-1)" 100
        # RESNAP (review, finding 2): the size after the first snap is the size every later restore and conversion back
        # to 100% must come back to, exactly (a restore asking for the snapped size again lost a cell per round)
        read -r x0 y0 x1 y1 <<<"$(bbox $name-res0 $c HEADLESS-1)"
        R0W=$((x1 - x0 + 1)); R0H=$((y1 - y0 + 1))
        echo "  $name: $(ctl "$t" state)"
        [ "$CONTROL_ONLY" = 1 ] && continue
        # maximized at 100%, scale to 150% while maximized, restore at 150%, back to 100%
        ctl "$t" $MAXCMD >/dev/null; sleep 3
        check_max "maximized at 100%" $name "$(bbox $name-max100 $c HEADLESS-1)" 1280
        randr --output HEADLESS-1 --scale 1.5; sleep "$SETTLE"
        check_max "still maximized at 150%" $name "$(bbox $name-max150 $c HEADLESS-1)" 1280
        ctl "$t" $RESTORECMD >/dev/null; sleep "$SETTLE"
        check "restored at 150%" $name "$(bbox $name-res150 $c HEADLESS-1)" 150
        randr --output HEADLESS-1 --scale 1; sleep "$SETTLE"
        check "back at 100%" $name "$(bbox $name-res100 $c HEADLESS-1)" 100
        same_size "back at 100%" $name "$(bbox $name-res100 $c HEADLESS-1)"
        # the other way round: maximized at 150%, back to 100% while maximized, restore at 100%
        randr --output HEADLESS-1 --scale 1.5; sleep "$SETTLE"
        ctl "$t" $MAXCMD >/dev/null; sleep 3
        check_max "maximized at 150%" $name "$(bbox $name-max150b $c HEADLESS-1)" 1280
        randr --output HEADLESS-1 --scale 1; sleep "$SETTLE"
        check_max "still maximized at 100%" $name "$(bbox $name-max100b $c HEADLESS-1)" 1280
        ctl "$t" $RESTORECMD >/dev/null; sleep "$SETTLE"
        check "restored at 100%" $name "$(bbox $name-res100b $c HEADLESS-1)" 100
        same_size "restored at 100%" $name "$(bbox $name-res100b $c HEADLESS-1)"
        echo "  $name: $(ctl "$t" state)"
    done
elif [ "$CASE" = min ]; then
    for name in $NAMES; do
        c=$(colour $name); t=$(title $name)
        ctl "$t" min >/dev/null; sleep 4
        echo "  $name minimized: $(ctl "$t" state)"
        ctl "$t" restore >/dev/null; sleep 4
        check "restored from minimized" $name "$(bbox $name-minres $c HEADLESS-1)" 100
        ctl "$t" $MAXCMD >/dev/null; sleep 3
        check_max "maximized" $name "$(bbox $name-minmax $c HEADLESS-1)" 1280
        ctl "$t" min >/dev/null; sleep 4
        echo "  $name minimized from maximized: $(ctl "$t" state)"
        ctl "$t" restore >/dev/null; sleep 4
        check_max "restored from minimized, maximized again" $name "$(bbox $name-minmax2 $c HEADLESS-1)" 1280
        ctl "$t" $RESTORECMD >/dev/null; sleep 4
        check "restored" $name "$(bbox $name-minres2 $c HEADLESS-1)" 100
        echo "  $name: $(ctl "$t" state)"
    done
elif [ "$CASE" = grow ]; then
    # RESNAP (D6 follow-up 3): a program grows the hosted window a little (within one snap of its size): the frame must
    # end at the request or the native's answer to it, never at the old size (R2's stale guard, untagged geometry);
    # then a resize beyond one snap becomes the intent, and a scale cycle keeps it (R1).
    for name in $NAMES; do
        c=$(colour $name); t=$(title $name)
        ctl "$t" grow 15 12 >/dev/null; sleep 4
        box=$(bbox $name-grow $c HEADLESS-1); read -r x0 y0 x1 y1 <<<"$box"
        w=$((x1 - x0 + 1)); h=$((y1 - y0 + 1))
        read -r _ _ _ _ _ _ cl ct cr cb st <<<"$(ctl "$t" state)"
        cw=$((cr - cl)); ch=$((cb - ct))
        if [ "$box" = none ]; then RC=1; echo "FAIL small grow ($name): not on the output"
        elif [ $w -le ${OW[$name]} ] && [ $h -le ${OH[$name]} ]; then
            RC=1; echo "FAIL small grow ($name): bbox $box, $w x $h is the old size ${OW[$name]} x ${OH[$name]} (a stale answer taken)"
        elif ! near $cw $w 2 || ! near $ch $h 2; then
            RC=1; echo "FAIL small grow ($name): the frame's client $cw x $ch does not follow the native's $w x $h"
        else echo "PASS small grow ($name): $w x $h (from ${OW[$name]} x ${OH[$name]}), the frame's client $cw x $ch"; fi
        # review G1: a move and a small grow in one SetWindowPos; the native's old size reported at the new place is
        # stale too, and must not snap the frame back
        pw=$w; ph=$h
        read -r _ wl wt _ <<<"$(ctl "$t" state)"
        ctl "$t" place $((wl + 30)) $((wt + 20)) 15 12 >/dev/null; sleep 4
        box=$(bbox $name-place $c HEADLESS-1); read -r x0 y0 x1 y1 <<<"$box"
        w=$((x1 - x0 + 1)); h=$((y1 - y0 + 1))
        read -r _ _ _ _ _ _ cl ct cr cb st <<<"$(ctl "$t" state)"
        cw=$((cr - cl)); ch=$((cb - ct))
        if [ "$box" = none ]; then RC=1; echo "FAIL move and grow ($name): not on the output"
        elif [ $w -le $pw ] && [ $h -le $ph ]; then
            RC=1; echo "FAIL move and grow ($name): bbox $box, $w x $h is the old size $pw x $ph (a stale answer at the new place)"
        elif ! near $cw $w 2 || ! near $ch $h 2; then
            RC=1; echo "FAIL move and grow ($name): the frame's client $cw x $ch does not follow the native's $w x $h"
        elif ! near $x0 $((OX0[$name] + 30)) $TOL || ! near $y0 $((OY0[$name] + 20)) $TOL; then
            RC=1; echo "FAIL move and grow ($name): bbox $box, not at the new place"
        else echo "PASS move and grow ($name): $w x $h at $x0,$y0 (from $pw x $ph)"; fi
        ctl "$t" grow 80 60 >/dev/null; sleep 4
        box=$(bbox $name-grow2 $c HEADLESS-1); read -r x0 y0 x1 y1 <<<"$box"
        OW[$name]=$((x1 - x0 + 1)); OH[$name]=$((y1 - y0 + 1)); OX0[$name]=$x0; OY0[$name]=$y0
        echo "  $name after a resize beyond one snap: bbox $box"
        randr --output HEADLESS-1 --scale 1.5; sleep "$SETTLE"
        check "the resized size at 150%" $name "$(bbox $name-grow150 $c HEADLESS-1)" 150
        randr --output HEADLESS-1 --scale 1; sleep "$SETTLE"
        check "the resized size back at 100%" $name "$(bbox $name-grow100 $c HEADLESS-1)" 100
        echo "  $name: $(ctl "$t" state)"
    done
elif [ "$CASE" = move ]; then
    read -r ml mt mr mb < <(awk '$1 != 0 || $2 != 0' "$OUT/monitors.txt" | head -1)
    [ -n "$ml" ] || { echo "FAIL Win32 sees one monitor only"; RC=1; }
    for name in $NAMES; do
        [ -n "$ml" ] || break
        c=$(colour $name); t=$(title $name)
        read -r _ wl wt _ <<<"$(ctl "$t" state)"
        ctl "$t" move $((ml + ${MOVEOFF:-60})) $((mt + ${MOVEOFF:-60})) >/dev/null; sleep "$SETTLE"
        echo "  $name on HEADLESS-2: $(ctl "$t" state)"
        on1=$(bbox $name-moved-1 $c HEADLESS-1)
        [ "$on1" = none ] && echo "PASS moved ($name): no longer on HEADLESS-1" || { RC=1; echo "FAIL moved ($name): still on HEADLESS-1 at $on1"; }
        # B263: the place too, not "anywhere" (per-monitor DPI off): the window asked for (60,60) in the output, so its colour
        # starts where it did in the window at the start (OX0 - wl, the frame's border, which is not scaled), within PTOL px
        if [[ ",$WINE_EXPERIMENTAL," == *,waylanddpi,* ]]; then pos=anywhere; else
            pos=place; sx=${OX0[$name]}; sy=${OY0[$name]}
            OX0[$name]=$((${MOVEOFF:-60} + sx - wl)); OY0[$name]=$((${MOVEOFF:-60} + sy - wt))
        fi
        TOL=${PTOL:-3} check "on HEADLESS-2 (150%)" $name "$(bbox $name-moved-2 $c HEADLESS-2)" 150 $pos
        [ $pos = place ] && { OX0[$name]=$sx; OY0[$name]=$sy; }
        ctl "$t" move $wl $wt >/dev/null; sleep "$SETTLE"
        echo "  $name back: $(ctl "$t" state)"
        check "back on HEADLESS-1 (100%)" $name "$(bbox $name-back $c HEADLESS-1)" 100
        on2=$(bbox $name-back-2 $c HEADLESS-2)
        [ "$on2" = none ] && echo "PASS back ($name): no longer on HEADLESS-2" || { RC=1; echo "FAIL back ($name): still on HEADLESS-2 at $on2"; }
    done
    # B263: a native reported at its own place needs no layout transaction timeout (a place on the wrong output was refused,
    # and the layout waited for its 2 s timeout, twice)
    to=$(grep -c "layout transaction timed out" "$OUT/comp.log" 2>/dev/null)
    if [ "${to:-0}" = 0 ]; then echo "PASS the moves took no layout timeout"; else RC=1; echo "FAIL the moves took $to layout timeouts"; fi
    if [ -n "${STRADDLE:-}" ]; then
        for name in $NAMES; do
            c=$(colour $name); t=$(title $name)
            # B263 (review D2): a frame across the two outputs. Its geometry is mapped from one output (the one its top left
            # is on), so the frame must keep the place it was asked for and follow the native's size: left and top within
            # PTOL px, and the client between its start size and 1.5 times it, never a mixture of two outputs' scales
            sx=$((ml - ${STRADDLE})); sy=$((mt + 60))
            ctl "$t" move $sx $sy >/dev/null; sleep "$SETTLE"
            read -r _ wl2 wt2 _ _ _ cl ct cr cb _ <<<"$(ctl "$t" state)"
            cw=$((cr - cl)); ch=$((cb - ct))
            if near $wl2 $sx ${PTOL:-3} && near $wt2 $sy ${PTOL:-3} && [ $cw -ge $((OW[$name] - 2)) ] && [ $cw -le $((OW[$name] * 3 / 2 + 2)) ]
            then echo "PASS straddle ($name): at $wl2,$wt2, client $cw x $ch"
            else RC=1; echo "FAIL straddle ($name): asked for $sx,$sy, at $wl2,$wt2, client $cw x $ch (start width ${OW[$name]})"; fi
        done
    fi
elif [ "$CASE" = dpimove ]; then
    # scripts/dpimove.c under Wine (DM names the built exe): a window moved across, straddling and maximized between the two
    # outputs, every step logged. Checked for each awareness variant: the run completes (a window that thrashes between two
    # scales never does: it was 14,000 position messages), and the window is where it was asked to be on the second monitor
    # (top left kept, the size is B209: Windows scales it, the driver does not report a per-monitor DPI, so no WM_DPICHANGED).
    read -r ml mt mr mb < <(awk '$1 != 0 || $2 != 0' "$OUT/monitors.txt" | head -1)
    [ -n "$ml" ] || { echo "FAIL Win32 sees one monitor only"; RC=1; }
    for v in "pmv2 1" "pmv2 0" "system 0" "unaware 0"; do
        [ -n "$ml" ] || break
        set -- $v
        log="$OUT/dm-$1-$2.log"
        rm -f "$WINEPREFIX/drive_c/dm-$1-$2.log"
        WAYLAND_DISPLAY=wex-shell-0 timeout 60 ./wine "Z:$DM" $1 $2 "C:\dm-$1-$2.log" >>"$L" 2>&1
        cp "$WINEPREFIX/drive_c/dm-$1-$2.log" "$log" 2>/dev/null
        lines=$(wc -l < "$log" 2>/dev/null || echo 0)
        if grep -q DONE "$log" 2>/dev/null && [ "$lines" -lt 400 ]; then echo "PASS dpimove $1 apply $2: completed, $lines log lines"
        else RC=1; echo "FAIL dpimove $1 apply $2: did not complete cleanly ($lines log lines, $(grep -c DONE "$log" 2>/dev/null) end)"; fi
        read -r wl wt < <(grep "to monitor 2, NOSIZE" "$log" | sed -E 's/.*win \(([0-9-]+),([0-9-]+)\)-.*/\1 \2/' | head -1)
        if [ -n "$wl" ] && near "$wl" $((ml + 100)) $TOL && near "$wt" 100 $TOL; then echo "PASS dpimove $1 apply $2: on monitor 2 at ($wl,$wt)"
        else RC=1; echo "FAIL dpimove $1 apply $2: asked for ($((ml + 100)),100) on monitor 2, got (${wl:-none},${wt:-none})"; fi
    done
elif [ "$CASE" = held ]; then
    vp() { WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 "$@" >> "$OUT/pointer.log" 2>&1; }
    press() { # LABEL X0 Y0 X1 Y1 EXPECTED [KNOWN FAULT]: as in x11-remade-order.sh
        local n=$(wc -l < "$log") got
        vp move $2 $3 sleep 400 down sleep 400 move $4 $5 sleep 400 up sleep 400
        got=$(tr -d '\r' < "$log" | tail -n +$((n + 1)) | sed -n '/^down/,/^up/p' | uniq | tr '\n' ' ' | sed 's/^\(down \([a-z]*\)\) move \2 /\1 /')
        if [ "$got" = "$6 " ]; then echo "PASS $1 ($got)"
        elif [ "$got" = "$7 " ]; then echo "NOTE $1: $got, expected $6: the known fault BINT-79"
        else RC=1; echo "FAIL $1: $got, expected $6"; fi
    }
    for n in one two; do
        log=$OUT/held-$n.txt; : > "$log"; what="held without a capture, windows of $n"
        for part in $([ $n = one ] && echo all || echo back front); do
            c=$(grep -c "^ready" "$log")
            (WAYLAND_DISPLAY=wex-shell-0 timeout 60 ./wine "$TOOLS/order.exe" held ${part#all} >> "$log" 2>>"$L"; echo gone >> "$log") &
            for i in $(seq 100); do [ $(grep -c "^ready" "$log") -gt $c ] && break; sleep 0.2; done
        done
        press "$what: from the window below to the one above" 330 220 440 280 "down back move front up front"
        press "$what: from the window above to the one below" 440 280 330 220 "down front move back up back" "down front up front"
        for i in $(seq 150); do grep -q "^gone" "$log" && break; sleep 0.2; done; sleep 3
    done
    # the thread sleeps while the mouse goes on to its other window and stops there: the last move is not lost
    log=$OUT/slow.txt; : > "$log"
    (WAYLAND_DISPLAY=wex-shell-0 timeout 60 ./wine "$TOOLS/order.exe" slow >> "$log" 2>>"$L"; echo gone >> "$log") &
    for i in $(seq 100); do grep -q "^ready" "$log" && break; sleep 0.2; done
    vp move 330 220 sleep 400 down sleep 150 move 340 230 sleep 100 move 440 280 sleep 3000 up & vpid=$!
    sleep 2.5; got=$(tr -d '\r' < "$log" | tail -1); wait $vpid
    if [ "$got" = "move front" ]; then echo "PASS the last move while the program slept"; else RC=1; echo "FAIL the last move while the program slept: $got, expected move front"; fi
    for i in $(seq 150); do grep -q "^gone" "$log" && break; sleep 0.2; done; sleep 3
    log=$OUT/order.txt
    vp move 600 350 sleep 60000 & vpid=$!
    WAYLAND_DISPLAY=wex-shell-0 timeout 120 ./wine "$TOOLS/order.exe" order 40 > "$log" 2>>"$L"; kill $vpid 2>/dev/null
    echo "NOTE BINT-78: of 40 windows made layered under the mouse, below the desktop: $(tr -d '\r' < "$log" | sed -n 's/^after //p') (before: $(tr -d '\r' < "$log" | sed -n 's/^before //p'))"
elif [ "$CASE" = dragback ]; then
    # The plain window asked to be at (0,0), dragged away with the pointer (the compositor's own moves), then dragged back to
    # (0,0): both drags must reach Win32. The driver does not convert a position that is the echo of one of its own requests;
    # a return to the place it once asked for is a move like any other and must not be swallowed (wayland_zones.c item_position).
    # VP names wex-vpointer. Run with OUTPUTS=1.
    t=$(title plain)
    drag() {   # drag FROMX FROMY TOX TOY: press on the caption, three steps, release
        WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move $1 $2 down sleep 150 \
            move $(( ($1 * 2 + $3) / 3 )) $(( ($2 * 2 + $4) / 3 )) sleep 150 \
            move $(( ($1 + $3 * 2) / 3 )) $(( ($2 + $4 * 2) / 3 )) sleep 150 \
            move $3 $4 sleep 250 up sleep 300 > "$OUT/pointer.log" 2>&1
    }
    ctl "$t" move 0 0 >/dev/null; sleep "$SETTLE"
    read -r _ x0 y0 _ <<<"$(ctl "$t" state)"
    echo "  plain asked for (0,0): $(ctl "$t" state)"
    near "${x0:-99999}" 0 $TOL && near "${y0:-99999}" 0 $TOL || { RC=1; echo "FAIL the window is not at (0,0) to start with: ($x0,$y0)"; }
    drag 160 14 660 514; sleep "$SETTLE"
    read -r _ x1 y1 _ <<<"$(ctl "$t" state)"
    echo "  plain after the drag away: $(ctl "$t" state)"
    if near "${x1:-99999}" 500 $TOL && near "${y1:-99999}" 500 $TOL; then echo "PASS the drag away reached Win32: ($x1,$y1)"
    else RC=1; echo "FAIL the drag away (by 500,500) did not reach Win32: ($x1,$y1)"; fi
    drag 660 514 160 14; sleep "$SETTLE"
    read -r _ x2 y2 _ <<<"$(ctl "$t" state)"
    echo "  plain after the drag back: $(ctl "$t" state)"
    if near "${x2:-99999}" 0 $TOL && near "${y2:-99999}" 0 $TOL; then echo "PASS the drag back to (0,0) reached Win32: ($x2,$y2)"
    else RC=1; echo "FAIL the drag back to (0,0) was swallowed: Win32 keeps ($x2,$y2)"; fi
elif [ "$CASE" = fullscreen-early ]; then
    # BINT-24: a native that asks for full screen before it has a frame (foot --fullscreen): the request is its own view's
    # until the shell hosts it, then the state is handed to the frame. Needs NATIVE=resnap. It covers the monitor once hosted,
    # and leaves to a window of its own when the client gives it up (rm $R/fs), without a layout transaction timeout.
    FSETTLE=${FSETTLE:-6}
    for name in $NAMES; do
        [ $name = foot ] || continue
        t=$(title $name)
        for i in $(seq 40); do [ "$(ctl "$t" state)" != none ] && break; sleep 0.5; done
        sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name started in full screen: $st"
        set -- $st
        if [ "$2 $3 $4 $5" = "0 0 1280 800" ]; then echo "PASS full screen from the start covers the monitor: $2 $3 $4 $5"
        else RC=1; echo "FAIL full screen from the start is $2 $3 $4 $5, the monitor is 0 0 1280 800"; fi
        rm -f "$R/fs"; sleep ${FSLEAVE:-$FSETTLE}
        st=$(ctl "$t" state); echo "  $name left full screen: $st"
        set -- $st
        if [ "$2 $3 $4 $5" != "0 0 1280 800" ]; then echo "PASS left full screen: $2 $3 $4 $5"
        else RC=1; echo "FAIL still full screen after the client gave it up: $2 $3 $4 $5"; fi
        n=$(grep -c "layout transaction timed out" "$OUT/comp.log")
        if [ $n = 0 ]; then echo "PASS no layout transaction timed out"; else RC=1; echo "FAIL $n layout transaction timeouts"; fi
    done
elif [ "$CASE" = min-born ]; then
    # BINT-34: a native that asks to be minimized before its first commit (xdg_toplevel.set_minimized, a program started
    # minimized) is hosted, minimized (a taskbar button exists), without taking the foreground, and restores to a window of
    # its own size on screen. Before this it came up visible and active (view_impl_map focuses, focusing restores).
    # Needs NATIVE=resnap.
    FSETTLE=${FSETTLE:-6}
    for name in $NAMES; do
        [ $name = foot ] || continue
        t=$(title $name)
        for i in $(seq 40); do [ "$(ctl "$t" state)" != none ] && break; sleep 0.5; done
        sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name started minimized: $st"
        set -- $st
        if [ "$2" = none ] || [ "$1" = none ]; then RC=1; echo "FAIL no host window for the minimized native (state: $st)"
        elif [ "${st##* }" = min ]; then echo "PASS the native is hosted and iconic from the start"
        else RC=1; echo "FAIL the native is not minimized from the start: $st"; fi
        fg=$(ctl tray-z)
        case "$fg" in *"$t"*) RC=1; echo "FAIL the minimized native took the foreground: $fg";; *) echo "PASS the minimized native did not take the foreground: $fg";; esac
        ctl "$t" restore >/dev/null; sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name restored: $st"
        set -- $st
        if [ "${st##* }" = normal ] && [ $(( $4 - $2 )) -ge 200 ] && [ $(( $4 - $2 )) -le 300 ] && [ "$2" -ge 0 ] && [ "$3" -ge 0 ]; then echo "PASS restored to a window of its own size on screen: $2 $3 $4 $5"
        else RC=1; echo "FAIL restored to $st (a window of about 240 wide on screen)"; fi
        n=$(grep -c "layout transaction timed out" "$OUT/comp.log")
        if [ $n = 0 ]; then echo "PASS no layout transaction timed out"; else RC=1; echo "FAIL $n layout transaction timeouts"; fi
    done
elif [ "$CASE" = min-client ]; then
    # BINT-34 review: a native that is mapped and active minimizes itself later (its own button, set_minimized): the host is
    # minimized, and the foreground passes to another window (SW_MINIMIZE, not SW_SHOWMINNOACTIVE, which would leave the
    # activation on the iconic window). Needs NATIVE=resnap.
    FSETTLE=${FSETTLE:-6}
    for name in $NAMES; do
        [ $name = foot ] || continue
        t=$(title $name)
        sleep $FSETTLE
        ctl "$t" activate >/dev/null; sleep 2
        echo "  foreground before: $(ctl tray-z)"
        touch "$R/mn"; sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name after its own minimize: $st"
        if [ "${st##* }" = min ]; then echo "PASS the client's own minimize minimized the host"
        else RC=1; echo "FAIL the host is not minimized: $st"; fi
        fg=$(ctl tray-z); echo "  foreground after: $fg"
        case "$fg" in *"$t"*) RC=1; echo "FAIL the iconic window is still the foreground";; *) echo "PASS the foreground passed to another window: $fg";; esac
    done
elif [ "$CASE" = maximized-early ]; then
    # A native that asks to be maximized before it has a frame (a program started maximized): it is hosted and maximized (a
    # taskbar button and a frame exist), covers the monitor's work area, and leaves to a window of its own (the default
    # rectangle of a window with no position: a cascade position and 3/4 of the work area) when the client gives it up
    # (rm $R/mx), without a layout transaction timeout. Needs NATIVE=resnap.
    FSETTLE=${FSETTLE:-6}
    for name in $NAMES; do
        [ $name = foot ] || continue
        t=$(title $name)
        for i in $(seq 40); do [ "$(ctl "$t" state)" != none ] && break; sleep 0.5; done
        sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name started maximized: $st"
        set -- $st
        if [ "$2" = none ] || [ "$1" = none ]; then RC=1; echo "FAIL no host window for the maximized native (state: $st)"
        elif [ "$2" -le 0 ] && [ "$3" -le 0 ] && [ "$4" -ge 1270 ] && [ "$5" -ge 700 ]; then echo "PASS maximized from the start fills the work area: $2 $3 $4 $5"
        else RC=1; echo "FAIL maximized from the start is $2 $3 $4 $5 (the work area is what the taskbar leaves of 0 0 1280 800)"; fi
        rm -f "$R/mx"; sleep ${FSLEAVE:-$FSETTLE}
        st=$(ctl "$t" state); echo "  $name left maximized: $st"
        set -- $st
        if [ $(( $4 - $2 )) -lt 1000 ] && [ $(( $4 - $2 )) -gt 300 ] && [ "$2" -gt 0 ] && [ "$3" -gt 0 ]; then echo "PASS left maximized to a window of its own: $2 $3 $4 $5"
        else RC=1; echo "FAIL still maximized, or at no sensible rectangle, after the client gave it up: $2 $3 $4 $5"; fi
        # S1 (review): the born flag does not outlive the hand-over. Moved, then maximized and restored by the client: the
        # window comes back to where it was moved, not to the default rectangle
        ctl "$t" move 200 150 >/dev/null; sleep $FSETTLE
        st=$(ctl "$t" state); echo "  $name moved: $st"
        set -- $st; mx0=$2; my0=$3
        touch "$R/mx"; sleep $FSETTLE; rm -f "$R/mx"; sleep ${FSLEAVE:-$FSETTLE}
        st=$(ctl "$t" state); echo "  $name maximized again and left: $st"
        set -- $st
        if [ $(( $2 - mx0 )) -ge -12 ] && [ $(( $2 - mx0 )) -le 12 ] && [ $(( $3 - my0 )) -ge -12 ] && [ $(( $3 - my0 )) -le 12 ]; then echo "PASS a later maximize and restore comes back to the moved rectangle: $2 $3 (moved: $mx0 $my0)"
        else RC=1; echo "FAIL restored to $2 $3 after the move to $mx0 $my0 (the default rectangle is 30 30)"; fi
        n=$(grep -c "layout transaction timed out" "$OUT/comp.log")
        if [ $n = 0 ]; then echo "PASS no layout transaction timed out"; else RC=1; echo "FAIL $n layout transaction timeouts"; fi
    done
elif [ "$CASE" = fullscreen ]; then
    # BINT-23: a hosted native taken to full screen (caption and thick frame off, then the whole screen by SetWindowPos, as
    # tests/uwp/lab-helpers/fullscreen-control.c does) and back. A full-screen window covers the monitor whatever the hosted
    # native snaps to, and no layout transaction may run into its 2 s timeout on the way (comp.log "layout transaction timed
    # out"). OUTPUTS=1 or 2, on HEADLESS-1 (1280x800 at 100%). FSETTLE per step (default 3 s; 0.3 s is the second round, where
    # the next step starts before the native's snap). Rounds: FSTARTS (default "max restored": from maximized and from the
    # restored window, S4) in FSROUTES (default "win32"; "native" with NATIVE=resnap, FSROUTES_RESNAP="win32 native" or FSNATIVE=1: the native asks for full screen
    # itself, as foot's F11 does, the shell's lw->fullscreen path, S3; FSNATIVE=1 is "native" only). With WINE_EXPERIMENTAL
    # containing waylanddpi a scale change 100% -> 150% -> 100% in full screen follows each entry, and the window must be
    # 0 0 1280x800 again afterwards (S3 (b), (c)).
    FSETTLE=${FSETTLE:-3}
    FSTARTS=${FSTARTS:-max restored}
    FSROUTES=${FSROUTES:-win32}
    [ "${NATIVE:-foot}" = resnap ] && FSROUTES=${FSROUTES_RESNAP:-win32 native toggle both}
    [ "${FSNATIVE:-0}" = 1 ] && FSROUTES=native
    fs_timeouts() { grep -c "layout transaction timed out" "$OUT/comp.log"; }
    covers() { [ "$2" = 0 ] && [ "$3" = 0 ] && [ "$4" = 1280 ] && [ "$5" = 800 ]; }
    for name in $NAMES; do
        [ $name = foot ] || continue   # the plain window has no snap; only the hosted native is the case
        t=$(title $name)
        for route in $FSROUTES; do
        for start in $FSTARTS; do
        for settle in $FSETTLE 0.3; do
            tag="$route route, from $start, $settle s"
            before=$(fs_timeouts)
            if [ $start = max ]; then ctl "$t" $MAXCMD >/dev/null; sleep $settle; fi
            if [ $route = native ] || [ $route = sc ]; then touch "$R/fs"; elif [ $route = toggle ]; then touch "$R/tg"; elif [ $route = both ]; then ctl "$t" full >/dev/null; sleep $settle; touch "$R/fs"; else ctl "$t" full >/dev/null; fi; sleep $settle
            st=$(ctl "$t" state); echo "  $name full screen ($tag): $st"
            set -- $st
            if covers $st; then echo "PASS full screen covers the monitor ($tag): $2 $3 $4 $5"
            elif [ "$settle" = 0.3 ]; then echo "  (0.3 s: the size may still be on its way: $2 $3 $4 $5)"   # settled below
            else RC=1; echo "FAIL full screen ($tag) is $2 $3 $4 $5, the monitor is 0 0 1280 800"; fi
            if [ "$settle" != 0.3 ] && [[ ",$WINE_EXPERIMENTAL," == *,waylanddpi,* ]]; then
                mon100=$(ctl monitors | head -1)
                randr --output HEADLESS-1 --scale 1.5; sleep 5
                st=$(ctl "$t" state); echo "  $name full screen at 150% ($tag): $st"
                set -- $st
                mon=$(ctl monitors | head -1); echo "  raw ctl monitors at 150% ($tag): $mon   raw ctl state: $st"; # independent of Wine (a blind spot where Wine and the compositor are wrong alike, e.g. Wine never took the scale change): the
                # compositor's own view of the output (wlr-randr: mode and scale), and the monitors line unchanged from 100%
                lbox=$(randr | awk '/^HEADLESS-1/{o=1} o&&/current/{split($1,m,"x")} o&&/Scale:/{printf "%d %d", m[1]/$2+0.5, m[2]/$2+0.5; exit}')
                echo "  compositor: HEADLESS-1 logical box at 150% = $lbox (a 1280x800 mode at 1.5)"
                if [ "$mon" != "$mon100" ] && [ "$(echo $mon)" != "$(echo $mon100)" ]; then echo "  NOTE the raw monitors line changed with the scale: 100%: $mon100, 150%: $mon"; fi
                set -- $mon; mon="$1 $2 $3 $4"; set -- $st   # the tool is DPI-unaware and so are both lines: monitors and window rectangles are in one (virtualized) space, no scaling
                # a DPI-unaware program's game-style full screen keeps the monitor covered across a scale change on Windows;
                # the comparison is in the tool's one coordinate space (the raw monitors line is 0 0 1280 800 at 150%, not 1920x1200): reported, a failure only with FSSTRICT150=1
                if [ "$2 $3 $4 $5" = "$mon" ]; then echo "PASS full screen at 150% covers the monitor ($tag): $mon"
                elif [ "${FSSTRICT150:-0}" = 1 ]; then RC=1; echo "FAIL full screen at 150% ($tag) is $2 $3 $4 $5, the monitor is $mon"
                else echo "  NOTE full screen at 150% ($tag) is $2 $3 $4 $5, the monitor is $mon (BINT-25, FSSTRICT150=1 fails on it)"; fi
                randr --output HEADLESS-1 --scale 1; sleep 5
                st=$(ctl "$t" state); echo "  $name full screen back at 100% ($tag): $st"
                set -- $st
                if covers $st; then echo "PASS full screen covers the monitor after a scale cycle ($tag): $2 $3 $4 $5"
                else RC=1; echo "FAIL full screen after a scale cycle ($tag) is $2 $3 $4 $5, the monitor is 0 0 1280 800"; fi
            fi
            if [ $route = sc ]; then ctl "$t" srestore >/dev/null; sleep $settle; rm -f "$R/fs"; elif [ $route = native ]; then rm -f "$R/fs"; elif [ $route = toggle ]; then touch "$R/tg"; elif [ $route = both ]; then rm -f "$R/fs"; sleep $settle; ctl "$t" unfull >/dev/null; else ctl "$t" unfull >/dev/null; fi; sleep $settle
            echo "  $name back from full screen ($tag): $(ctl "$t" state)"
            ctl "$t" $RESTORECMD >/dev/null; sleep $settle
            sleep 3   # a transaction's bound is 2 s: wait it out before counting
            n=$(( $(fs_timeouts) - before ))
            if [ $n = 0 ]; then echo "PASS no layout transaction timed out in the full-screen round ($tag)"
            else RC=1; echo "FAIL $n layout transaction timeouts in the full-screen round ($tag)"; grep "layout transaction timed out" "$OUT/comp.log" | tail -$n | cut -c1-220; fi
        done
        done
        done
    done
elif [ "$CASE" = unplug-emulated ]; then
    # BINT-38: a mode an application set on the second output (an emulated resolution, ChangeDisplaySettingsEx) survives a
    # refresh of the display devices that leaves the host's mode and place alone, and does not survive the first output going
    # away (the second moves to the origin: the stored mode would keep the old place). OUTPUTS=2, WEX_LAB_OUTPUT_HOTPLUG=first.
    FSETTLE=${FSETTLE:-3}
    cur() { ctl settings | awk -v d="$1" '$1 == d { print $5, $6, $7 }'; }   # "current: flag, at X,Y, WxH" -> "1 at X,Y WxH"
    dev2=$(ctl settings | awk '/ current 1 at 1280,0 /{print $1; exit}')
    if [ -z "$dev2" ]; then RC=1; echo "FAIL no second display device at 1280,0: $(ctl settings | tr '\n' '|')"; else
    echo "PASS-info second device $dev2: $(ctl settings | D="$dev2" awk '$1 == ENVIRON["D"]' | cut -c1-120)"
    ctl setmode "$dev2" 1024 768 >/dev/null; sleep $FSETTLE
    now=$(ctl settings | D="$dev2" awk '$1 == ENVIRON["D"] { print $6, $7, $8 }')
    if [ "$now" = "at 1280,0 1024x768" ]; then echo "PASS the emulated mode is set: $now"
    else RC=1; echo "FAIL the emulated mode is not set: $(ctl settings | D="$dev2" awk '$1 == ENVIRON["D"]' | cut -c1-120)"; fi
    # a refresh of the devices with the host's mode and place unchanged: the second output's scale
    randr --output HEADLESS-2 --scale 1.25 >/dev/null 2>&1; sleep $FSETTLE
    line=$(ctl settings | D="$dev2" awk '$1 == ENVIRON["D"]' | cut -c1-120)
    case "$line" in *"at 1280,0 1024x768"*) echo "PASS the emulated mode survives a refresh that leaves the host's mode alone: $line";; *) RC=1; echo "FAIL the emulated mode did not survive the refresh: $line";; esac
    kill -USR2 $CPID; sleep $FSETTLE; grep -a HOTPLUG "$OUT/comp.log" | tail -1
    ctl settings > "$OUT/settings-after.txt"
    echo "PASS-info after the first output went: $(tr '\n' '|' < "$OUT/settings-after.txt" | cut -c1-200)"
    if grep -a -q ' current 1 at 0,0 1280x800 ' "$OUT/settings-after.txt"; then echo "PASS the second output is back at the origin with the host's own mode, the stale emulated one dropped"
    else RC=1; echo "FAIL the stale emulated mode or position survived the unplug: $(tr '\n' '|' < "$OUT/settings-after.txt" | cut -c1-200)"; fi
    fi
elif [ "$CASE" = unplug-saved ]; then
    # BINT-38: a mode the user saved (CDS_UPDATEREGISTRY) on the second output keeps its size when only the place changes (the
    # first output goes), and is replaced when the size changes. OUTPUTS=2, WEX_LAB_OUTPUT_HOTPLUG=first.
    FSETTLE=${FSETTLE:-3}
    dev2=$(ctl settings | awk '/ current 1 at 1280,0 /{print $1; exit}')
    if [ -z "$dev2" ]; then RC=1; echo "FAIL no second display device at 1280,0"; else
    ctl setmode "$dev2" 1024 768 save >/dev/null; sleep $FSETTLE
    echo "PASS-info saved: $(ctl settings | D=$dev2 awk '$1 == ENVIRON["D"]' | cut -c1-120)"
    kill -USR2 $CPID; sleep $FSETTLE
    ctl settings > "$OUT/settings-saved.txt"
    echo "PASS-info after the first output went: $(tr '\n' '|' < "$OUT/settings-saved.txt" | cut -c1-200)"
    if grep -a -q 'registry 1 at 0,0 1024x768' "$OUT/settings-saved.txt"; then echo "PASS the saved 1024x768 is at the new place"
    else RC=1; echo "FAIL the saved mode did not keep its size and take the new place"; fi
    dev1=$(awk '{print $1; exit}' "$OUT/settings-saved.txt")
    ctl resetmode "$dev1" >/dev/null; sleep $FSETTLE
    if ctl settings | grep -a -q 'current 1 at 0,0 1024x768'; then echo "PASS a reset to the saved mode gives 1024x768 at the new place"
    else RC=1; echo "FAIL a reset to the saved mode: $(ctl settings | tr '\n' '|' | cut -c1-200)"; fi
    fi
elif [ "$CASE" = unplug-windows ]; then
    # BINT-65: a plain Wine window whose output goes comes to the one that is left, with its place there; the same rule as in
    # the X11 session (x11-two-monitors.sh). STATE: normal (default), max, full. OUTPUTS=2.
    FSETTLE=${FSETTLE:-3}; t=$(title plain); STATE=${STATE:-normal}
    rect() { ctl "$t" state | awk '{print $2, $3, $4, $5}'; }
    inside() {   # inside TEXT: mostly on the first monitor of a fresh process
        set -- "$1" $(rect) $(ctl monitors | head -1)
        if [ $((($2 + $4) / 2)) -ge $6 ] && [ $((($2 + $4) / 2)) -lt $8 ] && [ $((($3 + $5) / 2)) -ge $7 ] && [ $((($3 + $5) / 2)) -lt $9 ]; then
            echo "PASS $1: $2 $3 $4 $5 on $6 $7 $8 $9"; else RC=1; echo "FAIL $1: $2 $3 $4 $5 is not on $6 $7 $8 $9"; fi
    }
    two() { local n; n=$(ctl monitors | grep -c .); [ "$n" = 2 ] && echo "PASS two monitors $1" || { RC=1; echo "FAIL $n monitors $1, not two"; }; }
    two "at the start"
    read -r l2 t2 r2 b2 _ <<<"$(ctl monitors | sed -n 2p)"
    ctl "$t" move $((l2 + 100)) 100 >/dev/null; sleep $FSETTLE
    [ $STATE = normal ] || ctl "$t" $STATE >/dev/null; sleep $FSETTLE
    set -- $(rect)   # or the rest says nothing
    if [ -n "$b2" ] && [ $((($1 + $3) / 2)) -ge $l2 ] && [ $((($1 + $3) / 2)) -lt $r2 ]; then echo "PASS $STATE: the window is on the second monitor: $* on $l2 $t2 $r2 $b2"
    else RC=1; echo "FAIL $STATE: the window is not on the second monitor before the unplug: $* on $l2 $t2 $r2 $b2"; fi
    echo "PASS-info before: $(ctl "$t" state) monitors $(ctl monitors | tr '\n' '|')"
    kill -USR2 $CPID; sleep $((FSETTLE * 2))
    n=$(ctl monitors | grep -c .); [ "$n" = 1 ] && echo "PASS one monitor is left" || { RC=1; echo "FAIL $n monitors after the unplug"; }
    echo "PASS-info after: $(ctl "$t" state)"
    if [ $STATE = max ]; then
        set -- $(rect) $(ctl tray-rect)   # the taskbar has 30 pixels with a style that draws it, 28 with one that does not
        [ "$8" = 800 ] && { [ "$6" = 770 ] || [ "$6" = 772 ]; } && [ $((($1 + $3) - 1280)) = 0 ] && [ $(($4 + $2)) = $6 ] &&
            echo "PASS max: it fills the work area above the taskbar: $*" ||
            { RC=1; echo "FAIL max: $1 $2 $3 $4 does not fill the work area above the taskbar $5 $6 $7 $8"; }
    fi
    inside "$STATE: the window is on the monitor that is left"
    WAYLAND_DISPLAY=wex-shell-0 grim "$OUT/$STATE-unplugged.png" 2>/dev/null
    [ $STATE != max ] || ctl "$t" restore >/dev/null; [ $STATE != full ] || ctl "$t" unfull >/dev/null; sleep $FSETTLE
    [ $STATE = full ] || inside "$STATE: and when it is a normal window again"   # after full the program (wex-winctl) puts it where it was
    kill -USR2 $CPID; sleep $((FSETTLE * 2))
    echo "PASS-info plugged again: $(ctl "$t" state) monitors $(ctl monitors | tr '\n' '|')"; two "when it is plugged again"
    [ $STATE = full ] || inside "$STATE: it stays there when a monitor comes"
elif [ "$CASE" = max-monitor ]; then
    t=$(title plain); s2=${OUT2SCALE:-1.5}; IFS=, read -r px py <<<"${OUT2POS:-1280,0}"
    m1=$(ctl monitors | grep "^0 0 "); m2=$(ctl monitors | grep -v "^0 0 ")
    [ -n "$m1" ] && [ -n "$m2" ] && echo "PASS monitors $m1 and $m2" || { RC=1; echo "FAIL monitors: $(ctl monitors | tr '\n' '|')"; }
    z=${LOGPIXELS:-96}; edge=$((40 * z / 96))   # as much as a caption or the taskbar takes
    # the layout's box, for the pointer: both outputs
    read -r bx by bw bh <<<"$(python3 -c "
import math; px, py, s = $px, $py, $s2
x0, y0 = min(0, px), min(0, py); print(x0, y0, math.ceil(max(1280, px + 1280 / s)) - x0, math.ceil(max(800, py + 800 / s)) - y0)")"
    filled() {   # filled TEXT 1|2 [full]: the client area reaches to the monitor's sides, there and on the screen; a click at 200,200 of it
        local text=$1 n=$2 l t0 r b c x0 y0 x1 y1 cl ct cr cb s ox oy got want
        sleep 3; [ $n = 1 ] && { read -r l t0 r b <<<"$m1"; s=1 ox=0 oy=0; } || { read -r l t0 r b <<<"$m2"; s=$s2 ox=$px oy=$py; }
        c=$(ctl "$t" state); read -r cl ct cr cb <<<"$(echo "$c" | sed 's/.*client //')"; cb=${cb%% *}
        # 1280 pixels are not a whole number of the program's at 150%: a pixel more or less there
        if near $cl $l $((z > 96)) && near $cr $r $((z > 96)) && [ $ct -ge $t0 ] && [ $ct -lt $((t0 + edge)) ] && [ $cb -le $((b + (z > 96))) ] && [ $cb -gt $((b - edge)) ]; then
            echo "PASS $text: $c"; else RC=1; echo "FAIL $text: $c, not on $l $t0 $r $b"; fi
        c=$(bbox "$(echo "$text" | tr -c 'a-z0-9\n' -)" 0000ff HEADLESS-$n); read -r x0 y0 x1 y1 <<<"$c"
        if [ "$c" != none ] && [ $x0 -le 1 ] && [ $x1 -ge 1278 ] && [ $y0 -lt $((edge + 5)) ] && [ $y1 -gt $((795 - edge)) ]; then echo "PASS $text, its picture: $c"
        else RC=1; echo "FAIL $text, its picture on HEADLESS-$n: $c"; fi
        ctl "$t" click >/dev/null
        read -r x0 y0 <<<"$(python3 -c "print(round($ox - ($bx) + 200 / $s), round($oy - ($by) + 200 / $s))")"
        WAYLAND_DISPLAY=wex-shell-0 "$VP" $bw $bh move $x0 $y0 sleep 200 down sleep 100 up sleep 300 >>"$OUT/pointer.log" 2>&1
        got=$(ctl "$t" click); want="$(((l + 200 - cl) * 96 / z)) $(((t0 + 200 - ct) * 96 / z))"; read -r x0 y0 <<<"$got"; read -r x1 y1 <<<"$want"
        if [ "$got" != none ] && near $x0 $x1 2 && near $y0 $y1 2; then echo "PASS $text, a click: $got"
        else RC=1; echo "FAIL $text, a click: $got, expected $want"; fi
    }
    normal_at() { local c x y; sleep 3; c=$(ctl "$t" state); read -r _ x y _ <<<"$c"
        if near $x $2 $((z > 96)) && near $y $3 $((z > 96)) && [[ "$c" = *normal ]]; then echo "PASS $1: $c"; else RC=1; echo "FAIL $1: $c, not at $2 $3"; fi; }
    read -r l2 t2 _ _ <<<"$m2"
    ctl "$t" move $((l2 + 100)) $((t2 + 100)) >/dev/null; normal_at "moved to the second" $((l2 + 100)) $((t2 + 100))
    ctl "$t" max >/dev/null; filled "maximized on the second" 2
    ctl "$t" restore >/dev/null; normal_at "restored on the second" $((l2 + 100)) $((t2 + 100))
    ctl "$t" move 150 100 >/dev/null; normal_at "moved to the first" 150 100
    ctl "$t" max >/dev/null; filled "maximized on the first" 1
    ctl "$t" restore >/dev/null; normal_at "restored on the first" 150 100
    ctl "$t" move $((l2 + 60)) $((t2 + 60)) >/dev/null; normal_at "moved to the second again" $((l2 + 60)) $((t2 + 60))
    ctl "$t" smax >/dev/null; filled "maximized on the second again" 2
    ctl "$t" srestore >/dev/null; normal_at "restored on the second again" $((l2 + 60)) $((t2 + 60))
    ctl "$t" full >/dev/null; filled "full screen on the second" 2
    ctl "$t" unfull >/dev/null; normal_at "and back" $((l2 + 60)) $((t2 + 60))
elif [ "$CASE" = unplug ]; then
    # BINT-31 T1 (BINT-33): an output goes away, then a new one is plugged, while the taskbar is lowered (not topmost on its
    # output). Needs OUTPUTS=2 and WEX_LAB_OUTPUT_HOTPLUG=1 in the environment (the compositor's test-only SIGUSR2). The compositor
    # must survive both; the taskbar's node is where its Wine state says (shell_tree when topmost, the workspace when not), and
    # a taskbar that is topmost on an output nothing is full screen on never keeps a stale "not topmost" entry.
    FSETTLE=${FSETTLE:-3}
    t=$(title foot)
    expect() { local got; got=$(ctl tray-z); case "$got" in "tray $1 $2 "*) echo "PASS $3: $got";; *) RC=1; echo "FAIL $3: $got (expected tray $1 $2)";; esac; }
    tray_parent() {   # where the compositor has the taskbar's view (the one at the bottom): shell_tree, workspace or ?
        kill -USR1 $CPID 2>/dev/null; sleep 1
        awk '/SCENEDUMP begin/{d=""} {d=d $0 "\n"} END{printf "%s", d}' "$OUT/comp.log" | awk '
            { match($0, /^ */); ind=RLENGTH; line[ind]=$0 }
            /tree (view \([a-z.]*\)|tree) en=1 at 0,[5-9][0-9][0-9]$/ { for (i=ind-2; i>=0; i-=2) if (line[i] ~ /shell_tree|Workspace/) { print (line[i] ~ /shell_tree/ ? "shell_tree" : "workspace"); exit } }
            END { }'
    }
    where_ok() {   # where_ok TEXT: topmost <-> shell_tree, notopmost <-> workspace (the shell re-evaluates after a layout change: a few tries)
        local st par try
        for try in 1 2 3 4; do
            st=$(ctl tray-z | awk '{print $2}'); par=$(tray_parent)
            if { [ "$st" = topmost ] && [ "$par" = shell_tree ]; } || { [ "$st" = notopmost ] && [ "$par" = workspace ]; }; then
                echo "PASS $1: the taskbar is $st and its node is in the $par"; return; fi
            sleep 2
        done
        RC=1; echo "FAIL $1: the taskbar is $st but its node is in the ${par:-?} (after $try tries)"
    }
    alive() { if kill -0 $CPID 2>/dev/null; then echo "PASS the compositor is alive $1"; else RC=1; echo "FAIL the compositor is gone $1"; fi; }
    ctl "$t" full >/dev/null; sleep $FSETTLE
    expect notopmost below "taskbar lowered under the full-screen window"
    where_ok "before the unplug"
    ctl "$t" unfull >/dev/null 2>&1; sleep $FSETTLE; ctl "$t" move 300 200 >/dev/null; sleep $FSETTLE
    echo "PASS-info control, a move before the unplug: $(ctl "$t" state)"
    ctl "$t" full >/dev/null; sleep $FSETTLE
    kill -USR2 $CPID; sleep $FSETTLE
    grep -a 'HOTPLUG' "$OUT/comp.log" | tail -2
    alive "after the unplug"
    echo "  outputs now: $(randr 2>&1 | grep -a '^[A-Z]' | tr '\n' ' ')"
    ctl tray-z >/dev/null 2>&1 && echo "PASS the shell answers after the unplug"
    echo "PASS-info layout after the unplug: $(WAYLAND_DISPLAY=wex-shell-0 wlr-randr 2>&1 | grep -a -i 'HEADLESS\|Position\|Scale\|current' | tr -s ' ' | tr '\n' ';' | cut -c1-300)"
    echo "PASS-info display settings after the unplug: $(ctl settings | tr "\n" "|")"
    sleep 8; echo "PASS-info monitors 8 s later: $(ctl monitors | tr "\n" "|")"
    echo "PASS-info monitors after the unplug: $(ctl monitors | tr "\n" "|")"
    # BINT-35: the zones of the unplugged output (Wine's desktop-wide zone is anchored at an output) must still place windows
    ctl "$t" unfull >/dev/null 2>&1; sleep $FSETTLE
    # the target is on the remaining output, from Win32's own monitor list (BINT-38: a fresh process must see the new layout)
    ml=$(ctl monitors | head -1 | awk '{print $1}'); tx=$(( ml + 300 ))
    ctl "$t" move $tx 200 >/dev/null; sleep $FSETTLE
    st=$(ctl "$t" state); set -- $st
    if [ "$ml" = 0 ]; then echo "PASS a fresh process sees the remaining output at the origin after the unplug: $(ctl monitors | head -1)"
    else RC=1; echo "FAIL a fresh process sees the remaining output at $ml (not 0) after the unplug"; fi
    # Reported, not asserted: the window arrives, but at 1.5 times what was asked (asked 300 200, read 450 300, the remaining
    # output's scale): move and state disagree for a program that is not DPI aware on a scaled output (BINT-36)
    if [ "$2" -ge $(( tx - 20 )) ] && [ "$2" -le $(( tx + 20 )) ] && [ "$3" -ge 180 ] && [ "$3" -le 220 ]; then echo "PASS a window can be moved after the unplug: $st"
    else echo "PASS-info the window state after a move to $tx 200 on the remaining output (scale 1.5): $st"; fi
    ctl "$t" full >/dev/null; sleep $FSETTLE
    where_ok "after the unplug"
    kill -USR2 $CPID; sleep $FSETTLE
    grep -a 'HOTPLUG' "$OUT/comp.log" | tail -1
    alive "after the plug"
    echo "  outputs now: $(randr 2>&1 | grep -a '^[A-Z]' | tr '\n' ' ')"
    where_ok "after the plug"
    ctl "$t" unfull >/dev/null; sleep $FSETTLE
    expect topmost above "taskbar topmost again after leaving full screen"
    where_ok "after leaving full screen"
    # BINT-36: the layout burst after the unplug (a layout followed the frame's scale change, then transaction timeouts) is gone
    nto=$(grep -a -c 'layout transaction timed out' "$OUT/comp.log")
    if [ "$nto" = 0 ]; then echo "PASS no 'layout transaction timed out' in the compositor log"
    else RC=1; echo "FAIL $nto 'layout transaction timed out' lines in the compositor log (BINT-36)"; fi
elif [ "$CASE" = fs-table ]; then
    # BINT-37 step 1: the taskbar's decision for a table of full-screen situations, measured on Windows 10 19045 (probes a5-a15,
    # case numbers of the probe log). Each row starts a full-screen program (fs-twowin, on the shell's socket, so the tray sees
    # it), waits for the taskbar to lower, does one thing and compares the taskbar with the Windows result. A row is
    # "TAG|who|command|expected": who is main (the program itself, same thread), other (a second program) or none;
    # expected is lowered or restored. A row the shell does not agree with is FAIL-table (the rows the switch must fix are listed
    # in KNOWN_BUGS BINT-37), so the table passes only when the rule agrees with Windows.
    FSETTLE=${FSETTLE:-3}
    TW=$OUT/fs-twowin; TW2=$OUT/fs-other
    state() { ctl tray-z | awk '{print $2}'; }
    row() {   # row TAG WHO COMMAND EXPECTED
        local tag=$1 who=$2 cmd=$3 want=$4 got dir before
        # ROWS="tag tag": only these rows (stress runs)
        if [ -n "$ROWS" ]; then case " $ROWS " in *" $tag "*) ;; *) return;; esac; fi
        rm -rf $TW $TW2; mkdir -p $TW $TW2
        # the other program first: the full-screen program, started last, takes the foreground with its new window (a program in the
        # background cannot take it from another, on Windows neither) and the taskbar goes below it
        env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW2" other >/dev/null 2>&1 &
        sleep 4
        env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
        sleep 6
        for n in 1 2 3 4 5 6; do [ "$(state)" = notopmost ] && break; sleep 1; done
        got=$(state); before=$got; [ "$got" = notopmost ] || echo "  (row $tag: the taskbar is $got before the action, not lowered)"
        case "$who" in main) dir=$TW;; other) dir=$TW2;; esac
        # "switch-other": the user goes to the other program's full-screen window (Alt+Tab)
        # "o:NAME": a command to the other program, whoever the row is for
        for c in $cmd; do
            case $c in
                switch-other) ctl "fs-other full" switch >/dev/null;;
                o:*) touch $TW2/${c#o:};;
                *) touch $dir/$c;;
            esac
            sleep 2
        done
        sleep $FSETTLE
        got=$(state); [ "$got" = notopmost ] && got=lowered || got=restored
        # "same": a pure move changes nothing (Windows 10, case 29b/31): the state is the one before the action
        if [ "$want" = same ]; then [ "$before" = notopmost ] && want=lowered || want=restored; fi
        if [ "$got" = "$want" ]; then echo "PASS-table $tag: $who $cmd -> $got"
        else RC=1; echo "FAIL-table $tag: $who $cmd -> $got, Windows: $want (ring: $OUT/fsring-$tag.txt)"; ctl tray-fsdump > "$OUT/fsring-$tag.txt" 2>&1; fi
        touch $TW/quit $TW2/quit; sleep 2
    }
    row 19-other-cover      other "cover-full"            restored
    row 20a-other-tool      other "cover-tool"            lowered
    row 20b-other-small-top other "cover-small"           lowered
    row 25-same-thread      main  "cover-full"            lowered
    row 26-owned            main  "cover-owned"           lowered
    row 35-other-thread     main  "cover-thread"          restored
    row 27-overlay          other "cover-overlay"         restored
    row 28-second-full      main  "cover-full2"           lowered
    row 31-pure-move        main  "move"                  same
    row 33-activate-then-up other "second raise"          lowered
    # review M1: A is full screen and remembered, the user goes to the full-screen window of another program: lowered over it
    row 36-switch-programs  other "ofull switch-other"    lowered
    # a game: its popup takes the foreground while hidden, then is shown (no 0x8004 on Windows, only the 53 at the show)
    row 37-game-hidden-fg   main  "shrink o:ogame"        lowered
    # probe a18: a full-screen tool popup shown and activated in one call lowers the taskbar (47a, 47b: the 53 and the 0x8004(0) in
    # either order); shown without the foreground and activated later it does not (47c: the taskbar stays on top)
    # probe a22 (51b): an owned palette taking the foreground over a full-screen owner leaves the taskbar lowered, no 54, no ABN change
    row 40-owned-palette    main  "palette"               same
    row 38-tool-show-act    main  "shrink o:otool"        lowered
    row 39-tool-show-then-fg main "shrink o:otoolna o:otoolfg" restored
elif [ "$CASE" = alttab ]; then
    # BINT-37 (the activation raise): 20 cycles of a program switching its foreground between its two windows (SetForegroundWindow,
    # which raises the window it activates), counted by WM_ACTIVATE. Each switch must activate once: more is a focus ping-pong between
    # the compositor and win32u. (A real Alt+Tab through the compositor's virtual keyboard did not reach the lab's compositor.)
    TW=$OUT/fs-twowin; rm -rf $TW; mkdir -p $TW
    env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
    sleep 6
    touch $TW/second; sleep 1; touch $TW/stats; sleep 2
    a0=$(cnt $TW)
    if [ -z "$a0" ]; then RC=1; echo "FAIL alt+tab: no activation count from the program"; touch $TW/quit; sleep 1
    else
        for i in $(seq 1 20); do touch $TW/full; sleep 1; touch $TW/second; sleep 1; done
        touch $TW/stats; sleep 2
        a1=$(cnt $TW)
        da=$((a1 - a0))
        echo "activations over 20 cycles of 2 switches: +$da (40 expected)"
        if [ "$da" -ge 39 ] && [ "$da" -le 41 ]; then echo "PASS focus events: one activation per switch, no ping-pong"
        else RC=1; echo "FAIL focus events: +$da for 40 switches"; fi
        touch $TW/quit; sleep 1
    fi
elif [ "$CASE" = alttab-real ]; then
    # BINT-37: a real Alt+Tab (evdev keys through the virtual keyboard, vkey-client) with wexshell's alttab.c switching, as shipped
    # (labwc's own Alt+Tab is off in the config, ADMIN_GUIDE). Two programs with one visible window each: FS is full screen (the
    # taskbar lowered while it is in front), OTHER an ordinary window (the taskbar topmost while it is in front). CYCLES round trips
    # (default 10): every Alt+Tab must activate exactly the program it goes to, once (WM_ACTIVATE counted in the programs), and
    # the taskbar must follow (the tray's full-screen rule on the 0x8004 notices of the switch).
    FSETTLE=${FSETTLE:-3}; CYCLES=${CYCLES:-10}
    TW=$OUT/fs-twowin; TW2=$OUT/fs-other; rm -rf $TW $TW2; mkdir -p $TW $TW2
    vkey() { WAYLAND_DISPLAY=wayland-0 $TOOLS/vkey-client "$@"; }   # evdev codes: 56 Left Alt, 15 Tab
    # the tool's own checks: a bad token is refused before any key is sent; a kill while Alt is held releases Alt and the modifiers
    vkey d56 xx 2>/dev/null; [ $? = 2 ] && echo "PASS a bad token ends vkey-client with 2 before any key" || { RC=1; echo "FAIL vkey-client accepted a bad token"; }
    WAYLAND_DISPLAY=wayland-0 $TOOLS/vkey-client d56 ma s30000 & vp=$!; sleep 2; kill -TERM $vp; wait $vp; vrc=$?
    [ $vrc = 0 ] && echo "PASS vkey-client killed while Alt is down releases it and exits cleanly" || { RC=1; echo "FAIL vkey-client killed while Alt is down exited $vrc"; }
    env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW2" other >/dev/null 2>&1 &
    sleep 4
    env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
    sleep 6
    touch $TW/solo; sleep 1; touch $TW/full; sleep $FSETTLE
    tz() { ctl tray-z | awk '{print $2}'; }
    if [ "$(tz)" = notopmost ]; then echo "PASS the full-screen program is in front, the taskbar lowered"; else RC=1; echo "FAIL start: $(ctl tray-z)"; fi
    touch $TW/stats $TW2/stats; sleep 2; a0=$(cnt $TW); b0=$(cnt $TW2)
    keyfail=0
    for i in $(seq 1 $CYCLES); do
        for dir in other fs; do
            touch $TW/stats $TW2/stats; sleep 1; pa=$(cnt $TW); pb=$(cnt $TW2)
            vkey d56 ma d15 u15 s600 u56 m0; sleep $FSETTLE
            touch $TW/stats $TW2/stats; sleep 1; na=$(cnt $TW); nb=$(cnt $TW2); st=$(tz)
            # a count that went down was read while the program wrote it: ask once more
            if [ "${na:-0}" -lt "${pa:-0}" ] || [ "${nb:-0}" -lt "${pb:-0}" ]; then touch $TW/stats $TW2/stats; sleep 1; na=$(cnt $TW); nb=$(cnt $TW2); fi
            if [ $dir = other ]; then want=topmost; da_want=0; db_want=1; else want=notopmost; da_want=1; db_want=0; fi
            if [ "$st" != $want ] || [ $((na - pa)) != $da_want ] || [ $((nb - pb)) != $db_want ]; then
                keyfail=$((keyfail + 1)); RC=1
                echo "FAIL Alt+Tab $i to $dir: taskbar $st (want $want), activations A +$((na - pa)) B +$((nb - pb)) (want +$da_want +$db_want)"
            fi
        done
    done
    touch $TW/stats $TW2/stats; sleep 2; a1=$(cnt $TW); b1=$(cnt $TW2)
    echo "activations over $CYCLES round trips: A +$((a1 - a0)), B +$((b1 - b0)) ($CYCLES each expected)"
    if [ $keyfail = 0 ]; then echo "PASS $((CYCLES * 2)) real Alt+Tab switches: one activation each, the taskbar followed every time"; fi
    vkey m0   # a safety net (also after a failed switch): no modifier stays down in the compositor, whatever happened above
    touch $TW/quit $TW2/quit; sleep 1
elif [ "$CASE" = desk-click ]; then
    # a click on the desktop (the view takes the foreground) must leave the program windows above it: once activation raises a
    # window, the desktop view has to stay at the bottom (BINT-37)
    TW=$OUT/fs-twowin; rm -rf $TW; mkdir -p $TW
    env WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
    sleep 6
    got=$(ctl desk-click)
    case "$got" in desk-below*) echo "PASS the desktop view stays below the program's windows after a desktop click ($got)";;
                   *) RC=1; echo "FAIL the desktop view came above the program's windows after a desktop click ($got)";; esac
    touch $TW/quit; sleep 1
elif [ "$CASE" = unplug-cycles ]; then
    # BINT-35: the zones of an unplugged output are freed once no client uses them (one used to stay per plug/unplug cycle until
    # the compositor exited). A foreign client (wexcomp tests/wex/zone-cycles-client, path in ZONE_CLIENT) keeps one xx_zone_v1
    # per output as a shell would: get_zone for each output, including every output plugged later, and destroys it when its
    # output goes away. CYCLES (default 5) of unplug and plug; the compositor logs the live zone count at every zone created and
    # freed (COMP_ARGS=-V), so the count after the last cycle may not exceed the count after the first. Wine's own processes
    # share the shell's one zone by handle and make no zone of their own. OUTPUTS=2, WEX_LAB_OUTPUT_HOTPLUG=1.
    FSETTLE=${FSETTLE:-3}; CYCLES=${CYCLES:-5}
    zones() { grep -a -E 'zone (created, [0-9]+ zones|freed, [0-9]+ zones left)' "$OUT/comp.log" | tail -1 | grep -a -o '[0-9]\+ zone' | head -1 | awk '{print $1}'; }
    if [ ! -x "$ZONE_CLIENT" ]; then RC=1; echo "FAIL ZONE_CLIENT is not set to the built zone-cycles-client"; else
    rm -f $OUT/zc-quit; WAYLAND_DISPLAY=wex-shell-0 "$ZONE_CLIENT" $OUT/zc-quit > "$OUT/zone-client.log" 2>&1 &
    zcpid=$!; sleep 3
    z0=$(zones); echo "PASS-info zones before the first cycle: ${z0:-none logged}; $(tail -1 "$OUT/zone-client.log")"
    zc=""
    for i in $(seq 1 $CYCLES); do
        kill -USR2 $CPID; sleep $FSETTLE; kill -USR2 $CPID; sleep $FSETTLE
        zc="$zc $(zones)"
        kill -0 $CPID 2>/dev/null || { RC=1; echo "FAIL the compositor is gone in cycle $i"; break; }
        kill -0 $zcpid 2>/dev/null || { RC=1; echo "FAIL the zone client is gone in cycle $i"; break; }
    done
    echo "PASS-info live zone count after each cycle:$zc"
    echo "PASS-info the client's last line: $(tail -1 "$OUT/zone-client.log")"
    first=$(echo $zc | awk '{print $1}'); last=$(echo $zc | awk '{print $NF}')
    if [ -n "$first" ] && [ "$last" -le "$first" ]; then echo "PASS the live zone count does not grow over $CYCLES cycles: first $first, last $last (before: ${z0:-?})"
    else RC=1; echo "FAIL the live zone count grew over $CYCLES cycles: first ${first:-?}, last ${last:-?}"; fi
    touch $OUT/zc-quit; sleep 1
    fi
    nto=$(grep -a -c 'layout transaction timed out' "$OUT/comp.log")
    if [ "$nto" = 0 ]; then echo "PASS no 'layout transaction timed out' in the compositor log"
    else RC=1; echo "FAIL $nto 'layout transaction timed out' lines in the compositor log (BINT-36)"; fi
elif [ "$CASE" = unplug-last ]; then
    # BINT-35 follow-up: the last output goes and one comes back; a zone left with no output gets the new one, so a client's
    # set_position works again. A foreign client (wexcomp tests/wex/zone-orphan-client, ZONE_ORPHAN_CLIENT) holds one window in
    # a zone and places it on request. OUTPUTS=1, WEX_LAB_OUTPUT_HOTPLUG=1.
    FSETTLE=${FSETTLE:-3}
    if [ ! -x "$ZONE_ORPHAN_CLIENT" ]; then RC=1; echo "FAIL ZONE_ORPHAN_CLIENT is not set to the built zone-orphan-client"; else
    ZD=$OUT/zo-dir; rm -rf $ZD; mkdir -p $ZD
    WAYLAND_DISPLAY=wayland-0 "$ZONE_ORPHAN_CLIENT" $ZD > "$OUT/zone-orphan.log" 2>&1 &
    zopid=$!; sleep 4
    ask() { echo "$1 $2" > $ZD/setpos; sleep 2; tail -1 "$OUT/zone-orphan.log"; }
    r=$(ask 100 120); case "$r" in *"position 100 120"*) echo "PASS set_position works with the output: $r";; *) RC=1; echo "FAIL set_position before the unplug: $r";; esac
    kill -USR2 $CPID; sleep $FSETTLE; grep -a HOTPLUG "$OUT/comp.log" | tail -1
    kill -0 $CPID 2>/dev/null && echo "PASS the compositor is alive with no output" || { RC=1; echo "FAIL the compositor is gone with no output"; }
    r=$(ask 110 130); case "$r" in *position_failed*) echo "PASS-info with no output set_position fails: $r";; *) echo "PASS-info with no output: $r";; esac
    kill -USR2 $CPID; sleep $FSETTLE; grep -a HOTPLUG "$OUT/comp.log" | tail -1
    r=$(ask 130 140); case "$r" in *"position 130 140"*) echo "PASS set_position works again after an output came back: $r";; *) RC=1; echo "FAIL set_position after the output came back: $r";; esac
    touch $ZD/quit; sleep 1; kill $zopid 2>/dev/null
    fi
elif [ "$CASE" = fs-monitor ]; then
    # BINT-37: a full-screen window that covers a monitor before and after a change, but not the same one or not the same size.
    # OUTPUTS=1: the display mode changes and the window follows it, as a game does. OUTPUTS=2: the window moves to the other
    # monitor (at 150%) and back; the taskbar is on the first. Pass criterion: the taskbar's topmost state.
    TW=$OUT/fs-twowin; rm -rf $TW; mkdir -p $TW
    step() {   # step WANT "text" [command]
        local got=
        [ -z "$3" ] || touch "$TW/$3"
        for n in 1 2 3 4 5 6; do sleep 1; got=$(ctl tray-z); case "$got" in "tray $1 "*) break;; esac; done
        case "$got" in "tray $1 "*) echo "PASS $2: $got";; *) RC=1; echo "FAIL $2: $got (expected $1)"; ctl tray-fsdump > "$OUT/fsring-$RANDOM.txt" 2>&1;; esac
    }
    mode() { randr --output HEADLESS-1 --custom-mode $1 >/dev/null 2>&1; sleep 3; }
    for front in full second; do
        rm -f $TW/*
        WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
        sleep 6
        step notopmost "$front in front: full screen" $front
        for n in 1 2; do
            if [ "${OUTPUTS:-2}" = 1 ]; then
                mode 1024x640
                step notopmost "$front in front, $n: lower mode, the window follows" fit
                mode 1280x800
                # as on Windows 11 (scripts/mode-change-probe.c): a window that covers the only monitor gets its new size by itself
                step notopmost "$front in front, $n: higher mode, the window covers it at once"
                step notopmost "$front in front, $n: higher mode, the window follows by itself too" fit
            else
                step topmost "$front in front, $n: the window moved to the other monitor" othermon
                step notopmost "$front in front, $n: the window moved back" othermon
            fi
        done
        touch $TW/quit; sleep 2
    done
elif [ "$CASE" = fullscreen-output ]; then
    [ "${NATIVE:-foot}" = resnap ] || { echo "FAIL NATIVE=resnap is needed"; RC=1; }
    t=$(title foot); m1=$(ctl monitors | sed -n 1p | cut -d' ' -f1-4); m2=$(ctl monitors | sed -n 2p | cut -d' ' -f1-4)
    ask() { echo "$1" >"$R/fs.new"; mv "$R/fs.new" "$R/fs"; sleep ${FSETTLE:-4}; }
    place() { ctl "$t" state | cut -d' ' -f2-5; }
    on() {   # on OUTPUT "text" NAME: Win32's rectangle is that monitor, and the picture shows the window over all of it and nowhere else
        local m=$m1 got; [ $1 = 1 ] || m=$m2; got=$(place)
        if [ "$got" = "$m" ]; then echo "PASS $2: on monitor $1 ($got)"; else RC=1; echo "FAIL $2: at $got, monitor $1 is $m"; fi
        # up to three mixed rows and columns at the edge: a client that draws at 100% on an output at 150%
        got="$(bbox $3 338855 HEADLESS-$1); $(bbox $3-other 338855 HEADLESS-$((3 - $1)))"
        if [[ "$got" =~ ^[0-3]\ [0-3]\ 127[6-9]\ 79[6-9]\;\ none$ ]]; then echo "PASS $2: the picture fills output $1"
        else RC=1; echo "FAIL $2: the window is at $got on output $1 and the other one"; fi; }
    for from in restored maximized; do
        [ $from = restored ] || { ctl "$t" $MAXCMD >/dev/null; sleep ${FSETTLE:-4}; }
        before=$(ctl "$t" state)
        ask 2; on 2 "full screen on output 2, from $from" fo-$from-2
        ask 1; on 1 "then on output 1, from $from" fo-$from-1
        ask 2; on 2 "on output 2 again, from $from" fo-$from-3
        rm -f "$R/fs"; sleep ${FSETTLE:-4}; now=$(ctl "$t" state)
        if [ "$now" = "$before" ]; then echo "PASS given up, from $from: as before ($now)"; else RC=1; echo "FAIL given up, from $from: $now, before $before"; fi
        touch "$R/fs"; sleep ${FSETTLE:-4}; on 1 "full screen without an output, from $from" fo-$from-none
        rm -f "$R/fs"; sleep ${FSETTLE:-4}; now=$(ctl "$t" state)
        if [ "$now" = "$before" ]; then echo "PASS given up again, from $from: as before"; else RC=1; echo "FAIL given up again, from $from: $now, before $before"; fi
    done
    n=$(grep -c "layout transaction timed out" "$OUT/comp.log")
    if [ $n = 0 ]; then echo "PASS no layout transaction timed out"; else RC=1; echo "FAIL $n layout transactions timed out"; fi
elif [ "$CASE" = fs-output ]; then
    # the colour of a place without icons, on both outputs
    colours() { local o; for o in 1 2; do WAYLAND_DISPLAY=wex-shell-0 grim -o HEADLESS-$o "$OUT/$1-$o.png"
        python3 -c 'import sys; from PIL import Image; print("%02x%02x%02x" % Image.open(sys.argv[1]).convert("RGB").getpixel((900, 600)))' "$OUT/$1-$o.png"; done | tr '\n' ' '; }
    want() {   # want OUTPUT "text" NAME: the window's colour is on OUTPUT and not on the other one
        local got; got=$(colours $3); case "$1 $got" in "1 c03060 c03060 "|"2 c03060 c03060 ") got="$got(both)";; "1 c03060 "*|"2 "*" c03060 ") echo "PASS $2: $got"; return;; esac
        RC=1; echo "FAIL $2: $got (output 1, output 2)"; }
    got=$(colours desktop); case "$got" in 000000*) RC=1; echo "FAIL the shell started with the pointer on output 2: no desktop on output 1: $got";; *) echo "PASS the shell started with the pointer on output 2: desktop on output 1: $got";; esac
    for p in 1 2; do for m in 1 2; do
        pointer_on $p
        WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TOOLS/fs-output.exe" $m 7 >/dev/null 2>&1 & fp=$!
        sleep 5; want $m "pointer on $p, a window made on monitor $m" fs-$p-$m
        sleep 7; want $((3 - m)) "pointer on $p, the window moved from monitor $m" fs-$p-$m-moved
        wait $fp; sleep 1
    done; done
    # full screen, and moved before the first picture in that size: the driver must ask for the new output then (batch 1265's merge)
    for m in 1 2; do
        pointer_on $m
        WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TOOLS/fs-output.exe" $m 7 early >/dev/null 2>&1 & fp=$!
        sleep 7; want $((3 - m)) "the window moved from monitor $m before its first full-screen picture" fs-early-$m
        wait $fp; sleep 1
    done
elif [ "$CASE" = fstaskbar ]; then
    # BINT-26 follow-up (bint31): the taskbar is not topmost and below a hosted full-screen window, and topmost again as soon as
    # another window (here the taskbar itself, as the Win key and the Start button do) or nothing full screen is in front.
    # OUTPUTS=1, NAMES=foot. Pass criteria are the taskbar's extended style and z-order from wex-winctl.exe "tray-z".
    FSETTLE=${FSETTLE:-3}
    t=$(title foot)
    tz() { ctl tray-z; }
    expect() { local got; got=$(tz); case "$got" in "tray $1 $2 "*) echo "PASS $3: $got";; *) RC=1; echo "FAIL $3: $got (expected tray $1 $2)"; ctl tray-fsdump > "$OUT/fsring-$RANDOM.txt" 2>&1;; esac; }
    expect topmost above "taskbar before full screen"
    ctl "$t" full >/dev/null; sleep $FSETTLE
    expect notopmost below "taskbar in front of nothing, below the full-screen window"
    ctl tray-activate >/dev/null; sleep 1
    expect topmost above "taskbar after it took the foreground (Win key, Start)"
    # the taskbar is on top again, so a click in the middle goes to the full-screen window and gives it the foreground back
    click() { WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move $1 $2 sleep 200 down sleep 100 up sleep 300 > "$OUT/pointer.log" 2>&1; }
    click 640 300; sleep $FSETTLE
    expect notopmost below "taskbar below the full-screen window again after a click on it took the foreground back"
    # a click at the very bottom edge (where the taskbar was) reaches the full-screen window: it keeps the foreground, the taskbar stays below
    click 640 799; sleep 1
    expect notopmost below "taskbar still below the full-screen window after a click at y=799 (the click reached the native)"
    ctl "$t" unfull >/dev/null; sleep $FSETTLE
    expect topmost above "taskbar after leaving full screen"
    ctl "$t" $RESTORECMD >/dev/null; sleep 2
    ctl "$t" full >/dev/null; sleep $FSETTLE
    # T3: the taskbar hidden and shown, an always-on-top / auto-hide change, while it is lowered: it stays lowered, and when the
    # probe is on (COMP is the gdb wrapper of fullscreen-scanout-probe.sh) the output still reaches the scanout check afterwards
    scans() { grep -ac TRYSCANOUT "$OUT/comp.log"; }
    stay() {   # stay "step": lowered, and a scanout check after the step when the probe is on
        local before=$1 what=$2
        expect notopmost below "taskbar stays lowered: $what"
        # a change nothing shows (the taskbar is under an opaque window) makes no frame: a pointer move does
        WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move 600 300 sleep 100 move 610 310 sleep 100 move 620 320 sleep 300 >/dev/null 2>&1
        # a change nothing shows (the taskbar is under an opaque window) makes no frame: a pointer move does
        WAYLAND_DISPLAY=wex-shell-0 "$VP" 1280 800 move 600 300 sleep 100 move 610 310 sleep 100 move 620 320 sleep 300 >/dev/null 2>&1
        if [ "$before" -gt 0 ] || [ "$(scans)" -gt 0 ]; then
            if [ "$(scans)" -gt "$before" ]; then echo "PASS scanout check reached after: $what"
            else RC=1; echo "FAIL no scanout check after: $what"; fi
        fi
    }
    n=$(scans); ctl tray-hide >/dev/null; sleep 2; ctl tray-show >/dev/null; sleep $FSETTLE; stay $n "the taskbar hidden and shown"
    n=$(scans); ctl tray-setting AlwaysOnTop 0 >/dev/null; sleep $FSETTLE; stay $n "always on top off"
    ctl tray-setting AlwaysOnTop 1 >/dev/null; sleep 2
    n=$(scans); ctl tray-setting AutoHide 1 >/dev/null; sleep $FSETTLE; stay $n "auto-hide on"
    n=$(scans); ctl tray-setting AutoHide 0 >/dev/null; sleep $FSETTLE; stay $n "auto-hide off"
    ctl "$t" min >/dev/null; sleep $FSETTLE
    expect topmost above "taskbar after the full-screen window was minimized"
    ctl "$t" restore >/dev/null; sleep $FSETTLE
    ctl "$t" unfull >/dev/null; sleep $FSETTLE
    expect topmost above "taskbar after the end of the round"
    # Windows 10 (probe a6): a window of the full-screen window's own thread keeps the taskbar lowered; the full-screen window
    # shrinking or dying behind it gives topmost back (the events are for the remembered window, not the foreground one).
    # A plain Win32 program on its own thread, not a hosted native: the thread rule does not apply to the shell's own process.
    # BINT-32: full screen changes no topmost state. A native that was above (topmost) is above after leaving full screen.
    # With NATIVE=resnap the native asks for full screen itself (the shell's set_fullscreen, where the z-order is set); the plain
    # "full" of wex-winctl does its own SetWindowPos and passes whatever the shell does.
    fsmode() { if [ "${NATIVE:-foot}" = resnap ]; then [ $1 = on ] && touch "$R/fs" || rm -f "$R/fs"; else ctl "$t" $([ $1 = on ] && echo full || echo unfull) >/dev/null; fi; sleep $FSETTLE; }
    ctl "$t" topmost >/dev/null; sleep 1
    fsmode on
    fsmode off
    ex=$(ctl "$t" exstyle)
    if [ "$ex" = topmost ]; then echo "PASS a native that was above is above after leaving full screen"
    else RC=1; echo "FAIL a native that was above is $ex after leaving full screen"; fi
    ctl "$t" notopmost >/dev/null; sleep 1
    fsmode on
    ex=$(ctl "$t" exstyle)
    if [ "$ex" = notopmost ]; then echo "PASS full screen did not make the host topmost"
    else RC=1; echo "FAIL the full-screen host is topmost"; fi
    fsmode off
    TW=$OUT/fs-twowin; rm -rf $TW; mkdir -p $TW
    # the program re-raises its full-screen window while the taskbar is lowered (HWND_TOP, as games do): Wine's order stays
    # full-screen, taskbar, others, but the compositor must put the window above the taskbar's node too (the tray is another
    # process, so the driver reads its not-topmost property): the output still reaches the scanout check
    rm -f $TW/*
    env $FSDBG WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>"$OUT/twowin-$RANDOM.log" &
    sleep 6
    expect notopmost below "taskbar below the program's full-screen window (raise round)"
    touch $TW/second; sleep 2; touch $TW/full; sleep 2
    [ "${NORAISE:-0}" = 1 ] || touch $TW/raise; sleep 2
    expect notopmost below "taskbar still lowered after the program raised its window (HWND_TOP)"
    # the compositor's own order, from a SIGUSR1 scene dump (a z-order query through Wine cannot see this): the full-screen window's
    # view is above the taskbar's in the workspace tree; the dump goes to the compositor's log
    marks=$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log"); kill -USR1 $CPID 2>/dev/null; sleep 1
    if [ "$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log")" -gt "$marks" ]; then
        order=$(awk '/SCENEDUMP begin/{d=""} {d=d $0 "\n"} END{printf "%s", d}' "$OUT/comp.log" | awk '
            /tree view \(/ {v++} /buffer surface en=1 at 0,(770 size 1280x30|772 size 1280x28)/ {tray=v} /buffer surface en=1 at 0,0 size 1280x800/ && v>0 {full=v}
            END {print tray, full}')
        set -- $order
        if [ -n "$1" ] && [ -n "$2" ] && [ "$2" -gt "$1" ]; then echo "PASS the compositor stacks the re-raised window above the taskbar (view $2 above view $1)"
        else RC=1; echo "FAIL the compositor stacks the taskbar's node above the re-raised window (taskbar view ${1:-?}, window view ${2:-?})"; fi
    else RC=1; echo "FAIL no scene dump after the re-raise (SIGUSR1)"; fi
    touch $TW/quit; sleep 1
    # An ordinary program, as a game is in a real session: it connects to the unprivileged socket (wayland-0), so it has no
    # wex_window and the shell cannot place the taskbar relative to it by handle. The taskbar must still be below it in the
    # compositor: the render list has the program's window only (render-list candidates are the dump's VISIBLE nodes).
    visible_nodes() { awk '/SCENEDUMP begin/{d=""} {d=d $0 "\n"} END{printf "%s", d}' "$OUT/comp.log" | grep -a 'VISIBLE=' | grep -ac 'buffer\|rect'; }
    rm -f $TW/*
    n0=$(grep -ac TRYSCANOUT "$OUT/comp.log")
    WAYLAND_DISPLAY=wayland-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
    sleep 6
    if [ "$n0" -gt 0 ]; then   # the probe is on
        if [ "$(grep -ac TRYSCANOUT "$OUT/comp.log")" -gt "$n0" ]; then echo "PASS the output reached the scanout check for the unprivileged full-screen program"
        else RC=1; echo "FAIL no scanout check for the unprivileged full-screen program"; fi
    fi
    marks=$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log"); kill -USR1 $CPID 2>/dev/null; sleep 1
    if [ "$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log")" -gt "$marks" ]; then
        nv=$(visible_nodes)
        if [ "$nv" = 1 ]; then echo "PASS the render list of an unprivileged full-screen program is its window only (1 visible node)"
        else RC=1; echo "FAIL the render list of an unprivileged full-screen program has $nv visible nodes (the taskbar's node is above it?)"; awk '/SCENEDUMP begin/{d=""} {d=d $0 "\n"} END{printf "%s", d}' "$OUT/comp.log" | grep -a 'VISIBLE=' | cut -c1-150; fi
    else RC=1; echo "FAIL no scene dump for the unprivileged round (SIGUSR1)"; fi
    touch $TW/quit; sleep 1
    # BINT-32: a window of ANOTHER program is above the (non-topmost) full-screen frame when it is the foreground window, and a
    # topmost window of another program stays above it while the full-screen program has the foreground. Wine's z-order cannot show
    # it (the order inside Wine was right before): the dump's VISIBLE nodes are the compositor's order.
    TW2=$OUT/fs-other; rm -rf $TW2; mkdir -p $TW2; rm -f $TW/*
    WAYLAND_DISPLAY=wayland-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>&1 &
    WAYLAND_DISPLAY=wayland-0 ./wine "Z:$TWOWIN" "Z:$TW2" other >/dev/null 2>&1 &
    sleep 8
    dump_now() { local m; m=$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log"); kill -USR1 $CPID 2>/dev/null; sleep 1
        [ "$(grep -ac 'SCENEDUMP begin' "$OUT/comp.log")" -gt "$m" ]; }
    other_visible() { awk '/SCENEDUMP begin/{d=""} {d=d $0 "\n"} END{printf "%s", d}' "$OUT/comp.log" | grep -a 'VISIBLE=' | grep -ac 'surface en=1 at 6[0-9][0-9],3[0-9][0-9] '; }
    # The program in front hands the foreground over, to the other program's own window (found by class and title). A switch
    # from outside is refused for that window (BINT-42); it only worked where the title found the shell's frame.
    touch $TW/give; sleep 2
    if dump_now && [ "$(other_visible)" -ge 1 ]; then echo "PASS a window of another program is above the full-screen frame (its node is visible)"
    else RC=1; echo "FAIL a window of another program is below the full-screen frame"; fi
    expect topmost above "taskbar topmost again with another program in front"
    touch $TW2/hide; sleep 2; touch $TW/full; sleep 2   # the other program window goes; with no foreground window the full-screen program takes it
    # BINT-37: a full-screen window lowers the taskbar without being the foreground window (Windows 10, probes a5-a15), and with no
    # foreground window at all tray-z cannot say "below": the state alone
    case "$(tz)" in "tray notopmost "*) echo "PASS taskbar lowered again with the full-screen program in front (no foreground window needed)";; *) RC=1; echo "FAIL taskbar lowered again with the full-screen program in front: $(tz)";; esac
    touch $TW2/showtop; sleep 2
    if dump_now && [ "$(other_visible)" -ge 1 ]; then echo "PASS a topmost window of another program stays above the full-screen program"
    else RC=1; echo "FAIL a topmost window of another program is below the full-screen frame"; fi
    touch $TW/quit $TW2/quit; sleep 1
    for how in shrink kill caption; do
        rm -f $TW/*
        env $FSDBG WAYLAND_DISPLAY=wex-shell-0 ./wine "Z:$TWOWIN" "Z:$TW" >/dev/null 2>"$OUT/twowin-$RANDOM.log" &
        sleep 6; echo "  fs-twowin: $(cat $TW/info 2>/dev/null)"
        expect notopmost below "taskbar below the program's full-screen window ($how round)"
        touch $TW/second; sleep 2
        expect notopmost below "taskbar still lowered with a second window of the same thread in front ($how round)"
        touch $TW/$how; sleep 3
        expect topmost above "taskbar back on top after the full-screen window ($how) behind the same-thread window"
        touch $TW/quit; sleep 1
    done
    echo "taskbar events:"; grep -a 'full-screen app\|shell window' "$OUT/comp.log" | cut -c1-150 | tail -12
fi
touch "$WINEPREFIX/drive_c/scale.stop"
[ "${NATIVE:-foot}" = resnap ] && pkill -9 -f "$R/resnap-client" 2>/dev/null
stop_mine
watch_lines "$OUT/comp.log"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
rm -rf "$R"
[ "$RC" = 0 ] && echo "PASS placement case $CASE" || echo "FAIL placement case $CASE (screenshots in $OUT)"
exit $RC
