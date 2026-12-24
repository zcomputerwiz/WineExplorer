#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Root lab test for U1 (signed repository + isolated APT configuration).
# Creates a disposable Debian trixie chroot (mmdebstrap or debootstrap), runs a
# local python3 HTTP server on 127.0.0.1, generates throwaway GPG keys in a
# temporary directory, and tests every U1 acceptance item inside the chroot.
# Never touches the host machine's own apt or dpkg.
#
# Usage (as root on Debian trixie):
#   sudo bash scripts/lab/updates-u1.sh [--keep] [--root DIR]
#
# Requirements on the lab machine:
#   mmdebstrap (or debootstrap), python3, gnupg (gpg, gpgv), dpkg-deb, apt,
#   and network access to deb.debian.org for the initial trixie rootfs
#   (unless --root points to a directory already marked with .wex-u1-test-root).

set -uo pipefail

KEEP=0
CHROOT_DIR=""
while [ $# -gt 0 ]; do
    case "$1" in
        --keep) KEEP=1; shift ;;
        --root) CHROOT_DIR=${2:?missing dir}; shift 2 ;;
        *) echo "usage: updates-u1.sh [--keep] [--root DIR]" >&2; exit 2 ;;
    esac
done

[ "$(id -u)" -eq 0 ] || { echo "ERROR: must run as root" >&2; exit 2; }

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WEX_REPO="$REPO_ROOT/scripts/release/wex-repo.py"
PKG_KEYRING="$REPO_ROOT/installer/package-keyring.sh"
UPDATE_SRC="$REPO_ROOT/installer/update"

WORK=$(mktemp -d /var/tmp/wex-u1-work.XXXXXX)
MARKER=".wex-u1-test-root"
CREATED_CHROOT=0
HTTP_PID=""

if [ -z "$CHROOT_DIR" ]; then
    CHROOT_DIR="$WORK/rootfs"
    CREATED_CHROOT=1
else
    # Refuse to operate on any directory that does not carry our test marker.
    if [ ! -f "$CHROOT_DIR/$MARKER" ]; then
        echo "ERROR: refusing to use unmarked chroot directory: $CHROOT_DIR" >&2
        rm -rf "$WORK"
        exit 2
    fi
fi

# Never allow / or a host system directory.
CHROOT_REAL=$(realpath -m "$CHROOT_DIR")
case "$CHROOT_REAL" in
    /|/etc|/usr|/var|/home|/root)
        echo "ERROR: refusing unsafe chroot path: $CHROOT_REAL" >&2
        rm -rf "$WORK"
        exit 2
        ;;
esac

cleanup()
{
    if [ -n "$HTTP_PID" ] && kill -0 "$HTTP_PID" 2>/dev/null; then
        kill "$HTTP_PID" 2>/dev/null || true
        wait "$HTTP_PID" 2>/dev/null || true
    fi
    if [ "$KEEP" -eq 0 ]; then
        rm -rf "$WORK"
    else
        echo "INFO: kept workspace $WORK"
    fi
}
trap cleanup EXIT

for tool in python3 gpg dpkg-deb; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing required tool: $tool" >&2; exit 2; }
done

if [ "$CREATED_CHROOT" -eq 1 ]; then
    mkdir -p "$CHROOT_DIR"
    touch "$CHROOT_DIR/$MARKER"
    if command -v mmdebstrap >/dev/null 2>&1; then
        mmdebstrap --variant=apt --include=ca-certificates,gpgv,sqv,python3,coreutils trixie "$CHROOT_DIR" http://deb.debian.org/debian
    elif command -v debootstrap >/dev/null 2>&1; then
        debootstrap --variant=minbase --include=apt,ca-certificates,gpgv,python3 trixie "$CHROOT_DIR" http://deb.debian.org/debian
    else
        echo "ERROR: install mmdebstrap or debootstrap to build the trixie test root" >&2
        exit 2
    fi
fi

# Sanity check: marker must still exist and chroot must have its own apt & dpkg.
[ -f "$CHROOT_DIR/$MARKER" ] || { echo "ERROR: chroot marker missing" >&2; exit 2; }
[ -x "$CHROOT_DIR/usr/bin/apt-get" ] && [ -x "$CHROOT_DIR/usr/bin/dpkg" ] || {
    echo "ERROR: chroot lacks apt-get/dpkg" >&2; exit 2;
}

PASS_COUNT=0
FAIL_COUNT=0
pass() { PASS_COUNT=$((PASS_COUNT + 1)); echo "PASS $1"; }
fail() { FAIL_COUNT=$((FAIL_COUNT + 1)); echo "FAIL $1: $2"; }

inchroot() {
    chroot "$CHROOT_DIR" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 "$@"
}

# --- 1. Generate 4 throwaway keys (main, signing, reserve, attacker) ---
GNUPG_DIR="$WORK/gnupg"
PUB_DIR="$WORK/pubkeys"
mkdir -p "$GNUPG_DIR" "$PUB_DIR"
chmod 700 "$GNUPG_DIR"
export GNUPGHOME="$GNUPG_DIR"

gen_key() {
    local role=$1
    cat > "$WORK/key-$role.batch" <<EOF
%no-protection
Key-Type: eddsa
Key-Curve: ed25519
Name-Real: WexTest $role
Name-Email: $role@wex.invalid
Expire-Date: 30d
%commit
EOF
    gpg --batch --generate-key "$WORK/key-$role.batch" >/dev/null 2>&1
    gpg --batch --with-colons --list-secret-keys "$role@wex.invalid" | awk -F: '$1=="fpr"{print $10; exit}'
}

FPR_MAIN=$(gen_key main)
FPR_SIGN=$(gen_key signing)
FPR_RESV=$(gen_key reserve)
FPR_ATTACK=$(gen_key attacker)

gpg --batch --export "$FPR_MAIN" > "$PUB_DIR/main.pgp"
gpg --batch --export "$FPR_SIGN" > "$PUB_DIR/signing.pgp"
gpg --batch --export "$FPR_RESV" > "$PUB_DIR/reserve.pgp"

# --- 2. Build keyring package and tiny test .deb packages ---
DEBS_OUT="$WORK/debs"
mkdir -p "$DEBS_OUT"
bash "$PKG_KEYRING" "$PUB_DIR" "$DEBS_OUT" "11.19+wex20261223000001.000000000001-1" >/dev/null

# --- Test 0: the keyring package refuses a secret key without armour, and one key given three times ---
mkdir -p "$WORK/k1" "$WORK/k2" "$WORK/kout"
cp "$PUB_DIR"/*.pgp "$WORK/k1/"; gpg --batch --export-secret-keys "$FPR_RESV" > "$WORK/k1/reserve.pgp"
for role in main signing reserve; do cp "$PUB_DIR/main.pgp" "$WORK/k2/$role.pgp"; done
KEYRING_OK=1
for k in k1 k2; do bash "$PKG_KEYRING" "$WORK/$k" "$WORK/kout" "1-1" >/dev/null 2>&1 && KEYRING_OK=0; done
if [ "$KEYRING_OK" = 1 ] && [ -z "$(ls "$WORK/kout")" ] && [ -f "$DEBS_OUT/wineexplorer-archive-keyring_11.19+wex20261223000001.000000000001-1_all.deb" ]; then
    pass "keyring_refuses_secret_and_repeated_keys"
else
    fail "keyring_refuses_secret_and_repeated_keys" "a package was built, or the right one was not"
fi

make_pkg() {
    local dir="$WORK/pkg-$1-$2"
    mkdir -p "$dir/DEBIAN" "$dir/usr/share/doc/$1"
    echo "$1 $2" > "$dir/usr/share/doc/$1/version"
    cat > "$dir/DEBIAN/control" <<EOF
Package: $1
Source: ${3:-wineexplorer}
Version: $2
Architecture: ${4:-amd64}
Maintainer: Test <test@wex.invalid>
${5:-}
Description: Tiny U1 test package $1
EOF
    # Remove blank lines inside control
    sed -i '/^$/d' "$dir/DEBIAN/control"
    dpkg-deb --build --root-owner-group "$dir" "$DEBS_OUT/${1}_${2}_${4:-amd64}.deb" >/dev/null
}

V1="11.19+wex20261223000001.000000000001-1"
V2="11.19+wex20261223000002.000000000002-1"
V3="11.19+wex20261223000003.000000000003-1"
V4="11.19+wex20261223000004.000000000004-1"
V5="11.19+wex20261223000005.000000000005-1"

for v in "$V1" "$V2" "$V3" "$V4" "$V5"; do
    make_pkg wineexplorer "$v" wineexplorer amd64
    make_pkg wexcomp "$v" wineexplorer amd64
    make_pkg wineexplorer-session "$v" wineexplorer all "Depends: wineexplorer (= $v), wexcomp (= $v)"
done
make_pkg wineexplorer "99-1" foreign-wex amd64
make_pkg evil-provider "99-1" evil-provider amd64 "Provides: wineexplorer (= 99-1)"
make_pkg wex-unrelated "1.0-1" wex-unrelated all

# --- 3. Serve repositories on 127.0.0.1 ---
SRV_ROOT="$WORK/www"
MAIN_REPO="$SRV_ROOT/main"
FOREIGN_REPO="$SRV_ROOT/foreign"
mkdir -p "$MAIN_REPO" "$FOREIGN_REPO/dists/stable/main/binary-amd64" "$FOREIGN_REPO/pool"

PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$SRV_ROOT" > "$WORK/http.log" 2>&1 &
HTTP_PID=$!
sleep 0.5

# Build an unsigned foreign repo containing wineexplorer 99 and evil-provider
cp "$DEBS_OUT/wineexplorer_99-1_amd64.deb" "$DEBS_OUT/evil-provider_99-1_amd64.deb" "$FOREIGN_REPO/pool/"
python3 - "$FOREIGN_REPO" <<'PY'
import hashlib, pathlib, subprocess, sys
root = pathlib.Path(sys.argv[1])
lines = []
for deb in sorted((root / "pool").glob("*.deb")):
    ctrl = subprocess.check_output(["dpkg-deb", "-f", str(deb)], text=True).strip()
    data = deb.read_bytes()
    lines.append(f"{ctrl}\nFilename: pool/{deb.name}\nSize: {len(data)}\nSHA256: {hashlib.sha256(data).hexdigest()}\n")
pkg_text = "\n".join(lines).encode()
pkg_path = root / "dists/stable/main/binary-amd64/Packages"
pkg_path.write_bytes(pkg_text)
rel = (
    "Origin: ForeignEvil\nLabel: ForeignEvil\nSuite: stable\nCodename: stable\n"
    "Date: Wed, 23 Dec 2026 12:00:00 GMT\nArchitectures: amd64\nComponents: main\n"
    f"SHA256:\n {hashlib.sha256(pkg_text).hexdigest()} {len(pkg_text):>16d} main/binary-amd64/Packages\n"
)
(root / "dists/stable/Release").write_text(rel)
PY

# --- 4. Install WineExplorer update files and keyring into chroot ---
install -d -m 0755 \
    "$CHROOT_DIR/usr/lib/wineexplorer/update/apt.conf.d" \
    "$CHROOT_DIR/usr/lib/wineexplorer/update/preferences.d" \
    "$CHROOT_DIR/usr/lib/wineexplorer/update/trusted.gpg.d" \
    "$CHROOT_DIR/usr/lib/wineexplorer/update/auth.conf.d" \
    "$CHROOT_DIR/etc/wineexplorer/update" \
    "$CHROOT_DIR/etc/apt/preferences.d" \
    "$CHROOT_DIR/var/lib/wineexplorer/update/apt" \
    "$CHROOT_DIR/var/lib/wineexplorer/update/lists/partial" \
    "$CHROOT_DIR/var/lib/wineexplorer/update/sources.list.d" \
    "$CHROOT_DIR/var/cache/wineexplorer/update/archives/partial" \
    "$CHROOT_DIR/var/log/wineexplorer/update"
install -m 0644 "$UPDATE_SRC/apt.conf" "$CHROOT_DIR/usr/lib/wineexplorer/update/apt.conf"
install -m 0644 "$UPDATE_SRC/preferences-self" "$CHROOT_DIR/usr/lib/wineexplorer/update/preferences.d/wineexplorer"
install -m 0755 "$UPDATE_SRC/wex-update-apt" "$CHROOT_DIR/usr/lib/wineexplorer/update/wex-update-apt"
: > "$CHROOT_DIR/usr/lib/wineexplorer/update/empty.conf"
chmod 0644 "$CHROOT_DIR/usr/lib/wineexplorer/update/empty.conf"
install -m 0644 "$UPDATE_SRC/preferences-system" "$CHROOT_DIR/etc/apt/preferences.d/wineexplorer"

cat > "$CHROOT_DIR/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$PORT/main/
suite = testing
component = main
EOF
chmod 0644 "$CHROOT_DIR/etc/wineexplorer/update/source.conf"

# Install the keyring package into the chroot first (bootstrap trust).
cp "$DEBS_OUT/wineexplorer-archive-keyring_${V1}_all.deb" "$CHROOT_DIR/tmp/"
inchroot dpkg -i "/tmp/wineexplorer-archive-keyring_${V1}_all.deb" >/dev/null
rm -f "$CHROOT_DIR/tmp/wineexplorer-archive-keyring_${V1}_all.deb"

# Initialize repository with all 3 fingerprints.
python3 "$WEX_REPO" init --repo "$MAIN_REPO" --fingerprints "$FPR_MAIN,$FPR_SIGN,$FPR_RESV" >/dev/null

# an hour ago: APT refuses an index whose date is more than 10 s ahead
NOW_BASE=$(date -u -d "-1 hour" +%Y-%m-%dT%H:%M:%SZ)
ts_plus() { date -u -d "$NOW_BASE + $1 seconds" +%Y-%m-%dT%H:%M:%SZ; }

installed_ver() { inchroot dpkg-query -W -f='${Version}' "$1" 2>/dev/null || echo ""; }
all_at_ver() {
    local want=$1 p
    for p in wineexplorer wexcomp wineexplorer-session; do
        [ "$(installed_ver "$p")" = "$want" ] || return 1
    done
    return 0
}

W=/usr/lib/wineexplorer/update/wex-update-apt
# what the computer has as its index: refusing a new one must leave exactly this
lists_sum() { (cd "$CHROOT_DIR/var/lib/wineexplorer/update/lists" && find . -type f ! -name lock ! -path './partial/*' ! -path './auxfiles/*' -print0 | sort -z | xargs -0 sha256sum | sha256sum); }

# --- Test 1: first install with wex-update-apt alone ---
python3 "$WEX_REPO" add --repo "$MAIN_REPO" --suite testing --signer "$FPR_SIGN" --now "$(ts_plus 0)" \
    "$DEBS_OUT/wineexplorer_${V1}_amd64.deb" "$DEBS_OUT/wexcomp_${V1}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V1}_all.deb" >/dev/null
if inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt list | grep "$V1" >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt verify >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt install >/dev/null &&
   all_at_ver "$V1"; then
    pass "first_install"
else
    fail "first_install" "expected all three at $V1"
fi

# --- Test 2: update v1 -> v2 with wex-update-apt alone ---
python3 "$WEX_REPO" add --repo "$MAIN_REPO" --suite testing --signer "$FPR_SIGN" --now "$(ts_plus 10)" \
    "$DEBS_OUT/wineexplorer_${V2}_amd64.deb" "$DEBS_OUT/wexcomp_${V2}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V2}_all.deb" >/dev/null
# Debian's mirror does not answer meanwhile: that must not keep ours away
cp "$CHROOT_DIR/etc/apt/sources.list" "$WORK/sources.keep"
echo 'deb http://127.0.0.1:1/debian trixie main' > "$CHROOT_DIR/etc/apt/sources.list"
if inchroot $W check >/dev/null 2> "$WORK/debian.log" && grep "^WARNING: Debian's lists" "$WORK/debian.log" >/dev/null &&
   ls "$CHROOT_DIR"/var/lib/wineexplorer/update/lists/*debian*_Packages* >/dev/null 2>&1; then
    pass "debian_unreachable_ours_still_checked"
else
    fail "debian_unreachable_ours_still_checked" "$(tail -n 2 "$WORK/debian.log")"
fi
if inchroot $W download >/dev/null && inchroot $W verify >/dev/null && inchroot $W install >/dev/null && all_at_ver "$V2"; then
    pass "update_v1_to_v2"
else
    fail "update_v1_to_v2" "expected all three at $V2"
fi
cp "$WORK/sources.keep" "$CHROOT_DIR/etc/apt/sources.list"

# --- Test 3: apt-get upgrade in chroot leaves ours alone even when v3 exists ---
python3 "$WEX_REPO" add --repo "$MAIN_REPO" --suite testing --signer "$FPR_SIGN" --now "$(ts_plus 20)" \
    "$DEBS_OUT/wineexplorer_${V3}_amd64.deb" "$DEBS_OUT/wexcomp_${V3}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V3}_all.deb" >/dev/null
inchroot apt-get -qq upgrade -y >/dev/null 2>&1 || true
if all_at_ver "$V2"; then
    pass "system_apt_upgrade_leaves_ours_alone"
else
    fail "system_apt_upgrade_leaves_ours_alone" "version moved from $V2"
fi

# --- Test 3b: a Debian package that is behind is not ours to update ---
make_pkg hello "0.1-1" hello amd64
cp "$DEBS_OUT/hello_0.1-1_amd64.deb" "$CHROOT_DIR/tmp/"
inchroot dpkg -i /tmp/hello_0.1-1_amd64.deb >/dev/null
inchroot $W check >/dev/null
offered=$(inchroot $W list)
if grep -q "$V3" <<< "$offered" && ! grep -q '"hello"' <<< "$offered"; then
    pass "debian_packages_not_offered"
else
    fail "debian_packages_not_offered" "$(tr -d '\n' <<< "$offered" | cut -c1-300)"
fi

# --- Test 3c: our own server does not answer ---
LISTS_BEFORE=$(lists_sum)
cp "$CHROOT_DIR/etc/wineexplorer/update/source.conf" "$WORK/source.keep"
kill "$HTTP_PID"; wait "$HTTP_PID" 2>/dev/null
if ! inchroot $W check >/dev/null 2>&1 && [ "$(lists_sum)" = "$LISTS_BEFORE" ] && inchroot $W list | grep '"state": "due"' >/dev/null; then
    pass "ours_unreachable_lists_stay"
else
    fail "ours_unreachable_lists_stay" "check succeeded or the lists changed"
fi
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$SRV_ROOT" >> "$WORK/http.log" 2>&1 &
HTTP_PID=$!
sleep 0.5

# --- Test 4: changed .deb on the server ---
BACKUP_DEB="$WORK/orig_v3.deb"
POOL_V3="$MAIN_REPO/pool/main/w/wineexplorer/wineexplorer_${V3}_amd64.deb"
cp "$POOL_V3" "$BACKUP_DEB"
python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]); b=bytearray(p.read_bytes()); b[-1]^=1; p.write_bytes(b)' "$POOL_V3"
inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null
if ! inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null 2>&1 && all_at_ver "$V2"; then
    pass "changed_deb_on_server_refused"
else
    fail "changed_deb_on_server_refused" "tampered server deb was not refused"
fi
cp "$BACKUP_DEB" "$POOL_V3"

# --- Test 5: changed .deb in our archives (same size) ---
rm -f "$CHROOT_DIR/var/cache/wineexplorer/update/archives/"*.deb
inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null
ARCH_DEB="$CHROOT_DIR/var/cache/wineexplorer/update/archives/wineexplorer_${V3}_amd64.deb"
python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]); b=bytearray(p.read_bytes()); b[-1]^=1; p.write_bytes(b)' "$ARCH_DEB"
if ! inchroot /usr/lib/wineexplorer/update/wex-update-apt verify >/dev/null 2>&1 &&
   ! inchroot /usr/lib/wineexplorer/update/wex-update-apt install >/dev/null 2>&1 &&
   all_at_ver "$V2"; then
    pass "changed_deb_in_archives_refused"
else
    fail "changed_deb_in_archives_refused" "tampered cached deb was accepted"
fi
cp "$DEBS_OUT/wineexplorer_${V1}_amd64.deb" "$CHROOT_DIR/var/cache/wineexplorer/update/archives/"
echo half > "$CHROOT_DIR/var/cache/wineexplorer/update/archives/partial/wexcomp_${V3}_amd64.deb"
if inchroot $W download >/dev/null && inchroot $W verify >/dev/null &&
   [ ! -e "$CHROOT_DIR/var/cache/wineexplorer/update/archives/wineexplorer_${V1}_amd64.deb" ]; then
    pass "leftovers_do_not_block_the_next_download"
else
    fail "leftovers_do_not_block_the_next_download" "$(inchroot $W verify 2>&1 | tail -n 1)"
fi

# --- Test 6: changed Packages on the server (including by-hash copies) ---
PKG_IDX="$MAIN_REPO/dists/testing/main/binary-amd64/Packages"
PKG_XZ="$MAIN_REPO/dists/testing/main/binary-amd64/Packages.xz"
BYHASH_DIR="$MAIN_REPO/dists/testing/main/binary-amd64/by-hash/SHA256"
cp "$PKG_IDX" "$WORK/orig.Packages"
cp "$PKG_XZ" "$WORK/orig.Packages.xz"
cp -a "$BYHASH_DIR" "$WORK/orig.by-hash"
printf '\n# tampered\n' >> "$PKG_IDX"
python3 - "$PKG_XZ" "$PKG_IDX" "$BYHASH_DIR" <<'PY'
import lzma, pathlib, sys
xz_path = pathlib.Path(sys.argv[1])
idx_bytes = pathlib.Path(sys.argv[2]).read_bytes()
xz_bytes = lzma.compress(idx_bytes)
xz_path.write_bytes(xz_bytes)
by_hash = pathlib.Path(sys.argv[3])
for entry in sorted(by_hash.iterdir()):
    if entry.is_file():
        entry.write_bytes(idx_bytes if len(entry.read_bytes()) != len(xz_bytes) else xz_bytes)
PY
# a computer that has this InRelease already does not ask for the lists again: take them away first
LISTS="$CHROOT_DIR/var/lib/wineexplorer/update/lists"
cp -a "$LISTS" "$WORK/lists.keep"; rm -f "$LISTS"/*_dists_*
if ! inchroot $W check >/dev/null 2>&1 && all_at_ver "$V2" && ! ls "$LISTS"/*_Packages* >/dev/null 2>&1; then
    pass "changed_packages_refused"
else
    fail "changed_packages_refused" "tampered Packages was accepted"
fi
rm -rf "$LISTS"; cp -a "$WORK/lists.keep" "$LISTS"
cp "$WORK/orig.Packages" "$PKG_IDX"
cp "$WORK/orig.Packages.xz" "$PKG_XZ"
rm -rf "$BYHASH_DIR"
cp -a "$WORK/orig.by-hash" "$BYHASH_DIR"
rm -rf "$WORK/orig.by-hash"

# --- Test 7: changed InRelease ---
INREL="$MAIN_REPO/dists/testing/InRelease"
cp "$INREL" "$WORK/orig.InRelease"
LISTS_BEFORE=$(lists_sum)
sed -i 's/^Label: WineExplorer$/Label: WineExplorex/' "$INREL"
cmp -s "$INREL" "$WORK/orig.InRelease" && fail "changed_inrelease_setup" "nothing was changed"
if ! inchroot $W check >/dev/null 2>&1 && all_at_ver "$V2" && [ "$(lists_sum)" = "$LISTS_BEFORE" ]; then
    pass "changed_inrelease_refused"
else
    fail "changed_inrelease_refused" "tampered InRelease was accepted"
fi
cp "$WORK/orig.InRelease" "$INREL"

# --- Test 8: unsigned index ---
sed -n '/^Origin:/,/^-----BEGIN PGP SIGNATURE/p' "$WORK/orig.InRelease" | grep -v '^-----' > "$MAIN_REPO/dists/testing/Release"
rm -f "$INREL"
if ! inchroot $W check >/dev/null 2>&1 && all_at_ver "$V2" && [ "$(lists_sum)" = "$LISTS_BEFORE" ]; then
    pass "unsigned_index_refused"
else
    fail "unsigned_index_refused" "unsigned index was accepted"
fi
rm -f "$MAIN_REPO/dists/testing/Release"
cp "$WORK/orig.InRelease" "$INREL"

# --- Test 9: index signed by attacker key ---
python3 - "$INREL" "$FPR_ATTACK" <<'PY'
import pathlib, subprocess, sys
lines = pathlib.Path(sys.argv[1]).read_text().splitlines()
start = next(i for i, ln in enumerate(lines) if ln.startswith("Origin:"))
end = next(i for i, ln in enumerate(lines) if ln.startswith("-----BEGIN PGP SIGNATURE-----"))
nl = chr(10)
body = (nl.join(lines[start:end]) + nl).encode()
sig = subprocess.check_output(
    ["gpg", "--batch", "--yes", "--armor", "--digest-algo", "SHA256",
     "--local-user", sys.argv[2], "--clearsign", "--output", "-", "-"],
    input=body,
)
pathlib.Path(sys.argv[1]).write_bytes(sig)
PY
if ! inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null 2>&1 && all_at_ver "$V2"; then
    pass "wrong_key_refused"
else
    fail "wrong_key_refused" "attacker-signed index was accepted"
fi
cp "$WORK/orig.InRelease" "$INREL"

# --- Test 10: older valid index (replay rollback) ---
python3 - "$INREL" "$FPR_SIGN" <<'PY'
import datetime, email.utils, pathlib, subprocess, sys
lines = pathlib.Path(sys.argv[1]).read_text().splitlines()
start = next(i for i, ln in enumerate(lines) if ln.startswith("Origin:"))
end = next(i for i, ln in enumerate(lines) if ln.startswith("-----BEGIN PGP SIGNATURE-----"))
old_dt = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(hours=2)
new_vu = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(days=10)
out = []
for ln in lines[start:end]:
    if ln.startswith("Date: "):
        out.append("Date: " + email.utils.format_datetime(old_dt, usegmt=True))
    elif ln.startswith("Valid-Until: "):
        out.append("Valid-Until: " + email.utils.format_datetime(new_vu, usegmt=True))
    else:
        out.append(ln)
nl = chr(10)
sig = subprocess.check_output(
    ["gpg", "--batch", "--yes", "--armor", "--digest-algo", "SHA256",
     "--local-user", sys.argv[2], "--clearsign", "--output", "-", "-"],
    input=(nl.join(out) + nl).encode(),
)
pathlib.Path(sys.argv[1]).write_bytes(sig)
PY
inchroot $W check > "$WORK/older.log" 2>&1; echo "INFO older index: exit $?, $(tail -n 1 "$WORK/older.log" | cut -c1-160)"
if all_at_ver "$V2" && [ "$(lists_sum)" = "$LISTS_BEFORE" ]; then
    pass "older_index_refused"
else
    fail "older_index_refused" "older Date InRelease was accepted"
fi
cp "$WORK/orig.InRelease" "$INREL"

# --- Test 11: expired index ---
python3 - "$INREL" "$FPR_SIGN" <<'PY'
import datetime, email.utils, pathlib, subprocess, sys
lines = pathlib.Path(sys.argv[1]).read_text().splitlines()
start = next(i for i, ln in enumerate(lines) if ln.startswith("Origin:"))
end = next(i for i, ln in enumerate(lines) if ln.startswith("-----BEGIN PGP SIGNATURE-----"))
new_dt = datetime.datetime.now(datetime.timezone.utc)
old_vu = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=1)
out = []
for ln in lines[start:end]:
    if ln.startswith("Date: "):
        out.append("Date: " + email.utils.format_datetime(new_dt, usegmt=True))
    elif ln.startswith("Valid-Until: "):
        out.append("Valid-Until: " + email.utils.format_datetime(old_vu, usegmt=True))
    else:
        out.append(ln)
nl = chr(10)
sig = subprocess.check_output(
    ["gpg", "--batch", "--yes", "--armor", "--digest-algo", "SHA256",
     "--local-user", sys.argv[2], "--clearsign", "--output", "-", "-"],
    input=(nl.join(out) + nl).encode(),
)
pathlib.Path(sys.argv[1]).write_bytes(sig)
PY
if ! inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null 2>&1 && all_at_ver "$V2"; then
    pass "expired_index_refused"
else
    fail "expired_index_refused" "expired Valid-Until InRelease was accepted"
fi
cp "$WORK/orig.InRelease" "$INREL"

# --- Test 12 & 13: foreign source with wineexplorer 99 and Provides: wineexplorer ---
cat > "$CHROOT_DIR/etc/apt/sources.list.d/foreign-test.list" <<EOF
deb [trusted=yes] http://127.0.0.1:$PORT/foreign/ stable main
EOF
inchroot apt-get -qq update >/dev/null 2>&1 || true
if ! inchroot /usr/lib/wineexplorer/update/wex-update-apt list 2>/dev/null | grep "99-1" >/dev/null &&
   ! inchroot apt-get -s upgrade 2>/dev/null | grep "99-1" >/dev/null &&
   ! inchroot apt-get -s install wineexplorer 2>/dev/null | grep "99-1" >/dev/null &&
   all_at_ver "$V2"; then
    pass "foreign_source_wineexplorer_99_refused"
else
    fail "foreign_source_wineexplorer_99_refused" "foreign wineexplorer 99 was offered or taken"
fi
if inchroot apt-cache policy evil-provider 2>/dev/null | grep "99-1" >/dev/null &&
   ! inchroot apt-get -s install evil-provider 2>/dev/null | grep "Remv wineexplorer" >/dev/null &&
   all_at_ver "$V2"; then
    pass "foreign_provider_does_not_replace_ours"
else
    fail "foreign_provider_does_not_replace_ours" "evil-provider disturbed wineexplorer"
fi
rm -f "$CHROOT_DIR/etc/apt/sources.list.d/foreign-test.list"

# --- Test 14, 15, 16: hostile /etc/apt/apt.conf.d files have no effect on us ---
cat > "$CHROOT_DIR/etc/apt/apt.conf.d/99hostile-u1" <<'EOF'
APT::Get::AllowUnauthenticated "true";
Acquire::AllowInsecureRepositories "true";
Acquire::AllowDowngradeToInsecureRepositories "true";
DPkg::Pre-Invoke { "/bin/touch /tmp/u1-hook-ran"; };
Dir::State::lists "/tmp/u1-wrong-lists";
EOF
rm -f "$CHROOT_DIR/tmp/u1-hook-ran"
rm -rf "$CHROOT_DIR/tmp/u1-wrong-lists"
if inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt install >/dev/null &&
   [ ! -e "$CHROOT_DIR/tmp/u1-hook-ran" ] &&
   [ ! -e "$CHROOT_DIR/tmp/u1-wrong-lists" ] &&
   all_at_ver "$V3"; then
    pass "hostile_etc_apt_conf_d_ignored"
else
    fail "hostile_etc_apt_conf_d_ignored" "hostile apt.conf.d affected wex-update-apt"
fi
rm -f "$CHROOT_DIR/etc/apt/apt.conf.d/99hostile-u1"

# --- Test 17: system apt-get install SOMETHING, -f install, autoremove ---
cp "$DEBS_OUT/wex-unrelated_1.0-1_all.deb" "$CHROOT_DIR/tmp/"
if inchroot apt-get install -y /tmp/wex-unrelated_1.0-1_all.deb >/dev/null &&
   inchroot apt-get -f install -y >/dev/null &&
   inchroot apt-get autoremove -y >/dev/null &&
   [ "$(installed_ver wex-unrelated)" = "1.0-1" ] &&
   all_at_ver "$V3"; then
    pass "system_apt_install_fix_autoremove_ok"
else
    fail "system_apt_install_fix_autoremove_ok" "system apt operations failed or removed ours"
fi
rm -f "$CHROOT_DIR/tmp/wex-unrelated_1.0-1_all.deb"

# --- Test 18 & 19: rotation to reserve key, then main key ---
python3 "$WEX_REPO" add --repo "$MAIN_REPO" --suite testing --signer "$FPR_RESV" --now "$(ts_plus 40)" \
    "$DEBS_OUT/wineexplorer_${V4}_amd64.deb" "$DEBS_OUT/wexcomp_${V4}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V4}_all.deb" >/dev/null
if inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null &&
   inchroot /usr/lib/wineexplorer/update/wex-update-apt install >/dev/null &&
   all_at_ver "$V4"; then
    pass "key_rotation_to_reserve"
else
    fail "key_rotation_to_reserve" "reserve key update failed"
fi

python3 "$WEX_REPO" add --repo "$MAIN_REPO" --suite testing --signer "$FPR_MAIN" --now "$(ts_plus 50)" \
    "$DEBS_OUT/wineexplorer_${V5}_amd64.deb" "$DEBS_OUT/wexcomp_${V5}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V5}_all.deb" >/dev/null
python3 "$WEX_REPO" schedule --repo "$MAIN_REPO" --suite testing --source wineexplorer --version "$V5" --start "$(ts_plus 60)" >/dev/null
python3 "$WEX_REPO" resign --repo "$MAIN_REPO" --suite testing --signer "$FPR_MAIN" --now "$(ts_plus 60)" >/dev/null
if inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null; then
    pass "key_rotation_to_main"
else
    fail "key_rotation_to_main" "main key check failed"
fi

# --- Test 20: phasing. APT takes every phased update in a chroot, so this runs as a system of its own:
# own PID 1, and the test root really is the root.
as_system() {
    unshare --mount --pid --fork bash -c 'mount --make-rprivate / && mount --bind "$1" "$1" && cd "$1" && mkdir -p .old &&
        pivot_root . .old && exec chroot . /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /bin/bash -c "mount -t proc proc /proc && umount -l /.old && exec bash /tmp/phasing.sh"' as_system "$CHROOT_REAL"
}
cat > "$CHROOT_DIR/tmp/phasing.sh" <<'EOF'
# prints how many of 60 computers are offered all three packages, none, and only a part; then what our program says for
# one that is due and one that is not
id=$(cat /etc/machine-id 2>/dev/null); all=0; none=0; part=0; due=""; later=""
for i in $(seq 1 60); do
    printf 'computer %s' "$i" | md5sum | cut -c1-32 > /etc/machine-id; this=$(cat /etc/machine-id)
    n=$(APT_CONFIG=/usr/lib/wineexplorer/update/apt.conf apt-get -s upgrade --with-new-pkgs 2>/dev/null | grep -cE '^Inst (wineexplorer|wexcomp|wineexplorer-session) ')
    case $n in 3) all=$((all + 1)); due=$this;; 0) none=$((none + 1)); later=$this;; *) part=$((part + 1));; esac
done
ours() { [ -n "$1" ] || { echo -; return; }; echo "$1" > /etc/machine-id; /usr/lib/wineexplorer/update/wex-update-apt list | grep -c '"package"'; }
echo "$all $none $part $(ours "$due") $(ours "$later") $(/usr/lib/wineexplorer/update/wex-update-apt list | sed -n 's/.*"state": "\(.*\)".*/\1/p')"
if [ -n "$id" ]; then echo "$id" > /etc/machine-id; else rm -f /etc/machine-id; fi
EOF
read -r all none part due later state <<< "$(as_system)"
if [ "${all:-0}" -ge 1 ] && [ "$all" -le 10 ] && [ "$none" -ge 50 ] && [ "$part" = 0 ] && [ "$due" = 3 ] && [ "$later" = 0 ] && [ "$state" = later ]; then
    pass "phasing_5_percent ($all of 60 due, always all three packages)"
else
    fail "phasing_5_percent" "due '$all', not '$none', part '$part', our program: due '$due', not due '$later' ($state)"
fi
python3 "$WEX_REPO" stop --repo "$MAIN_REPO" --suite testing --source wineexplorer --version "$V5" --signer "$FPR_MAIN" --now "$(ts_plus 70)" >/dev/null
inchroot $W check >/dev/null
read -r all none part due later state <<< "$(as_system)"
if [ "$all" = 0 ] && [ "$none" = 60 ] && [ "$part" = 0 ]; then
    pass "stopped_release_goes_to_nobody"
else
    fail "stopped_release_goes_to_nobody" "due '$all', not '$none', part '$part'"
fi

# --- Test 21: resign refuses changes beyond Phased-Update-Percentage ---
cp "$MAIN_REPO/dists/testing/main/binary-amd64/Packages" "$WORK/orig-v5.Packages"
sed -i 's/^Description: Tiny U1 test package wineexplorer$/Description: Tampered/' "$MAIN_REPO/dists/testing/main/binary-amd64/Packages"
if ! python3 "$WEX_REPO" resign --repo "$MAIN_REPO" --suite testing --signer "$FPR_SIGN" --now "$(ts_plus 120)" >/dev/null 2>&1; then
    pass "resign_refuses_non_percentage_change"
else
    fail "resign_refuses_non_percentage_change" "resign accepted non-percentage modification"
fi
cp "$WORK/orig-v5.Packages" "$MAIN_REPO/dists/testing/main/binary-amd64/Packages"

# --- Test 22: missing one package in update installs nothing ---
V6="11.19+wex20261223000006.000000000006-1"
make_pkg wineexplorer "$V6" wineexplorer amd64
make_pkg wineexplorer-session "$V6" wineexplorer all "Depends: wineexplorer (= $V6), wexcomp (= $V6)"
BROKEN_REPO="$SRV_ROOT/broken"
mkdir -p "$BROKEN_REPO/dists/testing/main/binary-amd64/by-hash/SHA256" "$BROKEN_REPO/pool"
cp "$DEBS_OUT/wineexplorer_${V6}_amd64.deb" "$DEBS_OUT/wineexplorer-session_${V6}_all.deb" "$BROKEN_REPO/pool/"
python3 - "$BROKEN_REPO" "$FPR_SIGN" "$FPR_MAIN,$FPR_RESV" <<'PY'
import datetime, email.utils, hashlib, lzma, pathlib, subprocess, sys
root = pathlib.Path(sys.argv[1])
fpr = sys.argv[2]
others = sys.argv[3].split(",")
nl = chr(10)
stanzas = []
for deb in sorted((root / "pool").glob("*.deb")):
    ctrl = subprocess.check_output(["dpkg-deb", "-f", str(deb)], text=True).strip()
    data = deb.read_bytes()
    stanzas.append(f"{ctrl}{nl}Filename: pool/{deb.name}{nl}Size: {len(data)}{nl}SHA256: {hashlib.sha256(data).hexdigest()}{nl}")
pkg_bytes = nl.join(stanzas).encode()
xz_bytes = lzma.compress(pkg_bytes, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64)
bin_dir = root / "dists/testing/main/binary-amd64"
(bin_dir / "Packages").write_bytes(pkg_bytes)
(bin_dir / "Packages.xz").write_bytes(xz_bytes)
(bin_dir / "by-hash/SHA256" / hashlib.sha256(pkg_bytes).hexdigest()).write_bytes(pkg_bytes)
(bin_dir / "by-hash/SHA256" / hashlib.sha256(xz_bytes).hexdigest()).write_bytes(xz_bytes)
now = datetime.datetime.now(datetime.timezone.utc)
vu = now + datetime.timedelta(days=14)
signed_by = ", ".join([others[0], fpr, others[1]])
rel_lines = [
    "Origin: WineExplorer",
    "Label: WineExplorer",
    "Suite: testing",
    "Codename: testing",
    f"Date: {email.utils.format_datetime(now, usegmt=True)}",
    f"Valid-Until: {email.utils.format_datetime(vu, usegmt=True)}",
    "Architectures: amd64",
    "Components: main",
    "Acquire-By-Hash: yes",
    f"Signed-By: {signed_by}",
    "SHA256:",
    f" {hashlib.sha256(pkg_bytes).hexdigest()} {len(pkg_bytes):>16d} main/binary-amd64/Packages",
    f" {hashlib.sha256(xz_bytes).hexdigest()} {len(xz_bytes):>16d} main/binary-amd64/Packages.xz",
]
sig = subprocess.check_output(
    ["gpg", "--batch", "--yes", "--armor", "--digest-algo", "SHA256",
     "--local-user", fpr, "--clearsign", "--output", "-", "-"],
    input=(nl.join(rel_lines) + nl).encode(),
)
(root / "dists/testing/InRelease").write_bytes(sig)
PY
cat > "$CHROOT_DIR/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$PORT/broken/
suite = testing
component = main
EOF
inchroot /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null 2>&1 || true
inchroot /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null 2>&1 || true
inchroot /usr/lib/wineexplorer/update/wex-update-apt install >/dev/null 2>&1 || true
HELD=$(inchroot $W list)
if grep '"state": "held-back"' <<< "$HELD" >/dev/null && grep "wexcomp (= $V6)" <<< "$HELD" >/dev/null; then
    pass "held_back_is_said_with_the_reason"
else
    fail "held_back_is_said_with_the_reason" "$(tr -d '\n' <<< "$HELD" | cut -c1-400)"
fi
if all_at_ver "$V4"; then
    pass "missing_package_installs_nothing"
else
    fail "missing_package_installs_nothing" "partial release moved installed versions"
fi

echo "SUMMARY: $PASS_COUNT passed, $FAIL_COUNT failed"
[ "$FAIL_COUNT" -eq 0 ]
