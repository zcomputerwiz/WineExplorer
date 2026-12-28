#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# setup-slow-check.sh: GUI-mode Setup (setup.exe) and the first start (oobe.exe) on a slow computer, without a VM.
#   late:    the accounts service answers CreateUser too late, and nothing until the account is made: the account is complete in the end
#   refused: a password that cannot be set: a message, the installation is not finished; Retry finishes it
#   change:  the same with Cancel: the wizard, where the same name is still free
#   taken:   an account that is not Setup's own is left alone
#   cut:     a useradd that was ended in the middle (a power cut), then what wex-oobe.sh does first: account and home are gone
#   kept:    the same, where the home was there before the account: it stays
#   setup:   setup.exe's computer name, Administrator password and time zone: answers that come too late, then a refusal: a message,
#            Retry for the one, Cancel for the other; and unattended, where it goes on without a question
#   components: the components' coordinator starts after the page is there, and then loses ten answers during a download
# In a mount namespace of its own (needs root) with copies of /etc and /home; accountsd-fake-bus.py stands in for AccountsService.
# The passwords never appear in a log. Not covered: the real AccountsService and the restart itself (a whole installation).
# W: the Wine build under test. OUT. BITS: "64 32" (default). LATE: seconds for "late" (default 4). A call really waits 120 s: with
# REAL=1 nothing is answered early, and LATE=130 shows it (2 minutes and a half). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "$WEX_SETUPCHECK_NS" ]; then
    [ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root for its own mount namespace"; exit 2; }
    WEX_SETUPCHECK_NS=1 exec unshare --mount --pid --fork --kill-child --mount-proc --propagation private bash "$SELF_DIR/$(basename "$0")" "$@"
fi
OUT=${OUT:-/root/setup-slow-out}
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import python3 dbus-daemon x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
rm -rf "$OUT"; mkdir -p "$OUT/home"
for bits in 64 32; do
    [ $bits = 64 ] && cc=x86_64-w64-mingw32-gcc || cc=i686-w64-mingw32-gcc
    $cc -municode -O2 -Wall -o "$OUT/probe$bits.exe" "$SELF_DIR/setup-slow-probe.c" -luser32 >"$OUT/build.log" 2>&1 || tool_failed setup-slow-probe.exe "$OUT/build.log"
done
cp -a /etc "$OUT/etc" && mount --bind "$OUT/etc" /etc && mount --bind "$OUT/home" /home || { echo "FAIL no private /etc and /home"; exit 1; }
mkdir -p "$OUT/log" && mount --bind "$OUT/log" /var/log
# a computer with the Wayland session
mkdir -p "$OUT/share/new/wayland-sessions" "$OUT/share/work"; cp "$SELF_DIR/wine-explorer-wayland.desktop" "$OUT/share/new/wayland-sessions/"
mount -t overlay overlay -o "lowerdir=/usr/share,upperdir=$OUT/share/new,workdir=$OUT/share/work" /usr/share
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" TZ=UTC LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_SESSION_ID XDG_RUNTIME_DIR

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; [ -z "$DISPLAY" ] || import -window root "$OUT/fail-$((++SHOT)).png"; }
is() { if eval "$2"; then pass "$1"; else bad "$1"; fi; }
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }

cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display") WINEPREFIX=$OUT/pfx
finish() { ./server/wineserver -k 2>/dev/null; kill $XPID $BUSPID $FAKEPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
timeout 300 ./wine wineboot -i >/dev/null 2>&1; ./server/wineserver -w

SETUP=/etc/wineexplorer/setup
begin() {   # begin CASE [ANSWERS]: a new stand-in, and the stage that text Setup and setup.exe leave
    CASE=$1; LOG=$OUT/$CASE.log
    kill $FAKEPID $BUSPID 2>/dev/null
    grep -v '^anna' "$OUT/etc/passwd" >"$OUT/p" && cat "$OUT/p" >/etc/passwd
    rm -rf /etc/wineexplorer "$OUT/address" "$OUT/ready" "$LOG" /var/log/wineexplorer-*.log; mkdir -p $SETUP; echo oobe >$SETUP/stage
    [ -z "$2" ] || printf '[WexOobe]\r\n%b' "$2" >$SETUP/unattend.sif
    dbus-daemon --session --nofork --print-address=1 >"$OUT/address" 2>/dev/null & BUSPID=$!
    till 40 '[ -s "$OUT/address" ]' || { echo "FAIL no bus"; exit 1; }
    export DBUS_SYSTEM_BUS_ADDRESS=$(head -n1 "$OUT/address")
}
serve() {   # serve VARIABLE=VALUE...
    env "$@" FAKE_PASSWD=/etc/passwd python3 "$SELF_DIR/accountsd-fake-bus.py" "$DBUS_SYSTEM_BUS_ADDRESS" "$LOG" >"$OUT/ready" 2>"$OUT/fake.err" & FAKEPID=$!
    till 80 'grep -q READY "$OUT/ready"' || { echo "FAIL the bus stand-in does not start"; cat "$OUT/fake.err"; exit 1; }
}
oobe() { if [ "$BIT" = 64 ]; then OOBE='C:\windows\system32\oobe.exe'; else OOBE='C:\windows\syswow64\oobe.exe'; fi
         ./wine "$OOBE" >/dev/null 2>&1 & OOBEPID=$!; }
setup_exe() { local dir=system32; [ "$BIT" = 64 ] || dir=syswow64; ./wine "C:\\windows\\$dir\\setup.exe" -newsetup >/dev/null 2>&1 & OOBEPID=$!; }
drive() {   # drive WHAT STEP...
    local what=$1 got; shift
    got=$(timeout 300 ./wine "Z:$OUT/probe$BIT.exe" "${STEP_SECONDS:-20}" "$@" 2>/dev/null | tr -d '\r'); [ -z "$got" ] && pass "$CASE$BIT: $what" || bad "$CASE$BIT: $what: $got"
}
ended() { till "${1:-80}" '! kill -0 $OOBEPID 2>/dev/null'; }
logged() { grep -F "\"op\": \"$1\"" "$LOG" | grep -qF "$2"; }
finished() {   # the installation is finished, with the account complete
    ended "$1"; is "$CASE$BIT: Setup is finished" '[ -f $SETUP/stage-oobe-done ]'
    is "$CASE$BIT: the password is set, as a hash" 'logged SetPassword "\$6\$" && ! grep -rqF "$PASSWORD" "$LOG" /var/log /etc/wineexplorer --exclude=unattend.sif'
    is "$CASE$BIT: the session is set" 'logged SetXSession wine-explorer && logged SetAutomaticLogin false'
}
PASSWORD=S3cret-word
ANSWERS="User1=Anna\r\nUser1Password=$PASSWORD\r\n"
for BIT in ${BITS:-64 32}; do
    begin late "$ANSWERS"; echo "${LATE:-4}" >"$LOG.late"; [ -z "$REAL" ] || : >"$LOG.quiet"; serve; oobe; finished $((4 * ${LATE:-4} + 120))
    is "late$BIT: one account is made" '[ "$(grep -c "\"CreateUser\"" "$LOG")" = 1 ]'

    begin refused "$ANSWERS"; echo SetPassword >"$LOG.fail"; mkdir -p /home/anna; serve; oobe
    drive "a message" shows:"Setup could not finish the account for Anna"
    is "refused$BIT: Setup is not finished" '[ -f $SETUP/stage ] && [ ! -f $SETUP/stage-oobe-done ] && kill -0 $OOBEPID'
    is "refused$BIT: a home that was there before is noted" 'grep -qx "anna:kept" $SETUP/accounts-begun'; rm -rf /home/anna
    rm "$LOG.fail"; drive "Retry" box:4="Click Retry to try again"; finished

    begin change "$ANSWERS"; echo SetPassword >"$LOG.fail"; serve; mkdir /previous-system.2 /previous-system.11 /previous-system.part || exit 1; oobe
    drive "Cancel, and the wizard with the same name" box:2="could not finish" click:12324 click:12324 click:12324 click:12324 value:1031=Anna click:12324 \
        text:1041=$PASSWORD text:1042=$PASSWORD click:12324 shows:"anna (Anna)" click:12325 box:2="could not finish" shows:"anna (Anna)" shows:"click Finish"
    drive "Wayland is named a preview" shows:"session with Wayland, which the logon screen offers in its list, is a preview"; import -window root "$OUT/finish$BIT.png"
    drive "where the old systems are" shows:"The old systems are in /previous-system.2 and /previous-system.11, old user settings in .wine.backup folders."
    rmdir /previous-system.2 /previous-system.11 /previous-system.part
    drive "Back to the name" click:12323 click:12323 value:1031=Anna click:12324 text:1041=$PASSWORD text:1042=$PASSWORD click:12324 shows:"anna (Anna)"
    is "change$BIT: a new home is no old one" 'grep -qx "anna:" $SETUP/accounts-begun'
    is "change$BIT: Setup is not finished" '[ -f $SETUP/stage ] && [ ! -f $SETUP/stage-oobe-done ] && kill -0 $OOBEPID'
    rm "$LOG.fail"; drive "Finish again" click:12325; finished
    is "change$BIT: the finished account is noted" '[ "$(cat $SETUP/accounts-finished)" = anna: ]'
    # the two together, as wex-oobe.sh does it: the file that oobe.exe has really written, and the runner's function
    cp $SETUP/accounts-finished "$OUT/finished.oobe"; cp $SETUP/accounts-begun "$OUT/begun.oobe"
    is "change$BIT: one account is made" '[ "$(grep -c "\"CreateUser\"" "$LOG")" = 1 ]'

    begin taken "$ANSWERS"; echo 'anna:x:50001:50001::/home/anna:/bin/sh' >>/etc/passwd; serve FAKE_EXTRA=anna:50001; oobe; finished
    is "taken$BIT: the other account is left alone" 'logged CreateUser "\"anna2\"" && ! grep -qF "\"user\": \"anna\"" "$LOG"'

    begin begun "$ANSWERS"; echo 'anna:x:50001:50001::/home/anna:/bin/sh' >>/etc/passwd; echo 'anna:' >$SETUP/accounts-begun; serve FAKE_EXTRA=anna:50001; oobe; finished
    is "begun$BIT: the account of the start before is completed, no second one" '! grep -q "\"CreateUser\"" "$LOG" && ! grep -q anna2 "$LOG"'

    begin components; serve; export WEX_OOBE_SOCKET=$OUT/coordinator.sock; oobe
    drive "the page" click:12324 click:12324 click:12324 shows:"Review terms"; sleep 3
    python3 "$SELF_DIR/oobe-fake-coordinator.py" "$WEX_OOBE_SOCKET" 10 & COORDPID=$!
    drive "the list comes late" shows:"Fonts for the check"
    drive "answers are lost during a download" click:1053 click:1083 shows:"Downloading packages: 50%"
    kill $OOBEPID $COORDPID 2>/dev/null; ./server/wineserver -k; unset WEX_OOBE_SOCKET

    begin setup; echo gui >$SETUP/stage
    echo SetStaticHostname SetPassword SetTimezone >"$LOG.lost"; echo SetPassword SetTimezone >"$LOG.fail"; serve FAKE_EXTRA=root:0:admin
    setup_exe
    drive "the pages" click:12324 text:1010=Anna click:12324 text:1020=SLOWPC text:1021=$PASSWORD text:1022=$PASSWORD click:12324 click:12324 click:12324 click:12325 \
        shows:"Setup could not set the Administrator password"
    is "setup$BIT: Setup waits" '[ "$(cat $SETUP/stage)" = gui ] && [ ! -f $SETUP/stage-gui-done ]'
    echo SetTimezone >"$LOG.fail"; drive "Retry, and Cancel for the time zone" box:4="the Administrator password" box:2="the time zone"
    ended; is "setup$BIT: Setup is finished" '[ -f $SETUP/stage-gui-done ]'
    is "setup$BIT: the answers that were late" '[ "$(grep -c "\"lost\"" "$LOG")" = 3 ] && logged SetStaticHostname SLOWPC'
    is "setup$BIT: the password is set, as a hash" 'logged SetPassword "\$6\$" && ! grep -rqF "$PASSWORD" "$LOG" /var/log /etc/wineexplorer'
    is "setup$BIT: the log has the error" 'grep -q "the time zone could not be set" /var/log/wineexplorer-setup.log'

    begin setup-unattended; echo gui >$SETUP/stage; echo SetTimezone >"$LOG.fail"; serve FAKE_EXTRA=root:0:admin
    printf '[GuiUnattended]\r\nAdminPassword=%s\r\nTimeZone=Europe/Berlin\r\n' $PASSWORD >$SETUP/unattend.sif
    setup_exe; ended; is "setup-unattended$BIT: Setup goes on" '[ -f $SETUP/stage-gui-done ] && logged SetPassword "\$6\$"'
done

# a real useradd in the private /etc and /home
CASE=cut; BIT=; begin cut ""
rm -rf /etc/skel; mkdir -p /etc/skel/.wine/drive_c; for i in $(seq 4000); do echo "$i" >"/etc/skel/.wine/drive_c/$i"; done
echo 'anna:' >$SETUP/accounts-begun; printf '%s\n' 'daemon:' 'nobody:' '../x:' 'anna9:' >>$SETUP/accounts-begun
useradd -m anna9 -d /home/other >/dev/null 2>&1
useradd -m anna & p=$!; while kill -0 $p 2>/dev/null && [ ! -e /home/anna/.wine/drive_c ]; do :; done; kill -9 $p; wait $p 2>/dev/null
is "cut: an account with half a home" 'grep -q "^anna:" /etc/passwd && [ "$(ls /home/anna/.wine/drive_c | wc -l)" -lt 4000 ]'
# as if the home folder were an old system's, which the text mode left there; and an account whose home was not made yet
echo "a letter" >/home/anna/letter.txt; chown anna: /home/anna/letter.txt; echo "from the template" >/etc/skel/.wexcheck; rm -f /home/anna/.wexcheck
mkdir /home/anna/backup; echo "root's" >/home/anna/backup/file; echo "x" >/etc/skel/.wexfifo; mkfifo /home/anna/.wexfifo
useradd -M bert; echo 'bert:' >>$SETUP/accounts-begun; sed -i '/^bert:/d' /etc/shadow; chown root:root /home/anna/.wine
mend() { ( export WEX_LIB_DIR=$SELF_DIR/lib; . "$SELF_DIR/../installer/scripts/wex-setup-common.sh"; wex_setup_mend_begun ); }
mend >"$OUT/cut.txt" 2>&1
is "cut: the account stays, with every file of the home folder" 'grep -q "^anna:" /etc/passwd && [ "$(cat /home/anna/letter.txt)" = "a letter" ]'
is "cut: the half prefix is aside, and the first logon makes a whole one" '[ ! -e /home/anna/.wine ] && [ "$(ls -d /home/anna/.wine.backup-* | wc -l)" = 1 ]'
is "cut: the template's files are there, and the user's" '[ "$(cat /home/anna/.wexcheck)" = "from the template" ] && [ -z "$(find /home/anna -maxdepth 1 ! -user anna ! -name backup ! -name .wexfifo)" ]'
is "cut: what is no plain file is left alone" '[ -p /home/anna/.wexfifo ]'
is "cut: what root had put into the old home stays root's" '[ "$(stat -c %u /home/anna/backup /home/anna/backup/file | tr -d "\n")" = 00 ]'
is "cut: a home that was missing is made whole" '[ "$(ls /home/bert/.wine/drive_c | wc -l)" = 4000 ] && [ -z "$(find /home/bert ! -user bert)" ] && [ "$(stat -c %a /home/bert)" = 700 ]'
is "cut: a missing line in the shadow file too" 'grep -q "^bert:" /etc/shadow'
is "cut: no other account" 'grep -q "^daemon:" /etc/passwd && grep -q "^nobody:" /etc/passwd && ! grep -q "anna9\|daemon\|nobody" "$OUT/cut.txt"'
is "cut: the names stay noted, so that OOBE completes the same accounts" 'grep -qx "anna:" $SETUP/accounts-begun'
# a name that was given up for another one, and one that OOBE has finished
install -m 755 "$SELF_DIR/wex-home-handover.py" "$OUT/handover"
drop() { ( export WEX_LIB_DIR=$SELF_DIR/lib WEX_HOME_HANDOVER=$OUT/handover; . "$SELF_DIR/../installer/scripts/wex-setup-common.sh"; wex_setup_drop_unfinished ); }
drop; is "given up: without the list of the finished ones nobody goes" 'grep -q "^bert:" /etc/passwd && grep -q "^anna:" /etc/passwd'
printf 'nobody-here:\r\n' >$SETUP/accounts-finished; drop 2>/dev/null
is "given up: a list that names no account that is there takes nobody away" 'grep -q "^bert:" /etc/passwd && grep -q "^anna:" /etc/passwd'
cp $SETUP/accounts-begun "$OUT/begun.all"; cp "$OUT/finished.oobe" "$OUT/begun.oobe" $SETUP/; mv $SETUP/finished.oobe $SETUP/accounts-finished; mv $SETUP/begun.oobe $SETUP/accounts-begun
drop; is "given up: what oobe.exe has finished stays (its own two files)" 'grep -q "^anna:" /etc/passwd'
cp "$OUT/begun.all" $SETUP/accounts-begun
printf 'anna:\r\n' >$SETUP/accounts-finished; drop >"$OUT/drop.txt" 2>&1
is "given up: the account goes, its folder and the others stay" '! grep -q "^bert:" /etc/passwd && [ -d /home/bert/.wine ] && grep -q "^anna:" /etc/passwd && grep -q "^anna9:" /etc/passwd && grep -q "^daemon:" /etc/passwd'
is "given up: its folder is closed, no other account gets it with the number" '[ "$(stat -c "%u %a" /home/bert)" = "0 700" ]'
mend >"$OUT/cut2.txt" 2>&1; is "cut: a second time changes nothing" '[ "$(ls -d /home/anna/.wine.backup-* | wc -l)" = 1 ] && [ "$(cat /home/anna/letter.txt)" = "a letter" ]'

if [ $FAIL = 0 ]; then echo "PASS slow Setup"; else echo "FAIL slow Setup ($OUT)"; exit 1; fi
