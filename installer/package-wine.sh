#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds wineexplorer and wineexplorer-session deb packages.
# Run on the Debian VM (or via scripts/vm.sh ssh).
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# Compute versions that sort above the old fixed ones (11.19-wineexplorer1, 1.0-1) under Debian's rules:
# upstream_version is compared first, where "" < "+" (only "~" sorts before ""), so 11.19+wex... >> 11.19 and
# 1.0+wex... >> 1.0 regardless of the debian revision.
# WEX_PACKAGE_VERSION_SUFFIX (e.g. wex20261222081200.2478c3d1ced0 or ...dirty) lets callers that package a
# git archive export (installer/tests/build-test-iso.sh) pass the exported commit's suffix instead of reading
# the build clone's HEAD.
WINE_VERSION_BASE="11.19"
SESSION_VERSION_BASE="1.0"
WINE_VERSION_FALLBACK="11.19-wineexplorer1"
SESSION_VERSION_FALLBACK="1.0-1"

compute_package_versions()
{
    local suffix="${WEX_PACKAGE_VERSION_SUFFIX:-}"
    local revision commit_time dirty diff_rc

    if [ -n "$suffix" ]; then
        if [[ ! "$suffix" =~ ^[A-Za-z0-9][A-Za-z0-9.+~]*$ ]]; then
            echo "ERROR: Invalid WEX_PACKAGE_VERSION_SUFFIX: $suffix" >&2
            exit 1
        fi
        WINE_VERSION="${WINE_VERSION_BASE}+${suffix}-1"
        SESSION_VERSION="${SESSION_VERSION_BASE}+${suffix}-1"
        return 0
    fi

    if command -v git >/dev/null 2>&1 && [ -e "$ROOT_DIR/.git" ] &&
       revision=$(git -c safe.directory='*' -C "$ROOT_DIR" rev-parse HEAD 2>/dev/null) &&
       [[ "$revision" =~ ^[0-9a-f]{40}$ ]] &&
       commit_time=$(TZ=UTC git -c safe.directory='*' -C "$ROOT_DIR" log -1 --format=%cd --date=format-local:%Y%m%d%H%M%S HEAD 2>/dev/null) &&
       [[ "$commit_time" =~ ^[0-9]{14}$ ]]; then
        dirty=""
        diff_rc=0
        # Ignore dirty submodule worktrees because scripts/assemble.sh modifies wine/ during a normal build;
        # a moved submodule commit (gitlink mismatch) or any changed tracked file in this repo still adds .dirty.
        git -c safe.directory='*' -C "$ROOT_DIR" diff --ignore-submodules=dirty --quiet HEAD -- 2>/dev/null || diff_rc=$?
        if [ "$diff_rc" -ne 0 ]; then
            dirty=".dirty"
        fi
        suffix="wex${commit_time}.${revision:0:12}${dirty}"
        WINE_VERSION="${WINE_VERSION_BASE}+${suffix}-1"
        SESSION_VERSION="${SESSION_VERSION_BASE}+${suffix}-1"
    else
        echo "WARNING: No git checkout found at $ROOT_DIR (or git unavailable); using fixed fallback package versions." >&2
        WINE_VERSION="$WINE_VERSION_FALLBACK"
        SESSION_VERSION="$SESSION_VERSION_FALLBACK"
    fi
}

# OS-154: the same commit gives the same packages, bit by bit. dpkg-deb and gcc take SOURCE_DATE_EPOCH for the time: the
# commit's, which the version has. Not for a tree with changes (.dirty): two such builds of one commit differ, and with
# equal times an update would not see that its files are new (wineboot compares wine.inf's time).
set_source_date()
{
    local version="${WINE_VERSION#"$WINE_VERSION_BASE"+}"
    if [ -z "${SOURCE_DATE_EPOCH:-}" ] && [[ "$version" =~ ^wex([0-9]{8})([0-9]{2})([0-9]{2})([0-9]{2})\.[0-9a-f]+-1$ ]]; then
        SOURCE_DATE_EPOCH=$(date -u -d "${BASH_REMATCH[1]} ${BASH_REMATCH[2]}:${BASH_REMATCH[3]}:${BASH_REMATCH[4]}" +%s) || exit 1
    fi
    if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then export SOURCE_DATE_EPOCH; else unset SOURCE_DATE_EPOCH; fi
}

compute_package_versions

# /usr/lib/wineexplorer/release: which WineExplorer is installed, in the style of os-release. src/dlls/wexhost/release.c reads it
# (WexReleaseGet) for whoever shows the version. RELEASE_STAGE becomes empty with the first release; only the owner decides that.
# WEX_BUILD_NUMBER is the batch's number, set where the images are made; without it the file has no BUILD.
RELEASE_STAGE="Preview"
WEX_BUILD_NUMBER="${WEX_BUILD_NUMBER:-}"
if [ -n "$WEX_BUILD_NUMBER" ] && [[ ! "$WEX_BUILD_NUMBER" =~ ^[0-9]{1,8}$ ]]; then
    echo "ERROR: Invalid WEX_BUILD_NUMBER (digits only, at most 8): $WEX_BUILD_NUMBER" >&2
    exit 1
fi
print_release()
{
    printf 'NAME="WineExplorer"\nVERSION="%s"\nSTAGE="%s"\n' "$SESSION_VERSION_BASE" "$RELEASE_STAGE"
    [ -z "$WEX_BUILD_NUMBER" ] || printf 'BUILD="%s"\n' "$WEX_BUILD_NUMBER"
    printf 'PACKAGE_VERSION="%s"\n' "$SESSION_VERSION"
}
if [ "${1:-}" = "--print-release" ]; then
    print_release
    exit 0
fi
if [ "${1:-}" = "--print-versions" ]; then
    printf 'wineexplorer=%s\nwineexplorer-session=%s\n' "$WINE_VERSION" "$SESSION_VERSION"
    exit 0
fi
set_source_date
if [ "${1:-}" = "--print-source-date" ]; then
    echo "${SOURCE_DATE_EPOCH:-none}"
    exit 0
fi
[ -n "${SOURCE_DATE_EPOCH:-}" ] || echo "NOTE: not a clean commit: the packages get the time of this build."
# nor do the builder's own settings change what is in a package
umask 022
export TZ=UTC

BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/wow64}"
OUT_DIR="${OUT_DIR:-$SCRIPT_DIR/live-build/config/packages.chroot}"

mkdir -p "$OUT_DIR"

if [ ! -f "$BUILD_DIR/Makefile" ]; then
    echo "BUILD_DIR must point to a configured Wine build: $BUILD_DIR"
    echo "Refusing to package the build machine's installed runtime."
    exit 1
fi
if [ "$(realpath "$BUILD_DIR")" = /home/wineuser/inst/build ]; then
    echo "The legacy inst/build directory must not run make install."
    exit 1
fi
build_source=$(sed -n 's/^srcdir = //p' "$BUILD_DIR/Makefile" | head -1)
case "$build_source" in /*) ;; *) build_source="$BUILD_DIR/$build_source" ;; esac
if [ "$(realpath "$build_source")" != "$(realpath "$ROOT_DIR/wine")" ]; then
    echo "BUILD_DIR belongs to another Wine source checkout: $build_source"
    exit 1
fi

# OS-154: one way to configure what is packaged, so that a checkout in any folder gives the same packages
# (each compiler's flags: Wine's gcc and both MinGW ones)
mapped()
{
    local flags
    grep -qx 'srcdir = \.\./\.\./wine' "$BUILD_DIR/Makefile" && grep -qx 'prefix = /usr/local' "$BUILD_DIR/Makefile" || return 1
    for flags in CFLAGS i386_CFLAGS x86_64_CFLAGS; do
        grep "^$flags = " "$BUILD_DIR/Makefile" | grep -qF -- "-ffile-prefix-map=$(realpath "$BUILD_DIR")=/usr/src/" || return 1
    done
}
if ! mapped; then
    if [ "${WEX_ANY_CONFIGURE:-0}" != 1 ]; then
        echo "Not configured with installer/configure-wine.sh in build/wow64 of its checkout: $BUILD_DIR"
        echo "Its files have the folder's name in them. Delete it, configure it with that script and build it again,"
        echo "or set WEX_ANY_CONFIGURE=1 for packages that only you use."
        exit 1
    fi
    echo "NOTE: not configured with installer/configure-wine.sh: the packages have this folder's name in them."
fi

stage_license_documents()
{
    local doc_dir="$1/usr/share/doc/$2"
    mkdir -p "$doc_dir"
    install -m644 "$ROOT_DIR/LICENSE.md" "$doc_dir/copyright"
    install -m644 "$ROOT_DIR/COPYING" "$doc_dir/COPYING"
    install -m644 "$ROOT_DIR/wine/LICENSE" "$doc_dir/WINE-LICENSE"
    install -m644 "$ROOT_DIR/wine/COPYING.LIB" "$doc_dir/COPYING.LIB"
}

# WEX_STAGE_DIR=DIR (installer/tests/quick-stage.sh): leave the staged trees in DIR/wine and DIR/session, without their
# DEBIAN control files, instead of building the .deb files.
pack_deb()   # pack_deb STAGE TAG DEB
{
    if [ -n "${WEX_STAGE_DIR:-}" ]; then
        mkdir -p "$WEX_STAGE_DIR/$2"
        rsync -a --delete --exclude=/DEBIAN "$1/" "$WEX_STAGE_DIR/$2/"
        echo "Staged $2 in $WEX_STAGE_DIR/$2"
    else
        dpkg-deb --build --root-owner-group "$1" "$3"
        echo "Built $3"
    fi
}

PACKAGE_STAGE=$(mktemp -d "${TMPDIR:-/tmp}/wexpkg.XXXXXXXX")
trap 'rm -rf -- "$PACKAGE_STAGE"' EXIT
STAGE_WINE="$PACKAGE_STAGE/wine"
STAGE_SESSION="$PACKAGE_STAGE/session"

echo "=== 1. Packaging wineexplorer ($WINE_VERSION) ==="
mkdir -p "$STAGE_WINE/DEBIAN"
mkdir -p "$STAGE_WINE/usr/local"

echo "Installing from $BUILD_DIR into staging..."
# (what it still links gets the Wine commit's time, as in the build: scripts/lab/wex-make.sh)
(
    ! wine_date=$(bash "$ROOT_DIR/scripts/lib/wine-source-date.sh" "$BUILD_DIR") || export SOURCE_DATE_EPOCH="$wine_date"
    make -C "$BUILD_DIR" install prefix=/usr/local DESTDIR="$STAGE_WINE" >/dev/null
)

if [ ! -d "$STAGE_WINE/usr/local/lib/wine/x86_64-windows" ] || \
   [ ! -d "$STAGE_WINE/usr/local/lib/wine/i386-windows" ] || \
   [ ! -d "$STAGE_WINE/usr/local/lib/wine/x86_64-unix" ]; then
    echo "ERROR: Staged Wine installation is not a WoW64 build."
    echo "Expected x86_64-windows, i386-windows, and x86_64-unix under usr/local/lib/wine/."
    echo "Ensure Wine was configured with --enable-archs=i386,x86_64."
    exit 1
fi
# Lab hooks never ship (docs/SESSION0_CROSS_SERVER.md, X0 review): a wineserver built with the lab switches
# (scripts/lab/r8-lab-build.sh) has the X0 lab's control socket, through which root sends forged protocol frames, or the
# E1 lab's audit hooks. Their marker strings are only in those builds.
SERVERS=$(find "$STAGE_WINE" -type f -name wineserver)
[ -n "$SERVERS" ] || { echo "ERROR: no wineserver in the staged Wine installation."; exit 1; }
for server in $SERVERS; do
    for marker in wex-x0-lab E1S6_DENY; do
        if grep -a -q -F "$marker" "$server"; then
            echo "ERROR: the staged $server is a lab build (it contains \"$marker\"); package a normal build."
            exit 1
        fi
    done
done
# Our programs are signed, so that the administrator's prompt can name WineExplorer (docs/PROGRAM_SIGNING.md). The key is on the machine
# that makes the images. Without it the packages are made all the same, and the prompt says "Unknown publisher".
SIGNING_DIR="${WEX_SIGNING_DIR:-/root/wineexplorer-signing}"
if [ -f "$SIGNING_DIR/sign.key" ]; then
    bash "$SCRIPT_DIR/signing/sign-programs.sh" "$SIGNING_DIR" "$STAGE_WINE/usr/local/lib/wine/x86_64-windows" "$STAGE_WINE/usr/local/lib/wine/i386-windows"
elif [ "${WEX_SIGN_REQUIRED:-0}" = 1 ]; then
    echo "ERROR: WEX_SIGN_REQUIRED=1 and no key in $SIGNING_DIR." >&2
    exit 1
else
    echo "NOTE: no key in $SIGNING_DIR: the programs are not signed."
fi

mkdir -p "$STAGE_WINE/usr/local/share/wineexplorer/themes"
install -m644 "$ROOT_DIR/src/resources/themes/"*.theme "$STAGE_WINE/usr/local/share/wineexplorer/themes/"

# The WexComputer PowerShell module (Add-Computer, Remove-Computer, Test-ComputerSecureChannel,
# Reset-ComputerMachinePassword; docs/POWERSHELL.md). The PowerShell 7 component copies it into its Modules folder.
install -d -m 0755 "$STAGE_WINE/usr/local/share/wineexplorer/powershell/WexComputer"
install -m 0644 "$ROOT_DIR/src/powershell/WexComputer/WexComputer.psd1" "$ROOT_DIR/src/powershell/WexComputer/WexComputer.psm1" \
    "$STAGE_WINE/usr/local/share/wineexplorer/powershell/WexComputer/"

# Build open Luna visual style
echo "Building open Luna theme package..."
mkdir -p "$STAGE_WINE/usr/local/share/wineexplorer/themes/Luna"
python3 "$ROOT_DIR/scripts/build_msstyles.py" \
    "$ROOT_DIR/src/resources/themes/luna-open" \
    "$STAGE_WINE/usr/local/share/wineexplorer/themes/Luna/Luna.msstyles"

# Build open Aero visual style (not into a folder Aero: Wine's own style is in aero, and names that differ in case only are one name to Windows)
echo "Building open Aero theme package..."
mkdir -p "$STAGE_WINE/usr/local/share/wineexplorer/themes/AeroOpen"
python3 "$ROOT_DIR/scripts/build_msstyles.py" \
    "$ROOT_DIR/src/resources/themes/aero-open" \
    "$STAGE_WINE/usr/local/share/wineexplorer/themes/AeroOpen/Aero.msstyles"

# Build open icon pack (Fluent) if tools are available
echo "Building Fluent theme package..."
(
    set -e
    SRC_CACHE="${WEX_ICONSRC_CACHE:-/var/cache/wineexplorer/iconsrc}"
    export GIT_TERMINAL_PROMPT=0 GCM_INTERACTIVE=never
    mkdir -p "$SRC_CACHE"
    if [ ! -d "$SRC_CACHE/fluentui-system-icons/.git" ] && [ ! -d "$SRC_CACHE/fluentui-system-icons/assets" ]; then
        echo "Fetching fluentui-system-icons sparse checkout..."
        mkdir -p "$SRC_CACHE/fluentui-system-icons"
        (
            cd "$SRC_CACHE/fluentui-system-icons"
            git init
            git remote add origin https://github.com/microsoft/fluentui-system-icons.git
            git config core.sparseCheckout true
            echo "assets/*" > .git/info/sparse-checkout
            echo "LICENSE" >> .git/info/sparse-checkout
            timeout 600 git fetch --depth 1 origin a347af95478f989038cccbf085978865264c048a
            git checkout FETCH_HEAD
        ) || { rm -rf "$SRC_CACHE/fluentui-system-icons"; exit 1; }   # no half-made checkout left behind
    fi
    if [ ! -d "$SRC_CACHE/tela/.git" ] && [ ! -d "$SRC_CACHE/tela/src" ]; then
        echo "Fetching tela icon theme sparse checkout..."
        mkdir -p "$SRC_CACHE/tela"
        (
            cd "$SRC_CACHE/tela"
            git init
            git remote add origin https://github.com/UbuntuBudgie/Tela-icon-theme.git
            git config core.sparseCheckout true
            echo "src/scalable/places/user-trash*.svg" > .git/info/sparse-checkout
            echo "COPYING" >> .git/info/sparse-checkout
            timeout 600 git fetch --depth 1 origin 50f51f45d95c629cbb21530bf71c82cdb96269da
            git checkout FETCH_HEAD
        ) || { rm -rf "$SRC_CACHE/tela"; exit 1; }   # no half-made checkout left behind
    fi
    if [ ! -d "$SRC_CACHE/reactos/.git" ] && [ ! -d "$SRC_CACHE/reactos/dll" ]; then
        echo "Fetching reactos sparse checkout..."
        mkdir -p "$SRC_CACHE/reactos"
        (
            cd "$SRC_CACHE/reactos"
            git init
            git remote add origin https://github.com/reactos/reactos.git
            git config core.sparseCheckout true
            echo "base/applications/*" > .git/info/sparse-checkout
            echo "base/shell/*" >> .git/info/sparse-checkout
            echo "dll/cpl/*" >> .git/info/sparse-checkout
            echo "dll/shellext/netshell/res/*" >> .git/info/sparse-checkout
            echo "dll/win32/shell32/res/icons/*" >> .git/info/sparse-checkout
            echo "win32ss/user/user32/resources/*" >> .git/info/sparse-checkout
            echo "COPYING" >> .git/info/sparse-checkout
            timeout 600 git fetch --filter=blob:none --depth 1 origin 974a4464497c68c1ebcf41ab372bec2c010e6f8b
            git checkout FETCH_HEAD
        ) || { rm -rf "$SRC_CACHE/reactos"; exit 1; }
    fi
    python3 "$ROOT_DIR/scripts/build_iconpack.py" "$ROOT_DIR/assets/iconpacks/fluent.json" \
        "$STAGE_WINE/usr/local/share/wineexplorer/themes" \
        --source fluent="$SRC_CACHE/fluentui-system-icons" \
        --source tela="$SRC_CACHE/tela"
    python3 "$ROOT_DIR/scripts/build_msstyles.py" \
        "$ROOT_DIR/src/resources/themes/fluent-open" \
        "$STAGE_WINE/usr/local/share/wineexplorer/themes/Fluent/Fluent.msstyles"
    python3 "$ROOT_DIR/scripts/build_iconpack.py" "$ROOT_DIR/assets/iconpacks/xp.json" \
        "$STAGE_WINE/usr/local/share/wineexplorer/themes" \
        --source reactos="$SRC_CACHE/reactos" \
        --source fluent="$SRC_CACHE/fluentui-system-icons"
    python3 "$ROOT_DIR/scripts/build_cursors.py" "$ROOT_DIR/assets/cursors/fluent.json" \
        "$STAGE_WINE/usr/local/share/wineexplorer/themes" \
        --source fluent="$SRC_CACHE/fluentui-system-icons"
    python3 "$ROOT_DIR/scripts/build_cursors.py" "$ROOT_DIR/assets/cursors/xp.json" \
        "$STAGE_WINE/usr/local/share/wineexplorer/themes" \
        --source reactos="$SRC_CACHE/reactos"
    echo "Fluent and XP theme packages installed to staged share/wineexplorer/themes"
) || {
    echo "WARNING: Failed to build Fluent icon pack; skipping it for this build."
    rm -rf "$STAGE_WINE/usr/local/share/wineexplorer/themes/Fluent"
}

mkdir -p "$STAGE_WINE/usr/local/share/wineexplorer/startskins"
if [ -d "$ROOT_DIR/src/resources/startskins" ]; then
    install -m644 "$ROOT_DIR/src/resources/startskins/"*.skin* "$STAGE_WINE/usr/local/share/wineexplorer/startskins/" 2>/dev/null || true
    if [ -f "$ROOT_DIR/src/resources/startskins/LICENSE" ]; then
        install -m644 "$ROOT_DIR/src/resources/startskins/LICENSE" "$STAGE_WINE/usr/local/share/wineexplorer/startskins/" 2>/dev/null || true
    fi
fi

# Offline payloads and their full upstream notices. Build dependencies are
# explicit: python3, python3-fonttools, tar, zstd, unzip and msitools; never apt-install mid-build.
python3 "$SCRIPT_DIR/stage-runtime-assets.py" --stage "$STAGE_WINE" \
    --cache "${WEX_DOWNLOAD_CACHE:-/var/cache/wineexplorer/downloads}"

# Remove development include headers to save ISO squashfs space
rm -rf "$STAGE_WINE/usr/local/include"

# Remove session script from wineexplorer package (owned by wineexplorer-session)
rm -f "$STAGE_WINE/usr/local/bin/wine-explorer-session.sh"
rm -f "$STAGE_WINE/usr/local/bin/wex-"*.sh

WINE_DEPS="libc6, libasound2t64, libavcodec61, libavformat61, libcapi20-3t64, libcups2t64, libdbus-1-3, libfontconfig1, libfreetype6, libgdk-pixbuf-2.0-0, libgettextpo0, libgl1, libglu1-mesa, libgnutls30t64, libgphoto2-6t64, libgstreamer-plugins-base1.0-0, libkrb5-3, libldap2, libncursesw6, libopenal1, libosmesa6, libpcap0.8t64, libpcsclite1, libpulse0, librsvg2-common, libsdl2-2.0-0, libssl3t64, libudev1, libunwind8, libusb-1.0-0, libv4l-0t64, libvulkan1, libwayland-client0, libx11-6, libxcomposite1, libxcursor1, libxdamage1, libxext6, libxfixes3, libxi6, libxinerama1, libxkbfile1, libxkbregistry0, libxml2, libxmu6, libxrandr2, libxrender1, libxslt1.1, libxt6t64, libxtst6, libxxf86dga1, libxxf86vm1, zlib1g"

WINE_DEPS="$WINE_DEPS, fontconfig, fonts-dejavu-core, fonts-liberation, fonts-liberation-sans-narrow, fonts-crosextra-carlito, fonts-crosextra-caladea, fonts-noto-core, fonts-noto-cjk, fonts-noto-color-emoji, fonts-comic-neue, fonts-cascadia-code, fonts-texgyre, fonts-ipafont-gothic, fonts-ipafont-mincho, fonts-unfonts-core"

cat > "$STAGE_WINE/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ] && command -v fc-cache >/dev/null 2>&1; then
    fc-cache -f /usr/local/share/fonts
fi
# the machine root of the last setup; the library is the session package's, which is not there yet at the first installation
machine_root=/var/lib/wineexplorer/machine
if [ -r /usr/local/lib/wineexplorer/wex-common.sh ]; then
    . /usr/local/lib/wineexplorer/wex-common.sh
    if command -v wex_machine_root >/dev/null 2>&1; then machine_root=$(wex_machine_root); fi
fi
# (with another root that sysrun.conf does not name any more, setup says what to do)
if [ "$1" = "configure" ] && [ -x /usr/local/bin/wex-setup-machine.sh ] &&
   { [ -d "$machine_root/drive_c/windows/system32" ] || [ -e /etc/systemd/system/wex-session0.service.d/machine-root.conf ]; }; then
    /usr/local/bin/wex-setup-machine.sh --update
fi
exit 0
EOF
chmod 755 "$STAGE_WINE/DEBIAN/postinst"

# Recommends: the decoders for what Media Foundation, quartz and the media player play through winegstreamer; without them a file does not open.
# Not Depends: an update without a network would leave the package unpacked (see the session package below). The image has them in its list.
cat > "$STAGE_WINE/DEBIAN/control" <<EOF
Package: wineexplorer
Version: $WINE_VERSION
Section: otherosfs
Priority: optional
Architecture: amd64
Maintainer: WineExplorer Team <wineexplorer@local>
Depends: $WINE_DEPS
Recommends: gstreamer1.0-plugins-base, gstreamer1.0-plugins-good, gstreamer1.0-libav, gstreamer1.0-plugins-ugly, libxss1
Description: Wine customized and configured with Windows XP / Server 2003 shell
 This package provides Wine customized as a full desktop environment
 matching the Windows XP and Windows Server 2003 shell experience.
EOF

stage_license_documents "$STAGE_WINE" wineexplorer
pack_deb "$STAGE_WINE" wine "$OUT_DIR/wineexplorer_${WINE_VERSION}_amd64.deb"

echo "=== 2. Packaging wineexplorer-session ($SESSION_VERSION) ==="
mkdir -p "$STAGE_SESSION/DEBIAN"
mkdir -p "$STAGE_SESSION/usr/local/bin"
mkdir -p "$STAGE_SESSION/usr/local/sbin"
mkdir -p "$STAGE_SESSION/usr/share/xsessions"
mkdir -p "$STAGE_SESSION/usr/share/wayland-sessions"
mkdir -p "$STAGE_SESSION/etc/xdg/wineexplorer/wayland"
mkdir -p "$STAGE_SESSION/usr/share/xgreeters"
mkdir -p "$STAGE_SESSION/etc/lightdm/lightdm.conf.d"
mkdir -p "$STAGE_SESSION/etc/X11/xorg.conf.d"
mkdir -p "$STAGE_SESSION/lib/systemd/system"
mkdir -p "$STAGE_SESSION/etc/polkit-1/rules.d"

mkdir -p "$STAGE_SESSION/usr/lib/wineexplorer"
print_release > "$STAGE_SESSION/usr/lib/wineexplorer/release"
chmod 644 "$STAGE_SESSION/usr/lib/wineexplorer/release"

# Session launcher and setup runners
cp "$ROOT_DIR/scripts/wine-explorer-session.sh" "$STAGE_SESSION/usr/local/bin/wine-explorer-session.sh"
cp "$ROOT_DIR/scripts/wine-explorer-session-common.sh" "$STAGE_SESSION/usr/local/bin/"
install -D -m644 "$ROOT_DIR/scripts/lib/wex-common.sh" "$STAGE_SESSION/usr/local/lib/wineexplorer/wex-common.sh"
cp "$ROOT_DIR/scripts/personalize-prefix.sh" "$STAGE_SESSION/usr/local/bin/wex-personalize-prefix"
chmod 755 "$STAGE_SESSION/usr/local/bin/wex-personalize-prefix"
cp "$ROOT_DIR/scripts/wine-explorer-wayland-session.sh" "$STAGE_SESSION/usr/local/bin/"
# Safe Mode and the Advanced Options menu (docs/SAFE_MODE.md)
cp "$ROOT_DIR/scripts/wex-safe-terminal.sh" "$STAGE_SESSION/usr/local/bin/wex-safe-terminal.sh"
cp "$ROOT_DIR/scripts/wex-bootmode.sh" "$STAGE_SESSION/usr/local/bin/wex-bootmode"
install -m755 "$ROOT_DIR/scripts/wex-session-choice.sh" "$STAGE_SESSION/usr/local/bin/wex-session-choice"
cp "$ROOT_DIR/scripts/wex-safemode-pam-check.sh" "$STAGE_SESSION/usr/local/sbin/wex-safemode-pam-check.sh"
cp "$ROOT_DIR/scripts/wex-domain-admit-pam.sh" "$STAGE_SESSION/usr/local/sbin/wex-domain-admit-pam.sh"
cp "$ROOT_DIR/scripts/wex-register-profiles.sh" "$STAGE_SESSION/usr/local/sbin/wex-register-profiles.sh"
# BXSRV-18 (1): root's step after session 0's start (wex-session0-services.service)
cp "$ROOT_DIR/scripts/wex-session0-switch.sh" "$STAGE_SESSION/usr/local/sbin/wex-session0-switch"
cp "$ROOT_DIR/scripts/wex-advanced-options.py" "$STAGE_SESSION/usr/local/sbin/wex-advanced-options"
# Startup and Recovery's settings (sysdm.cpl; Safe Mode work order D5): a D-Bus activated root service, polkit-checked
cp "$ROOT_DIR/scripts/wex-boot1.py" "$STAGE_SESSION/usr/local/sbin/wex-boot1"
install -D -m644 "$ROOT_DIR/scripts/wexcommon.py" "$STAGE_SESSION/usr/local/lib/wineexplorer/python/wexcommon.py"
# the frame of the root services (Boot1, TimeSync1, Files1): errors, polkit, properties, idle exit
install -D -m644 "$ROOT_DIR/scripts/wexrootsvc.py" "$STAGE_SESSION/usr/local/lib/wineexplorer/python/wexrootsvc.py"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.Boot1.conf" "$STAGE_SESSION/usr/share/dbus-1/system.d/org.wineexplorer.Boot1.conf"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.Boot1.service" "$STAGE_SESSION/usr/share/dbus-1/system-services/org.wineexplorer.Boot1.service"
install -D -m644 "$SCRIPT_DIR/polkit/org.wineexplorer.boot1.policy" "$STAGE_SESSION/usr/share/polkit-1/actions/org.wineexplorer.boot1.policy"
# Date and Time's Internet Time servers (timedate.cpl): a D-Bus activated root service, polkit-checked
cp "$ROOT_DIR/scripts/wex-timesync1.py" "$STAGE_SESSION/usr/local/sbin/wex-timesync1"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.TimeSync1.conf" "$STAGE_SESSION/usr/share/dbus-1/system.d/org.wineexplorer.TimeSync1.conf"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.TimeSync1.service" "$STAGE_SESSION/usr/share/dbus-1/system-services/org.wineexplorer.TimeSync1.service"
install -D -m644 "$SCRIPT_DIR/polkit/org.wineexplorer.timesync1.policy" "$STAGE_SESSION/usr/share/polkit-1/actions/org.wineexplorer.timesync1.policy"
# Windows Explorer's file operations in root's folders (shell32, wexfileop.exe): the same kind of service
cp "$ROOT_DIR/scripts/wex-files1.py" "$STAGE_SESSION/usr/local/sbin/wex-files1"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.Files1.conf" "$STAGE_SESSION/usr/share/dbus-1/system.d/org.wineexplorer.Files1.conf"
install -D -m644 "$SCRIPT_DIR/dbus/org.wineexplorer.Files1.service" "$STAGE_SESSION/usr/share/dbus-1/system-services/org.wineexplorer.Files1.service"
install -D -m644 "$SCRIPT_DIR/polkit/org.wineexplorer.files1.policy" "$STAGE_SESSION/usr/share/polkit-1/actions/org.wineexplorer.files1.policy"
cp "$ROOT_DIR/scripts/wex-bootlog.sh" "$STAGE_SESSION/usr/local/sbin/wex-bootlog"
cp "$ROOT_DIR/scripts/wex-startup-check.sh" "$STAGE_SESSION/usr/local/sbin/wex-startup-check"
cp "$ROOT_DIR/scripts/wex-lastgood.sh" "$STAGE_SESSION/usr/local/sbin/wex-lastgood"
# runs a step of a unit for as long as it works (wex-session0-services.service, wex-locale-gen.service)
cp "$ROOT_DIR/scripts/wex-while-working.sh" "$STAGE_SESSION/usr/local/sbin/wex-while-working"
# The system locale is generated where Setup sets it (localed generates nothing)
cp "$ROOT_DIR/scripts/wex-locale-gen.sh" "$STAGE_SESSION/usr/local/sbin/wex-locale-gen"
# Setup's regional table (single source of truth) and root helper for /etc/default/keyboard and /etc/default/locale
install -D -m644 "$ROOT_DIR/src/include/wexregional.h" "$STAGE_SESSION/usr/local/share/wineexplorer/wexregional.h"
install -D -m755 "$ROOT_DIR/scripts/wex-apply-regional.py" "$STAGE_SESSION/usr/local/sbin/wex-apply-regional"
# A folder in /home that the system before this one left goes to the new account of its name (OS-146)
install -D -m755 "$ROOT_DIR/scripts/wex-home-handover.py" "$STAGE_SESSION/usr/local/sbin/wex-home-handover"
install -D -m755 "$SCRIPT_DIR/useradd-post-home" "$STAGE_SESSION/etc/shadow-maint/useradd-post.d/50-wineexplorer-home"
echo /etc/shadow-maint/useradd-post.d/50-wineexplorer-home >> "$STAGE_SESSION/DEBIAN/conffiles"
install -D -m755 "$SCRIPT_DIR/systemd/wex-bootmode-generator" "$STAGE_SESSION/usr/lib/systemd/system-generators/wex-bootmode-generator"
cp "$SCRIPT_DIR/scripts/wex-gui-setup.sh" "$STAGE_SESSION/usr/local/bin/wex-gui-setup.sh"
cp "$SCRIPT_DIR/scripts/wex-oobe.sh" "$STAGE_SESSION/usr/local/bin/wex-oobe.sh"
install -m 0644 "$SCRIPT_DIR/scripts/wex-setup-common.sh" "$STAGE_SESSION/usr/local/bin/wex-setup-common.sh"
install -m 0755 "$SCRIPT_DIR/scripts/wex-domain-state.sh" "$STAGE_SESSION/usr/local/bin/wex-domain-state.sh"
install -m 0755 "$SCRIPT_DIR/scripts/wex-domain-join.sh" "$STAGE_SESSION/usr/local/sbin/wex-domain-join.sh"
cp "$SCRIPT_DIR/systemd/wex-domain-join.socket" "$SCRIPT_DIR/systemd/wex-domain-join@.service" "$STAGE_SESSION/lib/systemd/system/"
# the questions any user may ask (NetValidateName, DsGetDcName, nltest /dclist and /sc_query): read only
cp "$SCRIPT_DIR/systemd/wex-domain-query.socket" "$SCRIPT_DIR/systemd/wex-domain-query@.service" "$STAGE_SESSION/lib/systemd/system/"
cp "$ROOT_DIR/scripts/wex-greeter.sh" "$STAGE_SESSION/usr/local/bin/wex-greeter.sh"
cp "$ROOT_DIR/scripts/setup-machine-root.sh" "$STAGE_SESSION/usr/local/bin/wex-setup-machine.sh"
cp "$ROOT_DIR/scripts/migrate-prefix-split.sh" "$STAGE_SESSION/usr/local/bin/wex-migrate-prefix.sh"
# The setup script installs this setgid launcher (wex-sysrun, on by default); build it here, next to the script.
cc -O2 -Wall -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -o "$STAGE_SESSION/usr/local/bin/wex-sysrun.bin" "$ROOT_DIR/tools/wex-sysrun/wex-sysrun.c"
# Root-only E1-S4 maintenance tool; no lab passwd/group or lookup hooks.
cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -o "$STAGE_SESSION/usr/local/bin/wex-accounts.bin" "$ROOT_DIR/tools/wex-accounts/wex-accounts.c"
# Unprivileged administrator check for scripts (same parser and rule as the server).
cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -o "$STAGE_SESSION/usr/local/bin/wex-is-admin.bin" "$ROOT_DIR/tools/wex-is-admin/wex-is-admin.c"
# The accounts helper (docs/LOCAL_USERS_DESIGN.md): its own account, polkit-granted; talks D-Bus through libsystemd
cc -O2 -Wall -Wextra -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -o "$STAGE_SESSION/usr/local/bin/wex-accountsd.bin" "$ROOT_DIR/tools/wex-accountsd/wex-accountsd.c" -lsystemd
install -m755 "$ROOT_DIR/scripts/wex-graphics.py" "$STAGE_SESSION/usr/local/bin/wex-graphics"
install -m755 "$ROOT_DIR/scripts/wex-pc-report.sh" "$STAGE_SESSION/usr/local/bin/wex-pc-report"
install -m755 "$ROOT_DIR/scripts/wex-components.py" "$STAGE_SESSION/usr/local/bin/wex-components"
# winetricks' wineserver for component installs through session 0 (MachineWine in wex-components)
install -D -m755 "$ROOT_DIR/scripts/wex-maint-wineserver.py" \
    "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-maint-wineserver"
install -m755 "$ROOT_DIR/scripts/check-font-targets.py" "$STAGE_SESSION/usr/local/bin/wex-check-font-targets"
install -Dm644 "$SCRIPT_DIR/wex-components.desktop" "$STAGE_SESSION/usr/share/applications/wex-components.desktop"
install -Dm644 "$SCRIPT_DIR/wex-pc-report.desktop" "$STAGE_SESSION/usr/share/applications/wex-pc-report.desktop"
mkdir -p "$STAGE_SESSION/etc/wineexplorer/component-licenses"
chmod 755 "$STAGE_SESSION/usr/local/bin/"*
chmod 755 "$STAGE_SESSION/usr/local/sbin/"*

# Desktop session definition
cp "$ROOT_DIR/scripts/wine-explorer.desktop" "$STAGE_SESSION/usr/share/xsessions/wine-explorer.desktop"
chmod 644 "$STAGE_SESSION/usr/share/xsessions/"*.desktop
install -m644 "$ROOT_DIR/scripts/wine-explorer-wayland.desktop" "$STAGE_SESSION/usr/share/wayland-sessions/"
install -m644 "$ROOT_DIR/scripts/wayland/"*.xml "$STAGE_SESSION/etc/xdg/wineexplorer/wayland/"
install -m644 "$ROOT_DIR/scripts/wineexplorer-greeter.desktop" "$STAGE_SESSION/usr/share/xgreeters/"
install -m644 "$SCRIPT_DIR/live-build/config/includes.chroot/etc/lightdm/lightdm.conf.d/50-wineexplorer.conf" "$STAGE_SESSION/etc/lightdm/lightdm.conf.d/"
# Safe Mode's last-resort GTK greeter: black (work order A4); wex-greeter.sh adds the directory to XDG_DATA_DIRS
install -D -m644 "$SCRIPT_DIR/lightdm/90-wineexplorer-safe-mode.conf" "$STAGE_SESSION/usr/share/wineexplorer/safe-greeter/lightdm/lightdm-gtk-greeter.conf.d/90-wineexplorer-safe-mode.conf"

# Xorg modesetting configuration
cp "$ROOT_DIR/scripts/20-wineexplorer-modesetting.conf" "$STAGE_SESSION/etc/X11/xorg.conf.d/20-wineexplorer-modesetting.conf"
chmod 644 "$STAGE_SESSION/etc/X11/xorg.conf.d/20-wineexplorer-modesetting.conf"

# The Advanced Options menu (F8) as a Vintner Boot variant
install -D -m644 "$SCRIPT_DIR/vintner/advanced.conf" "$STAGE_SESSION/etc/vintner/variants.d/advanced.conf"
echo /etc/vintner/variants.d/advanced.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
# Vintner Boot's menu names WineExplorer; /etc/os-release stays Debian's
install -D -m644 "$SCRIPT_DIR/vintner/product.conf" "$STAGE_SESSION/etc/vintner/product.conf"
echo /etc/vintner/product.conf >> "$STAGE_SESSION/DEBIAN/conffiles"

# Setup systemd units and polkit rule
cp "$SCRIPT_DIR/systemd/wex-textsetup.service" "$STAGE_SESSION/lib/systemd/system/"
cp "$SCRIPT_DIR/systemd/wex-setup.service" "$STAGE_SESSION/lib/systemd/system/"
cp "$SCRIPT_DIR/systemd/wex-oobe.service" "$STAGE_SESSION/lib/systemd/system/"
cp "$SCRIPT_DIR/systemd/wex-setup-screen@.service" "$STAGE_SESSION/lib/systemd/system/"
for unit in wex-advanced-options.target wex-advanced-options.service wex-safemode.target wex-safenet.target \
            wex-bootlog.service wex-startup-check.service wex-startup-record.service wex-bootmode-record.service \
            wex-failure-check.service wex-failure-screen.service wex-plymouth-quit.service wex-splash-end.service \
            wex-splash-again.service wex-session-choice.service \
            wex-locale-gen.service wex-boot1.service wex-timesync1.service wex-files1.service; do
    cp "$SCRIPT_DIR/systemd/$unit" "$STAGE_SESSION/lib/systemd/system/"
done
cp "$SCRIPT_DIR/systemd/wex-accounts.service" "$SCRIPT_DIR/systemd/wex-accounts.path" "$SCRIPT_DIR/systemd/wex-accounts.timer" "$STAGE_SESSION/lib/systemd/system/"
# the accounts helper's units and the one polkit rule that names its account (enabled with session 0 by setup-machine-root.sh)
cp "$SCRIPT_DIR/systemd/wex-register-profiles.service" "$STAGE_SESSION/lib/systemd/system/"
cp "$SCRIPT_DIR/systemd/wex-accounts-sync.service" "$SCRIPT_DIR/systemd/wex-accountsd.socket" "$SCRIPT_DIR/systemd/wex-accountsd.service" \
    "$STAGE_SESSION/lib/systemd/system/"
# disks inside the computer are mounted at the start, as on Windows
cp "$SCRIPT_DIR/systemd/wex-mount-disk@.service" "$STAGE_SESSION/lib/systemd/system/"
install -D -m755 "$SCRIPT_DIR/systemd/wex-mount-disk" "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-mount-disk"
install -D -m644 "$SCRIPT_DIR/systemd/90-wineexplorer-disks.rules" "$STAGE_SESSION/lib/udev/rules.d/90-wineexplorer-disks.rules"
install -D -m644 "$SCRIPT_DIR/polkit/49-wineexplorer-disks.rules" "$STAGE_SESSION/usr/share/polkit-1/rules.d/49-wineexplorer-disks.rules"
# a console that nobody uses leads to the desktop
install -D -m755 "$SCRIPT_DIR/systemd/wex-desktop-console" "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-desktop-console"
install -D -m644 "$SCRIPT_DIR/systemd/logind-consoles.conf" "$STAGE_SESSION/usr/lib/systemd/logind.conf.d/50-wineexplorer-consoles.conf"
for n in 7 8 9 10 11 12; do install -m644 "$SCRIPT_DIR/systemd/wex-desktop-console.service" "$STAGE_SESSION/lib/systemd/system/autovt@tty$n.service"; done
install -D -m644 "$SCRIPT_DIR/polkit/49-wexaccounts.rules" "$STAGE_SESSION/etc/polkit-1/rules.d/49-wexaccounts.rules"
# blank passwords at the logon screen only (docs/BLANK_PASSWORDS.md): the root-run reconcile of nopasswdlogin, its units, and
# the PAM change (applied by setup-machine-root.sh with the accounts helper)
cp "$SCRIPT_DIR/systemd/wex-accounts-blank.service" "$SCRIPT_DIR/systemd/wex-accounts-blank.path" "$STAGE_SESSION/lib/systemd/system/"
install -D -m755 "$SCRIPT_DIR/blank/wex-accounts-blank-reconcile" "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-accounts-blank-reconcile"
install -D -m755 "$SCRIPT_DIR/blank/wex-blank-pam.sh" "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-blank-pam.sh"
install -D -m755 "$SCRIPT_DIR/blank/wex-pam-update.sh" "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-pam-update.sh"
# system tier session 0 (docs/SYSTEM_TIER_WORK_ORDERS.md); enabled by setup-machine-root.sh with WEX_SESSION0=1 (the
# default for new installs, below)
cp "$SCRIPT_DIR/systemd/wex-session0.service" "$SCRIPT_DIR/systemd/wex-session0-services.service" "$STAGE_SESSION/lib/systemd/system/"
# domain Group Policy for Windows programs (docs/GROUP_POLICY.md); the timer is enabled with session 0
cp "$SCRIPT_DIR/systemd/wex-gpupdate.service" "$SCRIPT_DIR/systemd/wex-gpupdate-background.service" \
    "$SCRIPT_DIR/systemd/wex-gpupdate.timer" "$SCRIPT_DIR/systemd/wex-gpupdate.path" \
    "$STAGE_SESSION/lib/systemd/system/"
install -m 0755 "$SCRIPT_DIR/scripts/wex-gpupdate.sh" "$STAGE_SESSION/usr/local/bin/wex-gpupdate.sh"
# Session 0 and enforced elevation are on by default for new installs (owner, 2026-11-18): the package carries a
# marker for each, and the installed system's first setup (wex-gui-setup.sh) runs the machine root setup with
# WEX_SESSION0=1 and WEX_ELEVATION=1. The package's upgrade runs wex-setup-machine.sh --update, which does not look at
# the markers: it never removes the elevation helper, and since 2026-11-23 its defaults are session 0 and enforced
# elevation for every install (decision 2 of docs/SESSION0_SPLIT_REVIEW.md: the launcher without session 0 is
# retired). WEX_ELEVATION=0 at packaging time leaves its marker out (a test image without enforcement, for
# comparison; its first upgrade turns it on). WEX_SESSION0=0 no longer gives a machine without session 0: since R4c a
# launcher-started server needs it, and the first setup turns it on regardless.
case "${WEX_SESSION0:-1}" in 0|1) ;; *) echo "WEX_SESSION0 must be 0 or 1" >&2; exit 1 ;; esac
case "${WEX_ELEVATION:-1}" in 0|1) ;; *) echo "WEX_ELEVATION must be 0 or 1" >&2; exit 1 ;; esac
if [ "${WEX_SESSION0:-1}" = 1 ]; then
    install -d -m 0755 "$STAGE_SESSION/usr/local/share/wineexplorer"
    echo 1 > "$STAGE_SESSION/usr/local/share/wineexplorer/session0.enable"
fi
# enforced elevation: setup names the consent helper in the machine hive (docs/SYSTEM_TIER_WORK_ORDERS.md, "Enforced
# elevation on an installed machine")
if [ "${WEX_ELEVATION:-1}" = 1 ]; then
    install -d -m 0755 "$STAGE_SESSION/usr/local/share/wineexplorer"
    echo 1 > "$STAGE_SESSION/usr/local/share/wineexplorer/elevation.enable"
fi
# Desktop composition for test images only, off by default (the product default stays Composition=0 until the owner
# decides; docs/DWM_ARCHITECTURE.md): WEX_DWM_COMPOSITION=1 adds a marker, and the first setup (wex-gui-setup.sh) then
# runs the machine root setup with WEX_DWM_COMPOSITION=1, which turns composition on in the template prefix
case "${WEX_DWM_COMPOSITION:-0}" in 0|1) ;; *) echo "WEX_DWM_COMPOSITION must be 0 or 1" >&2; exit 1 ;; esac
if [ "${WEX_DWM_COMPOSITION:-0}" = 1 ]; then
    install -d -m 0755 "$STAGE_SESSION/usr/local/share/wineexplorer"
    echo 1 > "$STAGE_SESSION/usr/local/share/wineexplorer/dwm-composition.enable"
fi
# the session and everything it starts become candidates for kernel samepage merging (wexksmtuned decides when it runs)
install -D -m644 "$SCRIPT_DIR/systemd/wex-ksm.conf" "$STAGE_SESSION/lib/systemd/system/lightdm.service.d/wex-ksm.conf"
install -D -m644 "$SCRIPT_DIR/systemd/dropins/lightdm-wex-plymouth.conf" "$STAGE_SESSION/lib/systemd/system/lightdm.service.d/wex-plymouth.conf"
install -D -m644 "$SCRIPT_DIR/systemd/dropins/getty-wex-plymouth.conf" "$STAGE_SESSION/lib/systemd/system/getty@tty1.service.d/wex-plymouth.conf"

# PE image cache and prefetch service (docs/PREFETCH_SERVICE.md): socket-activated, runs as the wexcache user
make -C "$ROOT_DIR/src/wexprefetchd" >/dev/null
mkdir -p "$STAGE_SESSION/usr/local/sbin" "$STAGE_SESSION/usr/lib/sysusers.d" "$STAGE_SESSION/usr/lib/tmpfiles.d" "$STAGE_SESSION/etc/wineexplorer"
install -m755 "$ROOT_DIR/src/wexprefetchd/wexprefetchd" "$STAGE_SESSION/usr/local/sbin/wexprefetchd"
install -m755 "$ROOT_DIR/src/wexprefetchd/wexpf-client" "$STAGE_SESSION/usr/local/bin/wexpf-client"
cp "$SCRIPT_DIR/systemd/wexprefetchd.socket" "$SCRIPT_DIR/systemd/wexprefetchd.service" "$SCRIPT_DIR/systemd/wexksmtuned.service" "$STAGE_SESSION/lib/systemd/system/"
install -m644 "$SCRIPT_DIR/systemd/wexprefetchd.sysusers" "$STAGE_SESSION/usr/lib/sysusers.d/wexprefetchd.conf"
install -m644 "$SCRIPT_DIR/systemd/wexprefetchd.tmpfiles" "$STAGE_SESSION/usr/lib/tmpfiles.d/wexprefetchd.conf"
# session 0's logs: the unit's file and one per service, root's and session 0's account's only, rotated
install -m644 "$SCRIPT_DIR/systemd/wex-session0.tmpfiles" "$STAGE_SESSION/usr/lib/tmpfiles.d/wex-session0.conf"
install -D -m644 "$SCRIPT_DIR/systemd/wex-session0.logrotate" "$STAGE_SESSION/etc/logrotate.d/wex-session0"
echo /etc/logrotate.d/wex-session0 >> "$STAGE_SESSION/DEBIAN/conffiles"
install -m644 "$SCRIPT_DIR/systemd/prefetch.conf.example" "$STAGE_SESSION/etc/wineexplorer/prefetch.conf"
echo /etc/wineexplorer/prefetch.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
# the journal bridge (docs/EVENTLOG_JOURNAL.md): socket-activated, its own account in systemd-journal
make -C "$ROOT_DIR/src/wex-journal-bridge" >/dev/null
# B241: root's way to start session 0's programs (docs/SESSION0_LAUNCH_CAPABILITY.md); root only, mode 0700
make -C "$ROOT_DIR/src/wex-s0-run" >/dev/null
install -D -m700 "$ROOT_DIR/src/wex-s0-run/wex-s0-run" "$STAGE_SESSION/usr/local/sbin/wex-s0-run"
install -D -m755 "$ROOT_DIR/src/wex-journal-bridge/wex-journal-bridge" \
    "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-journal-bridge"
cp "$SCRIPT_DIR/systemd/wex-journal-bridge.socket" "$SCRIPT_DIR/systemd/wex-journal-bridge.service" \
    "$STAGE_SESSION/lib/systemd/system/"
install -m644 "$SCRIPT_DIR/systemd/wex-journal-bridge.sysusers" "$STAGE_SESSION/usr/lib/sysusers.d/wex-journal-bridge.conf"
# the app-service broker's session starter (docs/uwp/APP_SERVICES.md): activated on each user's session bus
make -C "$ROOT_DIR/src/wex-appservice-start" >/dev/null
install -D -m755 "$ROOT_DIR/src/wex-appservice-start/wex-appservice-start" \
    "$STAGE_SESSION/usr/local/libexec/wineexplorer/wex-appservice-start"
install -D -m644 "$SCRIPT_DIR/dbus/session/org.wineexplorer.AppServiceStart1.service" \
    "$STAGE_SESSION/usr/share/dbus-1/services/org.wineexplorer.AppServiceStart1.service"
# an account's protected data and its password (docs/DPAPI_SECRETS.md 4.9.11): the PAM module, its profile, the logoff step, the domain's part
bash "$SCRIPT_DIR/stage-protect.sh" "$STAGE_SESSION"
# /etc overrides the generator's own /usr/lib/systemd/zram-generator.conf, which systemd-zram-generator owns
install -d "$STAGE_SESSION/etc/systemd" "$STAGE_SESSION/usr/lib/sysctl.d"
install -m644 "$SCRIPT_DIR/systemd/zram-generator.conf" "$STAGE_SESSION/etc/systemd/zram-generator.conf"
echo /etc/systemd/zram-generator.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
# no network logon for root or the Administrator account if an SSH server is ever installed (SAFE_MODE_WORKORDER C4)
install -D -m644 "$SCRIPT_DIR/ssh/sshd-wineexplorer.conf" "$STAGE_SESSION/etc/ssh/sshd_config.d/wineexplorer.conf"
echo /etc/ssh/sshd_config.d/wineexplorer.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
# a login session may raise priorities: Windows' thread priorities, and the wineserver before the programs it serves (BGFX-31)
install -D -m644 "$SCRIPT_DIR/session/90-wineexplorer-limits.conf" "$STAGE_SESSION/etc/security/limits.d/90-wineexplorer.conf"
echo /etc/security/limits.d/90-wineexplorer.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
install -D -m644 "$SCRIPT_DIR/udisks/mount_options.conf" "$STAGE_SESSION/etc/udisks2/mount_options.conf"
echo /etc/udisks2/mount_options.conf >> "$STAGE_SESSION/DEBIAN/conffiles"
install -m644 "$SCRIPT_DIR/systemd/99-wineexplorer-memory.conf" "$STAGE_SESSION/usr/lib/sysctl.d/99-wineexplorer-memory.conf"
# Startup and Recovery's "Automatically restart", on by default as on XP: a kernel panic and a crash of systemd itself
# restart after 10 seconds. wex-boot1 writes the /etc files of the same names when the box is changed.
install -m644 "$SCRIPT_DIR/systemd/90-wineexplorer-recovery.conf" "$STAGE_SESSION/usr/lib/sysctl.d/90-wineexplorer-recovery.conf"
install -D -m644 "$SCRIPT_DIR/systemd/system-recovery.conf" "$STAGE_SESSION/usr/lib/systemd/system.conf.d/90-wineexplorer-recovery.conf"
chmod 644 "$STAGE_SESSION/lib/systemd/system/"*.service "$STAGE_SESSION/lib/systemd/system/"*.target
cp "$SCRIPT_DIR/systemd/49-wexsetup.rules" "$STAGE_SESSION/etc/polkit-1/rules.d/"
chmod 644 "$STAGE_SESSION/etc/polkit-1/rules.d/49-wexsetup.rules"

# Postinst to enable services and update existing machine root if present
cat > "$STAGE_SESSION/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
systemd-sysusers wexprefetchd.conf || true
systemd-tmpfiles --create wexprefetchd.conf || true
systemd-sysusers wex-journal-bridge.conf || true
# session 0's log folders (wexsys's services folder needs the account: before the machine's setup this fails, and
# the boot's tmpfiles run makes it)
systemd-tmpfiles --create wex-session0.conf || true

# Safe Mode (docs/SAFE_MODE.md). The earlier implementation (wex-safemode-setup.sh) edited LightDM, PAM and
# AccountsService files at every boot; remove what it may have left behind.
rm -f /etc/systemd/system/*.wants/wex-safemode.service /etc/lightdm/lightdm.conf.d/99-safemode.conf
if [ -d /run/wex-safemode ]; then
    for f in /run/wex-safemode/*.conf.bak; do
        if [ -f "$f" ]; then mv -f "$f" "/etc/lightdm/lightdm.conf.d/$(basename "$f" .bak)"; fi
    done
    for f in /run/wex-safemode/orig-*; do
        if [ -f "$f" ]; then cp -f "$f" "/var/lib/AccountsService/users/${f##*/orig-}"; fi
    done
    # It also wrote a file for every account that had none, hiding standard users (SystemAccount=true).
    for f in /var/lib/AccountsService/users/*; do
        u=${f##*/}
        if [ -f "$f" ] && [ ! -e "/run/wex-safemode/orig-$u" ] && [ "$u" != nobody ]; then
            uid=$(id -u "$u" 2>/dev/null || echo 0)
            if [ "$uid" -ge 1000 ]; then sed -i 's/^SystemAccount=true$/SystemAccount=false/' "$f"; fi
        fi
    done
    rm -rf /run/wex-safemode
fi
# WineExplorer's GRUB path was removed on 2026-11-11 (docs/VINTNER_BOOT.md section 4.2). On a machine Setup installed
# with GRUB before then, take the F8 entry out of grub.cfg, and drop the record of unfinished starts that the entry
# kept (wex_boot_pending): nothing clears it now, so every start would open the menu. A Vintner install has neither.
rm -f /etc/grub.d/11_wineexplorer_advanced
if [ -e /boot/grub/grub.cfg ] && command -v update-grub >/dev/null 2>&1; then update-grub || true; fi
if [ -e /boot/grub/grubenv ] && command -v grub-editenv >/dev/null 2>&1; then
    grub-editenv /boot/grub/grubenv unset wex_boot_pending || true
fi
# Only files that still name the old session: sed -i renames a temporary file in that directory, and accounts-daemon,
# when it runs meanwhile, removed one (2026-11-11), which failed the postinst. A file it rewrote meanwhile is left.
for f in /var/lib/AccountsService/users/*; do
    if [ -f "$f" ] && grep -q -E '^X?Session=wex-safe-terminal$' "$f"; then
        sed -i -e 's/^Session=wex-safe-terminal$/Session=wine-explorer/' \
               -e 's/^XSession=wex-safe-terminal$/XSession=wine-explorer/' "$f" || true
    fi
done
# Two pam_exec lines, added once, consult the boot mode: no automatic logon in Safe Mode, and administrators only
# in Safe Mode with Command Prompt. The account phase knows the user name even for a typed-in logon.
# A third line admits a domain account (DOMAIN\user) at its logon: wex-accounts gives it its record and groups, or
# the logon fails (docs/DOMAIN_LOGON.md); a local account passes. It comes after common-account, so pam_winbind has
# accepted the account first.
# Each file takes the old one's place whole (B361): an update that is cut off leaves the old lines or the new ones, never
# a stack without them, which would let everybody log on in Safe Mode.
. /usr/local/lib/wineexplorer/wex-common.sh
account_lines()   # SERVICE LINE LINE
{
    [ -f "/etc/pam.d/$1" ] || return 0
    wex_put_clean /etc/pam.d
    new=$(mktemp)
    { sed -e '/wex-safemode-pam-check\.sh/d' -e '/wex-domain-admit-pam\.sh/d' "/etc/pam.d/$1"; printf '%s\n' "$2" "$3"; } > "$new"
    cmp -s "$new" "/etc/pam.d/$1" ||
        wex_put_file "$new" "/etc/pam.d/$1" "$(stat -c %a "/etc/pam.d/$1")" "$(stat -c %u:%g "/etc/pam.d/$1")" || { rm -f "$new"; return 1; }
    rm -f "$new"
}
account_lines lightdm "account requisite pam_exec.so quiet stdout /usr/local/sbin/wex-safemode-pam-check.sh" \
    "account requisite pam_exec.so quiet /usr/local/sbin/wex-domain-admit-pam.sh"
account_lines lightdm-autologin "account requisite pam_exec.so quiet /usr/local/sbin/wex-safemode-pam-check.sh autologin" \
    "account requisite pam_exec.so quiet /usr/local/sbin/wex-domain-admit-pam.sh"
# The start-up check: a start counts once the logon screen is up (Vintner Boot's boot-complete.target waits for it).
systemctl enable --no-reload wex-startup-check.service || true
# Every boot records its mode in /run/wineexplorer/bootmode, where Wine reads it (SafeBoot\Option, SM_CLEANBOOT).
systemctl enable --no-reload wex-bootmode-record.service || true
# An ordinary start after failed ones shows "did not start successfully" (a condition skips it on a machine that
# Vintner Boot did not start).
systemctl enable --no-reload wex-failure-check.service || true
# A Safe Mode logon does not change the account's X11 or Wayland choice (a snapshot before LightDM starts).
systemctl enable --no-reload wex-session-choice.service || true
# The built-in Administrator account (docs/SAFE_MODE_WORKORDER.md C4): created locked, in the administrators' group
# (E1's admin_group= in sysrun.conf, default sudo). Setup gives it the Administrator password (wex-gui-setup.sh copies
# root's); until then it cannot log on, and the Welcome screen leaves it out. The AccountsService file makes it a
# cached account, which the Welcome screen lists (in Safe Mode only, or as SpecialAccounts\UserList says).
if ! getent passwd administrator >/dev/null 2>&1; then
    admin_group=
    if [ ! -e /etc/wineexplorer/sysrun.conf ] && [ ! -L /etc/wineexplorer/sysrun.conf ]; then
        # Before the first machine setup there is no configuration or installed helper yet.
        admin_group=sudo
    else
        is_admin=/usr/local/libexec/wineexplorer/wex-is-admin
        # The package ships a fresh reader beside setup, before setup installs it in libexec.
        [ ! -x /usr/local/bin/wex-is-admin.bin ] || is_admin=/usr/local/bin/wex-is-admin.bin
        admin_group=$("$is_admin" --print-group 2>/dev/null) || admin_group=
    fi
    if [ -n "$admin_group" ] && getent group "$admin_group" >/dev/null 2>&1; then
        useradd --create-home --comment Administrator --shell /bin/bash --groups "$admin_group" administrator || true
    else
        useradd --create-home --comment Administrator --shell /bin/bash administrator || true
    fi
fi
if getent passwd administrator >/dev/null 2>&1 && [ ! -e /var/lib/AccountsService/users/administrator ]; then
    mkdir -p /var/lib/AccountsService/users
    new=$(mktemp)
    printf '[User]\nSession=wine-explorer\nXSession=wine-explorer\nSystemAccount=false\n' > "$new"
    wex_put_file "$new" /var/lib/AccountsService/users/administrator 0644 "$(id -u):$(id -g)"
    rm -f "$new"
fi

# The module that binds an account's protected data to its password, in the common PAM files. When an administrator has changed those by hand
# pam-auth-update leaves them alone: logons work, and the data stays unbound (docs/DPAPI_SECRETS.md 4.9.11)
/usr/local/libexec/wineexplorer/wex-pam-update.sh package || true
for pam in common-auth common-session common-password; do
    grep -q '^[^#]*pam_wexprotect' /etc/pam.d/$pam 2>/dev/null ||
        logger -p authpriv.warning -t wineexplorer-session "/etc/pam.d/$pam has no pam_wexprotect line: protected data is not bound to the password as long as one of the three common files has none (see pam-auth-update)" || true
done
# A computer that joined its domain before these units were there: what the join does now
if [ "$(/usr/local/bin/wex-domain-state.sh --kind 2>/dev/null)" = winbind ]; then
    systemctl enable --no-reload wex-bkrp-key.timer || true
    systemctl --global enable --no-reload wex-protect-recover.path wex-protect-recover.timer || true
fi
# The system locale (wex-locale-gen): en_US.UTF-8, Setup's default, is generated here, so the image is built with it,
# and so is the machine's own when it differs. The unit generates a locale chosen in Setup at the next start.
/usr/local/sbin/wex-locale-gen en_US.UTF-8 || true
/usr/local/sbin/wex-locale-gen || true
systemctl enable --no-reload wex-locale-gen.service || true
systemctl enable --no-reload wex-textsetup.service wex-setup.service wex-oobe.service || true
systemctl enable --no-reload wexprefetchd.socket wex-journal-bridge.socket wexksmtuned.service || true
# The only reload here (each costs seconds on a slow machine), after the last unit is enabled: systemd warns at each start otherwise
systemctl daemon-reload || true
systemctl start wexprefetchd.socket || true
systemctl start wex-journal-bridge.socket || true
systemctl start wexksmtuned.service || true
# (the machine root of the last setup; with another one that sysrun.conf does not name any more, setup says what to do)
if [ "$1" = "configure" ] && [ -x /usr/local/bin/wex-setup-machine.sh ] &&
   { [ -d "$(wex_machine_root)/drive_c/windows/system32" ] || [ -e /etc/systemd/system/wex-session0.service.d/machine-root.conf ]; }; then
    /usr/local/bin/wex-setup-machine.sh --update
fi
exit 0
EOF
chmod 755 "$STAGE_SESSION/DEBIAN/postinst"
# the PAM files name the module no longer when its file goes
cat > "$STAGE_SESSION/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = remove ]; then
    /usr/local/libexec/wineexplorer/wex-pam-update.sh remove wexprotect || true
    systemctl --global disable wex-protect-recover.path wex-protect-recover.timer || true
    systemctl disable --now wex-bkrp-key.timer || true
fi
exit 0
EOF
chmod 755 "$STAGE_SESSION/DEBIAN/prerm"

# Replaces: matches only the package from before the split, 11.19-wineexplorer1; 11.19+wex...-1 sorts above 11.19-wineexplorer2
# (said here: a package's control file must not hold comments)
# Depends: only what the shipped versions depend on, or an update without a network leaves the package unpacked (batch 1269). Something new goes
# into Recommends and into the image's package list, and the scripts have to manage without it (scripts/test_package_versions.py).
cat > "$STAGE_SESSION/DEBIAN/control" <<EOF
Package: wineexplorer-session
Version: $SESSION_VERSION
Section: x11
Priority: optional
Architecture: all
Maintainer: WineExplorer Team <wineexplorer@local>
Recommends: systemd-zram-generator, console-setup, kbd, pipewire, pipewire-pulse, pipewire-alsa, wireplumber, rtkit, alsa-utils, alsa-ucm-conf, cups, cups-client, avahi-daemon, libnss-mdns, ipp-usb
Depends: wineexplorer, wexcomp, acl, logrotate, libcap2-bin, libpam0g, libpam-runtime, libsodium23, locales, lightdm, lightdm-gtk-greeter, accountsservice, xterm, xorg, xserver-xorg-video-all, xserver-xorg-input-all, x11-xserver-utils, x11-utils, xdotool, libfdisk1, libblkid1, ncurses-bin, desktop-base, python3, python3-dbus, python3-gi, vulkan-tools, winetricks, cabextract, zenity, pkexec, xvfb, xauth
Replaces: wineexplorer (<< 11.19-wineexplorer2)
Description: WineExplorer session scripts and desktop configuration
 Session scripts, Xorg configurations, LightDM greeter and systemd setup units
 for the WineExplorer Windows XP environment.
EOF

stage_license_documents "$STAGE_SESSION" wineexplorer-session
pack_deb "$STAGE_SESSION" session "$OUT_DIR/wineexplorer-session_${SESSION_VERSION}_all.deb"

# Clean up staging
rm -rf "$STAGE_WINE" "$STAGE_SESSION"
echo "Done packaging WineExplorer."
