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
# packed twice. Needs what the two scripts need, and a clean commit, or WEX_PACKAGE_VERSION_SUFFIX or SOURCE_DATE_EPOCH.
# WINE_TOO=1: the second packages come from a second checkout of this commit in another folder, with a Wine built there from nothing:
# what somebody gets who checks our packages (25 minutes more, 8 GB; without ccache). BUILD_DIR is then a build from nothing that
# installer/configure-wine.sh configured. SECOND=DIR: DIR is the second checkout, with its Wine built already (7 minutes).
# Only Wine's files, and where in them the difference is: test-wine-twice.sh.
# KEEP=1 leaves the packages in the folder that is printed.
set -uo pipefail
ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
[ $# -gt 0 ] || set -- wine wexcomp
T=$(mktemp -d "${TMPDIR:-/tmp}/wextwice.XXXXXXXX") || exit 1
[ -z "${SECOND:-}" ] || WINE_TOO=1
SECOND=${SECOND:-$ROOT}
compositor=build/wextwice.$$                    # its build folder in each checkout, with WINE_TOO
clean_up() { rm -rf -- "${ROOT:?}/$compositor" "$ROOT/$compositor-fx" "${SECOND:?}/$compositor" "$SECOND/$compositor-fx"; [ -n "${KEEP:-}" ] || rm -rf -- "${T:?}"; }
trap clean_up EXIT
[ -z "${KEEP:-}" ] || echo "The packages are in $T"
failed=0

second_checkout() {   # second_checkout DIR: this commit with its submodules, and Wine built from nothing in DIR/build/wow64
    local dir=$1 sub
    git -C "$ROOT" diff --quiet --ignore-submodules=all HEAD -- || { echo "FAIL: WINE_TOO needs a clean commit"; return 1; }
    (
        set -e
        git clone -q --no-checkout "$ROOT" "$dir"
        git -C "$dir" checkout -q "$(git -C "$ROOT" rev-parse HEAD)"
        for sub in wine wexcomp; do
            git clone -q --no-checkout "$ROOT/$sub" "$dir/$sub"
            git -C "$dir/$sub" checkout -q "$(git -C "$ROOT" rev-parse "HEAD:$sub")"
        done
        export CCACHE_DISABLE=1
        bash "$dir/scripts/assemble.sh"
        bash "$dir/installer/configure-wine.sh"
        bash "$dir/scripts/lab/wex-make.sh" -C "$dir/build/wow64" -j"$(nproc)"
    ) >"$T/second-checkout.log" 2>&1 || { echo "FAIL: the second checkout:"; tail -n 20 "$T/second-checkout.log"; return 1; }
}

run() {   # run ROUND PART: the packages of PART in $T/ROUND
    local round=$1 part=$2 dir root=$ROOT
    [ "$round" = 1 ] || root=$SECOND
    mkdir -p "$T/$round" "$T/tmp-$round"
    for dir in wexprefetchd wex-journal-bridge wex-s0-run wex-appservice-start; do
        if [ "$part" = wine ] && ! make -s -C "$root/src/$dir" clean; then echo "FAIL: $dir has no clean"; return 1; fi
    done
    (
        export OUT_DIR=$T/$round TMPDIR=$T/tmp-$round
        # the same path for both, unless two checkouts are compared
        export WEXCOMP_BUILD_DIR=$T/build/wexcomp; unset WEXCOMP_FX_BUILD_DIR
        [ -z "${WINE_TOO:-}" ] || WEXCOMP_BUILD_DIR=$root/$compositor
        [ "$root" = "$ROOT" ] || export BUILD_DIR=$root/build/wow64
        [ "$part" != wexcomp ] || rm -rf "$T/build"
        if [ "$round" = 2 ]; then umask 022; export TZ=Pacific/Auckland LC_ALL=C.UTF-8 LANG=C.UTF-8; else umask 002; export LC_ALL=C; fi
        exec bash "$root/installer/package-$part.sh"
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
    diff -rq --no-dereference "$T/x1" "$T/x2" | sed -n 1,20p      # the contents (sed reads to the end, so that diff is not cut off)
    diff "$T/list1" "$T/list2" | sed -n 1,20p                     # modes, sizes, times, order
    rm -rf "$T/x1" "$T/x2"
}

if [ -n "${WINE_TOO:-}" ] && [ "$SECOND" = "$ROOT" ]; then SECOND=$T/another/place/WineExplorer; second_checkout "$SECOND" || exit 1; fi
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
