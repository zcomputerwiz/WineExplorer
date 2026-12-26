#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-mouse-resize.sh: a Windows program's window is resized with the mouse in the Wayland session (BINT-100), without a VM.
# Headless wexcomp, explorer /shell, mouse-resize-probe.c; a virtual pointer (wex-vpointer.c) drags each side and each corner
# outwards and back. After every drag the window has the size and the place it must have, for the program and in a picture.
# Then the same with a program that limits its size, dragged too far, and a drag of the title, which only moves the window. One that
# makes itself narrower just after the drag keeps its left edge, and a drag by the right edge right after one by the left does too.
# COMP and W: the compositor and the wow64 build under test. WLR_RENDERER: pixman (default), or gles2 with a SceneFX build
# (without a GPU also modprobe vgem and WEX_BLUR_TEST_VGEM=1). PROBE_CC=i686-w64-mingw32-gcc for a 32-bit program. OUT,
# WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About two minutes.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlresize-out}
export WINEPREFIX=${WINEPREFIX:-/root/wlresize-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools gcc wayland-scanner grim wlr-randr python3 "$PROBE_CC"
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.png "${OUT:?}"/*.txt
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
"$PROBE_CC" -municode -o "$OUT/mouse-resize-probe.exe" "$SELF_DIR/../mouse-resize-probe.c" -lgdi32 -luser32 || exit 2
R=$(mktemp -d /tmp/wex-wmr-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
export WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
mkdir -p "$R/cfg"
cat >"$R/cfg/rc.xml" <<'END'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <resistance><screenEdgeStrength>0</screenEdgeStrength><windowEdgeStrength>0</windowEdgeStrength></resistance>
</labwc_config>
END
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
(timeout 900 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 15

pointer() { "$VP" 1280 800 "$@" >>"$OUT/pointer.log" 2>&1; }
# where the window is now: L T R_ B, and its client area in CL CT CR CB
place() { read -r _ L T R_ B _ CL CT CR CB < <(grep '^window' "$LOG" | tail -1 | tr -d '\r'); }
# the box of the blue pixels in the picture $1
blue() { python3 - "$1" <<'PY'
import sys
from PIL import Image, ImageChops
r, g, b = Image.open(sys.argv[1]).convert("RGB").split()
low, high = (lambda v: 255 if v < 40 else 0), (lambda v: 255 if v > 215 else 0)
print(*(ImageChops.multiply(ImageChops.multiply(r.point(low), g.point(low)), b.point(high)).getbbox() or (0, 0, 0, 0)))
PY
}
# drag NAME X Y DX DY LEFT TOP RIGHT BOTTOM: from X,Y by DX,DY in three steps; the edges must then be these
n=0
drag() { local name=$1 x=$2 y=$3 dx=$4 dy=$5 want="$6 $7 $8 $9" enter exits got shot
    enter=$(grep -c '^enter' "$LOG"); exits=$(grep -c '^exit' "$LOG"); n=$((n + 1))
    pointer move $x $y sleep 150 down sleep 150 move $((x + dx / 3)) $((y + dy / 3)) sleep 80 \
        move $((x + dx * 2 / 3)) $((y + dy * 2 / 3)) sleep 80 move $((x + dx)) $((y + dy)) sleep 80 up sleep 300 move 640 790
    till 10 'place; [ "$L $T $R_ $B" = "'"$want"'" ]'; sleep 0.3; place; got="$L $T $R_ $B"
    grim -o HEADLESS-1 "$OUT/$tag-$n.png"; shot=$(blue "$OUT/$tag-$n.png")
    [ "$got" = "$want" ] && ok "$tag: $name ($got)" || bad "$tag: $name: at $got, expected $want"
    [ "$shot" = "$CL $CT $CR $CB" ] || bad "$tag: $name: on the screen the client area is at $shot, for the program at $CL $CT $CR $CB"
    # Windows announces a resize and its end once each; a move is not looked at
    [ "$name" = title ] || { [ $(($(grep -c '^enter' "$LOG") - enter)) = 1 ] && [ $(($(grep -c '^exit' "$LOG") - exits)) = 1 ]; } ||
        bad "$tag: $name: not one WM_ENTERSIZEMOVE and one WM_EXITSIZEMOVE"
}
run() { tag=$1; LOG=$OUT/$tag.txt; (timeout 240 ./wine "$OUT/mouse-resize-probe.exe" 200 $2 >"$LOG" 2>"$OUT/$1.proto" &)
    till 60 'grep -q "^window" "$LOG"' || { bad "$tag: no window"; return 1; }; sleep 2; place; }
if run free; then
    # hx, vy: which edge the drag takes (-1 left or top, 1 right or bottom, 0 neither); way: 1 outwards, -1 back again
    for side in "left -1 0" "right 1 0" "top 0 -1" "bottom 0 1" "top-left -1 -1" "top-right 1 -1" "bottom-left -1 1" "bottom-right 1 1"; do
        set -- $side; name=$1 hx=$2 vy=$3
        for way in 1 -1; do place
            dx=$((hx * way * 42)) dy=$((vy * way * 33))
            case $hx in -1) x=$((L + 1)) ;; 1) x=$((R_ - 2)) ;; *) x=$(((L + R_) / 2)) ;; esac
            case $vy in -1) y=$((T + 1)) ;; 1) y=$((B - 2)) ;; *) y=$(((T + B) / 2)) ;; esac
            drag "$name $([ $way = 1 ] && echo outwards || echo back)" $x $y $dx $dy \
                $((L + (hx < 0 ? dx : 0))) $((T + (vy < 0 ? dy : 0))) $((R_ + (hx > 0 ? dx : 0))) $((B + (vy > 0 ? dy : 0)))
        done
    done
    place; drag title $((L + 120)) $((T + 14)) 60 -45 $((L + 60)) $((T - 45)) $((R_ + 60)) $((B - 45))
fi
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
if run limited limit; then
    place; drag "bottom-right, smaller than allowed" $((R_ - 2)) $((B - 2)) -201 -150 $L $T $((L + 300)) $((T + 200))
    place; drag "bottom-right, larger than allowed" $((R_ - 2)) $((B - 2)) 300 240 $L $T $((L + 500)) $((T + 400))
    place; drag "top-left, smaller than allowed" $((L + 1)) $((T + 1)) 330 270 $((R_ - 300)) $((B - 200)) $R_ $B
    place; drag "top-left, larger than allowed" $((L + 1)) $((T + 1)) -330 -270 $((R_ - 500)) $((B - 400)) $R_ $B
fi
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
if run narrower narrower; then
    place; drag "left, and then narrower by itself" $((L + 1)) $(((T + B) / 2)) -42 0 $((L - 42)) $T $((R_ - 10)) $B
fi
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
export WAYLAND_DEBUG=client
if run twice late; then
    place; l=$L t=$T r=$R_ b=$B y=$(((T + B) / 2)); m1= m2=
    for i in 1 2 3 4 5 6 7; do m1="$m1 move $((l + 1 - 42 * i / 7)) $y sleep 15"; m2="$m2 move $((r - 2 + 42 * i / 7)) $y sleep 15"; done
    pointer move $((l + 1)) $y sleep 150 down sleep 150 $m1 up sleep 40 move $((r - 2)) $y sleep 40 down sleep 110 $m2 up sleep 300 move 640 790; sleep 2; place
    [ "$L $T $R_ $B" = "$((l - 42)) $t $((r + 42)) $b" ] && ok "$tag: left and right at once after it ($L $T $R_ $B)" ||
        bad "$tag: left and right at once after it: at $L $T $R_ $B, expected $((l - 42)) $t $((r + 42)) $b"
    # the places the compositor tells after the second drag has begun: the left edge stays
    moved=$(awk -v l=$((l - 42)) '/-> xdg_toplevel#[0-9]*\.resize\(/ { n++ } n == 2 && /xx_zone_item_v1#[0-9]*\.position\(/ { t++; x = $0; sub( /.*position\(/, "", x ); sub( /,.*/, "", x ); if (x != l) print x } END { if (!t) print "nowhere: no place told" }' "$OUT/twice.proto" | sort -u | tr '\n' ' ')
    [ -z "$moved" ] && ok "$tag: the left edge stays in the second drag" || bad "$tag: the left edge went to $moved in the second drag"
fi
unset WAYLAND_DEBUG
# a program behind the mouse sends the places of earlier steps back: they must not move it
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
for how in slow behind; do
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
if run $how $how; then
    place; l=$L t=$T r=$R_ b=$B y=$(((T + B) / 2)); m1=
    for i in 1 2 3 4 5 6 7; do m1="$m1 move $((l + 1 - 42 * i / 7)) $y sleep 15"; done
    pointer move $((l + 1)) $y sleep 150 down sleep 150 $m1 up sleep 300 move 640 790; sleep 2; place
    [ "$L $T $R_ $B" = "$((l - 42)) $t $r $b" ] && ok "$tag: left, behind the mouse ($L $T $R_ $B)" ||
        bad "$tag: left, behind the mouse: at $L $T $R_ $B, expected $((l - 42)) $t $r $b"
fi; done
# past its limit by the left edge, and at once by the right one: it stays where it is
./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1
if run past limit; then
    place; l=$L t=$T r=$R_ b=$B y=$(((T + B) / 2)); m1= m2=
    for i in 1 2 3 4 5 6 7; do m1="$m1 move $((l + 1 + 150 * i / 7)) $y sleep 15"; m2="$m2 move $((r - 2 + 42 * i / 7)) $y sleep 15"; done
    pointer move $((l + 1)) $y sleep 150 down sleep 150 $m1 up sleep 40 move $((r - 2)) $y sleep 40 down sleep 110 $m2 up sleep 300 move 640 790; sleep 2; place
    [ "$L $T $R_ $B" = "$((r - 300)) $t $((r + 42)) $b" ] && ok "$tag: past its limit by the left edge, then by the right one ($L $T $R_ $B)" ||
        bad "$tag: past its limit by the left edge, then by the right one: at $L $T $R_ $B, expected $((r - 300)) $t $((r + 42)) $b"
fi
[ $RC = 0 ] && echo "PASS wayland mouse-resize" || echo "FAIL wayland mouse-resize"
exit $RC
