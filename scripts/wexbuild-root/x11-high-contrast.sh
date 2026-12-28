#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-high-contrast.sh: high contrast in the X11 session, without a VM. A program switches it on and off with SystemParametersInfo and
# the shell's theme follows; a high contrast theme chosen by hand sets the flag, and another one takes it back. Frames, menus and
# controls are drawn from the system colours, as measured on Windows 11 (docs/FLUENT_THEME.md).
# W: the Wine build under test. BITS=32: the programs are 32-bit ones. DPI=144: at that scale, to compare two
# builds: the numbers that are expected here are those of 96. OUT, WINEPREFIX (made new, removed at the end).
# The pictures *.png are for looking at. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11contrast-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11contrast-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools Xvfb import python3 rsvg-convert $CC
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log "${OUT:?}"/*.bmp
$CC -O2 -municode -o "$OUT/contrast.exe" "$SELF_DIR/../high-contrast-probe.c" -luxtheme -ldwmapi -lgdi32 -luser32 -ladvapi32 \
    -Wl,--major-subsystem-version,6,--minor-subsystem-version,0 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/gallery.exe" "$SELF_DIR/../theme-gallery-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 -ladvapi32 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/plain.exe" "$SELF_DIR/../plain-frame-probe.c" -lgdi32 -luser32 \
    -Wl,--major-subsystem-version,6,--minor-subsystem-version,0 || exit 2
$CC -O2 -municode -mwindows -o "$OUT/layout.exe" "$SELF_DIR/../control-layout-probe.c" -luxtheme -lcomctl32 -lgdi32 -luser32 || exit 2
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
mkdir -p "$dir/Fluent"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$dir/Fluent/Fluent.msstyles" >"$OUT/build.log" 2>&1 || { echo "FAIL the style does not build"; exit 1; }
cp "$themes/Classic.theme" "$themes/HighContrastBlack.theme" "$themes/HighContrastWhite.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 5; timeout 90 ./wine "$OUT/contrast.exe" "Z:$OUT/wait.log" wait >/dev/null 2>&1 || { echo "FAIL no taskbar"; exit 1; }
sleep 5
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 8; }
contrast() { local name=$1; shift; timeout 60 ./wine "$OUT/contrast.exe" "Z:$OUT/$name.log" "$@" >/dev/null 2>&1; sleep 4; }
look()      # NAME: a picture, and the state in a file of its own
{
    import -window root "$OUT/$1.png"
    timeout 30 ./wine "$OUT/contrast.exe" "Z:$OUT/$1-state.log" >/dev/null 2>&1; tr -d '\r' <"$OUT/$1-state.log" >"$OUT/$1.txt"
}
theme Classic; look classic-before; theme Fluent; (THEME_PAGE=x timeout 300 ./wine "$OUT/gallery.exe" - >/dev/null 2>&1 &); sleep 4; look before
contrast switch-on on; look black
timeout 90 ./wine "$OUT/layout.exe" "Z:$OUT/layout" >/dev/null 2>&1
contrast switch-white on "High Contrast White"
./wine taskkill /f /im gallery.exe >/dev/null 2>&1; (THEME_PAGE=x timeout 300 ./wine "$OUT/gallery.exe" - >/dev/null 2>&1 &); sleep 4; look white
contrast switch-off off; look after
theme HighContrastWhite; look theme-white
theme Classic; look classic
# a program that passes no SPIF_UPDATEINIFILE, or no SPIF_SENDCHANGE either: kept for good and the theme follows, as on Windows 11
contrast switch-session on "High Contrast White" session; look session
contrast switch-session-off off "High Contrast White" session; look session-off
contrast switch-silent on "High Contrast White" silent; look silent
contrast switch-silent-black on "High Contrast Black" silent; look silent-black
contrast switch-silent-off off "High Contrast Black" silent; look silent-off
# a theme file with one of the other names stays
sed 's/^HighContrast=3/HighContrast=1/' "$dir/HighContrastBlack.theme" >"$dir/HighContrastOne.theme"
theme HighContrastOne; look theme-one; theme Classic
# without composed frames and without a theme nobody loads uxtheme for a program that does not itself (BINT-110):
# one that was there before high contrast, and one started in it
./wine reg add 'HKCU\Software\WineExplorer\Shell' /v DwmFrameEffects /t REG_DWORD /d 0 /f >/dev/null 2>&1
theme Classic; (timeout 90 ./wine "$OUT/plain.exe" 40 40 60 >/dev/null 2>&1 &); sleep 3; look plain-classic
theme HighContrastBlack; (timeout 90 ./wine "$OUT/plain.exe" 400 40 60 >/dev/null 2>&1 &); sleep 3; look plain-black
./wine taskkill /f /im plain.exe >/dev/null 2>&1; theme Classic
./wine reg add 'HKCU\Software\WineExplorer\Shell' /v DwmFrameEffects /t REG_DWORD /d 1 /f >/dev/null 2>&1
# switched while there is no shell: it follows when it starts
./wine taskkill /f /im explorer.exe >/dev/null 2>&1; sleep 3
# in the registry: a program with a window would start the shell again
key='HKCU\Control Panel\Accessibility\HighContrast'
./wine reg add "$key" /v Flags /t REG_SZ /d 127 /f >/dev/null 2>&1
./wine reg add "$key" /v 'High Contrast Scheme' /t REG_SZ /d 'High Contrast White' /f >/dev/null 2>&1
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
sleep 25; look no-shell
python3 - "$OUT" <<'PY'
import sys
from PIL import Image
out = sys.argv[1]; bad = 0
def check(what, ok, value=""):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what}" + (f" ({value})" if value != "" else "")); bad |= not ok
def text(name): return open(f"{out}/{name}.txt", errors="replace").read().split("\n")
def picture(name): return Image.open(f"{out}/{name}.png").convert("RGB")
def count(im, box, colour): return sum(1 for y in range(box[1], box[3]) for x in range(box[0], box[2]) if im.getpixel((x, y)) == colour)
def has(name, part): return any(part.lower() in l.lower() for l in text(name))
def theme(name): return next((l.split("'")[1] for l in text(name) if "CurrentTheme: type" in l), "")
print("\n".join(text("black")[:12]))
for name, on, file in (("before", 0, "Fluent.theme"), ("black", 1, "HighContrastBlack.theme"), ("white", 1, "HighContrastWhite.theme"), ("after", 0, "Fluent.theme"),
                       ("theme-white", 1, "HighContrastWhite.theme"), ("classic", 0, "Classic.theme"),
                       ("session", 1, "HighContrastWhite.theme"), ("session-off", 0, "Classic.theme"),
                       ("silent", 1, "HighContrastWhite.theme"), ("silent-black", 1, "HighContrastBlack.theme"), ("silent-off", 0, "Classic.theme"),
                       ("theme-one", 1, "HighContrastOne.theme"),
                       ("no-shell", 1, "HighContrastWhite.theme")):
    check(f"{name}: the flag", has(name, "flags 7f" if on else "flags 7e"), "on" if on else "off")
    check(f"{name}: the theme", theme(name).lower().endswith(file.lower()), theme(name))
for name, flags in (("session", 127), ("session-off", 126), ("silent", 127), ("silent-off", 126)): check(f"{name}: the flag is kept for the next logon", has(name, f"HighContrast\\Flags: type 1 '{flags}'"))
check("theme-one: the name in the flag", has("theme-one", "scheme 'High Contrast #1'"))
check("the name of the scheme", has("black", "High Contrast Black") and has("white", "High Contrast White"))
same = lambda a, b: [f"{x} / {y}" for x, y in zip(text(a), text(b)) if x != y and "contrast" not in (x + y).lower()]
d = same("before", "after"); check("off again: the state is as before", not d, "; ".join(d[:4]))
d = same("classic-before", "classic"); check("Windows Classic after it: the state is as before", not d, "; ".join(d[:4]))
for name in ("black", "white", "theme-white"): check(f"{name}: the sizes of Windows 11", has(name, "caption 23 frame 8"), text(name)[-4])
for name in ("black", "white", "theme-white"): check(f"{name}: a dialog's frame is as wide as a window's", has(name, "window: client area at 8,31") and has(name, "dialog: client area at 8,31"), text(name)[-3:-1])
im = picture("black"); w = picture("white")
# the gallery's first window: 440 x 420 at 40, 40. The one that was open before "black" keeps its narrow frame (BINT-96), the one started in "white" has 8 and 30
edge = lambda im, xs: [im.getpixel((x, 300)) for x in xs]
check("black: a line round the window, then the caption's colour", edge(im, (40, 41, 42)) == [(0, 0, 0), (0xf5, 0xc5, 0x2a), (0xf5, 0xc5, 0x2a)], edge(im, (40, 41, 42)))
check("white: the same, seven pixels wide", edge(w, (40, 41, 47, 48)) == [(255,) * 3, (0x36, 0x58, 0x79), (0x36, 0x58, 0x79), (0xff, 0xfa, 0xef)], edge(w, (40, 41, 47, 48)))
n = count(im, (56, 340, 462, 425), (255,) * 3); check("black: the list has followed the colours", n < 2000, f"{n} white pixels")
n = count(im, (150, 42, 330, 68), (0xf5, 0xc5, 0x2a)); check("black: the active window's caption", n > 3000, f"{n} pixels")
n = count(w, (150, 42, 330, 68), (0x36, 0x58, 0x79)); check("white: the active window's caption", n > 3000, f"{n} pixels")
n = count(im, (330, 42, 472, 70), (0x20,) * 3); check("black: the caption's buttons have the button face", n > 2500, f"{n} pixels")
n = count(im, (60, 80, 470, 450), (0x20,) * 3); check("black: the window's background", n > 60000, f"{n} pixels")
n = count(im, (300, 772, 1000, 799), (0x20,) * 3); check("black: the taskbar", n > 15000, f"{n} pixels")
p = picture("plain-black"); amber = (0xf5, 0xc5, 0x2a)
# the first is not the active window by then: gray, and it keeps its narrow frame (BINT-96)
for what, x, colour, face in (("there before", 40, (0xa6,) * 3, (112,) * 3), ("started in it", 400, amber, (0x20,) * 3)):
    got = [p.getpixel((x + i, 200)) for i in (1, 2)]; check(f"a program without uxtheme, {what}: the frame has the caption's colour", got == [colour] * 2, got)
    n = count(p, (x + 160, 41, x + 292, 68), face); check(f"a program without uxtheme, {what}: large buttons in the button face", n > 2000, f"{n} pixels")
menu = Image.open(f"{out}/layout-menu.bmp").convert("RGB")
bar = Image.open(f"{out}/layout-bar.bmp").convert("RGB"); area = (8, 31, 530, 49)   # the frame is painted before it and must not keep it out
n = count(bar, area, (0x20,) * 3); check("menu bar: the window's colour", n > 8500, f"{n} of 9396 pixels")
n = count(bar, area, (255,) * 3); check("menu bar: its items in white", 60 < n < 800, f"{n} pixels")
n = count(menu, (0, 0) + menu.size, (0x20,) * 3); check("menu: the window's colour", n > 15000, f"{n} pixels")
n = count(menu, (0, 0) + menu.size, (255,) * 3); check("menu: border, separator and boxes in white", n > 900, f"{n} pixels")
n = count(menu, (0, 0) + menu.size, (0xa6,) * 3); check("menu: disabled items in the gray text's colour, without a shadow", n > 40, f"{n} pixels")
sys.exit(bad)
PY
[ $? = 0 ] && { echo "PASS x11 high-contrast"; exit 0; }
echo "FAIL x11 high-contrast"; exit 1
