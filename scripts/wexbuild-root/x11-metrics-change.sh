#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-metrics-change.sh: a program that is open while the sizes and fonts of windows change has them, and its windows have the
# frame, menu and scroll bars of that size, as a program that is started afterwards (BINT-96). By SPI_SETNONCLIENTMETRICS of
# another program, and by themes: Classic, Luna, Fluent with modern frames, high contrast, Aero, Classic. And, as measured on
# Windows 11, a window with a title bar keeps its client area and grows around it: by the border on all sides, by the title bar and
# menu downwards. A maximized one follows the border alone, one with scroll bars alone and a minimized one keep their size; a window that keeps the messages from DefWindowProc ("silent") is laid out too. Unlike on Windows, one that
# makes its frame client area does not grow. The menu bar's text is measured too. WM_SETTINGCHANGE without another size lays out
# nothing: a window that got its title bar by SetWindowLong alone stays as it is; at 150 % too, in a program with windows of two scales. No VM.
# W: the Wine build under test. BITS: "64 32", the width of the program. OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/metrics-out}
export WINEPREFIX=${WINEPREFIX:-/root/metrics-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb python3 rsvg-convert x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.txt "${OUT:?}"/*.end
for a in x86_64 i686; do $a-w64-mingw32-gcc -O2 -o "$OUT/metrics-$a.exe" "$SELF_DIR/../metrics-change-probe.c" -lgdi32 -luser32 || exit 2; done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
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
for t in luna:Luna:Luna aero:AeroOpen:Aero fluent:Fluent:Fluent; do
    IFS=: read -r src folder name <<<"$t"
    mkdir -p "$dir/$folder"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/$src-open" "$dir/$folder/$name.msstyles" >"$OUT/build-$src.log" 2>&1 ||
        { echo "FAIL the $name style does not build"; exit 1; }
done
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$themes/Luna.theme" "$themes/HighContrastBlack.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 12
RC=0
# what stays: the client areas of the windows with a frame (their size, and their place but for the caption: the left and the top of
# the window without its border), the outer size of the child with scroll bars, the popup and the minimized one. The maximized one's
# border lies outside the work area
sizes() {
    python3 - "$1" <<'PY'
import re, sys
line = sys.argv[1]
border = int(re.search(r" border (\d+) ", line).group(1))
print("main", re.search(r" client at \S+ (\S+) child", line).group(1))
for name, x, y, size, client in re.findall(r"(\w+) (-?\d+),(-?\d+) (\d+x\d+) \((\d+x\d+)\)", line.split("|")[2]):
    x, y = int(x), int(y)
    if name in ("scrolled", "popup", "minimized", "ownframe"): print(name, x, y, size)
    elif name == "fixed": print(name, client)   # a dialog's border is as wide as a sizing one in some styles
    elif name == "maximized": print(name, x + border, y + border, "%d" % (int(size.split("x")[0]) - 2 * border))
    else: print(name, x + border, y + border, client)
PY
}
compare() { # WHAT: the running program's last line and the line of a new one
    local a now new old sizes
    for a in $ARCHS; do
        timeout 60 ./wine "$OUT/metrics-$a.exe" once "Z:$OUT/once.log" >/dev/null 2>&1
        new=$(tr -d '\r' <"$OUT/once.log" | tail -1); now=$(tr -d '\r' <"$OUT/watch-$a.log" | tail -1); old=${LAST[$a]}; LAST[$a]=$now
        sizes=$(sizes "$now"); [ "${SIZES[$a]}" ] || SIZES[$a]=$sizes
        if [ "$sizes" = "${SIZES[$a]}" ]; then echo "PASS $a, $1: the sizes that stay"
        else RC=1; echo "FAIL $a, $1: the sizes that stay"; echo "    now      $sizes"; echo "    at first ${SIZES[$a]}"; fi
        # what a new program has too: all but the sizes of the windows
        now=$(sed 's/ | window [0-9x]* client at \([0-9,]*\) [0-9x]*/ | client at \1/; s/ | scrolled.*//' <<<"$now")
        new=$(sed 's/ | window [0-9x]* client at \([0-9,]*\) [0-9x]*/ | client at \1/; s/ | scrolled.*//' <<<"$new")
        if [ -n "$new" ] && [ "$new" = "$now" ]; then echo "PASS $a, $1$([ "$now" = "$old" ] && echo ' (nothing changed)')"
        else RC=1; echo "FAIL $a, $1"; echo "    open     $now"; echo "    started  $new"; fi
    done
}
declare -A LAST SIZES
ARCHS=; for b in ${BITS:-64 32}; do [ $b = 64 ] && ARCHS="$ARCHS x86_64" || ARCHS="$ARCHS i686"; done
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 7; }
theme Classic
for a in $ARCHS; do rm -f "$OUT/watch-$a.log"; (timeout 300 ./wine "$OUT/metrics-$a.exe" watch "Z:$OUT/watch-$a.log" 280 >/dev/null 2>&1 &); done
for a in $ARCHS; do till 100 "[ -s '$OUT/watch-$a.log' ]" || { echo "FAIL $a: the program did not start"; exit 1; }; done
sleep 1; compare "at first"
for a in $ARCHS; do cp "$OUT/watch-$a.log" "$OUT/before-$a.log"; done
timeout 30 ./wine "$OUT/metrics-x86_64.exe" touch; sleep 1.5
for a in $ARCHS; do
    if cmp -s "$OUT/watch-$a.log" "$OUT/before-$a.log"; then echo "PASS $a, WM_SETTINGCHANGE without another size: no window is laid out"
    else RC=1; echo "FAIL $a, WM_SETTINGCHANGE without another size"; tail -n 2 "$OUT/watch-$a.log" | sed 's/^.* | restyled/    restyled/'; fi
done
timeout 30 ./wine "$OUT/metrics-x86_64.exe" set 34 24 19 3; sleep 1.5; compare "sizes set and announced by another program"
timeout 30 ./wine "$OUT/metrics-x86_64.exe" set 18 16 11 3; sleep 1.5; compare "and back"
for t in Luna Fluent HighContrastBlack Luna AeroOpen Classic; do theme $t; compare "theme $t"; done
for a in $ARCHS; do : >"$OUT/watch-$a.log.end"; done
# at 150 %, a program that knows the scale with one window that does not: who asks for the sizes makes no difference
timeout 60 ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 144 /f >/dev/null 2>&1
timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
(timeout 300 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell-144.log" 2>&1 &)
sleep 12
for a in $ARCHS; do rm -f "$OUT/mixed-$a.log"; (timeout 100 ./wine "$OUT/metrics-$a.exe" watch "Z:$OUT/mixed-$a.log" 90 mixed >/dev/null 2>&1 &); done
for a in $ARCHS; do till 100 "[ -s '$OUT/mixed-$a.log' ]" || { echo "FAIL $a: the program did not start at 150 %"; exit 1; }; done
sleep 2
mixed() { # WHAT: WM_SETTINGCHANGE without another size leaves the program as it is
    local a
    for a in $ARCHS; do cp "$OUT/mixed-$a.log" "$OUT/before-$a.log"; done
    timeout 30 ./wine "$OUT/metrics-x86_64.exe" touch; sleep 1.5
    for a in $ARCHS; do
        if cmp -s "$OUT/mixed-$a.log" "$OUT/before-$a.log"; then echo "PASS $a, 150 %, windows of two scales, $1: no window is laid out"
        else RC=1; echo "FAIL $a, 150 %, windows of two scales, $1"; { tail -n 1 "$OUT/before-$a.log"; tail -n 1 "$OUT/mixed-$a.log"; } | sed 's/^.* \(item [0-9x]*\) |.* | normal/    \1 normal/'; fi
    done
}
mixed "WM_SETTINGCHANGE without another size"
for a in $ARCHS; do LAST[$a]=$(tail -n 1 "$OUT/mixed-$a.log" | grep -o 'item [0-9x]*' | paste -sd' '); done
timeout 30 ./wine "$OUT/metrics-x86_64.exe" set 34 24 19 3; sleep 1.5
for a in $ARCHS; do
    now=$(tail -n 1 "$OUT/mixed-$a.log" | grep -o 'item [0-9x]*' | paste -sd' ')
    if [ "${now% item*}" != "${LAST[$a]% item*}" ] && [ "${now#* item}" != "${LAST[$a]#* item}" ]; then echo "PASS $a, 150 %, windows of two scales, another font: both menus follow ($now)"
    else RC=1; echo "FAIL $a, 150 %, windows of two scales, another font: $now, before ${LAST[$a]}"; fi
done
mixed "and again WM_SETTINGCHANGE"
[ $RC = 0 ] && echo "PASS x11 metrics-change" || { echo "FAIL x11 metrics-change (logs in $OUT)"; exit 1; }
