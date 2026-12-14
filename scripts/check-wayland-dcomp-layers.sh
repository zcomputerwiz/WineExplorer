#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# check-wayland-dcomp-layers.sh: G4B/E, a DirectComposition scene of a swap chain and a composition surface shown as
# compositor layers on Wayland, checked on the compositor's own output (a Wine test cannot read it: GetPixel of the
# screen gives 0xffffffff under native Wayland).
#
# Headless wexcomp on a GPU renderer (gles2 with a DRM render node, llvmpipe over vgem where there is none), the dcomp
# test of the build under WINE_EXPERIMENTAL=dcomplayers with WINE_DCOMP_TEST_HOLD_MS (the layer test keeps its frame on
# the screen that long at each colour), `grim -t ppm` in a loop, then check-wayland-dcomp-layers.py on the frames: the
# four block colours, tolerance 0. Prints DCOMP_LAYERS_PASSED, or DCOMP_LAYERS_NOT_EXERCISED (exit 0) where the scene cannot be
# shown as layers (no WGL_WINE_layer), or DCOMP_LAYERS_FAILED. The test's own counter checks (no CPU composition and no readback per Commit, the
# surface was a layer) must not fail either; its GetPixel checks may (they read 0xffffffff here).
#
# Environment: WEX_CHECK_BUILD   the Wine build directory (default $PWD)
#              WEX_CHECK_COMP    the compositor binary (default /usr/local/bin/wexcomp)
#              WEX_CHECK_ARCH    x86_64 (default) or i386: the test executable of that width
#              WEX_CHECK_PREFIX  an isolated Wine prefix (created when absent)
#              WEX_CHECK_OUT     where the frames and logs go (default a new directory under /tmp)
#              WEX_CHECK_KEEP   keep the frames of a passing run (about 2 GB)
# Command:     WEX_CHECK_BUILD=/path/build/wow64 WEX_CHECK_PREFIX=/tmp/dl-pfx scripts/check-wayland-dcomp-layers.sh
set -euo pipefail
scripts=$(dirname "$(readlink -f "$0")")
b=${WEX_CHECK_BUILD:-$PWD}
comp=${WEX_CHECK_COMP:-/usr/local/bin/wexcomp}
arch=${WEX_CHECK_ARCH:-x86_64}
export WINEPREFIX=${WEX_CHECK_PREFIX:?Set an isolated Wayland prefix}
test "$WINEPREFIX" != "$HOME/.wine"
out=${WEX_CHECK_OUT:-$(mktemp -d /tmp/wex-dcomp-layers.XXXXXX)}
mkdir -p "$out/frames"
rm -f "$out"/frames/*.ppm
state=$(mktemp -d /tmp/wex-dcomp-layers-rt.XXXXXX)
chmod 700 "$state"
mkdir "$state/config"
printf '<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' > "$state/config/rc.xml"
export XDG_RUNTIME_DIR=$state WAYLAND_DISPLAY=wayland-0 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1
export WLR_RENDERER=${WLR_RENDERER:-gles2} WLR_RENDERER_ALLOW_SOFTWARE=1 WEX_SHELL_SOCKET=wex-shell-0
export WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'
unset DISPLAY
modprobe vgem 2>/dev/null || true
wine=$b/wine
test=$(ls "$b"/dlls/dcomp/tests/"$arch"-windows/*_test.exe)
"$comp" -C "$state/config" > "$out/compositor.log" 2>&1 &
compositor=$!
grabber=
cleanup() {
    rm -f "$state/grabbing"
    [ -z "$grabber" ] || wait "$grabber" 2>/dev/null || true
    "$b/server/wineserver" -k || true
    kill "$compositor" 2>/dev/null || true
    wait "$compositor" 2>/dev/null || true
}
trap cleanup EXIT
for ((i=0;i<100;++i)); do
    if [ -S "$state/wayland-0" ]; then break; fi
    kill -0 "$compositor"
    sleep .1
done
test -S "$state/wayland-0"
cd "$b"
[ -d "$WINEPREFIX" ] || { timeout 300 "$wine" wineboot -i > /dev/null 2>&1; "$b/server/wineserver" -w; }
touch "$state/grabbing"
( n=0; while [ -e "$state/grabbing" ]; do grim -t ppm "$out/frames/$n.ppm" 2>/dev/null; n=$((n+1)); sleep 0.2; done ) &
grabber=$!
WINE_EXPERIMENTAL=dcomplayers WINE_DCOMP_TEST_HOLD_MS=3000 timeout 900 "$wine" "$test" dcomp > "$out/dcomp.log" 2>&1 || true
rm -f "$state/grabbing"
wait "$grabber" 2>/dev/null || true
grabber=
grep -a 'tests executed' "$out/dcomp.log" | tail -3
# the counters of the layer test: the route composed nothing and read nothing back, and the surface was a layer
if grep -aE 'The surface was never a layer|CPU compositions|readbacks|surface layers, expected|snapshots, expected' "$out/dcomp.log"; then
    echo "DCOMP_LAYERS_FAILED the layer test's counters failed (above)"
    exit 1
fi
# no WGL_WINE_layer (the EGL has no dma-buf export, as on llvmpipe without a DRM render node) or no counters: the route
# cannot be exercised here, which is not a failure of it; the line below says so, and the exit status is 0
if grep -aqE 'The scene is not shown as compositor layers here|The scenes are not shown as compositor layers here|No composition counters' "$out/dcomp.log"; then
    echo "DCOMP_LAYERS_NOT_EXERCISED the scene was not shown as compositor layers here (no WGL_WINE_layer? set WINEDEBUG=warn+dcomplayers and look for \"No WGL_WINE_layer\"); output in $out"
    exit 0
fi
python3 "$scripts/check-wayland-dcomp-layers.py" "$out/frames" | tee "$out/result.log"
grep -q DCOMP_LAYERS_PASSED "$out/result.log"
# 600 frames of 3 MB: kept (WEX_CHECK_KEEP=1) or after a failure only
[ -n "${WEX_CHECK_KEEP:-}" ] || rm -rf "$out/frames"
echo "output in $out"
