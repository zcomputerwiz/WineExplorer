#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# OS-154: packages the same build twice and compares the .deb files bit by bit.
#
#   BUILD_DIR=DIR installer/tests/test-packages-twice.sh [wine] [wexcomp]     (both without arguments)
#
# The second time the clock, the umask, the time zone, the language and the temporary folder are others, our own small
# programs are compiled again, and the compositor is built from nothing. Wine is not built again: BUILD_DIR's files are
# packed twice. (Its DLLs carry the time of their linking: two builds of Wine differ, docs/TOOLING.md.) Needs what the
# two scripts need, and a clean commit, or WEX_PACKAGE_VERSION_SUFFIX or SOURCE_DATE_EPOCH.
# KEEP=1 leaves the packages in the folder that is printed.
set -uo pipefail
ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
[ $# -gt 0 ] || set -- wine wexcomp
T=$(mktemp -d "${TMPDIR:-/tmp}/wextwice.XXXXXXXX") || exit 1
if [ -n "${KEEP:-}" ]; then echo "The packages are in $T"; else trap 'rm -rf -- "$T"' EXIT; fi
failed=0

run() {   # run ROUND PART: the packages of PART in $T/ROUND
    local round=$1 part=$2 dir
    mkdir -p "$T/$round" "$T/tmp-$round"
    for dir in wexprefetchd wex-journal-bridge wex-s0-run wex-appservice-start; do
        if [ "$part" = wine ] && ! make -s -C "$ROOT/src/$dir" clean; then echo "FAIL: $dir has no clean"; return 1; fi
    done
    (
        export OUT_DIR=$T/$round TMPDIR=$T/tmp-$round
        # the same path for both: what a compiler writes of the source's path is not what is tested here
        export WEXCOMP_BUILD_DIR=$T/build/wexcomp; unset WEXCOMP_FX_BUILD_DIR
        [ "$part" != wexcomp ] || rm -rf "$T/build"
        if [ "$round" = 2 ]; then umask 022; export TZ=Pacific/Auckland LC_ALL=C.UTF-8 LANG=C.UTF-8; else umask 002; export LC_ALL=C; fi
        exec bash "$ROOT/installer/package-$part.sh"
    ) >"$T/$round-$part.log" 2>&1 || { echo "FAIL: package-$part.sh, round $round:"; tail -n 20 "$T/$round-$part.log"; return 1; }
}

difference() {   # difference NAME: what differs in the two packages of this name
    local n
    for n in 1 2; do
        mkdir -p "$T/x$n"
        dpkg-deb -e "$T/$n/$1" "$T/x$n/DEBIAN"
        dpkg-deb --fsys-tarfile "$T/$n/$1" | tar xf - -C "$T/x$n"
        dpkg-deb --fsys-tarfile "$T/$n/$1" | TZ=UTC tar tvf - --full-time >"$T/list$n"
    done
    diff -rq --no-dereference "$T/x1" "$T/x2" | head -n 20      # the contents
    diff "$T/list1" "$T/list2" | head -n 20                     # modes, sizes, times, order
    rm -rf "$T/x1" "$T/x2"
}

jobs=()
for part in "$@"; do
    { run 1 "$part" && sleep 2 && run 2 "$part"; } & jobs+=($!)      # (another second on the clock)
done
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
for deb in "$T"/1/*.deb; do
    name=${deb##*/}
    if [ ! -f "$deb" ]; then echo "FAIL: no package was made"; failed=1
    elif [ ! -f "$T/2/$name" ]; then echo "FAIL: $name was not made the second time"; failed=1
    elif cmp -s "$deb" "$T/2/$name"; then echo "PASS: $name is the same ($(sha256sum <"$deb" | cut -c1-16)...)"
    else echo "FAIL: $name differs:"; difference "$name"; failed=1
    fi
done
exit $failed
