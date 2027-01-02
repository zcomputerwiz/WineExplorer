#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wexappx for test-staged.sh, which ends or waits at a step that the environment names (WEXAPPX_TEST_STOP):
#
#   build-stop.sh WINE_BUILD_DIR OUT.exe
#
# With the commands that the build tree itself uses for wexappx.exe, 64 bit, but every output is beside OUT.exe. Nothing is
# written into the build tree: this program must never get onto an image. The tree has to be built already.
set -euo pipefail
build=$(readlink -f "$1"); out=$(readlink -m "$2")
# shellcheck disable=SC2034  # used in the commands that are taken from the Makefile
object=${out%.exe}.o
dir=programs/wexappx/x86_64-windows
[ -f "$build/$dir/wexappx.exe" ] || { echo "no $dir/wexappx.exe in $build" >&2; exit 1; }
case "$out" in "$build"/*) echo "the output must not be in the build tree" >&2; exit 1 ;; esac
mkdir -p "$(dirname "$out")"
cd "$build"
source=$(sed -n "\|^$dir/wexappx\.o: .*/wexappx\.c|{s|^$dir/wexappx\.o: \(.*/wexappx\.c\).*|\1|p;q}" Makefile)
[ -f "$source" ] || { echo "no source of wexappx.o in the Makefile" >&2; exit 1; }
# what make would do if the source were new, one command in a line
commands=$(make -n -W "$source" "$dir/wexappx.exe" | sed -e ':a' -e '/\\$/N; s/\\\n//; ta')
compile=$(grep -F -- " -o $dir/wexappx.o " <<<"$commands") link=$(grep -F -- " -o $dir/wexappx.exe " <<<"$commands")
[ "$(wc -l <<<"$compile")" = 1 ] && [ "$(wc -l <<<"$link")" = 1 ] || { echo "the commands for wexappx.exe are not as expected" >&2; exit 1; }
before=$(stat -c '%Y %s %i' "$dir/wexappx.exe" "$dir/wexappx.o")
eval "${compile/ -o $dir\/wexappx.o / -o \"\$object\" -DWEXAPPX_TEST_STOP }"
link=${link/ -o $dir\/wexappx.exe / -o \"\$out\" }
eval "${link/ $dir\/wexappx.o/ \"\$object\"}"
[ "$(stat -c '%Y %s %i' "$dir/wexappx.exe" "$dir/wexappx.o")" = "$before" ] || { echo "the build tree has changed" >&2; exit 1; }
# the one has the steps, the other must not have them
has_steps() { [ "$(strings -el "$1" | grep -cx WEXAPPX_STOP)" != 0 ]; }
has_steps "$out" || { echo "$out does not stop" >&2; exit 1; }
! has_steps "$dir/wexappx.exe" || { echo "the build tree's wexappx.exe has the test's steps" >&2; exit 1; }
echo "built $out"
