#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# OS-154: builds Wine twice from nothing and says what differs in the installed files, and where in each file.
#
#   WINE_SRC=DIR [T=DIR] installer/tests/test-wine-twice.sh
#
# WINE_SRC: a Wine tree of one commit with our modules in it (scripts/assemble.py); it is copied and stays as it is. Without ccache,
# which would hand the first build's objects to the second. The second time the clock, the umask, the time zone, the language, the
# temporary folder and the number of jobs are others. Both builds have the same path, as the packages' build has; ELSEWHERE=1 gives
# the second one another path, for sources and build. FIRST=DIR takes the files of an earlier run (T/1 of KEEP=1) for the first build.
# T: where to work (about 20 GB, removed at the end; KEEP=1 leaves it). A folder that exists is refused.
# By hand only: two full builds at low priority (scripts/lab/wex-make.sh), which hold the machine's build lock meanwhile.
set -uo pipefail
ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
[ -x "${WINE_SRC:-}/configure" ] || { echo "refusing to run: WINE_SRC is no Wine tree"; exit 2; }
T=${T:-${TMPDIR:-/tmp}/winetwice.$$}
mkdir "$T" || { echo "refusing to run: cannot make $T"; exit 2; }
T=$(cd "$T" && pwd)
if [ -n "${KEEP:-}" ]; then echo "The builds are in $T"; else trap 'rm -rf -- "${T:?}"' EXIT; fi
export CCACHE_DISABLE=1

build() {   # build ROUND PLACE JOBS: installs into $T/ROUND
    local round=$1 place=$2 jobs=$3 start=$SECONDS
    # (-L: scripts/assemble.py puts our modules there as links)
    mkdir -p "$place/build" "$T/tmp-$round" && cp -aL "$WINE_SRC" "$place/wine" || return 1
    (
        cd "$place/build" || exit 1
        export TMPDIR=$T/tmp-$round
        if [ "$round" = 2 ]; then umask 022; export TZ=Pacific/Auckland LC_ALL=C.UTF-8 LANG=C.UTF-8; else umask 002; export LC_ALL=C; fi
        nice -n 10 ../wine/configure --enable-archs=i386,x86_64 --prefix=/usr/local &&
        SOURCE_DATE_EPOCH=$(bash "$ROOT/scripts/lib/wine-source-date.sh" "$PWD") && export SOURCE_DATE_EPOCH &&
        bash "$ROOT/scripts/lab/wex-make.sh" -j"$jobs" &&
        nice -n 10 make -s install DESTDIR="$T/$round"
    ) >"$T/$round.log" 2>&1 || { echo "FAIL: build $round:"; tail -n 20 "$T/$round.log"; return 1; }
    echo "build $round: $(((SECONDS - start) / 60)) minutes, $(find "$T/$round" -type f | wc -l) files"
}

first=${FIRST:-$T/1} second=$T/place
[ -n "${FIRST:-}" ] || build 1 "$T/place" 16 || exit 1
if [ -n "${ELSEWHERE:-}" ]; then second=$T/another-place/below; else rm -rf -- "${T:?}/place"; fi
build 2 "$second" 11 || exit 1
python3 "$ROOT/installer/tests/tree-differences.py" "$first" "$T/2"
