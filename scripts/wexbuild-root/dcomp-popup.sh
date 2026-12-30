#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dcomp-popup.sh: a popup as Chromium builds one (scripts/dwm-popup-probe.cpp: a sheet of glass whose child is a DirectComposition
# target with a card and its soft shadow) over an orange window, with the shell running (BGFX-33). The shadow is blended with what is
# behind the popup; only on X11 without desktop effects, where nothing blends, the popup is cut to its card. The child in the same
# process and in another one, a popup that becomes glass after it was shown, and one with a system backdrop. Then a window with such
# content that is minimized and restored (scripts/restore-flash-probe.cpp, BXAML-72): it shows the content, on X11 at once (what is on
# the screen each millisecond, restore-flash-watch.c), not the bare window or black before it. The same checks in both
# sessions: SESSION=x11 (default) or wayland. EFFECTS=1 (default) or 0, RENDERER=gl (default) or vulkan (Mesa's software OpenGL shows
# alpha also where a graphics card does not), BITS=64 (default) or 32. W: the Wine build under test, COMP: the compositor (wayland).
# OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. Under a minute.
SESSION=${SESSION:-x11} EFFECTS=${EFFECTS:-1} RENDERER=${RENDERER:-gl} BITS=${BITS:-64}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP names the compositor under test"; exit 2; }
OUT=${OUT:-/root/dcomppopup-out}
export WINEPREFIX=${WINEPREFIX:-/root/dcomppopup-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.ppm "${OUT:?}"/*.txt "$OUT/display"
CXX=x86_64-w64-mingw32-g++; [ "$BITS" = 32 ] && CXX=i686-w64-mingw32-g++
if [ $SESSION = x11 ]; then need_tools Xvfb import; else need_tools grim wlr-randr; fi
need_tools python3 $CXX gcc
$CXX -O2 -municode -mwindows -static -o "$OUT/restore.exe" "$SELF_DIR/../restore-flash-probe.cpp" -ld3d11 -ldxgi -ldcomp -luser32 -lgdi32 || exit 2
[ $SESSION = wayland ] || gcc -O2 -o "$OUT/watch" "$SELF_DIR/../restore-flash-watch.c" -lX11 || exit 2
$CXX -municode -mwindows -static -o "$OUT/popup.exe" "$SELF_DIR/../dwm-popup-probe.cpp" -ld3d11 -ldxgi -ldcomp -luser32 -lgdi32 || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset DISPLAY WAYLAND_DISPLAY
R=$(mktemp -d /tmp/wex-popup-XXXXXX); chmod 700 "$R"
finish() { (cd "$W" && ./server/wineserver -k); kill $SPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
if [ $SESSION = x11 ]; then
    Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display"); DESKTOP=/desktop=Default,1280x800
    screen() { import -window root -depth 8 "ppm:$1"; }
else
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    export WLR_RENDERER_ALLOW_SOFTWARE=1
    mkdir -p "$R/cfg"
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/server.log"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1; DESKTOP=
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
    screen() { grim -t ppm -o HEADLESS-1 "$1"; }
fi
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
lab_step reg-renderer ./wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d $RENDERER /f
{ printf 'Windows Registry Editor Version 5.00\n\n[HKEY_CURRENT_USER\\Software\\WineExplorer\\Shell]\n'
  for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects DesktopEffects; do echo "\"$v\"=dword:$EFFECTS"; done; } >"$OUT/effects.reg"
lab_step reg-effects ./wine regedit /S "Z:$OUT/effects.reg"
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe $DESKTOP /shell >"$OUT/shell.log" 2>&1 &); sleep 8
cat >"$OUT/look.py" <<'EOF'
import sys

f = open(sys.argv[1], 'rb')
assert f.readline() == b'P6\n'
line = f.readline()
while line.startswith(b'#'): line = f.readline()
w, h = map(int, line.split())
f.readline(); s = f.read()
px = lambda x, y: tuple(s[(y * w + x) * 3:][:3])
under = {'orange': (255, 128, 0), 'backdrop': (243, 243, 243)}[sys.argv[2]]
want = {}
want['card'] = ((300, 250), (255, 255, 255))
for name, at in (('3 px below the card', (300, 383)), ('3 px right of it', (483, 250))):   # alpha 53 of 255 there
    want[name] = (at, tuple(round(c * (255 - 53) / 255) for c in under) if sys.argv[3] == 'soft' else (255, 128, 0))
for name, at in (('14 px below it', (300, 394)), ('corner of the popup', (104, 104))):
    want[name] = (at, under if sys.argv[3] == 'soft' else (255, 128, 0))
want['beside the popup'] = ((600, 500), (255, 128, 0))
bad = ['%s %s, not %s' % (n, px(*at), c) for n, (at, c) in want.items() if max(abs(a - b) for a, b in zip(px(*at), c)) > 2]
if bad: sys.exit('; '.join(bad))
print('3 px below the card', px(300, 383))
EOF
bad=0
look() { # WORDS UNDER soft|cut
    local name=${1:-plain} said
    rm -f "$WINEPREFIX/drive_c/popup.stop" "$WINEPREFIX/drive_c/popup.log"
    timeout 60 ./wine "$OUT/popup.exe" $1 >/dev/null 2>&1 &
    till 60 'grep -q "popup ready" "$WINEPREFIX/drive_c/popup.log" 2>/dev/null' || echo "note: the probe did not say that it is ready"
    sleep 2.5; screen "$OUT/${name// /-}.ppm"
    if said=$(python3 "$OUT/look.py" "$OUT/${name// /-}.ppm" $2 $3 2>&1); then echo "PASS $SESSION, $RENDERER, effects $EFFECTS: $name, $3 ($said)"
    else echo "FAIL $SESSION, $RENDERER, effects $EFFECTS: $name, $3 (${said##*$'\n'})"; bad=1; fi
    touch "$WINEPREFIX/drive_c/popup.stop"; wait $!
}
how=soft; [ $SESSION = x11 ] && [ $EFFECTS = 0 ] && how=cut
look '' orange $how
look foreign orange $how
look late orange $how
look 'foreign late' orange $how
if [ $EFFECTS = 0 ]; then   # with effects the backdrop is a material of the compositor's
    if [ $SESSION = wayland ]; then look 'foreign backdrop' backdrop soft; else look 'foreign backdrop' orange cut; fi
fi
restored() { # top|child: the window's own target or a child's
    local log=$OUT/restored-$1 said
    FLASH_COUNT=3 FLASH_STAY=2500 timeout 60 ./wine "$OUT/restore.exe" $1 >/dev/null 2>&1 &
    if [ $SESSION = x11 ]; then "$OUT/watch" 400 300 7 >"$log.txt"; else sleep 7; fi
    screen "$log.ppm"
    said=$(python3 - "$log" 2>&1 <<'EOF'
import os, sys
f = open(sys.argv[1] + '.ppm', 'rb'); f.readline(); line = f.readline()
while line.startswith(b'#'): line = f.readline()
w, h = map(int, line.split()); f.readline(); s = f.read()
end = s[(300 * w + 400) * 3:][:3].hex()
seen = []
if os.path.exists(sys.argv[1] + '.txt'):
    all = [l.split()[0] for l in open(sys.argv[1] + '.txt')]
    at = [i for i, c in enumerate(all) if c == '2040c0']   # the first may be the last probe's window
    if len(at) < 4: sys.exit('content seen %d times, not 4: %s' % (len(at), ' '.join(all)))
    seen = all[at[-4]:]
if end != '2040c0': sys.exit('after the restore ' + end)
if set(seen) & {'ffffff', '000000'}: sys.exit('before the content: ' + ' '.join(seen))
print('the content' + (' at once' if seen else ''))
EOF
    ) && echo "PASS $SESSION, $RENDERER, effects $EFFECTS: restored, $1 ($said)" ||
        { echo "FAIL $SESSION, $RENDERER, effects $EFFECTS: restored, $1 (${said##*$'\n'})"; bad=1; }
    wait $!
}
restored top
restored child
[ $bad = 0 ] && { echo "PASS dcomp-popup $SESSION"; exit 0; }
echo "FAIL dcomp-popup $SESSION (pictures in $OUT)"; exit 1
