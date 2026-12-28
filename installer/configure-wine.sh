#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# configure-wine.sh [BUILD_DIR] [CONFIGURE ARGUMENTS...]: configures Wine as the packages are built (WoW64), so that a checkout in any
# folder gives the same files (OS-154). BUILD_DIR: build/wow64 of this checkout. After it: scripts/lab/wex-make.sh -C BUILD_DIR -j16.
#
#   - The compilers and the assembler write the folders of the build and of the sources into the debug information, and __FILE__ into
#     the code. Here those folders are always /usr/src/wineexplorer/build/wow64 and /usr/src/wineexplorer/wine. Backtraces name
#     function, file and line as before; how a debugger finds the sources: docs/TOOLING.md.
#   - The prefix is /usr/local, where the packages install: some programs have it in them (widl, winegcc, wine).
#
# Wine's own tools write the relative path from the build to the sources into some files, which no flag changes: 389 headers that widl
# makes ("from ../../wine/...") and a text in winegcc. So packages are the same only with BUILD_DIR two folders below a checkout.
#
# CFLAGS, CXXFLAGS and CROSSCFLAGS (for the DLLs and programs) are added to, if they are set.
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
build=$ROOT/build/wow64
case "${1:-}" in ''|-*) ;; *) build=$1; shift ;; esac
[ -x "$ROOT/wine/configure" ] || { echo "no $ROOT/wine/configure: is the submodule there, and has scripts/assemble.sh run?" >&2; exit 1; }
mkdir -p "$build"
cd "$build"
build=$(pwd -P)
source=$(realpath --relative-to="$build" "$ROOT/wine")      # as the compilers see it
case "$build$ROOT" in *[[:space:]=]*) echo "a folder with a space or = cannot be mapped: $build" >&2; exit 1 ;; esac

# make does not compile again for other flags: what is there would stay as it is
for flags in CFLAGS i386_CFLAGS x86_64_CFLAGS; do
    if [ -f Makefile ] && ! grep "^$flags = " Makefile | grep -F -- "-ffile-prefix-map=$build=/usr/src/" >/dev/null; then
        echo "$build is configured otherwise, or was moved: delete it first" >&2
        exit 1
    fi
done

map="-ffile-prefix-map=$build=/usr/src/wineexplorer/build/wow64 -ffile-prefix-map=$source=/usr/src/wineexplorer/wine"
# As arguments: "config.status --recheck", which make runs by itself when configure is newer, repeats those. Of the environment it
# keeps CFLAGS and CXXFLAGS, but not CROSSCFLAGS: the DLLs would lose the map.
# (Not with exec, which makes the name absolute, and the sources' folder with it.)
"$source/configure" --enable-archs=i386,x86_64 --prefix=/usr/local CFLAGS="${CFLAGS:--g -O2} $map" \
    CXXFLAGS="${CXXFLAGS:--g -O2} $map" CROSSCFLAGS="${CROSSCFLAGS:--g -O2} $map" "$@"
