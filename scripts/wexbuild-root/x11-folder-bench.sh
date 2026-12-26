#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-folder-bench.sh: benchmark opening a folder with 2000 files (1800 .txt + 200 .exe
# with distinct embedded icons). Reports time to first paint and time to last icon change.
set -u

[ -n "${W:-}" ] || { echo "refusing to run: W is not set"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_DIR=$(cd "$SELF_DIR/../.." && pwd)
OUT=${OUT:-/root/small/folder-bench-out}
TMPBASE=${TMPBASE:-/root/small/tmp}
VIEW=${VIEW:-1}
export TMPDIR="$TMPBASE"

mkdir -p "$OUT" "$TMPBASE"
. "$SELF_DIR/lib-lab-tools.sh"
WEX_OWN_X11_DIR=${WEX_OWN_X11_DIR:-} own_x11_dir "$@"
export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY

TOOLS="$OUT/tools"
mkdir -p "$TOOLS"
x86_64-w64-mingw32-gcc -O2 -municode -o "$TOOLS/probe64.exe" "$REPO_DIR/scripts/folder-late-probe.c" \
    -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lshlwapi -luuid || exit 2
python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/base.ico" 10 20 30 || exit 2
printf '1 ICON "%s/base.ico"\n' "$TOOLS" > "$TOOLS/app.rc"
x86_64-w64-mingw32-windres "$TOOLS/app.rc" -o "$TOOLS/app.o" || exit 2
x86_64-w64-mingw32-gcc -O2 -mwindows -o "$TOOLS/base-app.exe" "$REPO_DIR/scripts/folder-late-app.c" "$TOOLS/app.o" || exit 2

pfx=$(mktemp -d "$TMPBASE/pfx-bench-XXXXXX")
trap 'WINEPREFIX="$pfx" "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "$pfx"' EXIT

mkdir -p "$pfx/drive_c/Bench"
python3 "$REPO_DIR/scripts/make-bench-folder.py" "$TOOLS/base-app.exe" "$pfx/drive_c/Bench" || exit 2

export WINEPREFIX="$pfx"
export XDG_DATA_HOME="$pfx/xdg-data"
export XDG_CONFIG_HOME="$pfx/xdg-cfg"
mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"
LOG="$OUT/bench.log"
rm -f "$LOG"

unshare -n bash -c '
    set -u
    ip link set lo up 2>/dev/null || true
    dispfile="'"$pfx"'/xvfb.disp"
    mkfifo "$dispfile"
    exec 3<>"$dispfile"
    Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
    xvfb=$!
    trap "exec 3>&- 2>/dev/null || true; rm -f \"$dispfile\"; WINEPREFIX=\"$WINEPREFIX\" \"$W/server/wineserver\" -k 2>/dev/null || true; kill $xvfb 2>/dev/null || true; wait $xvfb 2>/dev/null || true" EXIT
    read -t 10 -u 3 dispnum || exit 2
    exec 3>&-
    export DISPLAY=":$dispnum"
    for i in $(seq 50); do [ -e "/tmp/.X11-unix/X$dispnum" ] && break; sleep 0.1; done
    cd "$W" || exit 2
    timeout 120 ./wine wineboot -i >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1
    ./wine reg add "HKCR\\.exe" /ve /t REG_SZ /d exefile /f >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1
    timeout 60 ./wine "'"$TOOLS/probe64.exe"'" bench "C:\\Bench" "'"$LOG"'" "'"$VIEW"'" 15000
    timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
'
cat "$LOG"
