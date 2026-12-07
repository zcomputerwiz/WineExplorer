#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Build brokertest.exe for x64 and x86 with MinGW-w64, against the two Wine headers it needs.
#   build-brokertest.sh WINE_SOURCE_DIR OUT_DIR
set -euo pipefail
src=$(readlink -f "$1")
here=$(dirname "$(readlink -f "$0")")
out=$2
mkdir -p "$out/inc/wine" "$out/x64" "$out/x86"
cp "$src/include/wine/wex_pipe.h" "$src/include/wine/appservice_broker.h" "$out/inc/wine/"
for arch in x64 x86; do
  if [ $arch = x64 ]; then cc=x86_64-w64-mingw32-gcc; else cc=i686-w64-mingw32-gcc; fi
  $cc -O1 -Wall -Wno-unused-function -municode -D_WIN32_WINNT=0x0A00 -I "$out/inc" -o "$out/$arch/brokertest.exe" \
      "$here/brokertest.c" -Wl,--stack,8388608 -lole32 -luuid -ladvapi32
done
cp "$here/AppxManifest.xml" "$out/"
