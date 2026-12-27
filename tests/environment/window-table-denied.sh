#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Window calls with a sandbox's token (B399): none may fault, a thread with the token still gets its window (the table belongs to the
# process), and a process with it is told that there is no window.
#
#   window-table-denied.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist; its fresh prefix is the only one touched, and is removed at the end. Needs xvfb-run and the MinGW compilers.
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
if [ -z "${DENIED_TEST_SCREEN:-}" ]; then
  test ! -e "$run" || exit 1
  exec env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR DENIED_TEST_SCREEN=1 xvfb-run -a -s '-screen 0 1280x900x24 -noreset' bash "$0" "$build" "$run"
fi
mkdir -p -- "$run/prefix"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver" WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
trap '"$WINESERVER" -k; "$WINESERVER" -w; rm -rf --one-file-system "$run/prefix"' EXIT
for a in x86_64 i686; do $a-w64-mingw32-gcc -O1 -Wall -o "$run/$a.exe" "$here/window-table-denied.c" -ladvapi32 || exit 1; done
timeout 200s "$build/wine" wineboot -i > "$run/wineboot.log" 2>&1 || { echo "FAIL wineboot"; exit 1; }
# the desktop stays while the programs come and go
"$build/wine" explorer.exe /desktop=shell,1280x900 > /dev/null 2>&1 &
sleep 5
overall=0
check() { if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; overall=1; fi; }
part() { sed -n "/^== $1\$/,/^exit /p" "$run/$a.txt"; }
for a in x86_64 i686; do
  timeout 200s "$build/wine" "$run/$a.exe" 2>&1 | tr -d '\r' > "$run/$a.txt"
  for kind in plain thread identify process; do
    part $kind | grep -x END >/dev/null && part $kind | grep -x 'exit 0' >/dev/null; check $? "$a $kind: the program goes on to its end"
    ! part $kind | grep -E 'EXCEPTION|-1073741819' >/dev/null; check $? "$a $kind: no fault, and none in an answer"
  done
  for kind in thread identify; do
    [ "$(part $kind | grep -c 'window yes, error 0, IsWindow 1, visible 1')" = 3 ]; check $? "$a $kind: a window with the token, in another thread and without it"
    part $kind | grep -x 'the thread still has its token: 1, restricted 1' >/dev/null; check $? "$a $kind: it has its token back"
  done
  part process | grep 'desktop yes, IsWindow 0,' >/dev/null && part process | grep 'window no, error 1400,' >/dev/null; check $? "$a process: no window, with an error"
done
echo "RESULT $([ $overall = 0 ] && echo passed || echo failed)"
exit $overall
