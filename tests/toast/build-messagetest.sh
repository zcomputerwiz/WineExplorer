#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Build messagetest.exe (the checks of a notification message by themselves) for x64 and x86 with MinGW-w64.
#   build-messagetest.sh WINE_SOURCE_DIR OUT_DIR
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
src=$(readlink -f "$1")
out=$2
mkdir -p "$out/inc/wine"
cp "$src/include/wine/wex_toast.h" "$out/inc/wine/"
for arch in x64 x86; do
  if [ $arch = x64 ]; then cc=x86_64-w64-mingw32-gcc; else cc=i686-w64-mingw32-gcc; fi
  mkdir -p "$out/$arch"
  $cc -O1 -Wall -Wextra -Werror -I "$out/inc" -o "$out/$arch/messagetest.exe" "$here/messagetest.c"
done
