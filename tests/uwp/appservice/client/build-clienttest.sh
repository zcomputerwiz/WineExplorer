#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Build clienttest.exe for x64 and x86 the way the WoW64 Wine build builds its programs: MinGW-w64 with Wine's headers
# (the WinRT ones are generated in the build tree) and Wine's import libraries and C runtime, linked by winegcc.
#   build-clienttest.sh WINE_SOURCE_DIR WINE_BUILD_DIR OUT_DIR
set -euo pipefail
src=$(readlink -f "$1")
build=$(readlink -f "$2")
here=$(dirname "$(readlink -f "$0")")
out=$3
mkdir -p "$out/x64" "$out/x86"
for arch in x64 x86; do
  if [ $arch = x64 ]; then target=x86_64-w64-mingw32; dir=x86_64-windows; else target=i686-w64-mingw32; dir=i386-windows; fi
  "$target-gcc" -c -o "$out/$arch/clienttest.o" "$here/clienttest.c" -nostdinc -I "$build/include" -I "$src/include" \
      -I "$src/include/msvcrt" -D_UCRT -D__WINE_PE_BUILD -O1 -Wall -Wno-unused-function -fno-strict-aliasing
  libs=
  for lib in combase ole32 advapi32; do libs="$libs $build/dlls/$lib/$dir/lib$lib.a"; done
  "$build/tools/winegcc/winegcc" -o "$out/$arch/clienttest.exe" --wine-objdir "$build" --cc-cmd="$target-gcc" \
      -b $target -mconsole -municode "$out/$arch/clienttest.o" $libs \
      "$build/libs/winecrt0/$dir/libwinecrt0.a" "$build/libs/compiler-rt/$dir/libcompiler-rt.a" \
      "$build/dlls/ucrtbase/$dir/libucrtbase.a" "$build/dlls/kernel32/$dir/libkernel32.a" \
      "$build/dlls/ntdll/$dir/libntdll.a"
done
cp "$here/AppxManifest.xml" "$out/"
