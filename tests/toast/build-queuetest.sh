#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Build queuetest.exe (the shell's queue of notifications by itself) for x64 and x86 with MinGW-w64.
#   build-queuetest.sh OUT_DIR
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
shell=$here/../../src/dlls/wexshell
out=$1
for arch in x64 x86; do
  if [ $arch = x64 ]; then cc=x86_64-w64-mingw32-gcc; else cc=i686-w64-mingw32-gcc; fi
  mkdir -p "$out/$arch"
  $cc -O1 -Wall -Wextra -Wno-unused-parameter -Werror -I "$shell" -o "$out/$arch/queuetest.exe" "$here/queuetest.c" "$shell/toastqueue.c"
done
