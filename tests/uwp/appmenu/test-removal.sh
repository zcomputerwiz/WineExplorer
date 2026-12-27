#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The removal of a package whose application is running: its processes end, its files go, and nobody else's process ends.
#
#   test-removal.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist; its fresh prefix is the only one touched. The application is Wine's ping, which needs no display.
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
unset DISPLAY WAYLAND_DISPLAY
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 120s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
trap '"$WINESERVER" -k; "$WINESERVER" -w' EXIT
# the processes of this prefix with that program
count() { local n=0 f; for f in /proc/[0-9]*; do
  { tr '\0' ' ' < "$f/cmdline" | grep -iF "\\$1" >/dev/null && tr '\0' '\n' < "$f/environ" | grep -xF "WINEPREFIX=$WINEPREFIX" >/dev/null && n=$((n+1)); } 2>/dev/null; done; echo $n; }

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/" || exit 1
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f
python3 -I "$here/make-package.py" "$build/programs/ping/x86_64-windows/ping.exe" 1 "$run/v1.appx" || exit 1
store="$WINEPREFIX/drive_c/users/$USER/AppData/Local/WineExplorer/WindowsApps"

"$build/wine" ping -n 300 127.0.0.1 > /dev/null 2>&1 &
for round in 1 2; do
  w "$run/install-$round.log" wexappx install --development "Z:$run/v1.appx"; check $? "round $round: install"
  full=$(tr -d '\r' < "$run/install-$round.log" | sed -n 's/^Installed //p')
  id=$(tr -d '\r' < "$run/install-$round.log" | sed -n 's/^Application: \(.*!One\)$/\1/p')
  for i in 1 2; do w "$run/start-$round-$i.log" start "shell:AppsFolder\\$id" -n 300 127.0.0.1; done
  sleep 3
  [ "$(count app.exe)" = 2 ]; check $? "round $round: the application runs twice"
  w "$run/uninstall-$round.log" wexappx uninstall "$full"; check $? "round $round: uninstall"
  [ "$(count app.exe)" = 0 ]; check $? "round $round: its processes have ended"
  [ -n "$full" ] && [ ! -e "$store/$full" ]; check $? "round $round: its files are gone"
  [ "$(count ping.exe)" -ge 1 ]; check $? "round $round: a program that is not of the package still runs"
done
note "RESULT $([ $overall = 0 ] && echo passed || echo failed)"
exit $overall
