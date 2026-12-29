#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-screen-read.sh: a program that copies from the screen (GetDC( NULL ), GetPixel) gets it in the Wayland session (BINT-180):
# headless wexcomp with two outputs, screen-read-probe.c, 64 and 32 bit, and grim's pictures of the outputs to compare with, each
# pixel. LAYOUTS: "plain" (side by side), "scaled" (the second one at 150 %), "turned" (by 90 degrees) and "turned270". COMP and W: the compositor and the
# Wine build under test. Then the pointer is moved where no window of Wine's is, on both outputs, and GetCursorPos must know it (BINT-129). OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About a minute.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlscreenread-out}
export WINEPREFIX=${WINEPREFIX:-/root/wlscreenread-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc wayland-scanner grim wlr-randr python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; rm -f "${OUT:?}"/*.ppm "${OUT:?}"/*.raw "${OUT:?}"/*.txt
x86_64-w64-mingw32-gcc -municode -o "$OUT/read64.exe" "$SELF_DIR/../screen-read-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
i686-w64-mingw32-gcc -municode -o "$OUT/read32.exe" "$SELF_DIR/../screen-read-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
R=$(mktemp -d /tmp/wex-read-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=2 WEX_SHELL_SOCKET=wex-shell-0
export WLR_RENDERER_ALLOW_SOFTWARE=1 WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
mkdir -p "$R/cfg"
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { rm -f "$R"/*-client; (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz --pos 0,0 --scale 1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
cat >"$OUT/compare.py" <<'EOF'
import sys
raw, log, *pictures = sys.argv[1:]
lines = [l.split() for l in open(log)]
vx, vy, vw, vh = [list(map(int, l[1:5])) for l in lines if l[:1] == ['virtual']][0]
monitors = [list(map(int, l[1:5])) for l in lines if l[:1] == ['monitor']]
data = open(raw, 'rb').read()
bad = 0
for (left, top, right, bottom), name in zip(sorted(monitors), pictures):
    f = open(name, 'rb')
    assert f.readline() == b'P6\n'
    w, h = map(int, f.readline().split()); f.readline()
    want = f.read()
    label = '%s: the picture of the monitor %d,%d-%d,%d' % (sys.argv[2].split('/')[-1][:-4], left, top, right, bottom)
    if (w, h) != (right - left, bottom - top):
        print('FAIL %s: grim has %dx%d' % (label, w, h)); bad = 1; continue
    wrong = 0
    for y in range(h):
        row = data[((y + top - vy) * vw + left - vx) * 4:][:w * 4]
        ref = want[y * w * 3:(y + 1) * w * 3]
        if row[0::4] != ref[2::3] or row[1::4] != ref[1::3] or row[2::4] != ref[0::3]:
            wrong += sum(row[x * 4 + 2 - c] != ref[x * 3 + c] for x in range(w) for c in range(3))
    colours = len({want[i:i + 3] for i in range(0, len(want), 3)})
    ok = not wrong and colours > 1000
    print('%s %s is the compositor\'s (%d values differ, %d colours)' % ('PASS' if ok else 'FAIL', label, wrong, colours))
    bad |= not ok
sys.exit(bad)
EOF
bad=0
for layout in ${LAYOUTS:-plain scaled turned turned270}; do
    case $layout in
    plain) set -- --scale 1 --transform normal ;;
    scaled) set -- --scale 1.5 --transform normal ;;
    turned) set -- --scale 1 --transform 90 ;;
    turned270) set -- --scale 1 --transform 270 ;;
    esac
    wlr-randr --output HEADLESS-2 --on --custom-mode 1200x900@60Hz --pos 1280,0 "$@"; sleep 3
    for bits in 64 32; do
        [ $bits = 64 ] || [ $layout = plain ] || continue
        log=$OUT/$layout-$bits.txt; raw=$OUT/$layout-$bits.raw
        timeout 90 ./wine "$OUT/read$bits.exe" "Z:${log//\//\\}" "Z:${raw//\//\\}" 4 >/dev/null 2>&1 &
        P=$!
        till 120 'grep -q "^done" "$log" 2>/dev/null' || { echo "FAIL $layout $bits bit: the program does not end"; bad=1; }
        for o in 1 2; do grim -t ppm -o HEADLESS-$o "$OUT/$layout-$bits-$o.ppm"; done
        wait $P
        tr -d '\r' <"$log" | sed -n "s/^\(PASS\|FAIL\) /\1 $layout $bits bit: /p; /^50 times/p"
        grep -q '^FAIL' "$log" && bad=1
        tr -d '\r' <"$log" >"$log.lf"; mv "$log.lf" "$log"
        python3 "$OUT/compare.py" "$raw" "$log" "$OUT/$layout-$bits-1.ppm" "$OUT/$layout-$bits-2.ppm" || bad=1
    done
done
wlr-randr --output HEADLESS-2 --on --custom-mode 1200x900@60Hz --pos 1280,0 --scale 1.5 --transform normal; sleep 2
(timeout 60 ./wine "$OUT/read64.exe" cursor "Z:${OUT//\//\\}\\cursor.txt" >/dev/null 2>&1 &)
till 20 '[ -s "$OUT/cursor.txt" ]'
# the place in the layout (2080x800: 1280, and 1200 at 150 %), and the Win32 pixel there
while read x y want; do
    "$TOOLS/wex-vpointer" 2080 800 move $((x - 9)) $y sleep 50 move $x $y >"$OUT/pointer.log" 2>&1; sleep 1
    got=$(tr -d '\r' <"$OUT/cursor.txt" | tail -1)
    # half a logical pixel of rounding on the way
    if awk -v g="$got" -v w="$want" 'BEGIN { split(g, a); split(w, b); exit !(a[1] - b[1] <= 1 && b[1] - a[1] <= 1 && a[2] - b[2] <= 1 && b[2] - a[2] <= 1) }'
    then echo "PASS the pointer at $x,$y of the layout is at $got"; else echo "FAIL the pointer at $x,$y of the layout is at $got, expected $want"; bad=1; fi
done <<'EOP'
100 200 100 200
1200 700 1200 700
1300 40 1310 60
2000 500 2360 750
640 400 640 400
EOP
[ $bad = 0 ] && { echo "PASS wayland screen-read"; exit 0; }
echo "FAIL wayland screen-read (pictures in $OUT)"; exit 1
