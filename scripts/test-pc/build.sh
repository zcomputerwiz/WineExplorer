#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# build.sh OUT: the folder for a USB stick with the measurements for a real computer (measure.cpp, ../frame-cost-probe.cpp, README.txt)
set -e
S=$(cd "$(dirname "$0")" && pwd); O=${1:?usage: build.sh OUT}; mkdir -p "$O"
# dwmapi first: the import library of dcomp has a DwmFlush too, which Wine's dcomp has not
L="-ldwmapi -ld3d11 -ldxgi -ldcomp -lshlwapi -lole32 -luuid -luser32 -lgdi32 -lshell32 -ladvapi32"
x86_64-w64-mingw32-g++ -O2 -Wall -municode -mwindows -static -s -o "$O/measure.exe" "$S/measure.cpp" $L
x86_64-w64-mingw32-g++ -O2 -municode -mwindows -static -s -o "$O/frame-cost.exe" "${PROBE:-$S/../frame-cost-probe.cpp}" $L
x86_64-w64-mingw32-g++ -O2 -Wall -Wno-unused-function -municode -mwindows -static -s -o "$O/checks.exe" "$S/checks.cpp" -lgdiplus $L
x86_64-w64-mingw32-gcc -O2 -static -s -o "$O/partial-present.exe" "$S/../partial-present-probe.c" -ld3d9 -lgdi32 -luser32
x86_64-w64-mingw32-gcc -O2 -static -s -o "$O/foreign-view.exe" "$S/../foreign-view-probe.c" -lopengl32 -lgdi32 -luser32
sed 's/\r*$/\r/' "$S/README.txt" > "$O/README.txt"
for f in hung.sh logs.sh; do tr -d '\r' <"$S/$f" >"$O/$f"; done
tr -d '\r' <"$S/collect.sh" >"$O/collect.sh"   # logs of a computer that does not start: from the install stick's debug shell
