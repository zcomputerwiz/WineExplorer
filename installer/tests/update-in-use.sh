#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# A package update of an installed machine while a user is logged on, and what works afterwards without a restart
# (update-install.sh looks at the desktop only after a restart, so it never saw this).
#
#   update-in-use.sh --debs DIR SOURCE_VM TARGET_VM
#
#   SOURCE_VM     an installed disk under $VMTEST_DIR (never written), e.g. b1260-uefi, with automatic logon
#   TARGET_VM     a new overlay of it, powered off at the end
#   --debs DIR    the packages, installed with one dpkg -i as root while the desktop is up
#   WEX_TEST_FIRMWARE=uefi|bios   the firmware SOURCE_VM was installed with (default uefi)
#
# One start of the machine, no restart in it:
#   - the installed user's desktop is up (automatic logon), two more users have a Windows session without a screen; in each of the
#     three Notepad has text that is not saved (scripts/update-witness.c); the update runs;
#   - more than a minute after it each session has the same server, and the same Notepad still has its text;
#   - session 0 is active and its server settles down (it does not use a processor all the time);
#   - the user who stayed logged on can start a program, which has the user's USERPROFILE and TEMP, or the update has asked
#     for a restart (/run/reboot-required);
#   - the Welcome screen comes, a new user logs on with a password, another one without a password;
#   - the automatic logon reaches the desktop again.
# The Welcome screen and the logons are required in either case: a user who has not restarted yet must be able to log on.
# One line per check, "ok NAME" or "not ok NAME: detail"; exit 0 when all are ok. Screenshots of failures and the logs
# are kept in TARGET_VM/in-use/, and so is a record of any wineserver that kept a processor busy for a minute (a NOTE names
# it, wex-busy-server.py; a slow machine can make one without any fault). The accounts' passwords are random, made here, and never printed.
# Requires root, QEMU/KVM, qemu-nbd, the x86_64 MinGW compiler, Tesseract.
set -uo pipefail
usage() { sed -n '7,28p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
DEBS=
while [ $# -gt 0 ]; do
    case "$1" in
        --debs) DEBS=${2:?}; shift 2 ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# = 2 ] && [ "$1" != "$2" ] && [[ "$1$2" =~ ^[a-zA-Z0-9_-]+$ ]] || usage
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
SOURCE=$1; TARGET=$2; FW=${WEX_TEST_FIRMWARE:-uefi}
HERE=$(cd "$(dirname "$0")" && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/vmtest-gpt}
V=(python3 "$HERE/../../scripts/vmtest.py")
. "$HERE/nbd-connect.sh"
. "$HERE/test-diag.sh"
DIR=$VMTEST_DIR/$TARGET; DISK=$DIR/disk.qcow2; MNT=$DIR/root; OUT=$DIR/in-use; NBD=; BAD=0
START=(); [ "$FW" != uefi ] || START=(--efi)
[ -f "$VMTEST_DIR/$SOURCE/disk.qcow2" ] || { echo "no $VMTEST_DIR/$SOURCE/disk.qcow2"; exit 2; }
ls "$DEBS"/*.deb >/dev/null 2>&1 || { echo "no packages in '$DEBS'"; exit 2; }

detach() { mountpoint -q "$MNT" && umount "$MNT"; [ -z "$NBD" ] || qemu-nbd --disconnect "$NBD" >/dev/null; NBD=; }
finish() { detach; "${V[@]}" stop "$TARGET" >/dev/null 2>&1; }
trap finish EXIT
shot() { "${V[@]}" shot "$TARGET" "$OUT/$1.png" >/dev/null 2>&1; }
ok() { echo "ok $1"; }
notok() { echo "not ok $1: $2"; BAD=1; shot "$1-fail"; }
die() { echo "FAIL: $*"; [ ! -d "$OUT" ] || shot stopped-here; exit 1; }
sees() { "${V[@]}" wait "$TARGET" "$1" --timeout "$2" >/dev/null 2>&1; }
guest() { "${V[@]}" sh "$TARGET" wexserial "$OUT/pw-serial" "sudo /root/wex-in-use.sh $1" --timeout "${2:-60}" 2>&1; }

echo "=== $(date +%T) $TARGET: an update of $SOURCE in use, $FW"
"${V[@]}" stop "$TARGET" >/dev/null 2>&1
rm -rf -- "$DIR"; mkdir -p "$OUT" "$MNT"
qemu-img create -q -f qcow2 -b "$VMTEST_DIR/$SOURCE/disk.qcow2" -F qcow2 "$DISK" || die "no overlay"
for f in "$VMTEST_DIR/$SOURCE/efivars.fd" "$VMTEST_DIR/${SOURCE%-*}-base-$FW/efivars.fd"; do
    [ "$FW" != uefi ] || [ -f "$DIR/efivars.fd" ] || [ ! -f "$f" ] || cp "$f" "$DIR/"
done
x86_64-w64-mingw32-gcc -O2 -Wall -o "$DIR/update-witness.exe" "$HERE/../../scripts/update-witness.c" -luser32 || die "the witness does not build"
nbd_connect rw "$DISK" || die "cannot attach the disk"
udevadm settle; sleep 1
for p in "$NBD"p*; do [ "$(blkid -o value -s TYPE "$p" 2>/dev/null)" = ext4 ] && root=$p; done
[ -n "${root:-}" ] && mount "$root" "$MNT" || die "no root file system on $TARGET"
install -m 755 "$DIR/update-witness.exe" "$MNT/opt/update-witness.exe"
mkdir "$MNT/root/wex-in-use-debs"; cp "$DEBS"/*.deb "$MNT/root/wex-in-use-debs/" || die "the packages were not copied"
( umask 077
  for u in serial paula; do head -c 12 /dev/urandom | base64 | tr '+/' 'xy' | tr -d '=\n' > "$OUT/pw-$u"; done )
chroot "$MNT" useradd -m -s /bin/bash -c "Serial" wexserial && chroot "$MNT" useradd -m -s /bin/bash -c "Paula" paula &&
    chroot "$MNT" useradd -m -s /bin/bash -c "Nelson" nelson && chroot "$MNT" passwd -d nelson >/dev/null &&
    chroot "$MNT" useradd -m -s /bin/bash -c "Quentin" quentin && chroot "$MNT" useradd -m -s /bin/bash -c "Rosa" rosa || die "the accounts were not made"
{ printf 'wexserial:%s\n' "$(cat "$OUT/pw-serial")"; printf 'paula:%s\n' "$(cat "$OUT/pw-paula")"; } | chroot "$MNT" chpasswd || die "no passwords"
printf 'wexserial ALL=(root) NOPASSWD: /root/wex-in-use.sh\n' > "$MNT/etc/sudoers.d/wex-in-use"; chmod 440 "$MNT/etc/sudoers.d/wex-in-use"
AUTO=$(sed -n 's/^autologin-user=//p' "$MNT/etc/lightdm/lightdm.conf" | tail -1)
[ -n "$AUTO" ] || die "$SOURCE has no automatic logon"
chroot "$MNT" systemctl enable -q serial-getty@ttyS0.service 2>/dev/null
cat > "$MNT/root/wex-in-use.sh" <<'E'
#!/bin/bash
# update-in-use.sh's steps in the machine, as root
server() { pgrep -u wexsys -f 'wineserver --session0' | head -1; }
ticks() { awk '{ print $14 + $15 }' "/proc/$1/stat" 2>/dev/null || echo 0; }
case "$1" in
sessions)   # sessions USER: Notepad with unsaved text on USER's desktop, and in two sessions without a screen (accounts
            # of their own: their registry says so, and a logon at the screen would show no desktop)
    for u in quentin rosa; do su - "$u" -c 'WINEDEBUG=-all wine reg add "HKCU\Software\Wine\Drivers" /v Graphics /d null /f' >/dev/null 2>&1; done; sleep 8
    for u in quentin rosa "$2"; do
        d=(); [ "$u" != "$2" ] || d=(-E DISPLAY=:0)
        systemd-run -q --unit="wex-in-use-$u" --uid="$u" --working-directory=/tmp -E HOME="$(getent passwd "$u" | cut -d: -f6)" "${d[@]}" \
            wine /opt/update-witness.exe "/tmp/wex-in-use-$u.log"
    done; sleep 25; echo "quentin rosa $2" > /root/wex-in-use.users; exec "$0" servers > /root/wex-in-use.servers ;;
servers) for u in $(cat /root/wex-in-use.users); do echo "$u $(pgrep -u "$u" -x wineserver | sort -n | head -1)"; done ;;
lives)      # lives USER: this user's server is the one from before, and the same Notepad has its text
    f=/tmp/wex-in-use-$2.log; now=$("$0" servers | awk -v u="$2" '$1 == u { print $2 }'); was=$(awk -v u="$2" '$1 == u { print $2 }' /root/wex-in-use.servers)
    if [ -n "$was" ] && [ "$now" = "$was" ]; then echo "server same"; else echo "server was ${was:-none}, is ${now:-none}"; fi
    age=$(( $(date +%s) - $(stat -c %Y "$f" 2>/dev/null || echo 0) )); first=$(grep -m1 text= "$f" | cut -d' ' -f2); last=$(tail -1 "$f" 2>/dev/null)
    if [ "$age" -lt 20 ] && [ -n "$first" ] && [ "${last#* }" = "$first text=1 modified=1" ]; then echo "text there"; else echo "text gone: first $first, last $last, $age s ago"; fi ;;
ended) journalctl -b --no-pager -o short | grep -aE 'wex-in-use-.*\.service: (Main|Failed|Killing)|the session ends|session 0 (closed|has answered)|session0: session .* ended' | tail -12 ;;
start) systemd-run -q --unit=wex-in-use-update /root/wex-in-use.sh update ;;
update)
    DEBIAN_FRONTEND=noninteractive dpkg --force-confold -i /root/wex-in-use-debs/*.deb > /root/wex-in-use.log 2>&1
    echo "finished rc=$?" > /root/wex-in-use.rc ;;
state) cat /root/wex-in-use.rc 2>/dev/null || echo running ;;
log) tail -4 /root/wex-in-use.log ;;
load)       # the processor time of session 0's server over 20 s
    p=$(server); [ -n "$p" ] || { echo "load none"; exit; }
    a=$(ticks "$p"); sleep 20; b=$(ticks "$p"); [ "$p" = "$(server)" ] || { echo "load restarted"; exit; }
    echo "load $(( (b - a) * 100 / $(getconf CLK_TCK) / 20 )) pid $p exe $(readlink "/proc/$p/exe")" ;;
active) systemctl is-active wex-session0.service ;;
asked) if [ -e /run/reboot-required ]; then echo restart-asked; else echo restart-not-asked; fi ;;
program)    # a program started from outside the session: it runs, and says which folders its environment names
    o=$(su - "$2" -c 'cd /tmp; DISPLAY=:0 timeout 60 wine cmd /c "echo still-alive& echo profile=%USERPROFILE%& echo temp=%TEMP%"; echo "status $?"' 2>&1 | tr -d '\r')
    if grep -qx still-alive <<< "$o"; then grep -E '^(still-alive$|profile=|temp=)' <<< "$o"; else echo "no-answer: $(tail -4 <<< "$o" | tr '\n' ' ')"; fi ;;
greeter)    # the desktop goes, the Welcome screen comes
    [ -e /root/wex-in-use.auto ] || sed -n 's/^autologin-user=//p' /etc/lightdm/lightdm.conf | tail -1 > /root/wex-in-use.auto
    sed -i 's/^autologin-user=.*/autologin-user=/' /etc/lightdm/lightdm.conf; systemctl restart lightdm; echo restarted ;;
automatic) sed -i "s/^autologin-user=.*/autologin-user=$(cat /root/wex-in-use.auto)/" /etc/lightdm/lightdm.conf; systemctl restart lightdm; echo restarted ;;
who) loginctl list-sessions --no-legend | awk '{ print $3 }' | tr '\n' ' ' ;;
journal) journalctl -b --no-pager -o short | tail -400 ;;
esac
E
chmod 700 "$MNT/root/wex-in-use.sh"
diag_busy_install || die "the recorder of busy servers was not installed"
sync; detach

"${V[@]}" start "$TARGET" "${START[@]}" >/dev/null || die "QEMU did not start"
sees "My Documents" 420 || die "no desktop before the update"
ok "desktop_before_the_update"
sleep 20
guest "sessions $AUTO" 240 >/dev/null; USERS="$AUTO quentin rosa"
for u in $USERS; do [[ "$(guest "lives $u")" == *"server same"*"text there"* ]] || die "no Notepad with text for $u before the update: $(guest "lives $u" | tr '\n' ' ')"; done
ok "three_sessions_with_unsaved_text"
guest start >/dev/null || die "the update did not start"
echo "--- $(date +%T) the update runs"
state=running
for _ in $(seq 90); do
    sleep 10; state=$(guest state | tr -d '\n'); case "$state" in *finished*) break ;; esac
done
case "$state" in
    *"finished rc=0"*) ok "update" ;;
    *) notok "update" "$state $(guest log | tr '\n' ' ' | tail -c 300)" ;;
esac
echo "--- $(date +%T) after the update, without a restart"
sleep 100   # a server that the new session 0 refuses gives up after 60 s
gone=
for u in $USERS; do
    r=$(guest "lives $u" | tr '\n' ' '); n=$u; [ "$u" != "$AUTO" ] || n=desktop
    if [[ "$r" == *"server same"* ]]; then ok "session_goes_on_$n"; else gone=1; notok "session_goes_on_$n" "$r"; fi
    if [[ "$r" == *"text there"* ]]; then ok "unsaved_text_$n"; else gone=1; notok "unsaved_text_$n" "$r"; fi
done
[ -z "$gone" ] || guest ended | sed 's/^/  /'
asked=$(guest asked | tr -d '\n'); echo "  $asked"
if [[ "$(guest active)" == *active* && "$(guest active)" != *inactive* ]]; then ok "session_0_is_active"; else notok "session_0_is_active" "$(guest active | tr '\n' ' ')"; fi
load=$(guest load 60 | tr -d '\n'); pct=$(sed -n 's/.*load \([0-9]*\) .*/\1/p' <<< "$load")
if [ -n "$pct" ] && [ "$pct" -lt 50 ]; then ok "session_0s_server_settles_down"; else notok "session_0s_server_settles_down" "$load (percent of a processor)"; fi
said=$(guest "program $AUTO" 90)
if grep -qx still-alive <<< "$said"; then
    ok "the_logged_on_user_starts_a_program"
    # its session's volatile keys are still there (B360): without them USERPROFILE is missing and TEMP keeps its %
    if grep -qE '^profile=[A-Za-z]:' <<< "$said" && grep -qE '^temp=[A-Za-z]:' <<< "$said" && ! grep -qE '^(profile|temp)=.*%' <<< "$said"; then
        ok "the_program_has_the_users_folders"
    else notok "the_program_has_the_users_folders" "$(tr '\n' ' ' <<< "$said")"; fi
elif [ "$asked" != "${asked#*restart-asked}" ]; then ok "the_logged_on_user_is_asked_to_restart"
else notok "the_logged_on_user_starts_a_program" "$said, and no restart was asked for"; fi

welcome() {   # welcome NAME: the Welcome screen, after whoever is there was logged off
    guest greeter >/dev/null
    if sees "To begin" 240; then ok "welcome_screen_$1"; else notok "welcome_screen_$1" "it did not come in 240 s"; return 1; fi
}
desktop() {   # desktop NAME USER: this user's desktop
    if sees "My Documents" 180 && [[ " $(guest who) " == *" $2 "* ]]; then ok "$1"; else notok "$1" "no desktop of $2 in 180 s"; fi
}
if welcome password; then
    "${V[@]}" clicktext "$TARGET" "Paula" --timeout 20 >/dev/null 2>&1 || notok "tile_paula" "not on the Welcome screen"
    sees "Type your" 30 || sees "password" 5 || notok "password_box" "it did not come"
    "${V[@]}" type "$TARGET" "$(cat "$OUT/pw-paula")"; "${V[@]}" key "$TARGET" ret >/dev/null
    desktop "logon_with_a_password" paula
fi
if welcome no_password; then
    "${V[@]}" clicktext "$TARGET" "Nelson" --timeout 20 >/dev/null 2>&1 || notok "tile_nelson" "not on the Welcome screen"
    desktop "logon_without_a_password" nelson
fi
guest automatic >/dev/null
desktop "automatic_logon" "$AUTO"
[ "$BAD" = 0 ] || guest journal 90 > "$OUT/journal.txt"
rm -f "$OUT"/pw-*
# what a server did that kept a processor busy during all this (it is on the disk; the machine is not needed any more)
"${V[@]}" stop "$TARGET" >/dev/null 2>&1; sleep 3
if nbd_connect ro "$DISK"; then
    udevadm settle; sleep 1
    mount -o ro,noload "${NBD}p${root##*p}" "$MNT" && diag_busy_collect
    detach
fi
[ "$BAD" = 0 ] && echo "=== $(date +%T) PASS: $TARGET updated in use" || echo "=== $(date +%T) FAIL: $TARGET ($OUT)"
exit "$BAD"
