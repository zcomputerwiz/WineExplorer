#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-wm-stop.sh: the shell's window manager ends at once in the Wayland session (BGFX-57): headless wexcomp and
# scripts/wm-stop-probe.c, no shell, less than a minute. W: the Wine build, COMP: the compositor (both under test). OUT,
# WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] && [ -n "$COMP" ] || { echo "refusing to run: W and COMP are not set (the builds under test)"; exit 2; }
OUT=${OUT:-/root/wmstop-out}
export WINEPREFIX=${WINEPREFIX:-/root/wmstop-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc
mkdir -p "$OUT"
x86_64-w64-mingw32-gcc -O2 -I"$SELF_DIR/../../src/include" -o "$OUT/wm-stop-probe.exe" "$SELF_DIR/../wm-stop-probe.c" \
    -L"$W/dlls/wexhost/x86_64-windows" -lwexhost || exit 2
R=$(mktemp -d /tmp/wex-wmstop-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
cd "$W" || exit 2
"$COMP" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { ./server/wineserver -k; kill $CPID; wait $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
for i in $(seq 100); do [ -S "$R/wex-shell-0" ] && break; sleep 0.2; done
[ -S "$R/wex-shell-0" ] || { echo "FAIL no compositor"; tail -5 "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
timeout 40 ./wine "$OUT/wm-stop-probe.exe" 2>"$OUT/probe.err" | tr -d '\r' | tee "$OUT/probe.txt"
[ "$(tail -1 "$OUT/probe.txt")" = PASS ] || { echo "FAIL (logs in $OUT)"; exit 1; }
