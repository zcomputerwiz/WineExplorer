#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fluent-style.sh: the Fluent visual style in the X11 session, without a VM: its colours, font and controls after a live
# change of theme, the shell's bar as without a style, and Classic, Luna and Aero as they were after the way back.
# W: the Wine build under test. BITS=32: the programs are 32-bit ones. DPI=144: at that scale, to compare two
# builds: the numbers that are expected here are those of 96. OUT, WINEPREFIX (made new, removed at the end).
# The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11fluent-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11fluent-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import python3 rsvg-convert $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.bmp
$CC -O2 -municode -o "$OUT/numbers.exe" "$SELF_DIR/../style-numbers-probe.c" -luxtheme -lgdi32 -luser32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/gallery.exe" "$SELF_DIR/../theme-gallery-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 -ladvapi32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/scroll.exe" "$SELF_DIR/../scroll-hover-probe.c" -lgdi32 -luser32 -lcomctl32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/layout.exe" "$SELF_DIR/../control-layout-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/dark.exe" "$SELF_DIR/../dark-controls-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 || exit 2
$CC -O2 -municode -o "$OUT/mode.exe" "$SELF_DIR/../dark-mode-probe.c" -luxtheme -lgdi32 -luser32 -ladvapi32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/task.exe" "$SELF_DIR/../task-dialog-probe.c" -lcomctl32 -lgdi32 -luser32 || exit 2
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
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
[ -z "$DPI" ] || lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$DPI" /f
timeout 30 ./server/wineserver -w
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
# Aero not into the folder "aero" of Wine's own style: names differ in case only
for t in luna:Luna:Luna aero:AeroOpen:Aero fluent:Fluent:Fluent; do
    IFS=: read -r src folder name <<<"$t"
    mkdir -p "$dir/$folder"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/$src-open" "$dir/$folder/$name.msstyles" >"$OUT/build-$src.log" 2>&1 ||
        { echo "FAIL the $name style does not build"; exit 1; }
done
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$themes/Luna.theme" "$dir/"
# with the frame that scripts/build_iconpack.py gives the installed one
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 15
gallery() { (THEME_PAGE=$1 timeout 60 ./wine "$OUT/gallery.exe" - >/dev/null 2>&1 &); sleep 4; }
layout() { timeout 90 ./wine "$OUT/layout.exe" "Z:$OUT/layout-$1" >/dev/null 2>&1; tr -d '\r' <"$OUT/layout-$1.txt" >"$OUT/numbers-$1.txt"; }
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 8; }
look()      # NAME: a picture, the colours, fonts and sizes, the frame colour
{
    import -window root "$OUT/$1.png"
    timeout 30 ./wine "$OUT/numbers.exe" "Z:$OUT/$1.log" 96 Button >/dev/null 2>&1
    tr -d '\r' <"$OUT/$1.log" | grep '^colour\|^font\|^scroll' >"$OUT/$1.txt"
    timeout 30 ./wine reg query 'HKCU\Software\Microsoft\Windows\DWM' /v ColorizationColor 2>/dev/null | tr -d '\r' |
        grep -o '0x[0-9a-f]*$' | sed 's/^/frame /' >>"$OUT/$1.txt"
    timeout 30 ./wine reg query 'HKCU\Software\WineExplorer\Shell' /v DwmFrameStyle 2>/dev/null | tr -d '\r' |
        grep -o '0x[0-9a-f]*$' | sed 's/^/style of the frames /' >>"$OUT/$1.txt"
}
theme Classic; gallery; look classic
theme Fluent; look fluent                       # the gallery was made with Classic
./wine taskkill /f /im gallery.exe >/dev/null 2>&1; gallery states; look fluent-states
./wine taskkill /f /im gallery.exe >/dev/null 2>&1; timeout 60 ./wine "$OUT/scroll.exe" "Z:$OUT/scroll.log" >/dev/null 2>&1
tr -d '\r' <"$OUT/scroll.log" >"$OUT/scroll.txt"; layout fluent; timeout 60 ./wine "$OUT/task.exe" "Z:$OUT/task" >/dev/null 2>&1
timeout 60 ./wine "$OUT/dark.exe" "Z:$OUT/dark" >/dev/null 2>&1; timeout 60 ./wine "$OUT/mode.exe" "Z:$OUT/mode.log" dark >/dev/null 2>&1; gallery
theme Classic; look classic-again
theme Luna; look luna
theme Fluent; theme Luna; look luna-again
./wine taskkill /f /im gallery.exe >/dev/null 2>&1; layout luna; gallery
theme AeroOpen; look aero
theme Fluent; look fluent-after-aero
theme AeroOpen; look aero-again
python3 - "$OUT" <<'PY'
import sys
from PIL import Image
out = sys.argv[1]; bad = 0
def check(what, ok, value=""):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what}" + (f" ({value})" if value != "" else "")); bad |= not ok
def text(name): return open(f"{out}/{name}.txt").read().split("\n")
def picture(name): return Image.open(f"{out}/{name}.png").convert("RGB")
def count(im, box, colour, near=6):
    return sum(1 for y in range(box[1], box[3]) for x in range(box[0], box[2])
               if max(abs(a - b) for a, b in zip(im.getpixel((x, y)), colour)) <= near)
fluent = text("fluent")
check("the numbers are there", len(fluent) > 34, len(fluent))
for what, line in (("highlight colour", "colour 13: 0078d4"), ("button face", "colour 15: f0f0f0"), ("scroll bar colour", "colour 0: c8c8c8"),
                   ("menu highlight", "colour 29: 0078d4"), ("message font", "font message: Segoe UI -12 weight 400"),
                   ("caption font", "font caption: Segoe UI -12 weight 400")):
    check(f"Fluent: {what}", line in fluent, line)
def differs(a, b): return [f"{x} / {y}" for x, y in zip(text(a), text(b)) if x != y] or (len(text(a)) != len(text(b)) and ["length"])
for a, b in (("classic", "classic-again"), ("luna", "luna-again"), ("aero", "aero-again"), ("fluent", "fluent-after-aero")):
    d = differs(a, b)
    check(f"{a} and {b}: the same colours, fonts, sizes and frame colour", not d, "; ".join(d[:4]) if d else "")
check("Fluent has no frame colour of Aero's", not any(l.startswith("frame") for l in text("fluent-after-aero")))
for name, style in (("classic", 3), ("luna", 3), ("aero", 1), ("fluent", 0), ("fluent-after-aero", 0)):
    check(f"{name}: the style of its frames", f"style of the frames 0x{style}" in text(name), style)
# a theme that comes with other frames must leave no height behind: Classic, Fluent, Classic, Luna, Fluent, Luna, Aero, Fluent, Aero
for name, height in (("classic", 18), ("fluent", 22), ("classic-again", 18), ("luna", 25), ("luna-again", 25), ("aero", 25),
                     ("fluent-after-aero", 22), ("aero-again", 25)):
    sizes = [l for l in text(name) if l.startswith("scroll")]
    check(f"{name}: a caption of {height} pixels", len(sizes) == 1 and f" caption {height} " in sizes[0], "; ".join(sizes))
n = count(picture("fluent"), (150, 48, 330, 62), (0xf3, 0xf3, 0xf3), 1); check("the caption is that of the modern frame", n > 2500, f"{n} of 2520 pixels")
im = picture("fluent")
# the frame of a window that is there grows with the theme (BINT-96), and its client area moves over the old edge
n = count(im, (60, 440, 460, 459), (0xf0, 0xf0, 0xf0), 1); check("a window that was there is painted down to its lower edge", n == 7600, f"{n} of 7600 pixels")
n = count(im, (40, 40, 480, 220), (0x00, 0x5f, 0xb8)); check("check box and radio button are Fluent's after the change", n > 100, f"{n} pixels")
n = count(im, (40, 40, 480, 220), (0x00, 0x78, 0xd4)); check("the default button has its border", n > 180, f"{n} pixels")
n = count(im, (40, 40, 960, 460), (0xd4, 0xd0, 0xc8), 0); check("nothing of the windows has Classic's button face", n == 0, f"{n} pixels")
n = count(im, (40, 200, 480, 330), (0xf9, 0xf9, 0xf9), 0); check("the tab control has the style's page", n > 15000, f"{n} pixels")
scroll = text("scroll")
check("the thumbs of scroll bars follow the mouse", "PASSED" in scroll, "; ".join(l for l in scroll if l.startswith("FAIL"))[:300])
# menus, tool tips, lists and trees: what scripts/control-layout-probe.c measured on Windows 11
def shot(theme, name): return Image.open(f"{out}/layout-{theme}-{name}.bmp").convert("RGB")
def part(im, colour): return count(im, (0, 0) + im.size, colour, 0)
numbers = text("numbers-fluent"); luna = text("numbers-luna")
check("the layout probe ran to its end", "done" in numbers and "done" in luna)
heights = [l.split("x")[-1] for l in numbers if l.startswith("  item ")]
check("menu: seven items, the separator 9 high, the others alike", len(heights) == 7 and heights[5] == "9" and len(set(heights)) == 2, " ".join(heights))
for name, colour, least in (("menu", (0xf9, 0xf9, 0xf9), 20000), ("menu", (0xe5, 0xe5, 0xe5), 700), ("menu", (0xd7, 0xd7, 0xd7), 200),
                            ("tip", (0xf9, 0xf9, 0xf9), 600), ("tip", (0xe5, 0xe5, 0xe5), 100), ("tip-balloon", (0x00, 0x33, 0x99), 40),
                            ("explorer-list-focus", (0xcc, 0xe8, 0xff), 4000), ("explorer-list-focus", (0x00, 0x78, 0xd4), 500),
                            ("plain-list-focus", (0x00, 0x78, 0xd4), 4000)):
    n = part(shot("fluent", name), colour); check(f"{name}: {'%02x%02x%02x' % colour}", n > least, f"{n} pixels")
n = part(shot("fluent", "menu-first"), (0, 0, 0)) - part(shot("fluent", "menu"), (0, 0, 0))
check("menu: the keyboard's item has a black outline", n > 400, f"{n} pixels more")
n = part(shot("fluent", "explorer-list-hot"), (0xff, 0xff, 0xff)) - part(shot("fluent", "explorer-list-focus"), (0xff, 0xff, 0xff))
check("list of Explorer: the item under the mouse has a look", n < -2000, f"{-n} white pixels less")
im, was = shot("fluent", "plain-list-hot"), shot("fluent", "plain-list-focus")
check("other lists: the item under the mouse has none", im.tobytes() == was.tobytes())
frames = lambda lines: [l.split("style ")[1].split()[0] for l in lines if l.startswith("  text ")]
check("tool tips: no frame of the window with Fluent, but with Luna", frames(numbers)[0] == "94000003" and frames(luna)[0] == "94800003",
      " ".join(frames(numbers)[:1] + frames(luna)[:1]))
n = part(shot("luna", "tip"), (0xff, 0xff, 0xe1)); check("Luna's tool tip is the old one", n > 400, f"{n} yellow pixels")
n = part(shot("luna", "menu"), (0xf9, 0xf9, 0xf9)); check("Luna's menu too", n < 1000, f"{n} pixels of Fluent's colour, some are in the shadow")
im = Image.open(f"{out}/dark-tree.bmp").convert("RGB")
for what, place, want in (("push button", (20, 15), (0x33,) * 3), ("list of a combo box", (20, 108), (0x33,) * 3), ("scroll bar of a text", (285, 230), (0x17,) * 3),
                          ("corner between two scroll bars", (292, 262), (0x38,) * 3), ("scroll bar of a tree", (605, 130), (0x17,) * 3), ("scroll bar", (20, 288), (0x17,) * 3), ("background of a tree", (560, 60), (0x20,) * 3)):
    check(f"dark look: {what}", im.getpixel(place) == want, "%02x%02x%02x" % im.getpixel(place))
n = part(im, (0x60, 0xcd, 0xff)); check("dark look: marks and the selected item of the tree in light blue", n > 200, f"{n} pixels")
modes = {}
for line in open(f"{out}/mode.log", errors="replace").read().splitlines():
    if line.startswith("mode "): modes[line[5]] = found = []
    elif modes: found.append(line)
def dark(mode, start): return next((l for l in modes.get(mode, []) if l.split("button")[0].strip() == start), "")
for what, line, want in (("a program that did not ask has a light menu", dark("0", "no window"), "menu f9f9f9"), ("a program that allows it has a dark menu", dark("1", "no window"), "menu 2b2b2b"),
                         ("its windows stay light until it allows each", dark("1", "0>-1>0 Explorer"), "button fdfdfd"), ("then they are dark", dark("1", "0>0>1 Explorer"), "button 333333"),
                         ("combo boxes too", dark("1", "0>0>1 CFD"), "combo 333333"), ("a program can stay light", dark("3", "0>0>0 Explorer"), "button fdfdfd")):
    check(f"dark mode: {what}", want in line, line.strip()[:120])
def task(name): return Image.open(f"{out}/task-{name}.bmp").convert("RGB")
im = task("full"); column = [im.getpixel((1, y)) for y in range(im.height - 10)]   # without the round corner
check("task dialog: a white panel, a line, a gray one", column[0] == (255, 255, 255) and column[-1] == (0xf0, 0xf0, 0xf0) and column.count((0xdf, 0xdf, 0xdf)) == 2,
      f"{column.count((255, 255, 255))} white, {column.count((0xdf, 0xdf, 0xdf))} lines, {column.count((0xf0, 0xf0, 0xf0))} gray")
n = part(task("simple"), (0x00, 0x33, 0x99)); check("task dialog: the instruction is blue", n > 100, f"{n} pixels")
for name in ("fluent", "fluent-after-aero"):
    # Windows Classic's raised button: a dark line right and below. A push button of the style has none.
    n = count(picture(name), (0, 772, 70, 800), (0x69, 0x69, 0x69)); check(f"{name}: the Start button is a classic one", n > 40, f"{n} pixels")
bar = lambda name: [picture(name).crop((90, 772, 1100, 800)).getpixel((x, 14)) for x in range(0, 1010, 50)]
check("the bar has the button face's colour", all(p == (0xf0, 0xf0, 0xf0) for p in bar("fluent")[8:]), bar("fluent")[8:10])
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS x11 fluent-style"; exit 0; }
echo "FAIL x11 fluent-style"; exit 1
