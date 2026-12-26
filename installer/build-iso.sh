#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds the bootable hybrid ISO for Debian + WineExplorer.
# Run on Debian VM as root (or via scripts/vm.sh ssh "sudo /path/to/build-iso.sh").
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_ISO="${OUT_ISO:-$SCRIPT_DIR/wineexplorer.iso}"
WORK_DIR="${WORK_DIR:-/home/wineuser/iso-build}"

UNATTENDED=false
DO_CLEAN=false
# The installed system's boot loader is Vintner Boot (docs/VINTNER_BOOT.md section 4.2), from packages built out of
# the vintner submodule at the commit this repository pins; --vintner=DIR takes vintner-core and vintner-platform
# from DIR instead. (Setup installed GRUB until 2026-11-10; that path was removed on 2026-11-11.)
VINTNER_DEBS=

for arg in "$@"; do
    case "$arg" in
        --unattended) UNATTENDED=true ;;
        --clean) DO_CLEAN=true ;;
        --vintner=*) VINTNER_DEBS=${arg#--vintner=} ;;
        *) echo "Unknown option: $arg"; exit 1 ;;
    esac
done

if [ "$(id -u)" -ne 0 ]; then
    echo "This script must be run as root (or via sudo)."
    exit 1
fi

# live-build can restore a bootstrap chroot while retaining completed package
# stage markers. Reusing it then skips kernel installation and produces an
# incomplete image. Require a fresh workspace rather than patching that state.
if [ "$DO_CLEAN" != true ] && { [ -d "$WORK_DIR/chroot" ] || [ -d "$WORK_DIR/.build" ]; }; then
    echo "Existing live-build workspace requires --clean: $WORK_DIR"
    exit 1
fi

echo "=== WineExplorer ISO Builder ==="
echo "Source installer dir: $SCRIPT_DIR"
echo "Working build dir:    $WORK_DIR"
echo "Output ISO:           $OUT_ISO"
echo "Options: unattended=$UNATTENDED, clean=$DO_CLEAN${VINTNER_DEBS:+, Vintner Boot packages from $VINTNER_DEBS}"

# Vintner Boot's packages are built from the submodule unless --vintner=DIR gave them: check that this can work
# before the long steps
VINTNER_SRC="$ROOT_DIR/vintner"
if [ -z "$VINTNER_DEBS" ]; then
    if [ ! -f "$VINTNER_SRC/ci/package/build-debs.sh" ]; then
        echo "Vintner Boot: the vintner submodule is not checked out (git submodule update --init vintner)."
        echo "Or pass --vintner=DIR with vintner-core and vintner-platform packages."
        exit 1
    fi
    for tool in git dpkg-buildpackage go; do
        if ! command -v "$tool" >/dev/null; then
            echo "Vintner Boot: building its packages needs $tool. Install its build dependencies"
            echo "(vintner/debian/control: debhelper golang-go, plus git dpkg-dev fakeroot curl cpio kmod xz-utils"
            echo "binutils grub-pc-bin systemd-boot-efi python3-pefile), or pass --vintner=DIR."
            exit 1
        fi
    done
fi

# Clean if requested
if [ "$DO_CLEAN" = true ]; then
    echo "=== Cleaning previous build artifacts in $WORK_DIR ==="
    if [ -d "$WORK_DIR" ]; then
        cd "$WORK_DIR"
        lb clean --purge 2>/dev/null || true
        cd /
        rm -rf "$WORK_DIR"
    fi
fi

# Prepare work directory on native ext4 filesystem
mkdir -p "$WORK_DIR"
mkdir -p "$WORK_DIR/config"

# Test builds (installer/tests/build-test-iso.sh): WEX_LB_CACHE=DIR keeps live-build's bootstrap and package cache
# outside the work directory, so --clean does not download the ~900 packages again.
if [ -n "${WEX_LB_CACHE:-}" ]; then
    mkdir -p "$WEX_LB_CACHE"
    ln -sfn "$WEX_LB_CACHE" "$WORK_DIR/cache"
fi

if [ -z "$VINTNER_DEBS" ]; then
    echo "=== Vintner Boot: building its packages from $(git -C "$VINTNER_SRC" log --oneline -1) ==="
    VINTNER_DEBS="$WORK_DIR/vintner-debs"
    bash "$VINTNER_SRC/ci/package/build-debs.sh" "$VINTNER_DEBS"
fi
VINTNER_CORE=
VINTNER_PLATFORM=
for f in "$VINTNER_DEBS"/vintner-core_*_amd64.deb; do [ -f "$f" ] && VINTNER_CORE=$f; done
for f in "$VINTNER_DEBS"/vintner-platform_*_amd64.deb; do [ -f "$f" ] && VINTNER_PLATFORM=$f; done
if [ -z "$VINTNER_CORE" ] || [ -z "$VINTNER_PLATFORM" ]; then
    echo "Vintner Boot: no vintner-core or vintner-platform package in $VINTNER_DEBS"
    exit 1
fi
bash "$SCRIPT_DIR/check-vintner-words.sh" "$VINTNER_CORE" || exit 1

echo "=== Copying live-build configuration to $WORK_DIR ==="
cp -a "$SCRIPT_DIR/live-build/config"/* "$WORK_DIR/config/" 2>/dev/null || true
cp -a "$SCRIPT_DIR/tools/mklayout.py" "$WORK_DIR/config/" 2>/dev/null || true
cp -a "$SCRIPT_DIR/setupinfs/txtsetup.sif.in" "$WORK_DIR/config/" 2>/dev/null || true
mkdir -p "$WORK_DIR/config/packages.chroot"
# The packages built below are the only ones of their names: a copy that came with the configuration (package-*.sh
# writes into live-build/config/packages.chroot when run without OUT_DIR) is stale, and an old wexcomp_*.deb once won
# apt's version comparison over the new build, so the ISO had a compositor without WEX_OUTPUT_MODE (B40, 2026-11-17)
rm -f "$WORK_DIR/config/packages.chroot"/wexcomp_*.deb "$WORK_DIR/config/packages.chroot"/wineexplorer_*.deb \
    "$WORK_DIR/config/packages.chroot"/wineexplorer-session_*.deb
mkdir -p "$WORK_DIR/config/includes.chroot/setup/art"

# 1. Compile textsetup binary into work directory
echo "=== Step 1: Compiling textsetup ==="
make -C "$SCRIPT_DIR/textsetup" clean
make -C "$SCRIPT_DIR/textsetup"
mkdir -p "$WORK_DIR/config/includes.chroot/setup"
cp -f "$SCRIPT_DIR/textsetup/textsetup" "$WORK_DIR/config/includes.chroot/setup/textsetup"
chmod 755 "$WORK_DIR/config/includes.chroot/setup/textsetup"
make -C "$SCRIPT_DIR/textsetup" clean

# Vintner Boot: Setup's step and the two packages, which stay files on the ISO and are installed into the target only
# (vintner install deploys the payloads). vintner-core's dependencies come from Debian with the live system.
echo "=== Vintner Boot: $(basename "$VINTNER_CORE"), $(basename "$VINTNER_PLATFORM") ==="
rm -rf "$WORK_DIR/config/includes.chroot/setup/vintner"
mkdir -p "$WORK_DIR/config/includes.chroot/setup/vintner"
cp -f "$VINTNER_CORE" "$VINTNER_PLATFORM" "$WORK_DIR/config/includes.chroot/setup/vintner/"
install -m755 "$SCRIPT_DIR/textsetup/install-vintner.sh" "$WORK_DIR/config/includes.chroot/setup/install-vintner.sh"
printf '%s\n' systemd-boot-efi systemd-ukify sbsigntool > "$WORK_DIR/config/package-lists/vintner.list.chroot"

# 2. Package Wine and session
echo "=== Step 2: Packaging Wine and session ==="
OUT_DIR="$WORK_DIR/config/packages.chroot" \
    WEX_PACKAGE_VERSION_SUFFIX="${WEX_PACKAGE_VERSION_SUFFIX:-}" \
    "$SCRIPT_DIR/package-wine.sh"
OUT_DIR="$WORK_DIR/config/packages.chroot" \
    WEX_PACKAGE_VERSION_SUFFIX="${WEX_PACKAGE_VERSION_SUFFIX:-}" \
    bash "$SCRIPT_DIR/package-wexcomp.sh"

# 3. The ISO carries the open pictures of the Wine build only: never genuine XP files (docs/ASSETS.md). Build it from a
#    tree without the local overlay (vm.sh sync puts genuine pictures into ~/src on the dev VM).

# 4. Setup unattended file if requested
if [ "$UNATTENDED" = true ]; then
    echo "=== Unattended install mode enabled ==="
    if [ -f "$SCRIPT_DIR/setupinfs/unattend.sif" ]; then
        cp "$SCRIPT_DIR/setupinfs/unattend.sif" "$WORK_DIR/config/includes.chroot/setup/unattend.sif"
    else
        cp "$SCRIPT_DIR/setupinfs/unattend.sif.example" "$WORK_DIR/config/includes.chroot/setup/unattend.sif"
    fi
    sed -i 's/^set default=.*/set default=2/' "$WORK_DIR/config/hooks/live/9000-grub-menu.binary" 2>/dev/null || true
else
    rm -f "$WORK_DIR/config/includes.chroot/setup/unattend.sif"
    sed -i 's/^set default=.*/set default=0/' "$WORK_DIR/config/hooks/live/9000-grub-menu.binary" 2>/dev/null || true
fi

# 4. Configure live-build
cd "$WORK_DIR"
echo "=== Step 2: Configuring live-build ==="
# WEX_FAST_SQUASH=1: lz4 instead of the default xz (the build host kernel must mount it: zstd squashfs fails in the WSL kernel) for the root file system image (test ISOs only; several
# times faster to build, a little larger).
LB_EXTRA=()
# The machine's package cache (scripts/lab/apt-cache.sh: apt-cacher-ng on 127.0.0.1:3142), when it answers: debootstrap
# and the live system's apt fetch through it. WEX_APT_PROXY=URL names another, WEX_APT_PROXY=none fetches directly.
# live-build hands the proxy to apt in the environment only, so the image keeps no trace of it. (Vintner Boot's
# recovery packages come over https from its own mirror setting, and stay so.)
APT_PROXY=${WEX_APT_PROXY:-}
if [ -z "$APT_PROXY" ] && command -v curl >/dev/null 2>&1 &&
    curl -fs -m 3 -o /dev/null http://127.0.0.1:3142/acng-report.html; then
    APT_PROXY=http://127.0.0.1:3142
fi
if [ -n "$APT_PROXY" ] && [ "$APT_PROXY" != none ]; then
    echo "=== Packages through $APT_PROXY ==="
    LB_EXTRA+=(--apt-http-proxy "$APT_PROXY")
fi
if [ "${WEX_FAST_SQUASH:-0}" = 1 ]; then
    LB_EXTRA+=(--chroot-squashfs-compression-type lz4)
fi
lb config \
    "${LB_EXTRA[@]}" \
    --mode debian \
    --distribution trixie \
    --architectures amd64 \
    --binary-images iso-hybrid \
    --system live \
    --archive-areas "main contrib non-free non-free-firmware" \
    --security true \
    --updates true \
    --bootloaders "grub-efi,grub-pc" \
    --memtest none \
    --win32-loader false \
    --iso-application "WineExplorer" \
    --iso-publisher "WineExplorer Project" \
    --iso-volume "WEX_INSTALL"

# Clean any stale lockfile and ensure executable hooks
rm -f "$WORK_DIR/.lock"
chmod +x config/hooks/live/*.binary config/hooks/normal/*.chroot 2>/dev/null || true
if [ -d chroot/usr ] && [ ! -f .build/chroot ]; then
    touch .build/chroot
fi

# 5. Build ISO
echo "=== Step 3: Running lb build ==="
lb clean --binary 2>/dev/null || true
if [ "${WEX_BUILD_TIMES:-0}" = 1 ]; then
    # time stamps on every line, to see which stage is slow
    set -o pipefail
    lb build 2>&1 | awk '{ print strftime("%T"), $0; fflush() }'
else
    lb build
fi

ISO_BUILT=$(ls -t live-image-amd64.hybrid.iso live-image-amd64.iso 2>/dev/null | head -1 || true)
if [ -n "$ISO_BUILT" ] && [ -f "$ISO_BUILT" ]; then
    echo "=== Copying generated ISO to $OUT_ISO ==="
    mkdir -p "$(dirname "$OUT_ISO")"
    cp -f "$ISO_BUILT" "$OUT_ISO"
    rm -f "$ISO_BUILT"
    echo "=== Successfully built $OUT_ISO ==="
    ls -lh "$OUT_ISO"
else
    echo "ERROR: Failed to find generated ISO!"
    exit 1
fi
