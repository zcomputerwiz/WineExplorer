#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# taskbar-icons.sh: the taskbar's buttons show the icons of other programs' windows (BINT-176), without a VM: a folder, My
# Computer, the registry editor, the task manager, a program whose window class has a large icon only (class-icon-client.c), and
# Notepad; every icon is a picture and no two are the same. SESSION=x11 (Xvfb) or wayland (COMP: the compositor). The first two
# are windows of one program: from the program they would get the same icon.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About a minute.
SESSION=${SESSION:-x11}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -n "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
OUT=${OUT:-/root/baricons-out}
export WINEPREFIX=${WINEPREFIX:-/root/baricons-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc python3
[ $SESSION = x11 ] && need_tools Xvfb import || need_tools grim wlr-randr
python3 -c 'import PIL' 2>/dev/null || { echo "refusing to run: python3 has no PIL (python3-pil)"; exit 2; }
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
build_pe class-icon-client
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
R=$(mktemp -d /tmp/wex-bi-XXXXXX); chmod 700 "$R"; SPID=
finish() { ./server/wineserver -k; [ "$SPID" ] && kill $SPID; rm -rf "${R:?}" "${WINEPREFIX:?}"; }
trap finish EXIT
if [ $SESSION = x11 ]; then
    Xvfb -displayfd 3 -screen 0 1280x800x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
    SPID=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display")
    shot() { import -window root "$OUT/$1.png"; }
else
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    mkdir -p "$R/cfg"
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
    SPID=$!
    till 40 '[ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
    shot() { grim "$OUT/$1.png"; }
fi
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15; shot bar-0
i=0
# Notepad last: the button of the active window is pressed, which alone makes a different picture
for p in 'explorer C:\windows' 'explorer ::{20D04FE0-3AEA-1069-A2D8-08002B30309D}' regedit taskmgr "Z:$TOOLS/class-icon-client.exe" notepad; do
    (timeout 600 ./wine $p >/dev/null 2>&1 &)
    sleep 6; i=$((i + 1)); shot bar-$i
done
python3 - "$OUT" $i <<'PY'
import sys
from PIL import Image
out, n = sys.argv[1], int(sys.argv[2])
image = Image.open(f"{out}/bar-{n}.png").convert("RGB")
empty = Image.open(f"{out}/bar-0.png").convert("RGB")
W, H = image.size
y = H - 15                                            # the middle of Luna's taskbar
changed = [x for x in range(110, W - 120) if image.getpixel((x, y)) != empty.getpixel((x, y))]
if not changed: print("FAIL no button on the taskbar"); sys.exit(1)
left, width, bad, icons = changed[0], 160, 0, []     # taskband.c: a button is 160 wide while there is room
for i in range(n):
    x = left + i * width
    icon = image.crop((x + 3, H - 26, x + 21, H - 4)); icon.save(f"{out}/icon-{i}.png")
    colours = len(icon.getcolors(1000))
    same = [j for j, other in enumerate(icons) if other.tobytes() == icon.tobytes()]
    icons.append(icon)
    wrong = colours < 12 or same
    if i == n - 2:                                    # class-icon-client's is green
        wrong = icon.getpixel((9, 11))[1] < 150 or icon.getpixel((9, 11))[0] > 80
        colours = f"{icon.getpixel((9, 11))}, {colours}"
    bad |= bool(wrong)
    print(f"{'FAIL' if wrong else 'PASS'} button {i + 1}: {colours} colours" + (f", the same picture as button {same[0] + 1}" if same else ""))
image.crop((0, H - 30, W, H)).resize((W * 2, 60), 0).save(f"{out}/bar.png")
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS taskbar-icons $SESSION"; exit 0; }
echo "FAIL taskbar-icons $SESSION"; exit 1
