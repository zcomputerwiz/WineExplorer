#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer Desktop Environment Project
#
# BINT-19: the extended frame of a DwmAlpha window with a system backdrop, on Wayland. scripts/island-backdrop-probe.cpp
# (Notepad's DWM calls: backdrop 4, dark mode, DwmExtendFrameIntoClientArea top 75) runs under headless wexcomp/labwc
# with the DwmAlpha gate on; grim reads the screen; the strip above the menu island is sampled. With DwmMaterials off
# (the default) the strip must be the flat backdrop colour (light F3F3F3, dark 202020), not transparent over the
# desktop. With DwmMaterials on (WEX_CHECK_MATERIALS=1) the compositor draws the material and nothing here fills the
# strip: the sampled colour is only printed, to compare with a build without the fix.
# Prints ISLAND_BACKDROP_PASSED, ISLAND_BACKDROP_FAILED, or (materials on, or WEX_CHECK_EXPECT=none) ISLAND_BACKDROP_MEASURED
# with the sampled colours.
#
# Environment: WEX_CHECK_BUILD      the Wine build directory
#              WEX_CHECK_PROBE      island-backdrop-probe.exe of the width to test (x86_64 or i686 build)
#              WEX_CHECK_PREFIX     an isolated Wine prefix (created when absent)
#              WEX_CHECK_COMP       the compositor (default /usr/local/bin/wexcomp)
#              WEX_CHECK_MATERIALS  0 (default) or 1: the DwmMaterials gate
#              WEX_CHECK_EXPECT     flat (default with materials off) or none
set -euo pipefail
b=${WEX_CHECK_BUILD:?Set the Wine build directory}
probe=${WEX_CHECK_PROBE:?Set the probe executable}
comp=${WEX_CHECK_COMP:-/usr/local/bin/wexcomp}
materials=${WEX_CHECK_MATERIALS:-0}
expect=${WEX_CHECK_EXPECT:-flat}
[ "$materials" = 0 ] || expect=none
export WINEPREFIX=${WEX_CHECK_PREFIX:?Set an isolated Wayland prefix}
test "$WINEPREFIX" != "$HOME/.wine"
out=$(mktemp -d /tmp/wex-island-backdrop.XXXXXX)
state=$(mktemp -d /tmp/wex-island-backdrop-rt.XXXXXX)
chmod 700 "$state"
mkdir "$state/config"
printf '<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' > "$state/config/rc.xml"
export XDG_RUNTIME_DIR=$state WAYLAND_DISPLAY=wayland-0 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1
export WLR_RENDERER=${WLR_RENDERER:-gles2} WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'
unset DISPLAY
wine=$b/wine
"$comp" -C "$state/config" > "$out/compositor.log" 2>&1 &
compositor=$!
cleanup() {
    "$b/server/wineserver" -k || true
    kill "$compositor" 2>/dev/null || true
    wait "$compositor" 2>/dev/null || true
    rm -rf "$state"
}
trap cleanup EXIT
for ((i=0;i<100;++i)); do
    [ -S "$state/wayland-0" ] && break
    kill -0 "$compositor"
    sleep .1
done
test -S "$state/wayland-0"
cd "$b"
[ -d "$WINEPREFIX" ] || { timeout 300 "$wine" wineboot -i > /dev/null 2>&1; "$b/server/wineserver" -w; }
"$wine" reg add 'HKCU\Software\WineExplorer\Shell' /v DwmAlpha /t REG_DWORD /d 1 /f > /dev/null 2>&1
"$wine" reg add 'HKCU\Software\WineExplorer\Shell' /v DwmMaterials /t REG_DWORD /d "$materials" /f > /dev/null 2>&1
"$b/server/wineserver" -w
rc=0
result=
for dark in 0 1; do
    (env ISLAND_DARK=$dark ISLAND_SECONDS=20 timeout 40 "$wine" "$probe" > "$out/probe$dark.log" 2>&1 &)
    sleep 12
    grim -t ppm "$out/dark$dark.ppm"
    "$b/server/wineserver" -k || true
    sleep 2
    # the editor (0xf9f9f9) marks the client's column; the strip is 65 rows above its top, above the menu island
    val=$(python3 - "$out/dark$dark.ppm" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
head = d.split(b'\n', 3)
w, h = map(int, head[1].split())
px = head[3]
def at(x, y):
    i = (y * w + x) * 3
    return px[i], px[i + 1], px[i + 2]
y_mid = 340
x0 = next((x for x in range(0, w) if at(x, y_mid) == (0xf9, 0xf9, 0xf9)), None)
if x0 is None:
    print("none"); sys.exit(0)
y0 = next((y for y in range(0, h) if at(x0 + 20, y) == (0xf9, 0xf9, 0xf9)), None)
c = at(x0 + 20, y0 - 65)
print('%02x%02x%02x' % c)
PY
)
    result="$result dark$dark=$val"
    if [ "$expect" = flat ]; then
        want=f3f3f3; [ "$dark" = 0 ] || want=202020
        [ "$val" = "$want" ] || rc=1
    fi
done
if [ "$expect" != flat ]; then echo "ISLAND_BACKDROP_MEASURED$result"
elif [ $rc = 0 ]; then echo "ISLAND_BACKDROP_PASSED$result"
else echo "ISLAND_BACKDROP_FAILED$result (output in $out)"; fi
[ $rc = 0 ] || exit 1
rm -rf "$out"
