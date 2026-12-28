#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# A test ISO of one commit, built in the Wine build distro (wexbuild; docs/TOOLING.md), as root:
#
#   build-test-iso.sh REV NAME            ->  /mnt/d/WSL/wex-iso/NAME.iso (WEX_ISO_OUT to change the folder)
#
# REV is a commit of the checkout that holds this script (a branch, a tag or a hash; it need not be checked out), so
# the working tree's edits and its own `wine` checkout are never used:
#   1. git archive of REV, synced into the build clone /root/WineExplorer (WEX_BUILD_CLONE);
#   2. the clone's wine at REV's gitlink (fetched from the checkout's .git/modules/wine), assembled
#      (scripts/assemble.sh), configured with installer/configure-wine.sh and built (WoW64, build/wow64), unless the
#      last build was of the same Wine commit and the same assembled sources (src/, scripts/assemble.*): then the
#      build is kept as it is, which saves about 17 minutes (WEX_FORCE_WINE_BUILD=1 builds anyway). A build that another
#      configure-wine.sh configured, or none, is deleted first: make does not compile again for other flags.
#      WEX_FORCE_WINE_BUILD=clean builds from nothing, for an image whose packages others can check (OS-154: a DLL that
#      make finds up to date keeps the time of the older commit);
#   3. wexcomp and vintner at REV's gitlinks; installer/build-iso.sh --clean.
# The clone must have been set up once (a git clone in its wine folder: docs/TOOLING.md, wexbuild). The last line is
# "ISO DONE" when the ISO is in place.
set -uo pipefail
export DEBIAN_FRONTEND=noninteractive
REV=${1:?usage: build-test-iso.sh REV NAME}
NAME=${2:?usage: build-test-iso.sh REV NAME}
[[ "$NAME" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "invalid NAME"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
DST=${WEX_BUILD_CLONE:-/root/WineExplorer}
OUTDIR=${WEX_ISO_OUT:-/mnt/d/WSL/wex-iso}
EXPORT=/root/wex-test-iso-src
STAMP=$DST/build/wow64/.wex-test-iso-stamp
G=(git -c safe.directory='*')
W=(git -c safe.directory='*' -C "$DST/wine")

[ -e "$DST/wine/.git" ] || { echo "no Wine repository in $DST/wine: set up the build clone first (docs/TOOLING.md)"; exit 1; }
rev_of() { "${G[@]}" -C "$REPO" rev-parse "$REV:$1"; }
WEX_REV=$("${G[@]}" -C "$REPO" rev-parse "$REV^{commit}") || { echo "cannot resolve $REV"; exit 1; }
WEX_COMMIT_TIME=$(TZ=UTC "${G[@]}" -C "$REPO" log -1 --format=%cd --date=format-local:%Y%m%d%H%M%S "$WEX_REV") || { echo "cannot read commit time of $REV"; exit 1; }
[[ "$WEX_REV" =~ ^[0-9a-f]{40}$ ]] && [[ "$WEX_COMMIT_TIME" =~ ^[0-9]{14}$ ]] || { echo "invalid version metadata for $REV: $WEX_COMMIT_TIME $WEX_REV"; exit 1; }
WEX_PACKAGE_VERSION_SUFFIX="wex${WEX_COMMIT_TIME}.${WEX_REV:0:12}"
WREV=$(rev_of wine) && CREV=$(rev_of wexcomp) && VREV=$(rev_of vintner) || { echo "cannot read the gitlinks"; exit 1; }
# what the Wine build depends on besides Wine itself: the sources the assembly links in
INPUTS="$WREV $(rev_of src) $(rev_of scripts/assemble.py) $(rev_of scripts/assemble.sh)" || exit 1
echo "=== $(date +%T) $("${G[@]}" -C "$REPO" log --oneline -1 "$REV"): wine $WREV, wexcomp $CREV, vintner $VREV"

echo "=== $(date +%T) export and sync"
rm -rf "$EXPORT" && mkdir -p "$EXPORT"
"${G[@]}" -C "$REPO" archive "$REV" | tar -x -C "$EXPORT" || exit 1
rsync -rlpgoD --checksum --delete --exclude=/.git --exclude=/wine --exclude=/build --exclude=/wexcomp --exclude=/vintner \
    --exclude=/references --exclude=/archives \
    --exclude=/installer/live-build/config/packages.chroot --exclude='*.iso' --exclude='*.vdi' "$EXPORT/" "$DST/" || exit 1

echo "=== $(date +%T) wine"
# a commit from before configure-wine.sh is configured with this checkout's
[ -f "$DST/installer/configure-wine.sh" ] || cp "$REPO/installer/configure-wine.sh" "$DST/installer/" || exit 1
CONFIGURED=$DST/build/wow64/.wex-configured
SETUP=$(sha256sum < "$DST/installer/configure-wine.sh") || exit 1
if [ -e "$DST/build/wow64" ] && { [ "${WEX_FORCE_WINE_BUILD:-0}" = clean ] || [ "$(cat "$CONFIGURED" 2>/dev/null)" != "$SETUP" ]; }; then
    echo "wine: from nothing (WEX_FORCE_WINE_BUILD=clean, or not configured by this configure-wine.sh)"
    rm -rf "${DST:?}/build/wow64"
fi
if [ "${WEX_FORCE_WINE_BUILD:-0}" = 0 ] && [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$INPUTS" ] \
        && [ "$("${W[@]}" rev-parse HEAD)" = "$WREV" ]; then
    echo "wine: the build of $WREV with these sources is current; not rebuilt"
else
    rm -f "$STAMP"
    "${W[@]}" fetch -q "$REPO/.git/modules/wine" refs/remotes/origin/development || exit 1
    if ! "${W[@]}" cat-file -e "$WREV^{commit}"; then
        "${W[@]}" fetch -q "$REPO/.git/modules/wine" "$WREV" 2>/dev/null
        "${W[@]}" cat-file -e "$WREV^{commit}" || { echo "the gitlink $WREV is not in the checkout's wine repository"; exit 1; }
    fi
    "${W[@]}" checkout -q -- . && "${W[@]}" checkout -q --detach "$WREV" || { echo "cannot check out $WREV"; exit 1; }
    echo "wine at $("${W[@]}" log --oneline -1)"
    # the reset put back the stock modules that the assembly replaces; its saved copies of them (from the previous
    # Wine) are stale, and assemble.py refuses to overwrite them
    rm -rf "$DST/build/assembly-stock"
    bash "$DST/scripts/assemble.sh" "$DST/wine" > /root/assemble-test-iso.log 2>&1 \
        || { tail -n 30 /root/assemble-test-iso.log; exit 1; }
    bash "$DST/installer/configure-wine.sh" > /root/configure-test-iso.log 2>&1 \
        || { tail -n 30 /root/configure-test-iso.log; exit 1; }
    echo "$SETUP" > "$CONFIGURED"
    cd "$DST/build/wow64" || exit 1
    start=$(date +%s)
    bash "$REPO/scripts/lab/wex-make.sh" -j"$(nproc)" > /root/make-test-iso.log 2>&1 \
        || { grep -E 'error:|Error [0-9]' /root/make-test-iso.log | head -n 30; exit 1; }
    echo "wine built in $(( ($(date +%s) - start) / 60 )) min"
    echo "$INPUTS" > "$STAMP"
fi

echo "=== $(date +%T) wexcomp and vintner"
for sub in wexcomp:$CREV vintner:$VREV; do
    name=${sub%%:*} rev=${sub#*:}
    if [ ! -d "$DST/$name/.git" ] && [ ! -f "$DST/$name/.git" ]; then
        rm -rf "${DST:?}/$name"
        "${G[@]}" clone -q "$REPO/$name" "$DST/$name" || exit 1
    fi
    "${G[@]}" -C "$DST/$name" fetch -q "$REPO/.git/modules/$name" "$rev" 2>/dev/null \
        || "${G[@]}" -C "$DST/$name" fetch -q "$REPO/$name" "$rev" 2>/dev/null || true
    "${G[@]}" -C "$DST/$name" checkout -q --detach "$rev" || { echo "cannot check out $name $rev"; exit 1; }
    [ -f "$DST/$name/.gitmodules" ] && "${G[@]}" -C "$DST/$name" submodule update -q --init --recursive
    echo "$name at $("${G[@]}" -C "$DST/$name" log --oneline -1)"
done

if [ "${WEX_STAGE_ONLY:-0}" = 1 ]; then    # quick-stage.sh: the sources are in place and Wine is built; stop here
    echo "STAGE READY"
    exit 0
fi

echo "=== $(date +%T) build-iso.sh --clean (package suffix: $WEX_PACKAGE_VERSION_SUFFIX)"
mkdir -p /root/out "$OUTDIR"
start=$(date +%s)
cd "$DST" || exit 1
WEX_LB_CACHE=/root/lb-cache WEX_FAST_SQUASH=${WEX_FAST_SQUASH:-1} WEX_BUILD_TIMES=1 \
    WEX_PACKAGE_VERSION_SUFFIX="$WEX_PACKAGE_VERSION_SUFFIX" WEX_BUILD_NUMBER="${WEX_BUILD_NUMBER:-}" \
    WORK_DIR=/root/iso-build OUT_ISO=/root/out/$NAME.iso bash installer/build-iso.sh --clean > "/root/iso-build-$NAME.log" 2>&1 \
    || { tail -n 60 "/root/iso-build-$NAME.log"; echo "ISO BUILD FAILED"; exit 1; }
echo "built in $(( ($(date +%s) - start) / 60 )) min"
# Writing to the Windows drive needs memory in one piece, and after days of builds there is none at times ("Cannot allocate
# memory" with 6 GB free, batch 1276): the kernel puts it together, then once more
for try in 1 2 3; do
    cp -f "/root/out/$NAME.iso" "$OUTDIR/$NAME.iso" && cmp -s "/root/out/$NAME.iso" "$OUTDIR/$NAME.iso" && break
    [ $try -lt 3 ] || { echo "the image could not be copied to $OUTDIR"; exit 1; }
    echo "the copy failed, try $((try + 1))"; sync; echo 1 > /proc/sys/vm/compact_memory; sleep 10
done
grep -E 'vintner-(core|platform)_|wexcomp_|wineexplorer(-session)?_' "/root/iso-build-$NAME.log" | head -n 6
rm -f /root/out/*.iso
rm -rf /root/iso-build "$EXPORT"
ls -la "$OUTDIR/$NAME.iso"
df -h / | tail -n 1
echo "ISO DONE"
