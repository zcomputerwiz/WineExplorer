#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-foreign-views.sh: a window whose views another process draws, as programs with a WebView2 have them (BGFX-75), in the
# Wayland session without a VM: headless wexcomp, explorer /shell, foreign-view-probe.c, pictures with grim. A view whose parent
# is hidden goes from the screen while its process goes on drawing, and there is a mouse pointer over such a view. Then two threads that draw
# into one window: the picture of the first one does not come back when the window is moved (BGFX-76). Which of the
# two is on top while both are shown is not checked: the driver does not keep that order yet (BGFX-75, open half).
# COMP and W: the compositor and the wow64 build under test. PROBE_CC: i686-w64-mingw32-gcc for a 32-bit program. OUT: a
# folder that does not exist yet; the pictures and the prefix go there, and nothing is removed. The last line is PASS or
# FAIL. About a minute.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlforeign-out}; TOOLS=${TOOLS:-$OUT/tools}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools gcc wayland-scanner grim wlr-randr python3 "$PROBE_CC"
R=$OUT/run; mkdir -p "$R/cfg" "$TOOLS"; chmod 700 "$R"
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
"$PROBE_CC" -O2 -o "$OUT/probe.exe" "$SELF_DIR/../foreign-view-probe.c" -lopengl32 -lgdi32 -luser32 || exit 2
export WINEPREFIX=$OUT/pfx XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1
export WEX_SHELL_SOCKET=wex-shell-0 WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 --scale 1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 12
RC=0
(timeout 60 ./wine "$OUT/probe.exe" >"$OUT/probe.txt" 2>"$OUT/probe.err" &)
for s in both hidden; do
    till 120 'tr -d "\r" <"$OUT/probe.txt" | grep -qx '$s || { RC=1; echo "FAIL $s: the program did not come to it"; break; }
    [ $s = both ] && x=340 || x=360
    "$VP" 1280 800 move $((x - 20)) 330 sleep 100 move $x 350 sleep 700 >>"$OUT/pointer.log" 2>&1
    grim "$OUT/$s.png"; grim -c "$OUT/$s-pointer.png"
    python3 - "$OUT/$s" $x <<'PY' || RC=1
import sys
from PIL import Image
name, x = sys.argv[1], int(sys.argv[2]); stage = name.rsplit("/", 1)[1]
want = [(0, 255, 0)] + [(255, 0, 0)] * (stage == "both")
got = Image.open(name + ".png").convert("RGB").getpixel((450, 450))
print("PASS" if got in want else "FAIL", f"{stage}: the view: {got}" + ("" if got in want else f", expected {want}"))
box = Image.open(name + "-pointer.png").convert("RGB").crop((x - 24, 326, x + 24, 374)).tobytes()
drawn = sum(box[i:i + 3] != bytes(got) for i in range(0, len(box), 3))
print("PASS" if drawn > 40 else "FAIL", f"{stage}: a pointer over it, {drawn} pixels")
sys.exit(got not in want or drawn <= 40)
PY
done
till 60 'tr -d "\r" <"$OUT/probe.txt" | grep -qx end' && echo "PASS the program ended by itself" || { RC=1; echo "FAIL the program did not end by itself"; }
(timeout 60 ./wine "$OUT/probe.exe" threads >"$OUT/threads.txt" 2>"$OUT/threads.err" &)
till 120 'tr -d "\r" <"$OUT/threads.txt" | grep -qx moved' && sleep 0.5 && grim "$OUT/moved.png" && python3 - "$OUT/moved.png" <<'PY' || RC=1
import sys
from PIL import Image
got = Image.open(sys.argv[1]).convert("RGB").getpixel((350, 350))
print("PASS" if got == (0, 255, 0) else "FAIL", f"two threads, one window: the last picture stays: {got}")
sys.exit(got != (0, 255, 0))
PY
[ $RC = 0 ] && echo "PASS wayland foreign-views" || echo "FAIL wayland foreign-views"
exit $RC
