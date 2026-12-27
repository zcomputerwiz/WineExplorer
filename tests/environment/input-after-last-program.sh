#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Without the shell: does a program get mouse and keyboard input when it is started after the last one ended and the server closed
# the desktop (BXAML-139)? Three programs one after the other, three seconds apart, on a screen of its own.
#
#   input-after-last-program.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist; its fresh prefix is the only one touched, and is removed at the end. Needs xvfb-run, xdotool and the MinGW compiler.
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
if [ -z "${INPUT_TEST_SCREEN:-}" ]; then
  test ! -e "$run" || exit 1
  exec env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR INPUT_TEST_SCREEN=1 xvfb-run -a -s '-screen 0 800x600x24 -noreset' bash "$0" "$build" "$run"
fi
mkdir -p -- "$run/prefix"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver" WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
trap '"$WINESERVER" -k; "$WINESERVER" -w; rm -rf --one-file-system "$run/prefix"' EXIT
x86_64-w64-mingw32-gcc -O1 -Wall -o "$run/input.exe" "$here/input-after-last-program.c" -lgdi32 -luser32 || exit 1
timeout 200s "$build/wine" wineboot -i > "$run/wineboot.log" 2>&1 || { echo "FAIL wineboot"; exit 1; }
overall=0
for i in 1 2 3; do
  timeout 60s "$build/wine" "$run/input.exe" > "$run/$i.log" 2>&1 & program=$!
  # until the window is there
  for t in $(seq 40); do [ -n "$(xdotool search --onlyvisible --name '^input$' 2>/dev/null)" ] && break; sleep 0.25; done
  sleep 1; xdotool mousemove 300 250; sleep 0.3; xdotool mousemove 200 200; sleep 0.3; xdotool mousedown 1; sleep 0.1; xdotool mouseup 1; sleep 0.5
  xdotool key a; wait $program
  got=$(tr -d '\r' < "$run/$i.log" | tr '\n' ' ')
  if [ "$got" = "click key " ]; then echo "PASS program $i: $got"; else echo "FAIL program $i: $got"; overall=1; fi
  sleep 3
done
echo "RESULT $([ $overall = 0 ] && echo passed || echo failed)"
exit $overall
