#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-dwm-frame.sh: the frames of x11-dwm-frame.sh under wexcomp, without a VM: border, shadows and round corners are
# those measured on Windows (dwm-frame-check.py, the same checks as in the X11 session), and the band around the visible
# frame still takes the mouse for resizing. Headless wexcomp, explorer /shell with all DWM settings on; pictures with grim.
# COMP and W: the compositor and the wow64 build under test. WLR_RENDERER: pixman (default) or gles2 with a SceneFX build
# of wexcomp. PROBE_CC as in x11-dwm-frame.sh. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or
# FAIL. About six minutes.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wldwmframe-out}
export WINEPREFIX=${WINEPREFIX:-/root/wldwmframe-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools gcc pkg-config grim wlr-randr convert python3 "$PROBE_CC"
mkdir -p "$OUT"; rm -f "$OUT"/*.png "$OUT"/*.txt
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
"$PROBE_CC" -municode -Wl,--major-subsystem-version=6,--minor-subsystem-version=0 -o "$OUT/dwm-frame-probe.exe" \
    "$SELF_DIR/../dwm-frame-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
"$PROBE_CC" -municode -Wl,--major-subsystem-version=5,--minor-subsystem-version=2 -o "$OUT/dwm-frame-old.exe" \
    "$SELF_DIR/../dwm-frame-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
R=$(mktemp -d /tmp/wex-wdf-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
export WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
mkdir -p "$R/cfg"
cat >"$R/cfg/rc.xml" <<'END'
<?xml version="1.0"?>
<labwc_config>
  <core><decoration>none</decoration></core>
</labwc_config>
END
gcc -shared -fPIC -o "$OUT/output-damage-log.so" "$SELF_DIR/../output-damage-log.c" $(pkg-config --cflags wlroots-0.18) -DWLR_USE_UNSTABLE -ldl &&
    "$PROBE_CC" -municode -o "$OUT/small-damage-probe.exe" "$SELF_DIR/../small-damage-probe.c" -lgdi32 -luser32 || exit 2
OUTPUT_DAMAGE_LOG=$OUT/damage.txt LD_PRELOAD=$OUT/output-damage-log.so "$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { watch_lines "$OUT/comp.log"; (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800 >/dev/null 2>&1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
timeout 30 ./server/wineserver -w
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
(cat "$SELF_DIR/../../src/resources/themes/Classic.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/WexModern.theme"
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
(timeout 900 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 15
(timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\WexModern.theme' >/dev/null 2>&1 &); sleep 10
./wine reg delete 'HKCU\Software\Microsoft\Windows\DWM' /v ColorizationColor /f >/dev/null 2>&1
pointer() { "$VP" 1280 800 "$@" >>"$OUT/pointer.log" 2>&1; }
pointer move 640 785   # it is in the pictures: over the taskbar, where nothing is compared
two() { local tag=$1
    (timeout 60 ./wine "$OUT/${PROBE:-dwm-frame-probe}.exe" 6 $2 $3 >"$OUT/$tag.txt" 2>/dev/null &)
    till 60 'grep -q height "$OUT/'$tag'.txt"' || bad "$tag: no window"; sleep 1.5; grim -o HEADLESS-1 "$OUT/$tag.png"; sleep 7; }
two round round; two square square; two small small; two moved round moved; two plain plain; two large large; two dark dark; two own own; two fixed fixed
PROBE=dwm-frame-old; two fixed-old fixed; PROBE=
two plain-red plain 2020C0; two own-red own 2020C0; two plain-none plain FFFFFFFE; two own-none own FFFFFFFE; two max max
python3 "$SELF_DIR/dwm-frame-check.py" "$OUT" || RC=1
p=$(convert "$OUT/max.png" -crop 1x1+600+0 -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | head -1)
[ "$p" = '#F3F3F3' ] && ok "maximized: the title reaches the top" || bad "maximized: the top row is $p"
# the band around the visible frame, 893 to 900 here, belongs to the window: dragging it by 50 pixels makes the window wider
(timeout 60 ./wine "$OUT/dwm-frame-probe.exe" 12 plain >"$OUT/drag.txt" 2>/dev/null &)
till 60 'grep -q height "$OUT/drag.txt"' || bad "drag: no window"
pointer move 896 220 sleep 300 down sleep 300 move 920 220 sleep 200 move 946 220 sleep 300 up sleep 700
pointer move 303 220 sleep 300 down sleep 300 move 280 220 sleep 40 move 253 220 up sleep 300 move 640 785   # the last step and the end at once
sleep 2; grim -o HEADLESS-1 "$OUT/drag.png"
gray() { convert "$OUT/drag.png" -crop 1x1+$1+220 -depth 8 txt:- | sed -n 's/.*#\(..\)[0-9A-F]* .*/\1/p' | tail -1; }
got="$(gray 892) $(gray 942)"
[ "${got% *}" = FF ] && [ $((16#${got#* })) -lt 200 ] && ok "dragged by the invisible band: the frame's right edge has moved ($got)" ||
    bad "dragged by the invisible band: the frame's right edge is not 50 pixels further ($got)"
got="$(gray 307) $(gray 257)"
[ "${got% *}" = FF ] && [ $((16#${got#* })) -lt 200 ] && ok "the same quickly on the left ($got)" ||
    bad "dragged quickly on the left: the frame's left edge is not 50 pixels further ($got)"
# no seams between the pieces of the shadow: below the frame its darkness changes by little from one column to the next
got=$(python3 - "$OUT/dark.png" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("L")
row = [im.getpixel((x, 350)) for x in range(311, 889)]; col = [im.getpixel((897, y)) for y in range(112, 334)]
print(max(max(abs(a - b) for a, b in zip(l, l[1:])) for l in (row, col)))
PY
)
[ "${got:-99}" -le 4 ] && ok "no seams in the shadow (steps of at most $got)" || bad "a seam in the shadow (a step of $got)"
# a window that changes 10x10 pixels: no more than these are drawn again, and sent to a GPU
small() { local from
    (timeout 60 ./wine "$OUT/small-damage-probe.exe" 12 >"$OUT/small.txt" 2>/dev/null &)
    till 60 'grep -q ready "$OUT/small.txt"' || { bad "at $1 %: no window that changes"; return; }
    sleep 1; from=$(wc -l <"$OUT/damage.txt"); sleep 4
    tail -n +$((from + 1)) "$OUT/damage.txt" | python3 -c '
import sys, statistics
seen = {}
for line in sys.stdin: seen.setdefault(line.split()[1], []).append(int(line.split()[2]))
frame = statistics.median(seen.get("frame", [0])); sent = statistics.median(seen.get("upload", []) + seen.get("texture", []) or [0])
ok = 0 < frame <= 1000 and (sys.argv[2] == "pixman" or 0 < sent <= 1000)
print("PASS" if ok else "FAIL", f"at {sys.argv[1]} %: a change of 10x10 pixels draws {frame:.0f} pixels again and sends {sent:.0f}"); sys.exit(not ok)
' "$1" "$WLR_RENDERER" || RC=1
    sleep 9; }
small 100
# at a scale that is no whole number (here with programs for 96 DPI) the frame ends between logical pixels: still sharp, and
# the border whole. The modes are multiples of the scale: grim resizes the picture otherwise.
for mode in "125 1600x1000" "150 1920x1200" "175 1680x1050"; do
    set -- $mode; pc=$1
    wlr-randr --output HEADLESS-1 --custom-mode $2 --scale ${pc:0:1}.${pc:1} >/dev/null 2>&1; sleep 3
    two scaled$pc dark
    [ $pc = 175 ] || small $pc
    python3 - "$OUT/scaled$pc" $pc <<'PY' || RC=1
import sys
from PIL import Image
o = sys.argv[1]; scale = int(sys.argv[2]) / 100; im = Image.open(o + ".png").convert("L"); px = im.getpixel
said = {line.split()[0]: [int(v) for v in line.split()[1:5]] for line in open(o + ".txt") if line.startswith(("window", "bounds"))}
l, t, r, b = said["bounds"]
# the window itself begins at a logical pixel: at 150 % y 100 is 66.67, so 67, so 100.5, so 101
move = [int(int(v / scale + 0.5) * scale + 0.5) - v for v in said["window"][:2]]
l += move[0]; r += move[0]; t += move[1]; b += move[1]
x, y = (l + r) // 2 + 100, (t + b) // 2; rc = 0
def check(ok, text):
    global rc
    print("PASS" if ok else "FAIL", f"at {sys.argv[2]} %:", text); rc |= not ok
title = {px((i, j)) for i in range(l + 4, l + 60) for j in range(t + 4, t + 26)}
check(title == {32, 255}, f"the title is not blurred (values {sorted(title)[:8]})")
for name, at in (("left", lambda d: (l + d, y)), ("right", lambda d: (r - 1 - d, y)), ("bottom", lambda d: (x, b - 1 - d))):
    v = [px(at(d)) for d in (0, 1, 2)]
    check(v[0] < 200 and v[1:] == [255, 255], f"{name}: one pixel of border, then the window {v}")
v = [px((x, t + d)) for d in (0, 1, 2)]
check(v[0] > 60 and v[1:] == [32, 32], f"top: one pixel of border, then the title {v}")
sys.exit(rc)
PY
done
[ $RC = 0 ] && echo "PASS wayland dwm-frame" || echo "FAIL wayland dwm-frame"
exit $RC
