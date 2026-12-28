#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-drag-monitors.sh: a Windows program's window is dragged by its title from a monitor at 100 % to one at 150 % and
# back in the Wayland session (BINT-109), without a VM. Headless wexcomp, explorer /shell, mouse-resize-probe.c, a virtual
# pointer (wex-vpointer.c). After every drag the window is where the pointer has let it go, for the program and in a
# picture, and it has asked the compositor for no place of its own. Then the same with a program that is slow to take each
# new place, with two that know nothing of the DPI (Wine enlarges them with LOGPIXELS=120 or 144), one that moves itself
# away and back, one that knows the DPI of each monitor, one that snaps and one that refuses to be moved: for these two the
# program and the screen must agree. At the end the second monitor gets another scale.
# COMP and W: the compositor and the wow64 build under test. WLR_RENDERER as for wayland-mouse-resize.sh. PROBE_CC.
# LOGPIXELS. TRIPS: round trips of each program (4). OUT: a folder that does not exist yet; the prefix goes there too, and
# nothing is removed. The last line is PASS or FAIL. About eight minutes.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wldrag-out}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
export WINEPREFIX=$OUT/pfx
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools gcc wayland-scanner grim wlr-randr python3 "$PROBE_CC"
mkdir -p "$OUT/run/cfg"
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
"$PROBE_CC" -municode -o "$OUT/mouse-resize-probe.exe" "$SELF_DIR/../mouse-resize-probe.c" -lgdi32 -luser32 || exit 2
R=$OUT/run; chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=2 WEX_SHELL_SOCKET=wex-shell-0
export WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
cat >"$R/cfg/rc.xml" <<'END'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>server</decoration></core>
  <resistance><screenEdgeStrength>0</screenEdgeStrength><windowEdgeStrength>0</windowEdgeStrength></resistance>
</labwc_config>
END
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { watch_lines "$OUT/comp.log"; (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 --scale 1
wlr-randr --output HEADLESS-2 --on --custom-mode 1280x800 --pos 1280,0 --scale 1.5
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
[ -z "$LOGPIXELS" ] || lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $LOGPIXELS /f
timeout 30 ./server/wineserver -w
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
(timeout 900 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 15
pointer() { "$VP" 2133 800 "$@" >>"$OUT/pointer.log" 2>&1; }
place() { read -r _ L T R_ B _ CL CT CR CB < <(grep '^window' "$LOG" | tail -1 | tr -d '\r'); }
blue() { python3 - "$1" <<'PY'
import sys
from PIL import Image, ImageChops
r, g, b = Image.open(sys.argv[1]).convert("RGB").split()
low, high = (lambda v: 255 if v < 40 else 0), (lambda v: 255 if v > 215 else 0)
print(*(ImageChops.multiply(ImageChops.multiply(r.point(low), g.point(low)), b.point(high)).getbbox() or (0, 0, 0, 0)))
PY
}
near() { local d=$(($1 - $2)); [ ${d#-} -le 3 ]; }
requests() { grep -c 'xx_zone_item_v1#[0-9]*\.set_position' "$OUT/$tag.wl"; }
# the window's client area on the screen is where the program has it: agree MONITOR TEXT
agree() { local m=$1 x0 y0 x1 y1 off=$((($1 - 1) * 1280)); grim -o HEADLESS-$m "$OUT/$tag-$n.png"; read -r x0 y0 x1 y1 <<<"$(blue "$OUT/$tag-$n.png")"
    near $((x0 + off)) $CL && near $y0 $CT && near $((x1 + off)) $CR && near $y1 $CB && ok "$tag, $2: on the screen at the same place" ||
        bad "$tag, $2: on monitor $m the client area is at $x0 $y0 $x1 $y1, for the program at $CL $CT $CR $CB"; }
# Win32 pixels to the layout, in which the second monitor is 853 wide, and back
lx() { [ $1 -lt 1280 ] && echo $1 || echo $((1280 + ($1 - 1280) * 2 / 3)); }
ly() { [ $1 -lt 1280 ] && echo $2 || echo $(($2 * 2 / 3)); }
# drag MONITOR X Y: the title is taken and let go so that the window's corner is at X,Y in the layout, on that monitor
n=0
drag() { local m=$1 x=$2 y=$3 gx gy i a wl wt r=$(requests); n=$((n + 1)); place
    local ox=$(lx $L) oy=$(ly $L $T); gx=$((ox + 60)) gy=$((oy + 9)); a=(move $gx $gy sleep 200 down sleep 150)
    for i in 1 2 3 4 5 6 7 8; do a+=(move $((gx + (x - ox) * i / 8)) $((gy + (y - oy) * i / 8)) sleep 35); done
    pointer "${a[@]}" up sleep 300 move 640 790; sleep 3; place
    wl=$x wt=$y; [ $m = 1 ] || wl=$((1280 + (x - 1280) * 3 / 2)) wt=$((y * 3 / 2))
    r=$(($(requests) - r))
    case $tag in snap|refuse) [ $L -ge 1280 ] && m=2 || m=1; echo "NOTE $tag, drag $n: $r requests, at $L,$T" ;; *)
        near $L $wl && near $T $wt && ok "$tag, drag $n to monitor $m: at $L,$T" || bad "$tag, drag $n to monitor $m: at $L,$T, let go at $wl,$wt"
        case $tag in plain|slow|old|old-slow) [ $r = 0 ] && ok "$tag, drag $n: it asked for no place" || bad "$tag, drag $n: it asked for a place $r times" ;;
            *) echo "NOTE $tag, drag $n: $r requests" ;; esac ;;
    esac; agree $m "drag $n"; }
run() { local i; tag=$1; LOG=$OUT/$tag.txt; n=0; (WAYLAND_DEBUG=client timeout 400 ./wine "$OUT/mouse-resize-probe.exe" 380 $2 >"$LOG" 2>"$OUT/$tag.wl" &)
    till 60 'grep -q "^window" "$LOG"' || { bad "$tag: no window"; return 1; }; sleep 3
    for i in $(seq ${3:-${TRIPS:-4}}); do drag 2 $((1380 + i * 20)) $((60 + i * 10)); drag 1 $((100 + i * 30)) $((80 + i * 12)); done
    [ "$4" ] || end_probe; }
end_probe() { ./wine taskkill /f /im mouse-resize-probe.exe >/dev/null 2>&1; sleep 1; }
run plain plain; run slow heavy; run old "plain unaware" 2; run old-slow "heavy unaware" 2; run hop hop 2; run aware aware 2; run snap snap 2; run refuse refuse 1
# the window lies where the compositor has put it, and its monitor gets another scale
# (the shell resizes a framed window for it; a window without a frame keeps its size and must be placed all the same)
for k in plain bare; do run scale-$k $k 1 stay || continue; drag 2 1400 70
    for s in 1.25 1.5; do n=$((n + 1)); wlr-randr --output HEADLESS-2 --scale $s 2>/dev/null; sleep 4; place; agree 2 "its monitor at $s"; done; end_probe
done
grep -h '^dpi' "$OUT/aware.txt" | tr -d '\r' | sort | uniq -c | sed 's/^ */NOTE aware: WM_DPICHANGED, times and DPI: /'
[ $RC = 0 ] && echo "PASS wayland drag-monitors" || echo "FAIL wayland drag-monitors"
exit $RC
