#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Real booted end-to-end lab test for Stage U2 (docs/UPDATES_DESIGN.md sections 5, 8, 9).
# Uses a disposable Debian trixie rootfs built once under /root/u2/base-rootfs (or --root DIR),
# copies a clean clone for EVERY case, signs tiny WineExplorer packages with throwaway GPG keys
# via scripts/release/wex-repo.py, and boots each container with systemd-nspawn --boot
# (--register=no --keep-unit --private-network --console=pipe).
#
# Requirements on the host (Debian trixie, WSL2 with cgroups v2):
#   mmdebstrap (or debootstrap), systemd-container (systemd-nspawn), gpg, gpgv, sqv,
#   dpkg-deb, gcc, python3, libsystemd-dev. Never touches the host's apt/dpkg/systemd/polkit.
#
# Usage (as root):
#   sudo bash scripts/lab/updates-u2.sh [--keep] [--base DIR] [--only CASE1,CASE2,...]

set -euo pipefail

KEEP=0
BASE_DIR="/root/u2/base-rootfs"
ONLY=""
while [ $# -gt 0 ]; do
    case "$1" in
        --keep) KEEP=1; shift ;;
        --base) BASE_DIR=${2:?missing dir}; shift 2 ;;
        --only) ONLY=${2:?missing list}; shift 2 ;;
        *) echo "usage: updates-u2.sh [--keep] [--base DIR] [--only CASE,...]" >&2; exit 2 ;;
    esac
done

[ "$(id -u)" -eq 0 ] || { echo "ERROR: must run as root" >&2; exit 2; }
for tool in python3 gpg gpgv dpkg-deb gcc systemd-nspawn; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing required tool: $tool" >&2; exit 2; }
done

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WEX_REPO="$REPO_ROOT/scripts/release/wex-repo.py"
PKG_KEYRING="$REPO_ROOT/installer/package-keyring.sh"
WORK=$(mktemp -d "${TMPDIR:-/root/u2}/wex-u2-run.XXXXXX")
MARKER=".wex-u2-test-root"
RESULTS="$WORK/results.txt"
: > "$RESULTS"

cleanup() {
    command -v gpgconf >/dev/null 2>&1 && gpgconf --homedir "$WORK/gnupg" --kill gpg-agent >/dev/null 2>&1 || true
    for mp in /run/systemd/nspawn/unix-export/wexu2-*; do
        [ -e "$mp" ] && umount -l "$mp" 2>/dev/null || true
    done
    if [ "$KEEP" -eq 0 ]; then
        rm -rf "$WORK"
    else
        echo "INFO: kept workspace $WORK"
    fi
}
trap cleanup EXIT

# 1. Build clean base rootfs once if missing
if [ ! -f "$BASE_DIR/$MARKER" ]; then
    mkdir -p "$BASE_DIR"
    if command -v mmdebstrap >/dev/null 2>&1; then
        flock -s /mnt/wsl/wex-timing.lock nice -n 19 mmdebstrap --variant=apt \
            --include=systemd,systemd-sysv,dbus,ca-certificates,gpgv,sqv,python3,python3-dbus,python3-gi,coreutils,procps,util-linux,libsystemd0 \
            trixie "$BASE_DIR" http://deb.debian.org/debian
    elif command -v debootstrap >/dev/null 2>&1; then
        flock -s /mnt/wsl/wex-timing.lock nice -n 19 debootstrap --variant=minbase \
            --include=systemd,systemd-sysv,dbus,apt,ca-certificates,gpgv,python3,python3-dbus,python3-gi,procps,util-linux \
            trixie "$BASE_DIR" http://deb.debian.org/debian
    else
        echo "ERROR: install mmdebstrap or debootstrap" >&2
        exit 2
    fi
    touch "$BASE_DIR/$MARKER"
fi

# 2. Build shipped wex-updated binary once
mkdir -p "$WORK/bin" "$WORK/gnupg" "$WORK/pubkeys" "$WORK/debs" "$WORK/www/main"
chmod 700 "$WORK/gnupg"
export GNUPGHOME="$WORK/gnupg"
flock -s /mnt/wsl/wex-timing.lock nice -n 19 gcc -O2 -Wall -Wextra -Werror \
    "$REPO_ROOT/tools/wex-updated/wex-updated.c" -o "$WORK/bin/wex-updated" -lsystemd

# 3. Generate throwaway keys (main, signing, reserve, attacker)
gen_key() {
    local role=$1
    cat > "$WORK/key-$role.batch" <<EOF
%no-protection
Key-Type: eddsa
Key-Curve: ed25519
Name-Real: WexU2 $role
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
gpg --batch --export "$FPR_MAIN" > "$WORK/pubkeys/main.pgp"
gpg --batch --export "$FPR_SIGN" > "$WORK/pubkeys/signing.pgp"
gpg --batch --export "$FPR_RESV" > "$WORK/pubkeys/reserve.pgp"

V1="11.19+wex20261225000001-1"
V2="11.19+wex20261225000002-1"
V3="11.19+wex20261225000003-1"

bash "$PKG_KEYRING" "$WORK/pubkeys" "$WORK/debs" "$V1" >/dev/null

# Build tiny packages matching real postinst offline-boot mark behavior
make_pkg() {
    local pkg="$1" ver="$2" arch="$3" deps="${4:-}" extra_mode="${5:-normal}"
    local dir="$WORK/pkg-${pkg}-${ver}-${extra_mode}"
    rm -rf "$dir"
    mkdir -p "$dir/DEBIAN" "$dir/usr/share/doc/$pkg"
    echo "$pkg $ver" > "$dir/usr/share/doc/$pkg/version"
    cat > "$dir/DEBIAN/control" <<EOF
Package: $pkg
Source: wineexplorer
Version: $ver
Architecture: $arch
Maintainer: Test <test@wex.invalid>
EOF
    [ -n "$deps" ] && echo "Depends: $deps" >> "$dir/DEBIAN/control"
    echo "Description: Tiny U2 test package $pkg ($extra_mode)" >> "$dir/DEBIAN/control"

    if [ "$extra_mode" = "slow_unpack" ] && [ "$pkg" = "wineexplorer" ]; then
        cat > "$dir/DEBIAN/preinst" <<'EOF'
#!/bin/sh
echo "UNPACKING_WINEEXPLORER" > /var/log/wex-u2-stage
sleep 4
exit 0
EOF
        chmod 755 "$dir/DEBIAN/preinst"
    fi

    cat > "$dir/DEBIAN/postinst" <<EOF
#!/bin/sh
set -e
if [ "\$1" = "configure" ]; then
    if [ "$extra_mode" = "fail_postinst" ] && [ "$pkg" = "wineexplorer-session" ]; then
        echo "FAILING_POSTINST" > /var/log/wex-u2-stage
        exit 1
    fi
    if [ "$extra_mode" = "slow_between" ] && [ "$pkg" = "wineexplorer" ]; then
        echo "BETWEEN_PKGS" > /var/log/wex-u2-stage
        sleep 4
    fi
    if [ "$extra_mode" = "slow_postinst" ] && [ "$pkg" = "wineexplorer-session" ]; then
        echo "IN_SESSION_POSTINST" > /var/log/wex-u2-stage
        sleep 4
    fi
    if [ -d /var/lib/wineexplorer/machine/drive_c/windows/system32 ] && [ -x /usr/local/bin/wex-setup-machine.sh ]; then
        if [ -e /run/wineexplorer-update-offline ]; then
            mkdir -p /var/lib/wineexplorer/update
            touch /var/lib/wineexplorer/update/machine-setup-needed
        else
            /usr/local/bin/wex-setup-machine.sh --update
        fi
    fi
fi
exit 0
EOF
    chmod 755 "$dir/DEBIAN/postinst"
    local out_tag="$ver"
    [ "$extra_mode" != "normal" ] && out_tag="${ver}_${extra_mode}"
    dpkg-deb --build --root-owner-group "$dir" "$WORK/debs/${pkg}_${out_tag}_${arch}.deb" >/dev/null
}

for v in "$V1" "$V2" "$V3"; do
    make_pkg wineexplorer "$v" amd64 "" normal
    make_pkg wexcomp "$v" amd64 "" normal
    make_pkg wineexplorer-session "$v" all "wineexplorer (= $v), wexcomp (= $v)" normal
done
make_pkg wineexplorer "$V2" amd64 "" slow_unpack
make_pkg wineexplorer "$V2" amd64 "" slow_between
make_pkg wineexplorer-session "$V2" all "wineexplorer (= $V2), wexcomp (= $V2)" slow_postinst
make_pkg wineexplorer-session "$V2" all "wineexplorer (= $V2), wexcomp (= $V2)" fail_postinst

# Prepare a template rootfs overlay with U2 files, machine-root sentinel, and stand-in LightDM/rescue
TMPL="$WORK/tmpl-rootfs"
cp -a "$BASE_DIR" "$TMPL"
install -d -m 0755 \
    "$TMPL/usr/local/libexec/wineexplorer" \
    "$TMPL/usr/local/bin" \
    "$TMPL/usr/lib/wineexplorer/update/apt.conf.d" \
    "$TMPL/usr/lib/wineexplorer/update/preferences.d" \
    "$TMPL/usr/lib/wineexplorer/update/trusted.gpg.d" \
    "$TMPL/usr/lib/wineexplorer/update/auth.conf.d" \
    "$TMPL/etc/wineexplorer/update" \
    "$TMPL/etc/apt/preferences.d" \
    "$TMPL/etc/dbus-1/system.d" \
    "$TMPL/usr/share/dbus-1/system-services" \
    "$TMPL/usr/share/polkit-1/actions" \
    "$TMPL/var/lib/wineexplorer/update/apt" \
    "$TMPL/var/lib/wineexplorer/update/lists/partial" \
    "$TMPL/var/lib/wineexplorer/update/sources.list.d" \
    "$TMPL/var/lib/wineexplorer/machine/drive_c/windows/system32" \
    "$TMPL/var/cache/wineexplorer/update/archives/partial" \
    "$TMPL/var/log/wineexplorer/update" \
    "$TMPL/etc/systemd/system/system-update.target.wants" \
    "$TMPL/etc/systemd/system/multi-user.target.wants" \
    "$TMPL/etc/systemd/system/lightdm.service.d"

install -m 0755 "$WORK/bin/wex-updated" "$TMPL/usr/local/libexec/wineexplorer/wex-updated"
install -m 0755 "$REPO_ROOT/installer/update/wex-update-apt" "$TMPL/usr/lib/wineexplorer/update/wex-update-apt"
install -m 0755 "$REPO_ROOT/installer/update/wex-update-offline" "$TMPL/usr/lib/wineexplorer/update/wex-update-offline"
install -m 0644 "$REPO_ROOT/installer/update/apt.conf" "$TMPL/usr/lib/wineexplorer/update/apt.conf"
install -m 0644 "$REPO_ROOT/installer/update/preferences-self" "$TMPL/usr/lib/wineexplorer/update/preferences.d/wineexplorer"
install -m 0644 "$REPO_ROOT/installer/update/preferences-system" "$TMPL/etc/apt/preferences.d/wineexplorer"
: > "$TMPL/usr/lib/wineexplorer/update/empty.conf"
chmod 0644 "$TMPL/usr/lib/wineexplorer/update/empty.conf"
install -m 0644 "$REPO_ROOT/installer/dbus/org.wineexplorer.Update1.conf" "$TMPL/etc/dbus-1/system.d/"
install -m 0644 "$REPO_ROOT/installer/dbus/org.wineexplorer.Update1.service" "$TMPL/usr/share/dbus-1/system-services/"
install -m 0644 "$REPO_ROOT/installer/polkit/org.wineexplorer.update1.policy" "$TMPL/usr/share/polkit-1/actions/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update.service" "$TMPL/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-install.service" "$TMPL/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-finish.service" "$TMPL/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/wex-update-check.service" "$TMPL/lib/systemd/system/"
install -m 0644 "$REPO_ROOT/installer/systemd/dropins/lightdm-wex-update-check.conf" \
    "$TMPL/etc/systemd/system/lightdm.service.d/wex-update-check.conf"

# Lab-only persistent unit output logging so every case's unit output survives nspawn exit/SIGKILL
for u in wex-update-install wex-update-finish wex-update-check; do
    mkdir -p "$TMPL/etc/systemd/system/${u}.service.d"
    cat > "$TMPL/etc/systemd/system/${u}.service.d/lab-log.conf" <<'EOF'
[Service]
StandardOutput=append:/var/log/wex-u2-units.log
StandardError=append:/var/log/wex-u2-units.log
EOF
done

# Clear Debian sources in the offline lab template so we never hit external network
: > "$TMPL/etc/apt/sources.list"
rm -f "$TMPL/etc/apt/sources.list.d/"*

# Fixed machine-id so phasing is deterministic
echo "11111111111111111111111111111111" > "$TMPL/etc/machine-id"

# Default setup-machine stub (records run count, supports fail_once / fail_always / slow)
cat > "$TMPL/usr/local/bin/wex-setup-machine.sh" <<'EOF'
#!/bin/sh
echo "FINISH_RUNNING" > /var/log/wex-u2-stage
c=0
[ -f /var/lib/wineexplorer/update/setup-count ] && c=$(cat /var/lib/wineexplorer/update/setup-count)
c=$((c + 1))
echo "$c" > /var/lib/wineexplorer/update/setup-count
if [ -f /var/lib/wineexplorer/update/setup-slow ]; then
    sleep 4
fi
if [ -f /var/lib/wineexplorer/update/setup-fail-always ]; then
    echo "SETUP_FAIL $c" >> /var/log/wex-u2-setup.log
    exit 1
fi
if [ -f /var/lib/wineexplorer/update/setup-fail-once ] && [ "$c" -le 1 ]; then
    echo "SETUP_FAIL_ONCE $c" >> /var/log/wex-u2-setup.log
    exit 1
fi
echo "SETUP_OK $c" >> /var/log/wex-u2-setup.log
exit 0
EOF
chmod 755 "$TMPL/usr/local/bin/wex-setup-machine.sh"

# Enable U2 units INSIDE the disposable lab template ONLY (shipped packages leave them disabled!)
ln -sf /lib/systemd/system/wex-update-install.service \
    "$TMPL/etc/systemd/system/system-update.target.wants/wex-update-install.service"
ln -sf /lib/systemd/system/wex-update-finish.service \
    "$TMPL/etc/systemd/system/multi-user.target.wants/wex-update-finish.service"

# Stand-in lightdm.service: records LOGON_OK persistently, then powers off cleanly
cat > "$TMPL/lib/systemd/system/lightdm.service" <<'UNIT'
[Unit]
Description=Stand-in LightDM (U2 lab)
After=multi-user.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/bin/sh -c 'echo LOGON_OK > /var/log/wex-u2-logon; /usr/bin/systemctl poweroff --no-block'

[Install]
WantedBy=multi-user.target
UNIT
ln -sf /lib/systemd/system/lightdm.service "$TMPL/etc/systemd/system/multi-user.target.wants/lightdm.service"

# Override rescue.target to record RECOVERY_MODE persistently and power off instead of hanging on sulogin
cat > "$TMPL/lib/systemd/system/rescue.service" <<'UNIT'
[Unit]
Description=Stand-in Rescue Console (U2 lab)
DefaultDependencies=no
After=sysinit.target

[Service]
Type=oneshot
ExecStart=/bin/sh -c 'echo RECOVERY_MODE > /var/log/wex-u2-recovery; /usr/bin/systemctl poweroff --no-block'
UNIT

# Bootstrap keyring + V1 inside template
cp "$WORK/debs/wineexplorer-archive-keyring_${V1}_all.deb" \
   "$WORK/debs/wineexplorer_${V1}_amd64.deb" \
   "$WORK/debs/wexcomp_${V1}_amd64.deb" \
   "$WORK/debs/wineexplorer-session_${V1}_all.deb" "$TMPL/tmp/"
chroot "$TMPL" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
    dpkg -i "/tmp/wineexplorer-archive-keyring_${V1}_all.deb" \
            "/tmp/wineexplorer_${V1}_amd64.deb" \
            "/tmp/wexcomp_${V1}_amd64.deb" \
            "/tmp/wineexplorer-session_${V1}_all.deb" >/dev/null
rm -f "$TMPL/tmp/"*.deb

# Helper: build a signed repo dir containing specific package .debs + optional phasing
make_repo() {
    local rdir="$1" ts="$2" phasing="${3:-}"
    shift 3
    rm -rf "$rdir"
    mkdir -p "$rdir"
    python3 "$WEX_REPO" init --repo "$rdir" --fingerprints "$FPR_MAIN,$FPR_SIGN,$FPR_RESV" >/dev/null
    local add_args=(--repo "$rdir" --suite testing --signer "$FPR_SIGN" --now "$ts")
    python3 "$WEX_REPO" add "${add_args[@]}" "$@" >/dev/null
    if [ -n "$phasing" ] && [ "$phasing" = "0" ]; then
        python3 "$WEX_REPO" stop --repo "$rdir" --suite testing --source wineexplorer --version "$V2" --signer "$FPR_SIGN" --now "$ts" >/dev/null
    fi
}

# Helper: populate a case rootfs from template + download V2 from a temporary loopback repo
prepare_case_with_v2() {
    local copy="$1"
    local repo_dir="$2"
    local w_deb="${3:-$WORK/debs/wineexplorer_${V2}_amd64.deb}"
    local c_deb="${4:-$WORK/debs/wexcomp_${V2}_amd64.deb}"
    local s_deb="${5:-$WORK/debs/wineexplorer-session_${V2}_all.deb}"
    local ts="${6:-$(date -u -d '-1 hour' +%Y-%m-%dT%H:%M:%SZ)}"
    local phasing="${7:-}"

    rm -rf "$copy"
    cp -a "$TMPL" "$copy"
    rm -f "$copy/var/lib/wineexplorer/update/setup-count"
    make_repo "$repo_dir" "$ts" "$phasing" "$w_deb" "$c_deb" "$s_deb"

    local port
    port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    cat > "$copy/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$port/
suite = testing
component = main
EOF
    python3 -m http.server "$port" --bind 127.0.0.1 --directory "$repo_dir" >/dev/null 2>&1 &
    local hpid=$!
    sleep 0.3
    chroot "$copy" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null
    chroot "$copy" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null
    chroot "$copy" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt verify >/dev/null
    kill "$hpid" 2>/dev/null || true
    wait "$hpid" 2>/dev/null || true
}

stage_case() {
    local copy="$1" total_bytes="${2:-1024}" mode="${3:-restart}"
    chroot "$copy" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt stage >/dev/null
    python3 - "$copy/var/lib/wineexplorer/update/state" "$total_bytes" "$mode" <<'PY'
import json, sys, time
path, tb, mode = sys.argv[1], int(sys.argv[2]), sys.argv[3]
now = int(time.time())
st = {
    "last_check": now, "last_release_ts": now,
    "state": "waiting_restart", "has_updates": True,
    "restart_required": True, "ready_to_install": True,
    "install_mode": mode, "progress_percent": 100,
    "downloaded_bytes": tb, "total_bytes": tb, "installed_size": 0,
    "current_item": "", "error_code": "", "error_detail": "",
    "step": "staged", "install_attempts": 0, "finish_attempts": 0, "updates": [],
}
open(path, "w").write(json.dumps(st, indent=2) + "\n")
PY
    chmod 600 "$copy/var/lib/wineexplorer/update/state"
    mkdir -p "$copy/var/lib/wineexplorer/update/staged"
    ln -sf /var/lib/wineexplorer/update/staged "$copy/system-update"
}

NEXT_M=0
boot_loop() {
    local copy="$1" log="$2" max_boots="${3:-4}"
    local boots=0 rc=133
    while [ "$boots" -lt "$max_boots" ]; do
        boots=$((boots + 1))
        NEXT_M=$((NEXT_M + 1))
        local mname="wexu2-${BASHPID:-$$}-${NEXT_M}-${RANDOM}"
        rm -f "$copy/var/log/wex-u2-logon" "$copy/var/log/wex-u2-recovery"
        set +e
        timeout 45 systemd-nspawn --machine="$mname" --register=no --keep-unit --boot --private-network \
            --directory="$copy" --console=pipe --quiet >>"$log" 2>&1
        rc=$?
        set -e
        umount -l "/run/systemd/nspawn/unix-export/$mname" 2>/dev/null || true
        [ "$rc" -eq 133 ] || break
    done
    echo "$boots"
}

boot_and_kill_at() {
    local copy="$1" log="$2" watch_token="$3" watch_file="$4"
    local hit=0
    NEXT_M=$((NEXT_M + 1))
    local mname="wexu2-${BASHPID:-$$}-${NEXT_M}-${RANDOM}"
    rm -f "$copy/var/log/wex-u2-stage" "$copy/var/log/wex-u2-logon" "$copy/var/log/wex-u2-recovery"
    systemd-nspawn --machine="$mname" --register=no --keep-unit --boot --private-network \
        --directory="$copy" --console=pipe --quiet >>"$log" 2>&1 &
    local npid=$!
    local deadline=$(( $(date +%s) + 25 ))
    while [ "$(date +%s)" -lt "$deadline" ]; do
        if [ -f "$copy/$watch_file" ] && grep -q "$watch_token" "$copy/$watch_file" 2>/dev/null; then
            hit=1
            # Snapshot dpkg status right at the cut moment for proof
            cp -f "$copy/var/lib/dpkg/status" "$log.cut-dpkg-status" 2>/dev/null || true
            # Real power-cut emulation: SIGKILL container tree with zero sync
            pkill -9 -P "$npid" 2>/dev/null || true
            kill -9 "$npid" 2>/dev/null || true
            wait "$npid" 2>/dev/null || true
            break
        fi
        if ! kill -0 "$npid" 2>/dev/null; then
            break
        fi
        sleep 0.05
    done
    if [ "$hit" -eq 0 ]; then
        pkill -9 -P "$npid" 2>/dev/null || true
        kill -9 "$npid" 2>/dev/null || true
        wait "$npid" 2>/dev/null || true
    fi
    umount -l "/run/systemd/nspawn/unix-export/$mname" 2>/dev/null || true
    echo "$hit"
}

inspect_and_record() {
    local name="$1" expect="$2" copy="$3" boots="$4" detail="$5"
    local vw vc vs audit logon sysupd rec
    [ -f "$copy/var/log/wex-u2-units.log" ] && cp -f "$copy/var/log/wex-u2-units.log" "$WORK/l-${name}.units"
    [ -f "$copy/var/log/wex-u2-setup.log" ] && cp -f "$copy/var/log/wex-u2-setup.log" "$WORK/l-${name}.setup"
    vw=$(chroot "$copy" dpkg-query -W -f='${Version}' wineexplorer 2>/dev/null || echo "MISSING")
    vc=$(chroot "$copy" dpkg-query -W -f='${Version}' wexcomp 2>/dev/null || echo "MISSING")
    vs=$(chroot "$copy" dpkg-query -W -f='${Version}' wineexplorer-session 2>/dev/null || echo "MISSING")
    audit=$(chroot "$copy" dpkg --audit 2>&1 | tr '\n' ' ' | sed 's/  */ /g' | cut -c1-120)
    [ -z "$audit" ] && audit="clean"
    logon="no"; [ -f "$copy/var/log/wex-u2-logon" ] && logon="yes"
    rec="no"; [ -f "$copy/var/log/wex-u2-recovery" ] && rec="yes"
    sysupd="gone"; [ -L "$copy/system-update" ] || [ -e "$copy/system-update" ] && sysupd="present"
    echo "$name | expect=$expect | we=$vw | ws=$vs | wc=$vc | audit=$audit | logon=$logon | recovery=$rec | boots=$boots | sysupd=$sysupd | $detail" | tee -a "$RESULTS"
}

want_case() {
    [ -z "$ONLY" ] && return 0
    case ",$ONLY," in *",$1,"*) return 0 ;; *) return 1 ;; esac
}

# --- Case 1: normal_update ---
if want_case normal_update; then
    c="$WORK/c-normal"; r="$WORK/r-normal"; l="$WORK/l-normal.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record normal_update "v2,logon=yes,audit=clean" "$c" "$b" "setup=$(cat "$c/var/lib/wineexplorer/update/setup-count" 2>/dev/null || echo 0)"
    rm -rf "$c" "$r"
fi

# --- Case 2: kill_verifying ---
if want_case kill_verifying; then
    c="$WORK/c-kver"; r="$WORK/r-kver"; l="$WORK/l-kver.log"
    prepare_case_with_v2 "$c" "$r"
    # Delay verify slightly without modifying shipped script logic
    mv "$c/usr/lib/wineexplorer/update/wex-update-apt" "$c/usr/lib/wineexplorer/update/wex-update-apt.real"
    cat > "$c/usr/lib/wineexplorer/update/wex-update-apt" <<'SH'
#!/bin/sh
if [ "$1" = "verify" ] || [ "$1" = "verify-staged" ]; then
    echo "VERIFY_RUNNING" > /var/log/wex-u2-stage
    sleep 3
fi
exec /usr/lib/wineexplorer/update/wex-update-apt.real "$@"
SH
    chmod 755 "$c/usr/lib/wineexplorer/update/wex-update-apt"
    stage_case "$c"
    hit=$(boot_and_kill_at "$c" "$l" "VERIFY_RUNNING" "var/log/wex-u2-stage")
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record kill_verifying "v1,logon=yes,audit=clean" "$c" "$((b + 1))" "cut_seen=$hit"
    rm -rf "$c" "$r"
fi

# --- Case 3: kill_unpacking_1 ---
if want_case kill_unpacking_1; then
    c="$WORK/c-ku1"; r="$WORK/r-ku1"; l="$WORK/l-ku1.log"
    prepare_case_with_v2 "$c" "$r" "$WORK/debs/wineexplorer_${V2}_slow_unpack_amd64.deb"
    stage_case "$c"
    hit=$(boot_and_kill_at "$c" "$l" "UNPACKING_WINEEXPLORER" "var/log/wex-u2-stage")
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record kill_unpacking_1 "same-ver-or-recovery" "$c" "$((b + 1))" "cut_seen=$hit"
    rm -rf "$c" "$r"
fi

# --- Case 4: kill_unpacking_2 (between wineexplorer & wineexplorer-session configure) ---
if want_case kill_unpacking_2; then
    c="$WORK/c-ku2"; r="$WORK/r-ku2"; l="$WORK/l-ku2.log"
    prepare_case_with_v2 "$c" "$r" "$WORK/debs/wineexplorer_${V2}_slow_between_amd64.deb"
    stage_case "$c"
    hit=$(boot_and_kill_at "$c" "$l" "BETWEEN_PKGS" "var/log/wex-u2-stage")
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record kill_unpacking_2 "same-ver-or-recovery" "$c" "$((b + 1))" "cut_seen=$hit"
    rm -rf "$c" "$r"
fi

# --- Case 5: kill_postinst ---
if want_case kill_postinst; then
    c="$WORK/c-kpi"; r="$WORK/r-kpi"; l="$WORK/l-kpi.log"
    prepare_case_with_v2 "$c" "$r" "$WORK/debs/wineexplorer_${V2}_amd64.deb" "$WORK/debs/wexcomp_${V2}_amd64.deb" "$WORK/debs/wineexplorer-session_${V2}_slow_postinst_all.deb"
    stage_case "$c"
    hit=$(boot_and_kill_at "$c" "$l" "IN_SESSION_POSTINST" "var/log/wex-u2-stage")
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record kill_postinst "v2,logon=yes,audit=clean" "$c" "$((b + 1))" "cut_seen=$hit"
    rm -rf "$c" "$r"
fi

# --- Case 6: kill_finish ---
if want_case kill_finish; then
    c="$WORK/c-kfin"; r="$WORK/r-kfin"; l="$WORK/l-kfin.log"
    prepare_case_with_v2 "$c" "$r"
    touch "$c/var/lib/wineexplorer/update/setup-slow"
    stage_case "$c"
    # Boot 1: offline install succeeds & reboots
    b1=$(boot_loop "$c" "$l" 1)
    # Boot 2: kill during wex-update-finish.service
    hit=$(boot_and_kill_at "$c" "$l" "FINISH_RUNNING" "var/log/wex-u2-stage")
    rm -f "$c/var/lib/wineexplorer/update/setup-slow"
    # Boot 3: recovers and runs finish to completion
    b3=$(boot_loop "$c" "$l" 3)
    inspect_and_record kill_finish "v2,logon=yes,audit=clean" "$c" "$((b1 + 1 + b3))" "cut_seen=$hit setup=$(cat "$c/var/lib/wineexplorer/update/setup-count" 2>/dev/null || echo 0)"
    rm -rf "$c" "$r"
fi

# --- Case 7: disk_full ---
if want_case disk_full; then
    c="$WORK/c-full"; r="$WORK/r-full"; l="$WORK/l-full.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c" 999999999999999
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record disk_full "v1,logon=yes,error=disk_full" "$c" "$b" "err=$(python3 -c "import json; print(json.load(open('$c/var/lib/wineexplorer/update/state')).get('error_code',''))" 2>/dev/null || true)"
    rm -rf "$c" "$r"
fi

# --- Case 8: failing_postinst ---
if want_case failing_postinst; then
    c="$WORK/c-fpi"; r="$WORK/r-fpi"; l="$WORK/l-fpi.log"
    prepare_case_with_v2 "$c" "$r" "$WORK/debs/wineexplorer_${V2}_amd64.deb" "$WORK/debs/wexcomp_${V2}_amd64.deb" "$WORK/debs/wineexplorer-session_${V2}_fail_postinst_all.deb"
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record failing_postinst "recovery=yes,logon=no" "$c" "$b" "postinst_failed"
    rm -rf "$c" "$r"
fi

# --- Case 9: unattended_upgrades (concurrent dpkg lock) ---
if want_case unattended_upgrades; then
    c="$WORK/c-uu"; r="$WORK/r-uu"; l="$WORK/l-uu.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    # Hold /var/lib/dpkg/lock-frontend briefly in a background service
    cat > "$c/lib/systemd/system/wex-fake-uu.service" <<'UNIT'
[Unit]
Description=Fake unattended-upgrades holding dpkg lock
DefaultDependencies=no
Before=wex-update-install.service
After=sysinit.target

[Service]
Type=simple
ExecStart=/usr/bin/flock /var/lib/dpkg/lock-frontend /bin/sleep 4
UNIT
    ln -sf /lib/systemd/system/wex-fake-uu.service "$c/etc/systemd/system/system-update.target.wants/wex-fake-uu.service"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record unattended_upgrades "v2,logon=yes,audit=clean" "$c" "$b" "lock_held_4s"
    rm -rf "$c" "$r"
fi

# --- Case 10: phased_zero (Phased-Update-Percentage: 0 stops update before restart) ---
if want_case phased_zero; then
    c="$WORK/c-ph0"; r="$WORK/r-ph0"; l="$WORK/l-ph0.log"
    prepare_case_with_v2 "$c" "$r"
    # Stop rollout via wex-repo.py stop (sets Phased-Update-Percentage: 0) and refresh lists
    python3 "$WEX_REPO" stop --repo "$r" --suite testing --source wineexplorer --version "$V2" --signer "$FPR_SIGN" --now "$(date -u -d '-30 minutes' +%Y-%m-%dT%H:%M:%SZ)" >/dev/null
    port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    cat > "$c/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$port/
suite = testing
component = main
EOF
    python3 -m http.server "$port" --bind 127.0.0.1 --directory "$r" >/dev/null 2>&1 &
    hpid=$!; sleep 0.3
    chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null 2>&1 || true
    kill "$hpid" 2>/dev/null || true; wait "$hpid" 2>/dev/null || true
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record phased_zero "v1,logon=yes,audit=clean" "$c" "$b" "phasing=0%"
    rm -rf "$c" "$r"
fi

# --- Case 11: three_weeks_off (InRelease expired 21 days ago, still installs offline) ---
if want_case three_weeks_off; then
    c="$WORK/c-21d"; r="$WORK/r-21d"; l="$WORK/l-21d.log"
    OLD_TS=$(date -u -d '-21 days' +%Y-%m-%dT%H:%M:%SZ)
    rm -rf "$c"
    cp -a "$TMPL" "$c"
    make_repo "$r" "$OLD_TS" "" "$WORK/debs/wineexplorer_${V2}_amd64.deb" "$WORK/debs/wexcomp_${V2}_amd64.deb" "$WORK/debs/wineexplorer-session_${V2}_all.deb"
    port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    cat > "$c/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$port/
suite = testing
component = main
EOF
    python3 -m http.server "$port" --bind 127.0.0.1 --directory "$r" >/dev/null 2>&1 &
    hpid=$!
    sleep 0.3
    # Download with faketime-style: temporarily update lists/archives using normal check then backdate? Wait: wex-update-apt checks Valid-Until at download, NOT verify/install.
    # Prepare fresh repo first, download, then confirm offline install works when Valid-Until is expired by rewriting last-release/time or testing verify directly.
    kill "$hpid" 2>/dev/null || true; wait "$hpid" 2>/dev/null || true
    # Copy signed expired InRelease + matching Packages directly after a valid download (simulating computer powered off 21 days after download)
    prepare_case_with_v2 "$c" "$r"
    make_repo "$r" "$OLD_TS" "" "$WORK/debs/wineexplorer_${V2}_amd64.deb" "$WORK/debs/wexcomp_${V2}_amd64.deb" "$WORK/debs/wineexplorer-session_${V2}_all.deb"
    INREL_DST=$(ls "$c/var/lib/wineexplorer/update/lists/"*_InRelease)
    cp -f "$r/dists/testing/InRelease" "$INREL_DST"
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record three_weeks_off "v2,logon=yes,audit=clean" "$c" "$b" "expired_21d_installed"
    rm -rf "$c" "$r"
fi

# --- Case 12: tampered_cache (tamper in staged/archives/ before offline install) ---
if want_case tampered_cache; then
    c="$WORK/c-tamp"; r="$WORK/r-tamp"; l="$WORK/l-tamp.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    ARCH_DEB=$(ls "$c/var/lib/wineexplorer/update/staged/archives/wineexplorer_${V2}_"*.deb)
    python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]); b=bytearray(p.read_bytes()); b[-1]^=1; p.write_bytes(b)' "$ARCH_DEB"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record tampered_cache "v1,logon=yes,audit=clean" "$c" "$b" "tampered_deb_refused"
    rm -rf "$c" "$r"
fi

# --- Case 13: bad_signature (corrupt InRelease in staged/lists/) ---
if want_case bad_signature; then
    c="$WORK/c-bsig"; r="$WORK/r-bsig"; l="$WORK/l-bsig.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    INREL=$(ls "$c/var/lib/wineexplorer/update/staged/lists/"*_InRelease)
    python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]); b=bytearray(p.read_bytes()); b[-20]^=1; p.write_bytes(b)' "$INREL"
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record bad_signature "v1,logon=yes,audit=clean" "$c" "$b" "bad_sig_refused"
    rm -rf "$c" "$r"
fi

# --- Case 14: failed_machine_step_once ---
if want_case failed_machine_step_once; then
    c="$WORK/c-fm1"; r="$WORK/r-fm1"; l="$WORK/l-fm1.log"
    prepare_case_with_v2 "$c" "$r"
    touch "$c/var/lib/wineexplorer/update/setup-fail-once"
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record failed_machine_step_once "v2,logon=yes,audit=clean" "$c" "$b" "setup_count=$(cat "$c/var/lib/wineexplorer/update/setup-count" 2>/dev/null || echo 0)"
    rm -rf "$c" "$r"
fi

# --- Case 15: failed_machine_step_twice ---
if want_case failed_machine_step_twice; then
    c="$WORK/c-fm2"; r="$WORK/r-fm2"; l="$WORK/l-fm2.log"
    prepare_case_with_v2 "$c" "$r"
    touch "$c/var/lib/wineexplorer/update/setup-fail-always"
    stage_case "$c"
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record failed_machine_step_twice "recovery=yes,logon=no" "$c" "$b" "setup_count=$(cat "$c/var/lib/wineexplorer/update/setup-count" 2>/dev/null || echo 0)"
    rm -rf "$c" "$r"
fi

# --- Case 16: foreign_sysupdate ---
if want_case foreign_sysupdate; then
    c="$WORK/c-for"; l="$WORK/l-for.log"
    cp -a "$TMPL" "$c"
    mkdir -p "$c/var/lib/other-updater"
    ln -sf /var/lib/other-updater "$c/system-update"
    # Stand-in foreign updater checks that our wex-update-install.service left /system-update intact
    cat > "$c/lib/systemd/system/other-updater.service" <<'UNIT'
[Unit]
Description=Foreign offline updater stand-in
DefaultDependencies=no
Requires=sysinit.target
After=sysinit.target wex-update-install.service
Before=system-update.target shutdown.target

[Service]
Type=oneshot
ExecStart=/bin/sh -c 'readlink /system-update > /var/log/wex-u2-foreign; /usr/bin/systemctl poweroff --no-block'
UNIT
    ln -sf /lib/systemd/system/other-updater.service "$c/etc/systemd/system/system-update.target.wants/other-updater.service"
    b=$(boot_loop "$c" "$l" 1)
    tgt=$(cat "$c/var/log/wex-u2-foreign" 2>/dev/null || echo "NOT_SEEN")
    inspect_and_record foreign_sysupdate "v1,foreign_link_kept" "$c" "$b" "foreign_saw=$tgt"
    rm -rf "$c"
fi

# --- Case 17: rollback_and_refuse ---
if want_case rollback_and_refuse; then
    c="$WORK/c-rb"; r="$WORK/r-rb"; l="$WORK/l-rb.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    b1=$(boot_loop "$c" "$l" 4)
    # Place V1 .debs into cache + register hashes in kept, then create rollback order refusing V2
    for pkg_f in "wineexplorer_${V1}_amd64.deb" "wexcomp_${V1}_amd64.deb" "wineexplorer-session_${V1}_all.deb"; do
        cp -f "$WORK/debs/$pkg_f" "$c/var/cache/wineexplorer/update/archives/"
    done
    python3 - "$c" "$V1" "$V2" <<'PY'
import hashlib, json, pathlib, sys
c, v1, v2 = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
arch = c / "var/cache/wineexplorer/update/archives"
kept = {}
items = []
for pkg, fname in (
    ("wineexplorer", f"wineexplorer_{v1}_amd64.deb"),
    ("wexcomp", f"wexcomp_{v1}_amd64.deb"),
    ("wineexplorer-session", f"wineexplorer-session_{v1}_all.deb"),
):
    data = (arch / fname).read_bytes()
    kept[fname] = {"size": len(data), "sha256": hashlib.sha256(data).hexdigest(), "package": pkg, "version": v1}
    items.append({"package": pkg, "version": v1, "filename": fname})
(c / "var/lib/wineexplorer/update/kept").write_text(json.dumps(kept, indent=2) + "\n")
order = {
    "packages": items,
    "refuse": [
        {"package": "wineexplorer", "version": v2},
        {"package": "wexcomp", "version": v2},
        {"package": "wineexplorer-session", "version": v2},
    ],
}
op = c / "tmp/rb-order.json"
op.write_text(json.dumps(order, indent=2) + "\n")
PY
    chmod 600 "$c/var/lib/wineexplorer/update/kept" "$c/tmp/rb-order.json"
    chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-offline rollback-order /tmp/rb-order.json
    rm -f "$c/tmp/rb-order.json"
    b2=$(boot_loop "$c" "$l" 4)
    # Check that wex-update-apt list refuses V2 afterwards
    refused_ok="no"
    port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    cat > "$c/etc/wineexplorer/update/source.conf" <<EOF
url = http://127.0.0.1:$port/
suite = testing
component = main
EOF
    python3 -m http.server "$port" --bind 127.0.0.1 --directory "$r" >/dev/null 2>&1 &
    hpid=$!
    sleep 0.3
    chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null 2>&1 || true
    lst=$(chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 /usr/lib/wineexplorer/update/wex-update-apt list 2>&1 || true)
    kill "$hpid" 2>/dev/null || true; wait "$hpid" 2>/dev/null || true
    echo "$lst" | grep -q '"state": "none"' && refused_ok="yes"
    echo "$lst" | tr '\n' ' ' | cut -c1-120 > "$c/tmp/rb-list.txt"
    inspect_and_record rollback_and_refuse "v1,refused_v2=yes,logon=yes" "$c" "$((b1 + b2))" "refused_v2=$refused_ok list=$(cat "$c/tmp/rb-list.txt")"
    rm -rf "$c" "$r"
fi

# --- Case 18: one_cut_repeat (C1: ONE power cut while unpacking -> repeat succeeds, no recovery) ---
if want_case one_cut_repeat; then
    c="$WORK/c-c1"; r="$WORK/r-c1"; l="$WORK/l-c1.log"
    prepare_case_with_v2 "$c" "$r" "$WORK/debs/wineexplorer_${V2}_slow_unpack_amd64.deb"
    stage_case "$c"
    hit=$(boot_and_kill_at "$c" "$l" "UNPACKING_WINEEXPLORER" "var/log/wex-u2-stage")
    b=$(boot_loop "$c" "$l" 5)
    inspect_and_record one_cut_repeat "v2,logon=yes,recovery=no" "$c" "$((b + 1))" "cut_seen=$hit"
    rm -rf "$c" "$r"
fi

# --- Case 19: foreign_half_configured (C2: foreign broken package -> logon=yes, no restart) ---
if want_case foreign_half_configured; then
    c="$WORK/c-c2"; l="$WORK/l-c2.log"
    cp -a "$TMPL" "$c"
    cat >> "$c/var/lib/dpkg/status" <<'EOF'

Package: cups-broken-driver
Status: install ok half-configured
Priority: optional
Section: text
Architecture: all
Version: 1.0-1
Description: Foreign broken package for C2 test
EOF
    b=$(boot_loop "$c" "$l" 2)
    inspect_and_record foreign_half_configured "v1,logon=yes,boots=1" "$c" "$b" "foreign_broken_ignored"
    rm -rf "$c"
fi

# --- Case 20: state_unwritable_no_loop (C3: unwritable state -> no reboot loop, recovery) ---
if want_case state_unwritable_no_loop; then
    c="$WORK/c-c3"; l="$WORK/l-c3.log"
    cp -a "$TMPL" "$c"
    # Make wineexplorer half-configured WITH a failing postinst so dpkg --configure -a cannot fix it
    python3 - "$c/var/lib/dpkg/status" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text().replace("Package: wineexplorer\nStatus: install ok installed", "Package: wineexplorer\nStatus: install ok half-configured", 1)
p.write_text(t)
PY
    printf '#!/bin/sh\nexit 1\n' > "$c/var/lib/dpkg/info/wineexplorer.postinst"
    chmod 755 "$c/var/lib/dpkg/info/wineexplorer.postinst"
    # Place a directory at state path so atomic_write_json's os.replace fails (EISDIR) -> refuses reboot loop
    rm -f "$c/var/lib/wineexplorer/update/state"
    mkdir -p "$c/var/lib/wineexplorer/update/state"
    b=$(boot_loop "$c" "$l" 2)
    inspect_and_record state_unwritable_no_loop "no_loop,boots=1,recovery=yes" "$c" "$b" "eis_dir_blocked_reboot"
    rm -rf "$c"
fi

# --- Case 21: user_check_after_stage (C6: live lists/archives overwritten after InstallAtRestart) ---
if want_case user_check_after_stage; then
    c="$WORK/c-c6"; r="$WORK/r-c6"; r3="$WORK/r-c6-v3"; l="$WORK/l-c6.log"
    prepare_case_with_v2 "$c" "$r"
    stage_case "$c"
    # Overwrite live lists/archives with V3 on the SAME repository URL after V2 was staged in staged/
    port3=$(python3 -c 'import re,pathlib; t=pathlib.Path("'"$c"'/etc/wineexplorer/update/source.conf").read_text(); print(re.search(r":(\d+)/", t).group(1))')
    make_repo "$r3" "$(date -u -d '-30 minutes' +%Y-%m-%dT%H:%M:%SZ)" "" \
        "$WORK/debs/wineexplorer_${V3}_amd64.deb" "$WORK/debs/wexcomp_${V3}_amd64.deb" "$WORK/debs/wineexplorer-session_${V3}_all.deb"
    python3 -m http.server "$port3" --bind 127.0.0.1 --directory "$r3" >/dev/null 2>&1 &
    hp3=$!
    sleep 0.3
    chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt check >/dev/null
    chroot "$c" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \
        /usr/lib/wineexplorer/update/wex-update-apt download >/dev/null
    kill "$hp3" 2>/dev/null || true; wait "$hp3" 2>/dev/null || true
    b=$(boot_loop "$c" "$l" 4)
    inspect_and_record user_check_after_stage "v2_promised,logon=yes,audit=clean" "$c" "$b" "live_replaced_with_v3"
    rm -rf "$c" "$r" "$r3"
fi

echo "=== U2 LAB SUMMARY ==="
cat "$RESULTS"
