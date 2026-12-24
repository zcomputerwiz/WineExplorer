#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-fluent-style.sh: the Fluent visual style in the X11 session, without a VM: its colours, font and controls after a live
# change of theme, the shell's bar as without a style, and Classic, Luna and Aero as they were after the way back.
# W: the Wine build under test. BITS=32: the programs are 32-bit ones. OUT, WINEPREFIX (made new, removed at the end).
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
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt
$CC -O2 -municode -o "$OUT/numbers.exe" "$SELF_DIR/../style-numbers-probe.c" -luxtheme -lgdi32 -luser32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/gallery.exe" "$SELF_DIR/../theme-gallery-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 -ladvapi32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/scroll.exe" "$SELF_DIR/../scroll-hover-probe.c" -lgdi32 -luser32 -lcomctl32 || exit 2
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
tr -d '\r' <"$OUT/scroll.log" >"$OUT/scroll.txt"; gallery
theme Classic; look classic-again
theme Luna; look luna
theme Fluent; theme Luna; look luna-again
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
n = count(im, (40, 40, 480, 220), (0x00, 0x5f, 0xb8)); check("check box and radio button are Fluent's after the change", n > 100, f"{n} pixels")
n = count(im, (40, 40, 480, 220), (0x00, 0x78, 0xd4)); check("the default button has its border", n > 180, f"{n} pixels")
n = count(im, (40, 40, 960, 460), (0xd4, 0xd0, 0xc8), 0); check("nothing of the windows has Classic's button face", n == 0, f"{n} pixels")
n = count(im, (40, 200, 480, 330), (0xf9, 0xf9, 0xf9), 0); check("the tab control has the style's page", n > 15000, f"{n} pixels")
scroll = text("scroll")
check("the thumbs of scroll bars follow the mouse", "PASSED" in scroll, "; ".join(l for l in scroll if l.startswith("FAIL"))[:300])
for name in ("fluent", "fluent-after-aero"):
    # Windows Classic's raised button: a dark line right and below. A push button of the style has none.
    n = count(picture(name), (0, 772, 70, 800), (0x69, 0x69, 0x69)); check(f"{name}: the Start button is a classic one", n > 40, f"{n} pixels")
bar = lambda name: [picture(name).crop((90, 772, 1100, 800)).getpixel((x, 14)) for x in range(0, 1010, 50)]
check("the bar has the button face's colour", all(p == (0xf0, 0xf0, 0xf0) for p in bar("fluent")[8:]), bar("fluent")[8:10])
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS x11 fluent-style"; exit 0; }
echo "FAIL x11 fluent-style"; exit 1
