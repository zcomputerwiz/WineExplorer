#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-batch.sh REV NAME [STAGE...] - the checks before a merge, side by side (docs/TOOLING.md, "Batches"):
#
#   - the full suite of this worktree (scripts/lab/wex-run.sh full), which must be at REV, and meanwhile
#   - a test ISO from REV (installer/tests/build-test-iso.sh, in a WSL-native clone of the shared object store),
#     the probes, and the VM chain on it (installer/tests/run-chain.sh: install, then the STAGEs, default all).
#
# Both start at once; their two Wine compiles take turns through scripts/lab/wex-make.sh (the second is mostly ccache
# hits). The suite takes about 50 minutes, the ISO and the chain about as long with 3 VMs at once, so a batch takes
# about an hour instead of the two of running them one after the other.
#
# Run as root in wexbuild: wsl.exe -d wexbuild -u root --exec bash /mnt/d/.../<worktree>/scripts/lab/wex-batch.sh
# REV NAME [STAGE...]. REV is a full commit id. Environment: WEX_BATCH_LANES (VMs at once, default 3),
# WEX_BATCH_FWS (default "bios uefi"); WEX_SESSION0 / WEX_ELEVATION pass through to the packaging (default on).
# WEX_BATCH_PARTS (default "suite image") runs one part only, to rerun the part that failed (suite or image);
# WEX_BATCH_SUITE (default full) is the wex-run.sh mode of the suite part (normalsuite, normal1suite, normal2suite,
# t1suite or labsuite rerun only those suites on the build the batch made; docs/TOOLING.md, "Reruns"). The normal
# suite runs as two runs, each under the cap; the suite part fails if either fails (wex-run.sh's status).
# Output: one line per part and its result; logs in /var/tmp/wex-batch/NAME-{suite,iso,chain}.log. The exit status is
# 0 when both parts passed.
set -u
REV=${1:?usage: wex-batch.sh REV NAME [STAGE...]}
NAME=${2:?usage: wex-batch.sh REV NAME [STAGE...]}
shift 2
[[ "$REV" =~ ^[0-9a-f]{40}$ ]] || { echo "REV must be a full commit id"; exit 2; }
[[ "$NAME" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "invalid NAME"; exit 2; }
D=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
G=(git -c safe.directory='*')
LOGS=/var/tmp/wex-batch
mkdir -p "$LOGS"
T0=$SECONDS
part() { echo "$(date +%T) $*"; }

# The suite runs the worktree as it is: it must be REV, with nothing changed. A git worktree's .git file names a
# Windows path (D:/...): translated for WSL, as wex-run.sh does.
if [ -f "$D/.git" ]; then
    GD=$(sed -n 's/^gitdir: //p' "$D/.git" | tr -d '\r' | sed 's#^\([A-Za-z]\):#/mnt/\L\1#')
    WG=("${G[@]}" --git-dir="$GD" --work-tree="$D")
else
    WG=("${G[@]}" -C "$D")
fi
head=$("${WG[@]}" rev-parse HEAD 2>/dev/null)
[ "$head" = "$REV" ] || { echo "the worktree is at ${head:-?}, not at $REV"; exit 2; }
[ -z "$("${WG[@]}" status --porcelain --untracked-files=no --ignore-submodules=dirty 2>/dev/null)" ] ||
    { echo "the worktree has changes; commit them (the suite runs the worktree, the ISO REV)"; exit 2; }
# The suite builds the worktree's wine folder: it must be a checkout of the commit REV pins. A batch worktree made
# with "git worktree add" has an empty wine folder; the suite's sync then fails at once while the image part runs on
# for an hour (batch 1243's first run, 2026-12-17). On the Windows side:
#   git -C <main checkout>\wine worktree add --detach <worktree>\wine <pin>
if [[ " ${WEX_BATCH_PARTS:-suite image} " == *" suite "* ]]; then
    pin=$("${WG[@]}" rev-parse "$REV:wine" 2>/dev/null)
    if [ -f "$D/wine/.git" ]; then
        WGD=$(sed -n 's/^gitdir: //p' "$D/wine/.git" | tr -d '\r' | sed 's#^\([A-Za-z]\):#/mnt/\L\1#')
        case $WGD in /*) ;; *) WGD=$(cd "$D/wine/$WGD" 2>/dev/null && pwd) ;; esac
        whead=$("${G[@]}" --git-dir="$WGD" --work-tree="$D/wine" rev-parse HEAD 2>/dev/null)
    elif [ -d "$D/wine/.git" ]; then
        whead=$("${G[@]}" -C "$D/wine" rev-parse HEAD 2>/dev/null)
    else
        whead=
    fi
    [ -n "$pin" ] && [ "$whead" = "$pin" ] ||
        { echo "the worktree's wine folder is at ${whead:-nothing (not checked out)}, not at the pinned ${pin:-?}"; exit 2; }
fi

PARTS=" ${WEX_BATCH_PARTS:-suite image} "
SUITE_MODE=${WEX_BATCH_SUITE:-full}

# The uwpxaml stage's payloads (one zip per architecture) from the host's component cache (outside the repository),
# so the chain does not download them from GitHub: for each architecture the zip of REV's pin (wex-components.py,
# the file given). When the cache directory exists, a pin that cannot be read or whose zip is not cached fails:
# another version (the newest zip there, as before batch 1252) could pass the batch on the wrong XamlShim. With no
# cache directory at all the guests download. Sets xnames and xzip. Checked before anything starts and again by the
# image part.
xcache=/mnt/d/WSL/wex-iso/component-cache/uwp-xaml
xaml_payloads() {
    local xarch xname
    xnames= xzip=
    for xarch in x64 x86; do
        xname=$(grep -o "xamlshim-[0-9][0-9.]*-win-$xarch\.zip" "$1" 2>/dev/null | head -n 1)
        if [ -z "$xname" ]; then
            [ -d "$xcache" ] || continue
            part "image: FAIL no XamlShim $xarch zip name in REV's wex-components.py"; return 1
        fi
        xnames="$xnames $xname"
        if [ -f "$xcache/$xname" ]; then
            xzip="${xzip:+$xzip }$xcache/$xname"
        elif [ -d "$xcache" ]; then
            part "image: FAIL the pinned $xname is not in $xcache; cache the release first (docs/TOOLING.md)"
            return 1
        fi
    done
}
# what the image part needs from the machine, named at the start: on a new machine (2026-12-22) the build clone was missing and
# nobody saw it for two hours, then a Python module, and without virt-fw-vars the chain missed the boot menu
image_missing() {
    local m= t
    [ -f "${WEX_BUILD_CLONE:-/root/WineExplorer}/build/wow64/config.status" ] || m="$m build-clone(docs/TOOLING.md)"
    for t in lb mksquashfs xorriso dpkg-buildpackage go qemu-system-x86_64 qemu-img tesseract convert virt-fw-vars; do
        command -v "$t" >/dev/null || m="$m $t"
    done
    python3 -c "import fontTools" 2>/dev/null || m="$m python3-fonttools"
    echo "${m# }"
}
if [[ $PARTS == *" image "* ]]; then
    miss=$(image_missing)
    [ -z "$miss" ] || { echo "image: FAIL this machine lacks: $miss"; echo "ALL FAILED batch $NAME (0 min): preflight"; exit 1; }
    pre=$(mktemp)
    if "${WG[@]}" show "$REV:scripts/wex-components.py" > "$pre" 2>/dev/null; then
        xaml_payloads "$pre"; rc=$?
    else
        part "image: FAIL cannot read REV's scripts/wex-components.py"; rc=1
    fi
    rm -f "$pre"
    [ $rc = 0 ] || { echo "ALL FAILED batch $NAME (0 min): preflight"; exit 1; }
fi
suite_pid= image_pid=
if [[ $PARTS == *" suite "* ]]; then
    part "suite: wex-run.sh $SUITE_MODE"
    ( bash "$D/scripts/lab/wex-run.sh" "$SUITE_MODE" > "$LOGS/$NAME-suite.log" 2>&1 ) &
    suite_pid=$!
fi

image() {
    local SRC=/root/wex-isosrc SHARED=/mnt/d/DeepThought/Projects/WineExplorer/.git REPO ISO a cc
    [ -d "$SRC/.git" ] || "${G[@]}" clone -q --no-checkout "$SHARED" "$SRC" || return 1
    "${G[@]}" -C "$SRC" fetch -q "$SHARED" "$REV" && "${G[@]}" -C "$SRC" checkout -q -f "$REV" || return 1
    "${G[@]}" -C "$SRC" config submodule.wine.url "$SHARED/modules/wine"
    "${G[@]}" -C "$SRC" config submodule.wexcomp.url "$SHARED/modules/wexcomp"
    "${G[@]}" -C "$SRC" config submodule.vintner.url /root/WineExplorer/vintner   # the build clone has vintner
    "${G[@]}" -C "$SRC" -c protocol.file.allow=always submodule update -q --init wine wexcomp vintner || return 1
    part "image: ISO of $("${G[@]}" -C "$SRC" log --oneline -1 | cut -c1-70)"
    bash "$SRC/installer/tests/build-test-iso.sh" "$REV" "$NAME" > "$LOGS/$NAME-iso.log" 2>&1 || return 1
    ISO=/mnt/d/WSL/wex-iso/$NAME.iso
    [ -f "$ISO" ] || return 1
    REPO=$SRC
    mkdir -p /var/tmp/wex-probes
    for a in 32 64; do
        cc=x86_64-w64-mingw32-gcc; [ $a = 32 ] && cc=i686-w64-mingw32-gcc
        $cc -O2 -o "/var/tmp/wex-probes/safeboot-probe$a.exe" "$REPO/installer/tests/safeboot-probe.c" -ladvapi32 -luser32 &&
            $cc -O2 -o "/var/tmp/wex-probes/display-probe$a.exe" "$REPO/installer/tests/display-probe.c" -luser32 -lgdi32 &&
            $cc -O2 -I"$REPO/src/include" -o "/var/tmp/wex-probes/accounts-chain-probe$a.exe" "$REPO/scripts/accounts_chain_probe.c" ||
            return 1
    done
    x86_64-w64-mingw32-gcc -O2 -municode -o /var/tmp/wex-probes/tierprobe64.exe "$REPO/scripts/system-tier-probe.c" -ladvapi32 -lntdll || return 1
    xaml_payloads "$REPO/scripts/wex-components.py" || return 1
    if [ -n "$xzip" ]; then part "image: uwpxaml payloads from the cache:$(for z in $xzip; do printf ' %s' "$(basename "$z")"; done) (pins:${xnames:- ?})"
    else part "image: uwpxaml payloads: no cached zip in $xcache, the guests download${xnames:- them}"; fi
    part "image: chain on ${WEX_BATCH_FWS:-bios uefi}, ${WEX_BATCH_LANES:-3} at once: ${*:-all stages}"
    WEX_TEST_XAML_ZIP=$xzip \
    VMTEST_DIR=/var/tmp/vmtest-gpt WEX_TEST_PROBES=/var/tmp/wex-probes bash "$REPO/installer/tests/run-chain.sh" \
        -j "${WEX_BATCH_LANES:-3}" --fws "${WEX_BATCH_FWS:-bios uefi}" --iso "$ISO" "$NAME" "$@" \
        > "$LOGS/$NAME-chain.log" 2>&1
}
if [[ $PARTS == *" image "* ]]; then
    image "$@" &
    image_pid=$!
fi

suite=0 chain=0
if [ -n "$suite_pid" ]; then
    wait "$suite_pid"; suite=$?
    part "suite: $(grep -E '^(ALL PASS|ALL FAILED)' "$LOGS/$NAME-suite.log" | tail -1 || echo "status $suite")"
fi
if [ -n "$image_pid" ]; then
    wait "$image_pid"; chain=$?
    summary=/var/tmp/wex-chain/$NAME/summary.txt
    if [ -f "$summary" ]; then
        grep -E 'PASS|FAIL' "$summary" | sed 's/^/  /'
    else
        tail -n 5 "$LOGS/$NAME-iso.log" "$LOGS/$NAME-chain.log" 2>/dev/null | sed 's/^/  /'
    fi
    part "image: $([ "$chain" = 0 ] && echo PASS || echo "FAILED ($chain)")"
fi
ONLY=
[ "$PARTS" = " suite image " ] && [ "$SUITE_MODE" = full ] || ONLY=" (parts:$PARTS suite mode $SUITE_MODE)"
if [ "$suite" = 0 ] && [ "$chain" = 0 ]; then
    echo "ALL PASS batch $NAME ($(( (SECONDS - T0 + 30) / 60 )) min)$ONLY"
    exit 0
fi
echo "ALL FAILED batch $NAME ($(( (SECONDS - T0 + 30) / 60 )) min)$ONLY"
exit 1
