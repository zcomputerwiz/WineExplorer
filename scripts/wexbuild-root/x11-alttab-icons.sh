#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-alttab-icons.sh: Alt+Tab in the X11 session shows an icon for the windows of other programs (row 4 of the visual audit of
# 2026-12-22), without a VM: Notepad, the registry editor, the task manager and a folder window; every icon is a picture and no two
# are the same. W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11icons-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11icons-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import python3
python3 -c 'import PIL' 2>/dev/null || { echo "refusing to run: python3 has no PIL (python3-pil)"; exit 2; }
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/*.png
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
titles=("Untitled - Notepad" "Registry Editor" "Windows Task Manager" "windows")
i=0
for p in notepad regedit taskmgr 'explorer C:\windows'; do
    (timeout 600 ./wine $p >/dev/null 2>&1 &)
    till 60 'xdotool search --name "^${titles[$i]}$" >/dev/null 2>&1' || { echo "FAIL no window \"${titles[$i]}\""; echo "FAIL x11 alttab-icons"; exit 1; }
    i=$((i + 1)); sleep 2
done
sleep 2; import -window root "$OUT/before.png"
xdotool keydown alt; sleep 0.3; xdotool key Tab; sleep 1.5
import -window root "$OUT/alttab.png"
xdotool keyup alt
python3 - "$OUT" ${#titles[@]} <<'PY'
import sys
from PIL import Image, ImageChops
out, n = sys.argv[1], int(sys.argv[2])
before, shown = (Image.open(f"{out}/{f}.png").convert("RGB") for f in ("before", "alttab"))
# the switcher is what changed in the middle of the screen (the taskbar's clock is not)
middle = (200, 100, 1080, 700)
box = ImageChops.difference(before.crop(middle), shown.crop(middle)).getbbox()
if not box or box[2] - box[0] < 48 * n or box[3] - box[1] < 60:
    print(f"FAIL Alt+Tab shows no switcher ({box})"); sys.exit(1)
x, y = 200 + (box[0] + box[2]) / 2, 100 + box[1] + 35   # alttab.c: places of 48 px in the middle, the icon 8 + 4 + 4 px below the frame
icons, bad = [], 0
for i in range(n):
    cx = int(x + (i - (n - 1) / 2) * 48)
    icon = shown.crop((cx - 14, int(y) - 14, cx + 14, int(y) + 14)); icon.save(f"{out}/icon-{i}.png")
    colours = len(icon.getcolors(1000))
    same = [j for j, other in enumerate(icons) if other.tobytes() == icon.tobytes()]
    icons.append(icon)
    if colours < 12 or same: bad = 1
    print(f"{'FAIL' if colours < 12 or same else 'PASS'} place {i + 1}: {colours} colours" + (f", the same picture as place {same[0] + 1}" if same else ""))
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS x11 alttab-icons"; exit 0; }
echo "FAIL x11 alttab-icons"; exit 1
