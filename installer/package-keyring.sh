#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Build the wineexplorer-archive-keyring .deb from a directory holding the three
# public keys: main, signing, and reserve (.pgp, .gpg, or ASCII-armored .asc).
# This repository holds no key material, not even test keys.
set -euo pipefail

usage()
{
    echo "usage: package-keyring.sh KEY_DIR [OUT_DIR] [VERSION]" >&2
    exit 2
}

[ $# -ge 1 ] && [ $# -le 3 ] || usage
KEY_DIR=$1
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT_DIR=$(cd "$SCRIPT_DIR/.." && pwd)
OUT_DIR=${2:-"$ROOT_DIR/installer/live-build/config/packages.chroot"}
VERSION=${3:-}

[ -d "$KEY_DIR" ] || { echo "ERROR: KEY_DIR does not exist: $KEY_DIR" >&2; exit 1; }

if [ -z "$VERSION" ]; then
    # shellcheck source=package-version.sh
    . "$SCRIPT_DIR/package-version.sh"
    wex_compute_package_version "$ROOT_DIR"
    VERSION="$WEX_PACKAGE_VERSION"
fi
if [[ ! "$VERSION" =~ ^[A-Za-z0-9][A-Za-z0-9.+:~-]*$ ]]; then
    echo "ERROR: Invalid version: $VERSION" >&2
    exit 1
fi

find_key()
{
    local role=$1 found="" ext
    for ext in pgp gpg asc; do
        if [ -f "$KEY_DIR/$role.$ext" ]; then
            if [ -n "$found" ]; then
                echo "ERROR: multiple files found for key role '$role' in $KEY_DIR" >&2
                exit 1
            fi
            found="$KEY_DIR/$role.$ext"
        fi
    done
    if [ -z "$found" ]; then
        echo "ERROR: missing public key for role '$role' (expected $role.{pgp,gpg,asc}) in $KEY_DIR" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

KEY_MAIN=$(find_key main)
KEY_SIGNING=$(find_key signing)
KEY_RESERVE=$(find_key reserve)

STAGE=$(mktemp -d "${TMPDIR:-/tmp}/wexkeyring.XXXXXXXX")
trap 'rm -rf -- "$STAGE"' EXIT
PKG_DIR="$STAGE/pkg"
KEYRING="$PKG_DIR/usr/share/keyrings/wineexplorer-archive-keyring.pgp"
mkdir -p "$PKG_DIR/DEBIAN" "$PKG_DIR/usr/share/keyrings" "$PKG_DIR/usr/share/doc/wineexplorer-archive-keyring" "$OUT_DIR"

# Refuse any input that contains private key material before assembling the keyring.
for k in "$KEY_MAIN" "$KEY_SIGNING" "$KEY_RESERVE"; do
    if grep -a -q "PRIVATE KEY" "$k"; then
        echo "ERROR: refusing secret key material in $k" >&2
        exit 1
    fi
done

dearmor_into()
{
    local src=$1 dst=$2
    if grep -a -q "BEGIN PGP PUBLIC KEY BLOCK" "$src"; then
        if command -v gpg >/dev/null 2>&1; then
            gpg --dearmor --output "$dst" "$src"
        else
            echo "ERROR: gpg is required to dearmor $src" >&2
            exit 1
        fi
    else
        cp -f "$src" "$dst"
    fi
}

BIN_KEYS=()
for role in main signing reserve; do
    src_var="KEY_${role^^}"
    dst="$STAGE/$role.pgp"
    dearmor_into "${!src_var}" "$dst"
    BIN_KEYS+=("$dst")
done

if command -v gpg >/dev/null 2>&1; then
    for dst in "${BIN_KEYS[@]}"; do
        if gpg --show-keys --with-colons "$dst" 2>/dev/null | grep -q '^sec:'; then
            echo "ERROR: refusing secret key packet in $dst" >&2
            exit 1
        fi
    done
    cat "${BIN_KEYS[@]}" > "$KEYRING"
    fpr_count=$(gpg --show-keys --with-colons "$KEYRING" 2>/dev/null | awk -F: '$1 == "pub" { c++ } END { print c+0 }')
    if [ "$fpr_count" -ne 3 ]; then
        echo "ERROR: expected exactly 3 public keys in keyring, found $fpr_count" >&2
        exit 1
    fi
    unique_count=$(gpg --show-keys --with-colons "$KEYRING" 2>/dev/null | awk -F: '$1 == "fpr" { print $10 }' | sort -u | wc -l)
    if [ "$unique_count" -lt 3 ]; then
        echo "ERROR: expected 3 distinct key fingerprints, found $unique_count" >&2
        exit 1
    fi
else
    cat "${BIN_KEYS[@]}" > "$KEYRING"
fi

chmod 644 "$KEYRING"
install -m644 "$ROOT_DIR/LICENSE.md" "$PKG_DIR/usr/share/doc/wineexplorer-archive-keyring/copyright"

cat > "$PKG_DIR/DEBIAN/control" <<EOF
Package: wineexplorer-archive-keyring
Source: wineexplorer-archive-keyring
Version: $VERSION
Section: misc
Priority: optional
Architecture: all
Maintainer: WineExplorer Team <wineexplorer@local>
Description: OpenPGP archive keys for the WineExplorer repository
 Contains the three public OpenPGP keys (main, signing, and reserve) used to
 verify InRelease files fetched by /usr/lib/wineexplorer/update/wex-update-apt.
EOF

OUT_DEB="$OUT_DIR/wineexplorer-archive-keyring_${VERSION}_all.deb"
dpkg-deb --build --root-owner-group "$PKG_DIR" "$OUT_DEB"
echo "Built $OUT_DEB"
