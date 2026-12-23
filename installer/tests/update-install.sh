#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# A package update on an installed machine (KNOWN_BUGS BXSRV-28: no batch had ever updated one).
#
#   update-install.sh [--times N] [--debs DIR] [--break-with SCRIPT] [--setup SCRIPT] [--user] [--logs] SOURCE_VM TARGET_VM
#
#   SOURCE_VM     an installed disk under $VMTEST_DIR (never written), e.g. b1260-uefi
#   TARGET_VM     a new overlay of it; what is left there is the updated machine, powered off. Named NAME-uefi or
#                 NAME-bios, the chain's logon stages run on it:
#                 run-chain.sh -j 1 --fws uefi NAME logon=safe,normal wayland
#   --times N     N updates, each in a start of its own (default 2)
#   --debs DIR    install the packages in DIR (dpkg -i, all in one call; their version number does not change from batch
#                 to batch, so for dpkg this is a reinstallation); without it the installed packages' postinst
#                 scripts are run again ("configure"), which is what an update of the same version does
#   --break-with SCRIPT   first run this setup-machine-root.sh --update once (an old one, to break the machine)
#   --setup SCRIPT        put this setup-machine-root.sh on the machine before the updates (test it without packages)
#   --user        what the installed user (wineuser) has stays: a registry value, a file of the own, one in Shared Documents
#                 (the last is shown, not judged: KNOWN_BUGS BXSRV-27). On a machine whose sysrun.conf names admins_user
#                 (BXSRV-25), also: a folder and a file that an elevated program locked keep owner and mode, and a user's
#                 file in an open folder of ProgramData stays the user's
#   --logs        after the updates, session 0's service logs (batch 1259), in two more starts
#   WEX_TEST_FIRMWARE=uefi|bios   the firmware SOURCE_VM was installed with (default uefi)
#
# Each start runs one step as root from a one-shot unit and powers off. After each update, without a restart, and again
# at the next start before anything is changed: session 0 reads its files, and they are its account's. The files and
# folders below drive_c that others cannot read are listed before the first update and after each (changes are shown,
# not judged: KNOWN_BUGS BXSRV-29). One line per check, "ok NAME" or "not ok NAME: detail"; exit 0 when all are ok.
# Requires root, QEMU/KVM, qemu-nbd.
set -uo pipefail
usage() { sed -n '7,26p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
TIMES=2; DEBS=; BREAK=; SETUP=; USERS=; LOGS=
while [ $# -gt 0 ]; do
    case "$1" in
        --times) TIMES=${2:?}; shift 2 ;;
        --debs) DEBS=${2:?}; shift 2 ;;
        --break-with) BREAK=${2:?}; shift 2 ;;
        --setup) SETUP=${2:?}; shift 2 ;;
        --user) USERS=1; shift ;;
        --logs) LOGS=1; shift ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# = 2 ] && [ "$1" != "$2" ] && [[ "$1$2" =~ ^[a-zA-Z0-9_-]+$ ]] && [[ "$TIMES" =~ ^[1-9]$ ]] || usage
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
SOURCE=$1; TARGET=$2; FW=${WEX_TEST_FIRMWARE:-uefi}
HERE=$(cd "$(dirname "$0")" && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/vmtest-gpt}
V=(python3 "$HERE/../../scripts/vmtest.py")
. "$HERE/nbd-connect.sh"
DIR=$VMTEST_DIR/$TARGET; DISK=$DIR/disk.qcow2; MNT=$DIR/root; NBD=; BAD=0
START=(); [ "$FW" != uefi ] || START=(--efi)
for f in "$VMTEST_DIR/$SOURCE/disk.qcow2" ${BREAK:+"$BREAK"} ${SETUP:+"$SETUP"}; do [ -f "$f" ] || { echo "no $f"; exit 2; }; done
[ -z "$DEBS" ] || ls "$DEBS"/*.deb >/dev/null || exit 2

running() { pgrep -f "file=$DISK," >/dev/null; }
detach() { mountpoint -q "$MNT" && umount "$MNT"; [ -z "$NBD" ] || qemu-nbd --disconnect "$NBD" >/dev/null; NBD=; }
trap detach EXIT
die() { echo "FAIL: $*"; exit 1; }
attach()
{
    local p r=
    nbd_connect rw "$DISK" || die "cannot attach the disk"
    udevadm settle; sleep 1
    for p in "$NBD"p*; do [ "$(blkid -o value -s TYPE "$p" 2>/dev/null)" = ext4 ] && r=$p; done
    [ -n "$r" ] && mkdir -p "$MNT" && mount "$r" "$MNT" || die "no root file system on $TARGET"
}
in_machine()   # in_machine NAME < SCRIPT: one start that runs SCRIPT as root and powers off; its output is NAME.log
{
    local i u=wex-test-once.service
    attach
    # (its unit file stays until the machine is off: without it a reload, which every update does, gives the running unit
    # systemd's default time limit of 90 s)
    { printf '#!/bin/bash\nexec > /root/wex-test-once.log 2>&1\nsystemctl disable %s\nsleep 15\n' "$u"
      cat; printf '\nsync; systemctl poweroff\n'; } > "$MNT/root/wex-test-once.sh"
    chmod 755 "$MNT/root/wex-test-once.sh"
    printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=oneshot\nTimeoutStartSec=infinity\nExecStart=/root/wex-test-once.sh\n' > "$MNT/etc/systemd/system/$u"
    mkdir -p "$MNT/etc/systemd/system/multi-user.target.wants"
    ln -sf "../$u" "$MNT/etc/systemd/system/multi-user.target.wants/$u"
    sync; detach
    "${V[@]}" start "$TARGET" "${START[@]}" >/dev/null || die "QEMU did not start"
    for i in $(seq 240); do sleep 5; running || break; done
    if running; then "${V[@]}" shot "$TARGET" "$DIR/$1-stuck.png" >/dev/null; "${V[@]}" stop "$TARGET" >/dev/null; die "$1: the machine did not power off in 1200 s ($DIR/$1-stuck.png)"; fi
    attach
    cp "$MNT/root/wex-test-once.log" "$DIR/$1.log" || die "$1: no output"
    cp "$MNT"/root/wex-test-private.* "$DIR/" 2>/dev/null
    rm -f "$MNT/root/wex-test-once.sh" "$MNT/root/wex-test-once.log" "$MNT/etc/systemd/system/$u"
    detach
    grep -E '^(not )?ok ' "$DIR/$1.log"
    ! grep -q '^not ok ' "$DIR/$1.log" || BAD=1
}
# what each start defines: check NAME: session 0's private files are its account's and it reads them, now
GUEST='M=/var/lib/wineexplorer/machine; S0=$(sed -n "s/^session0_user=//p" /etc/wineexplorer/sysrun.conf)
launcher() {   # its rights, which setup gives it anew at every update; without them elevated programs make files of the user again (BXSRV-25)
    local l=/usr/local/libexec/wineexplorer/wex-sysrun g a got
    grep -q "setcap cap_setuid" /usr/local/bin/wex-setup-machine.sh || return 0   # a release before that
    g=$(sed -n "s/^group=//p" /etc/wineexplorer/sysrun.conf); a=$(sed -n "s/^admins_user=//p" /etc/wineexplorer/sysrun.conf)
    got="$(stat -c "%a %U:%G" $l 2>&1) $(/usr/sbin/getcap $l 2>&1)"
    if [ -n "$g" ] && [ -n "$a" ] && [ "$got" = "2755 root:$g $l cap_setuid=ep" ]; then echo "ok $1_launcher_rights"; else echo "not ok $1_launcher_rights: $got, account ${a:-none}"; fi
}
server_ids() {   # and they work: the server of the logged on user can take the account of elevated programs
    local a u p got
    a=$(id -u "$(sed -n "s/^admins_user=//p" /etc/wineexplorer/sysrun.conf)" 2>/dev/null) && grep -q "setcap cap_setuid" /usr/local/bin/wex-setup-machine.sh || return 0
    u=$(id -u "$U"); for p in $(seq 30); do p=$(pgrep -u "$U" -x wineserver | head -1); [ -z "$p" ] || break; sleep 2; done
    got=$(awk "/^Uid:/ { print \$2, \$3, \$4, \$5 }" "/proc/$p/status" 2>&1)
    if [ "$got" = "$u $u $a $u" ]; then echo "ok $1_server_can_take_the_administrators_account"; else echo "not ok $1_server_can_take_the_administrators_account: uids $got, want $u $u $a $u"; fi
}
check() {
    local f bad= seen=0 since
    launcher "$1"
    for f in "$M"/session0.* "$M/wexsd.key"; do [ -f "$f" ] || continue; seen=$((seen + 1)); [ "$(stat -c %U "$f")" = "$S0" ] || bad="$bad ${f##*/}=$(stat -c %U:%a "$f")"; done
    if [ "$seen" -ge 3 ] && [ -z "$bad" ]; then echo "ok $1_files_are_session_0s"; else echo "not ok $1_files_are_session_0s: $seen files,$bad"; fi
    for f in "$M/session0.ids" "$M/wexsd.key"; do runuser -u "$S0" -- cat "$f" >/dev/null 2>&1 || bad="$bad unreadable:${f##*/}"; done
    # the whole start, or after an update what session 0 said since it came back
    since=$(systemctl show -p ActiveEnterTimestamp --value wex-session0.service)
    if [ "${2:-}" = start ]; then bad="$bad$(journalctl -b -u wex-session0.service -o cat --no-pager 2>/dev/null | grep -E "cannot read|cannot be opened|cannot open" | tail -1)"
    else bad="$bad$(journalctl -u wex-session0.service -o cat --no-pager --since "${since#* }" 2>/dev/null | grep -E "cannot read|cannot be opened|cannot open" | tail -1)"; fi
    if [ "$(systemctl is-active wex-session0.service)" = active ] && [ -z "$bad" ]; then echo "ok $1_session_0_reads_them"; else echo "not ok $1_session_0_reads_them: $bad"; fi
}
U=wineuser; UK="HKCU\\Software\\WexUpdateTest"; UD="$M/drive_c/users/Public/Documents/wex-update-test.txt"
uwine() { su - "$U" -c "cd /tmp; DISPLAY=:0 WINEDEBUG=-all timeout 90 wine $1" 2>/dev/null | tr -d "\r"; }
user_make() {
    uwine "reg add \"$UK\" /v Kept /d before-the-update /f" >/dev/null; su - "$U" -c "echo mine > ~/wex-update-test.txt; echo letter > \"$UD\""; sleep 5
    echo "user before: $(uwine "reg query \"$UK\" /v Kept" | grep -o before-the-update), shared document $(stat -c %U:%G:%a "$UD" 2>&1)"
}
user_check() {
    server_ids "$1"
    if [ "$(uwine "reg query \"$UK\" /v Kept" | grep -o before-the-update)" = before-the-update ]; then echo "ok $1_users_registry"; else echo "not ok $1_users_registry"; fi
    if [ "$(su - "$U" -c "cat ~/wex-update-test.txt")" = mine ]; then echo "ok $1_users_own_file"; else echo "not ok $1_users_own_file"; fi
    echo "shared document $1: $(stat -c %U:%G:%a "$UD" 2>&1), $(su - "$U" -c "echo more >> \"$UD\"" 2>/dev/null && echo "the user can change it" || echo "the user can no longer change it")"
}
AL="$M/drive_c/windows/wex-update-locked"; AO="$M/drive_c/ProgramData/wex-update-open"
admin_state() { stat -c "%n %U:%G:%a" "$AL" "$AL/key" "$AO" "$AO/user.txt" "$M/drive_c/ProgramData" "$M/drive_c/ProgramData/Microsoft" 2>&1 | sed "s|$M/drive_c/||"; }
admin_make() {
    local AU; AU=$(sed -n "s/^admins_user=//p" /etc/wineexplorer/sysrun.conf)   # there since the first update that brings it
    [ -n "$AU" ] && [ ! -e "$AL" ] || return 0
    install -d -m 2770 -o "$AU" -g "$S0" "$AL"; install -m 600 -o "$AU" -g "$S0" /dev/null "$AL/key"; install -d -m 1777 -o "$AU" -g "$S0" "$AO"
    su - "$U" -c "echo mine > \"$AO/user.txt\""; admin_state > /root/wex-test-admins; sed "s/^/  made: /" /root/wex-test-admins
}
admin_check() {
    [ -e /root/wex-test-admins ] || return 0
    if d=$(admin_state | diff /root/wex-test-admins -) && su - "$U" -c "echo more >> \"$AO/user.txt\""; then echo "ok $1_elevated_programs_files"; else echo "not ok $1_elevated_programs_files: $(tr "\n" " " <<< "$d")"; fi
}
private() { find "$M/drive_c" ! -type l ! -perm -004 -printf "%m %u:%g %P\n" | sort -k3 > "/root/wex-test-private.$1"; echo "$(wc -l < "/root/wex-test-private.$1") files and folders below drive_c that others cannot read ($1)"; }
'

echo "=== $(date +%T) $TARGET: $TIMES updates of $SOURCE, $FW"
"${V[@]}" stop "$TARGET" >/dev/null 2>&1
rm -rf -- "$DIR"; mkdir -p "$DIR"
qemu-img create -q -f qcow2 -b "$VMTEST_DIR/$SOURCE/disk.qcow2" -F qcow2 "$DISK" || die "no overlay"
for f in "$VMTEST_DIR/$SOURCE/efivars.fd" "$VMTEST_DIR/${SOURCE%-*}-base-$FW/efivars.fd"; do
    [ "$FW" != uefi ] || [ -f "$DIR/efivars.fd" ] || [ ! -f "$f" ] || cp "$f" "$DIR/"
done
if [ -n "$BREAK" ]; then
    attach; install -m 755 "$BREAK" "$MNT/root/wex-test-old-setup.sh"
    # it finds its helpers beside itself, as the packaged one does
    cp -a "$MNT/usr/local/bin/wex-setup-machine.sh" "$MNT/root/wex-test-kept-setup.sh"; detach
    echo "--- $(date +%T) the old setup, to break it (its checks are expected to fail)"
    in_machine broken <<< "$GUEST${USERS:+"user_make; "}"'private before; cp /root/wex-test-old-setup.sh /usr/local/bin/wex-setup-machine.sh
/usr/local/bin/wex-setup-machine.sh --update > /root/wex-test-update.log 2>&1; echo "update rc=$?"
cp -a /root/wex-test-kept-setup.sh /usr/local/bin/wex-setup-machine.sh; rm /root/wex-test-kept-setup.sh /root/wex-test-old-setup.sh; check old_update'
    BAD=0
fi
attach
[ -z "$SETUP" ] || install -m 755 "$SETUP" "$MNT/usr/local/bin/wex-setup-machine.sh"
[ -z "$DEBS" ] || { rm -rf "$MNT/root/wex-test-debs"; mkdir "$MNT/root/wex-test-debs"; cp "$DEBS"/*.deb "$MNT/root/wex-test-debs/"; }
detach
for i in $(seq "$TIMES"); do
    echo "--- $(date +%T) update $i"
    in_machine "update$i" <<< "$GUEST"'N='"$i"' USERS='"$USERS"'
[ -e /root/wex-test-private.before ] || { private before; [ -z "$USERS" ] || user_make; }
[ "$N" = 1 ] || { check "restart_after_update_$((N - 1))" start; [ -z "$USERS" ] || { user_check "restart_after_update_$((N - 1))"; admin_check "restart_after_update_$((N - 1))"; }; }
dpkg-query -W -f "packages before update $N: \${Package} \${Version} \${db:Status-Status}\n" wineexplorer wineexplorer-session wexcomp vintner-core vintner-platform
export DEBIAN_FRONTEND=noninteractive; rc=0
if [ -d /root/wex-test-debs ]; then dpkg --force-confold -i /root/wex-test-debs/*.deb > /root/wex-test-update.log 2>&1 || rc=$?
else
    : > /root/wex-test-update.log
    for p in wineexplorer wineexplorer-session; do "/var/lib/dpkg/info/$p.postinst" configure "$(dpkg-query -W -f "\${Version}" $p)" >> /root/wex-test-update.log 2>&1 || rc=$?; done
fi
if [ "$rc" = 0 ] && grep -q "Setup Completed Successfully" /root/wex-test-update.log; then echo "ok update_$N"; else echo "not ok update_$N: rc=$rc $(tail -2 /root/wex-test-update.log | tr "\n" " ")"; fi
if [ -d /root/wex-test-debs ]; then   # the installed files are the packages (their version number says nothing)
    for d in /root/wex-test-debs/*.deb; do dpkg-deb --fsys-tarfile "$d" | tar -C / --compare -f - 2>&1; done |
        grep -E "Contents differ|Size differs|No such file|Symlink differs|File type differs" | grep -vE "^(\./)?etc/|^tar: (\./)?etc/|^(\./)?(lib|bin|sbin): File type differs" > /root/wex-test-files
    if [ ! -s /root/wex-test-files ]; then echo "ok update_${N}_installed_the_packages_files"; else echo "not ok update_${N}_installed_the_packages_files: $(wc -l < /root/wex-test-files), $(head -4 /root/wex-test-files | tr "\n" ";")"; fi
fi
grep -E "given back|removed \(" /root/wex-test-update.log; sleep 5; check "after_update_$N"; private "after$N"
[ -z "$USERS" ] || { admin_check "after_update_$N"; admin_make; }
M_SETUP=$(sha256sum /usr/local/bin/wex-setup-machine.sh | cut -c1-12); echo "setup script now: $M_SETUP"'
    grep -E 'given back|removed \(|taken from|cannot read \(|^user before|^  made: |^shared document|^packages before|^setup script' "$DIR/update$i.log"
    diff "$DIR/wex-test-private.before" "$DIR/wex-test-private.after$i" > "$DIR/private$i.diff"
    echo "  $(grep -c '^<' "$DIR/private$i.diff") of them changed or can be read by others after update $i ($DIR/private$i.diff)"
done
echo "--- $(date +%T) the start after the last update"
in_machine last <<< "$GUEST"'check "restart_after_the_last_update" start; [ -z "'"$USERS"'" ] || { user_check restart_after_the_last_update; admin_check restart_after_the_last_update; }; rm -rf /root/wex-test-admins /root/wex-test-debs /root/wex-test-private.* /root/wex-test-update.log'
grep '^shared document' "$DIR/last.log"
if [ -n "$LOGS" ]; then
    echo "--- $(date +%T) session 0's service logs"
    LOGF='L=/var/log/wineexplorer; ENVF=/etc/wineexplorer/session0.env
t() { if eval "$2"; then echo "ok logs_$1"; else echo "not ok logs_$1: $3"; fi; }
files() { ls -l "$L" "$L/services" 2>&1 | tr -s " " | cut -d" " -f1,3,4,5,9 | tr "\n" ";"; }
folders() {
    t "$1_folders" "[ \"\$(stat -c %U:%G:%a $L)\" = root:root:755 ] && [ \"\$(stat -c %U:%G:%a $L/services)\" = wexsys:wexsys:700 ] && [ \"\$(stat -c %U:%G:%a $L/session0.log)\" = root:root:600 ]" "$(files)"
    t "$1_unit_runs" "[ \"\$(systemctl is-active wex-session0-services.service)\" = active ]" "$(systemctl status wex-session0-services.service --no-pager 2>&1 | tail -3 | tr "\n" " ")"
    n=0; other=0; bad=
    for p in $(pgrep -u wexsys); do   # each Windows service process writes to a file of its own there
        out=$(readlink "/proc/$p/fd/2"); name=$(tr "\0" " " < "/proc/$p/cmdline" | cut -c1-60)
        case "$out" in "$L/services/"*.log) n=$((n + 1)); echo "  $p $name -> ${out##*/}" ;; *) echo "  $p $name -> $out"; other=$((other + 1)) ;; esac
    done
    for f in "$L"/services/*.log; do [ "$(stat -c %U:%a "$f")" = wexsys:600 ] || bad="$bad ${f##*/}=$(stat -c %U:%a "$f")"; done
    t "$1_each_service_its_own_file" "[ $n -ge 4 ] && [ -z \"$bad\" ]" "$n processes write there, $bad"
}
'
    in_machine logs1 <<< "$GUEST$LOGF"'folders first
t logrotate_accepts "logrotate -d /etc/logrotate.d/wex-session0 >/root/wex-lr 2>&1 && ! grep -i error /root/wex-lr" "$(grep -i error /root/wex-lr | head -2 | tr "\n" " ")"; rm -f /root/wex-lr
[ ! -e $ENVF ] || cp -a $ENVF $ENVF.wextest
printf "WINEDEBUG=err+all,trace+service\nWEXTESTLEAK=1\nWINEDLLOVERRIDES=wextestleak=n\n" > $ENVF
for f in "$L"/services/*.log "$L/session0.log"; do : > "$f"; done'
    in_machine logs2 <<< "$GUEST$LOGF"'folders with_env
seen=0; leak=
for p in $(pgrep -u wexsys); do
    e=$(tr "\0" "\n" < "/proc/$p/environ" 2>/dev/null)
    case "$(readlink "/proc/$p/fd/2")" in "$L/services/"*) grep -qx "WINEDEBUG=err+all,trace+service" <<< "$e" && seen=$((seen + 1)) ;; esac
    ! grep -qi wextestleak <<< "$e" || leak="$leak $p"
done
t winedebug_reaches_the_services "[ $seen -ge 4 ]" "$seen service processes have it"
t nothing_else_of_the_file_does "[ -z \"$leak\" ]" "processes$leak"
grep -l "trace:service" "$L"/services/*.log "$L/session0.log" 2>/dev/null | sed "s/^/  trace lines in /"
rm -f $ENVF; [ ! -e $ENVF.wextest ] || mv $ENVF.wextest $ENVF
rm -rf /var/log/wineexplorer'
    in_machine logs3 <<< "$GUEST$LOGF"'folders after_the_folder_was_deleted; check after_the_folder_was_deleted start'
    grep -hE '^  ' "$DIR/logs1.log" "$DIR/logs2.log" | head -40
fi
"${V[@]}" start "$TARGET" "${START[@]}" >/dev/null || die "QEMU did not start"
if "${V[@]}" wait "$TARGET" "My Documents" --timeout 300 >/dev/null 2>&1; then echo "ok automatic_logon_desktop"; else echo "not ok automatic_logon_desktop"; BAD=1; fi
"${V[@]}" shot "$TARGET" "$DIR/desktop.png" >/dev/null
"${V[@]}" shutdown "$TARGET" --timeout 90 >/dev/null 2>&1 || "${V[@]}" stop "$TARGET" >/dev/null 2>&1
[ "$BAD" = 0 ] && echo "=== $(date +%T) PASS: $TARGET updated" || echo "=== $(date +%T) FAIL: $TARGET"
exit "$BAD"
