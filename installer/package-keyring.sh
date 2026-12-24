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

# Without gpg nobody could tell a secret key from a public one here.
command -v gpg >/dev/null 2>&1 || { echo "ERROR: gpg is required" >&2; exit 1; }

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

BIN_KEYS=()
for role in main signing reserve; do
    src_var="KEY_${role^^}"
    dst="$STAGE/$role.pgp"
    if grep -a -q "BEGIN PGP PUBLIC KEY BLOCK" "${!src_var}"; then
        gpg --batch --dearmor --output "$dst" "${!src_var}"
    else
        cp -f "${!src_var}" "$dst"
    fi
    listing=$(gpg --batch --show-keys --with-colons "$dst")
    if grep -qE '^(sec|ssb):' <<< "$listing"; then
        echo "ERROR: refusing the secret key given as $role" >&2
        exit 1
    fi
    if [ "$(grep -c '^pub:' <<< "$listing")" -ne 1 ]; then
        echo "ERROR: expected exactly one public key as $role" >&2
        exit 1
    fi
    BIN_KEYS+=("$dst")
done
cat "${BIN_KEYS[@]}" > "$KEYRING"

# The fingerprints of the primary keys only: a subkey has an fpr line, too.
distinct=$(gpg --batch --show-keys --with-colons "$KEYRING" | awk -F: '$1 == "pub" { want = 1 } $1 == "fpr" && want { print $10; want = 0 }' | sort -u | wc -l)
if [ "$distinct" -ne 3 ]; then
    echo "ERROR: expected 3 different keys, found $distinct" >&2
    exit 1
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
