#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wexgpo-iso.sh BRANCH - on the build machine wexgpo (docs/GPO_LAB.md): a session 0 ISO of BRANCH, installed
# unattended into /root/vmtest-gpo/wex-gpo, the disk that "gpo-lab.sh machine" takes. As root. Steps, each
# logged in /root/gpo-iso-*.log:
#   deps     the ISO's build dependencies (live-build's packages are there from wexgpo-provision.sh; labwc's
#            build dependencies need the source lists)
#   clone    /root/WE-iso, BRANCH with its submodules, from GitHub (the branch must be pushed)
#   build    assemble, configure and build the clone (package-wine.sh takes only a build of its own checkout)
#   package  WEX_SESSION0=1 package-wine.sh with that build
#   iso      WEX_SESSION0=1 build-iso.sh --clean --unattended -> /root/out/wex-gpo.iso
#   install  install-unattended.sh -> /root/vmtest-gpo/wex-gpo (the VM ends stopped)
# package-wine.sh fetches third-party assets (agreed by the owner on 2026-11-09). About 1.5 hours.
set -uo pipefail
WEX_MAKE="$(cd "$(dirname "$0")" && pwd)/wex-make.sh"  # every build on the machine goes through it (one at a time)
make() { bash "$WEX_MAKE" "$@"; }
BRANCH=${1:?branch}
R=/root/WE-iso
B=/root/WE-iso/build/wow64
L=/root/gpo-iso
step() { echo "=== $1 $(date +%H:%M)"; }

step deps
# the WSL image names its list 0000debian.sources
for f in /etc/apt/sources.list.d/*.sources; do
    sed -i 's/^Types: deb$/Types: deb deb-src/' "$f"
done
export DEBIAN_FRONTEND=noninteractive
{ apt-get update -q && apt-get build-dep -y -q labwc &&
  apt-get install -y -q live-build debootstrap squashfs-tools xorriso mtools msitools zstd unzip golang-go libsystemd-dev libpam0g-dev libsodium-dev \
      debhelper grub-pc-bin systemd-boot-efi python3-pefile python3-pil python3-fonttools tesseract-ocr imagemagick; } > $L-deps.log 2>&1 ||
    { echo "DEPS FAILED"; tail -5 $L-deps.log; exit 1; }

step clone
# The clone and its build stay between runs: a later run updates the clone in place (only what changed is built
# again, minutes instead of the half hour of a whole Wine build). WEX_ISO_FRESH=1 starts from nothing.
[ "${WEX_ISO_FRESH:-0}" != 1 ] || rm -rf "$R"
if [ -d "$R/.git" ]; then
    {
        git -C "$R" remote set-url origin https://github.com/zcomputerwiz/WineExplorer.git &&
        # No submodule recursion here, for good: it asks for the Wine commit of every fetched superproject commit, and
        # master's history pins Wine commits that exist nowhere any more (146 of them: early October 2026 and three
        # local test merges of 2026-11-15; session 0's scan, 2026-11-24), so a recursive fetch of it can never succeed.
        # submodule update below fetches only the one the head pins.
        git -C "$R" fetch -q --recurse-submodules=no origin "$BRANCH" &&
        git -C "$R" checkout -q -f -B "$BRANCH" FETCH_HEAD &&
        git -C "$R" submodule update -q --init --recursive --force &&
        # untracked files of the clone go, the build folder stays; the wine folder's generated files stay too (the
        # assemble step rewrites them, and cleaning them would make it rebuild what did not change)
        git -C "$R" clean -q -fdx -e build/;
    } > $L-clone.log 2>&1 || { echo "UPDATE FAILED"; tail -5 $L-clone.log; exit 1; }
    echo "updated $R in place"
else
    rm -rf "$R"
    git clone -q --recurse-submodules -b "$BRANCH" https://github.com/zcomputerwiz/WineExplorer.git "$R" > $L-clone.log 2>&1 ||
        { echo "CLONE FAILED"; tail -5 $L-clone.log; exit 1; }
fi
git -C "$R" log --oneline -1

# package-wine.sh takes only a build of the clone's own wine (it refuses another checkout's)
step build
cd "$R" || exit 1
# The submodule update above puts the stock modules back as real folders; a backup that an earlier run made of the
# same module would make assemble refuse ("Stock backup already exists"). A backup whose module is a real folder
# again is stale: it goes. (A module that is still the replacement's link keeps its backup, the only copy.)
for b in build/assembly-stock/*/*/*; do
    [ -e "$b" ] || continue
    key=${b#*/*/*/}
    if [ -d "wine/$key" ] && [ ! -L "wine/$key" ]; then rm -rf "$b"; fi
done
timeout 900 bash scripts/assemble.sh > $L-assemble.log 2>&1 || { echo "ASSEMBLE FAILED"; tail -5 $L-assemble.log; exit 1; }
# (a build that configure-wine.sh did not configure is made new: make does not compile again for other flags)
grep '^i386_CFLAGS = ' "$B/Makefile" 2>/dev/null | grep -- '-ffile-prefix-map=' >/dev/null || rm -rf "${B:?}"
mkdir -p "$B" && cd "$B" || exit 1
if [ ! -f "$B/Makefile" ]; then
    timeout 1800 bash "$R/installer/configure-wine.sh" "$B" > $L-configure.log 2>&1 ||
        { echo "CONFIGURE FAILED"; tail -5 $L-configure.log; exit 1; }
fi
timeout 5400 bash "$WEX_MAKE" -j16 > $L-make.log 2>&1 || { echo "MAKE FAILED"; grep -m8 'error:' $L-make.log; exit 1; }

step package
cd "$R" || exit 1
WEX_SESSION0=1 BUILD_DIR="$B" timeout 3000 bash installer/package-wine.sh > $L-package.log 2>&1 ||
    { echo "PACKAGE FAILED"; tail -5 $L-package.log; exit 1; }

step iso
mkdir -p /root/out
WEX_SESSION0=1 WORK_DIR=/root/iso-build-gpo OUT_ISO=/root/out/wex-gpo.iso BUILD_DIR="$B" timeout 4200 \
    bash installer/build-iso.sh --clean --unattended > $L-iso.log 2>&1 || { echo "ISO FAILED"; tail -8 $L-iso.log; exit 1; }
ls -lh /root/out/wex-gpo.iso
rm -rf /root/iso-build-gpo

step install
export VMTEST_DIR=/root/vmtest-gpo
mkdir -p "$VMTEST_DIR"
timeout 3300 bash installer/tests/install-unattended.sh /root/out/wex-gpo.iso wex-gpo > $L-install.log 2>&1 ||
    { echo "INSTALL FAILED"; tail -8 $L-install.log; exit 1; }
tail -3 $L-install.log
step done
echo GPO-ISO-DONE
