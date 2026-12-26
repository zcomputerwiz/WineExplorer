#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# run-folder-module-tests.sh: run required shell32 and comdlg32 tests for both widths
# in a fresh prefix under unshare -n with its own Xvfb.
set -u

[ -n "${W:-}" ] || { echo "refusing to run: W is not set"; exit 2; }
OUT=${OUT:-/root/small/modtests-out}
TMPBASE=${TMPBASE:-/root/small/tmp}
export TMPDIR="$TMPBASE"
mkdir -p "$OUT" "$TMPBASE"

SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
WEX_OWN_X11_DIR=${WEX_OWN_X11_DIR:-} own_x11_dir "$@"

export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY

pfx=$(mktemp -d "$TMPBASE/pfx-modtest-XXXXXX")
trap 'WINEPREFIX="$pfx" "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "$pfx"' EXIT
export WINEPREFIX="$pfx"
export XDG_DATA_HOME="$pfx/xdg-data"
export XDG_CONFIG_HOME="$pfx/xdg-cfg"
mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"

unshare -n bash -c '
    set -u
    ip link set lo up 2>/dev/null || true
    dispfile="'"$pfx"'/xvfb.disp"
    mkfifo "$dispfile"
    exec 3<>"$dispfile"
    Xvfb -displayfd 3 -screen 0 1024x768x24 -nolisten tcp >/dev/null 2>&1 &
    xvfb=$!
    trap "exec 3>&- 2>/dev/null || true; rm -f \"$dispfile\"; WINEPREFIX=\"$WINEPREFIX\" \"$W/server/wineserver\" -k 2>/dev/null || true; kill $xvfb 2>/dev/null || true; wait $xvfb 2>/dev/null || true" EXIT
    read -t 10 -u 3 dispnum || exit 2
    exec 3>&-
    export DISPLAY=":$dispnum"
    for i in $(seq 50); do [ -e "/tmp/.X11-unix/X$dispnum" ] && break; sleep 0.1; done
    cd "$W" || exit 2
    timeout 120 ./wine wineboot -i >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1

    for arch in x86_64 i386; do
        s32="$W/dlls/shell32/tests/$arch-windows/shell32_test.exe"
        cd32="$W/dlls/comdlg32/tests/$arch-windows/comdlg32_test.exe"
        for t in shlview ebrowser shelllink shlfileop shellpath systray; do
            echo "=== shell32:$t ($arch) ==="
            timeout 180 ./wine "$s32" "$t" >"'"$OUT"'/shell32-$t-$arch.log" 2>&1
            tail -n 3 "'"$OUT"'/shell32-$t-$arch.log"
            grep -E "Test failed|tests executed" "'"$OUT"'/shell32-$t-$arch.log" | tail -n 10 || true
        done
        for t in itemdlg filedlg; do
            echo "=== comdlg32:$t ($arch) ==="
            timeout 180 ./wine "$cd32" "$t" >"'"$OUT"'/comdlg32-$t-$arch.log" 2>&1
            tail -n 3 "'"$OUT"'/comdlg32-$t-$arch.log"
            grep -E "Test failed|tests executed" "'"$OUT"'/comdlg32-$t-$arch.log" | tail -n 10 || true
        done
    done
    timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
'
