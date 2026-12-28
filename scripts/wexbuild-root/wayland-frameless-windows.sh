#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-frameless-windows.sh: windows without a frame that draw themselves once stay on the screen in the Wayland session
# (BINT-114), without a VM: headless wexcomp, explorer /shell, frameless-windows-probe.c, pictures with grim. They are looked
# for when another window has the front, after one was moved, and when the window behind them is hidden. The program itself
# checks that a window shown without being activated leaves the active window alone.
# COMP and W: the compositor and the wow64 build under test. PROBE_CC: i686-w64-mingw32-gcc for a 32-bit program. OUT: a
# folder that does not exist yet; the pictures and the prefix go there, and nothing is removed. The last line is PASS or
# FAIL. About a minute.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlframeless-out}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools grim wlr-randr python3 "$PROBE_CC"
R=$OUT/run; mkdir -p "$R/cfg"; chmod 700 "$R"
"$PROBE_CC" -O2 -municode -o "$OUT/probe.exe" "$SELF_DIR/../frameless-windows-probe.c" -lgdi32 -luser32 || exit 2
export WINEPREFIX=$OUT/pfx XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1
export WEX_SHELL_SOCKET=wex-shell-0 WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { watch_lines "$OUT/comp.log"; (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; }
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
(timeout 90 ./wine "$OUT/probe.exe" >"$OUT/probe.txt" 2>"$OUT/probe.err" &)
for s in front moved alone; do
    till 120 'tr -d "\r" <"$OUT/probe.txt" | grep -qx '$s || { RC=1; echo "FAIL $s: the program did not come to it"; break; }
    sleep 1; grim "$OUT/$s.png"
    python3 - "$OUT/$s.png" $s <<'PY' || RC=1
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); stage = sys.argv[2]; bad = 0
wanted = {"active before": (90, 90 if stage == "front" else 210, (0, 0, 255)), "with a picture set before it was shown": (250, 90, (255, 0, 0)),
          "shown without being activated": (410, 90, (255, 255, 0)), "hidden and shown again": (570, 90, (0, 255, 255)), "with a frame": (350, 350, (255, 255, 255))}
if stage == "front": wanted["behind"] = (650, 450, (0, 128, 0))
if stage == "moved": wanted["behind, where the first one was"] = (90, 90, (0, 128, 0))
for name, (x, y, want) in wanted.items():
    got = im.getpixel((x, y)); bad |= got != want
    print("PASS" if got == want else "FAIL", f"{stage}: the window {name}: {got}" + ("" if got == want else f", expected {want}"))
if stage == "alone":
    got = im.getpixel((650, 450)); bad |= got == (0, 128, 0); print("FAIL" if got == (0, 128, 0) else "PASS", f"alone: the window behind is gone: {got}")
sys.exit(bad)
PY
done
till 60 'tr -d "\r" <"$OUT/probe.txt" | grep -qx end' && echo "PASS the program ended by itself" || { RC=1; echo "FAIL the program did not end by itself"; }
tr -d '\r' <"$OUT/probe.txt" | sed -n 's/^focus \(PASS\|FAIL\)/\1 focus/p'
[ "$(grep -c '^focus PASS' "$OUT/probe.txt")" = 5 ] || { RC=1; echo "FAIL focus: not all 5 checks passed"; }
[ $RC = 0 ] && echo "PASS wayland frameless-windows" || echo "FAIL wayland frameless-windows"
exit $RC
