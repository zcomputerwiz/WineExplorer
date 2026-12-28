#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-menu-glass.sh: under Aero and Fluent in the Wayland session the menu bar and the scroll bars have no holes, as x11-menu-glass.sh has it for
# X11. Headless wexcomp, explorer /shell, menu-glass.c. COMP and W: the compositor and the Wine build under test. BITS=32: a 32-bit
# program. WLR_RENDERER: pixman (default). OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. A minute and a half.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlmenuglass-out}
export WINEPREFIX=${WINEPREFIX:-/root/wlmenuglass-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
CC=x86_64-w64-mingw32-gcc; [ "$BITS" = 32 ] && CC=i686-w64-mingw32-gcc
need_tools grim wlr-randr python3 rsvg-convert $CC
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.png "${OUT:?}"/*.log
$CC -municode -o "$OUT/menu-glass.exe" "$SELF_DIR/../menu-glass.c" -lgdi32 -luser32 || exit 2
R=$(mktemp -d /tmp/wex-mglass-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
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
wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
    lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f
done
timeout 30 ./server/wineserver -w
(timeout 900 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 12
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes
# not into the folder "aero" of Wine's own style: names differ in case only
mkdir -p "$dir/AeroOpen"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 ||
    { echo "FAIL the Aero style does not build"; exit 1; }
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\AeroOpen.theme' >/dev/null 2>&1; sleep 4
fluent=$(ls -d "$dir"/[Ff]luent 2>/dev/null | head -1); [ -n "$fluent" ] || mkdir -p "${fluent:=$dir/Fluent}"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$fluent/Fluent.msstyles" >"$OUT/build-fluent.log" 2>&1 ||
    { echo "FAIL the Fluent style does not build"; exit 1; }
sed 's/^FrameStyle=.*/FrameStyle=modern/; s/Themes.Aero.Aero.msstyles/Themes\\Fluent\\Fluent.msstyles/' "$themes/AeroOpen.theme" >"$dir/FluentTest.theme"
(timeout 60 ./wine "$OUT/menu-glass.exe" 7 >/dev/null 2>&1; timeout 60 ./wine "$OUT/menu-glass.exe" 30 late >/dev/null 2>&1) & sleep 5
grim -o HEADLESS-1 "$OUT/menu.png"; sleep 12
grim -o HEADLESS-1 "$OUT/late.png"
python3 "$SELF_DIR/../menu-glass-check.py" "$OUT/menu.png"; bad=$?
echo "the menu bar and the scroll bars taken away and given back:"
python3 "$SELF_DIR/../menu-glass-check.py" "$OUT/late.png" || bad=1
echo "Fluent:"; sleep 14
timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\FluentTest.theme' >/dev/null 2>&1; sleep 4
(timeout 60 ./wine "$OUT/menu-glass.exe" 30 >/dev/null 2>&1 &); sleep 5
grim -o HEADLESS-1 "$OUT/fluent.png"
python3 "$SELF_DIR/../menu-glass-check.py" "$OUT/fluent.png" fluent || bad=1
[ $bad = 0 ] && { echo "PASS wayland menu-glass"; exit 0; }
echo "FAIL wayland menu-glass (picture in $OUT)"; exit 1
