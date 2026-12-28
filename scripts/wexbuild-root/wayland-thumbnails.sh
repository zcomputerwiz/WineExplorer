#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-thumbnails.sh: x11-thumbnails.sh's window (thumb-frame.c) in the Wayland session, without a VM: the live thumbnail of a
# window with a frame shows its client and stays in rcDestination of the client, at each scale of SCALES ("1 1.5"), and the
# first Alt+Tab shows the switcher. COMP: labwc of wexcomp, W: the Wine build under test. OUT, WINEPREFIX (made new, removed
# at the end). The last line is PASS or FAIL; alttab-*.png are for looking at.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W (the build under test) or COMP (the compositor) is not set"; exit 2; }
OUT=${OUT:-/root/wlthumbs-out}
export WINEPREFIX=${WINEPREFIX:-/root/wlthumbs-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc wayland-scanner wlr-randr grim python3 x86_64-w64-mingw32-gcc
[ ! -e "$OUT/comp.log" ] || { echo "refusing to run: $OUT holds an earlier run"; exit 2; }
mkdir -p "$OUT" "$TOOLS"
x86_64-w64-mingw32-gcc -municode -o "$OUT/thumb-frame.exe" "$SELF_DIR/../thumb-frame.c" -lgdi32 -luser32 -ldwmapi || exit 2
build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
R=$(mktemp -d /tmp/wex-th-XXXXXX); chmod 700 "$R"; mkdir "$R/cfg"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core><keyboard><keybind key="A-Tab"><action name="None"/></keybind></keyboard></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
cd "$W" || exit 2
finish() { watch_lines "$OUT/comp.log"; ./server/wineserver -k; kill $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
for i in $(seq 60); do [ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ] && break; sleep 0.2; done
[ -S "$R/wex-shell-0" ] || { echo "FAIL the compositor did not start"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1   # as the session sets it
wlr-randr --output HEADLESS-1 --custom-mode 1920x1200 --pos 0,0 >/dev/null 2>&1
lab_step boot ./wine wineboot -i
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects AltTabThumbnails; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
timeout 30 ./server/wineserver -w
bad=0
for scale in ${SCALES:-1 1.5}; do
    wlr-randr --output HEADLESS-1 --scale $scale
    (timeout 900 ./wine explorer.exe /shell >"$OUT/shell-$scale.log" 2>&1 &); sleep 15
    for p in notepad regedit; do (timeout 600 ./wine $p >/dev/null 2>&1 &); sleep 5; done
    grim "$OUT/before-$scale.png"
    # evdev codes: 56 Left Alt, 15 Tab; the picture 1.8 s after the keys go down
    WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" d56 ma d15 u15 s4000 u56 m0 & V=$!
    sleep 1.8; grim "$OUT/alttab-$scale.png"; wait $V
    for p in notepad.exe regedit.exe; do timeout 20 ./wine taskkill /f /im $p >/dev/null 2>&1; done; sleep 2
    timeout 60 ./wine "$OUT/thumb-frame.exe" "Z:${OUT//\//\\}\\live-$scale.txt" live 4 >/dev/null 2>&1 &
    P=$!; for i in $(seq 60); do grep -q "^client\|^failed" "$OUT/live-$scale.txt" 2>/dev/null && break; sleep 0.5; done
    grim "$OUT/live-$scale.png"; wait $P
    python3 - "$OUT" $scale <<'PY' || bad=1
import sys
from PIL import Image, ImageChops
out, scale = sys.argv[1], sys.argv[2]; bad = 0
def check(what, ok, value):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} scale {scale}: {what} ({value})"); bad |= not ok
a, b = (Image.open(f"{out}/{n}-{scale}.png").convert("RGB") for n in ("before", "alttab"))
box = ImageChops.difference(a, b).getbbox()
check("the first Alt+Tab shows the switcher", box and box[2] - box[0] > 200 and box[3] - box[1] > 100, box)
im = Image.open(f"{out}/live-{scale}.png").convert("RGB"); px = im.load(); w, h = im.size
def bbox(c, x0, y0, x1, y1):
    p = [(x, y) for y in range(y0, y1) for x in range(x0, x1) if max(abs(px[x, y][i] - c[i]) for i in range(3)) < 13]
    return (min(x for x, y in p), min(y for x, y in p), max(x for x, y in p) + 1, max(y for x, y in p) + 1) if p else None
teal = bbox((0, 160, 160), 0, 0, w, h)
if not teal: check("the teal window is there", False, teal); sys.exit(1)
mag = bbox((255, 0, 255), *teal)
if not mag: check("the thumbnail shows the source's client", False, f"teal {teal}"); sys.exit(1)
# at 1.5 the shell gives the window 1.5 times its size, in Win32 pixels as well: rcDestination stays what it is
rel = [mag[i] - teal[i % 2] for i in range(4)]
check("the source's client, left, right and bottom", all(abs(rel[i] - t) <= 6 for i, t in ((0, 23), (2, 217), (3, 137))), rel)
check("a caption above it", 26 <= rel[1] <= 60, rel[1])
def at(x, y): return px[teal[0] + x, teal[1] + y]
def teal_at(x, y): return max(abs(at(x, y)[i] - (0, 160, 160)[i]) for i in range(3)) < 13
check("the caption is drawn", not teal_at(120, 24), at(120, 24))
for name, x, y in (("above", 120, 14), ("left of", 14, 100), ("right of", 226, 100), ("below", 120, 146)):
    check(f"nothing {name} it", teal_at(x, y), at(x, y))
sys.exit(bad)
PY
    ./server/wineserver -k; sleep 2
done
[ $bad = 0 ] && { echo "PASS wayland thumbnails"; exit 0; }
echo "FAIL wayland thumbnails"; exit 1
