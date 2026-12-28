#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# user-accounts-check.sh: User Accounts (nusrmgr.cpl), Change Password and Windows Security through their dialogs, without a VM.
#   User Accounts as an administrator: create, password, name, type, picture, remove the password, delete with and without
#   the files; the only administrator, the own account and a user who is logged on; an account that goes away while its page is open; a computer
#   without blank passwords; the Welcome screen's switch; its colours with a dark theme and in high contrast. As a limited user: the own password and picture only.
#   Change Password: a wrong old password, and passwd(1) getting both passwords.
#   Removing the own password: the order of the calls (passwd, wex-protect-blank, the accounts service) and what is asked, when
#   each of them fails, and after "No".
#   Ctrl+Alt+Delete: Windows Security with the classic logon, Task Manager with the Welcome screen, also from the keyboard.
# Stand-ins, in a mount namespace of the script's own (needs root): accountsd-fake-bus.py for AccountsService and logind on a
# private bus, user-accounts-probe.exe for the accounts service of session 0, fake-passwd.sh bound over /usr/bin/passwd, a script
# in place of wex-protect-blank, a copy of /etc/group, and of /etc/passwd with another home for root. The machine is not changed.
# netapi32 asks the server whether there is a session 0, and here is none: a netapi32.dll made with WEX_NETAPI_LAB_TEST, which reads the
# stand-in's pipe from the registry, lies over the build's (64-bit, in this namespace only; a shipped one never reads that value).
# Not covered: the elevation prompt and polkit's (an installed machine), "Browse for more pictures", the logon screen.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "$WEX_UACHECK_NS" ]; then
    [ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root for its own mount namespace"; exit 2; }
    WEX_UACHECK_NS=1 exec unshare --mount --propagation private bash "$SELF_DIR/$(basename "$0")" "$@"
fi
OUT=${OUT:-/root/uacheck-out}
export WINEPREFIX=${WINEPREFIX:-/root/uacheck-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import python3 dbus-daemon x86_64-w64-mingw32-gcc
rm -rf "$OUT/pw" "$OUT"/fake.log* "$OUT"/service.log* "$OUT/display" "$OUT"/*.png "$OUT/commands" "$OUT/netapi"; mkdir -p "$OUT/pw" "$OUT/netapi"
x86_64-w64-mingw32-gcc -municode -O2 -Wall -I"$SELF_DIR/../src/include" -o "$OUT/probe.exe" "$SELF_DIR/user-accounts-probe.c" \
    -luser32 >"$OUT/build.log" 2>&1 || tool_failed user-accounts-probe.exe "$OUT/build.log"

printf 'old-secret' >"$OUT/pw/password"; echo normal >"$OUT/pw/mode"
printf '#!/bin/bash\necho passwd >>%q\nFAKE_PASSWD_DIR=%q exec bash %q\n' "$OUT/service.log" "$OUT/pw" "$SELF_DIR/fake-passwd.sh" >"$OUT/passwd"; chmod 755 "$OUT/passwd"
# wex-protect-blank: a line in the same log as the accounts service, and the exit code that pw/protect has.
cat >"$OUT/protect" <<E
#!/bin/bash
undo=; [ "\$1" != --undo ] || { undo=" undo"; shift; }
IFS= read -r pw; [ "\$pw" = "\$(cat "$OUT/pw/password")" ] && pw=right || pw=wrong
case \$1 in S-1-5-21-0-0-0-1000) sid=user ;; *) sid="\$1" ;; esac
echo "protect\$undo \$sid \$pw" >>"$OUT/service.log"
exit "\$(cat "$OUT/pw/protect")"
E
chmod 755 "$OUT/protect"; echo 0 >"$OUT/pw/protect"
cp /etc/group "$OUT/group"
# root's home for getpwuid, with a file of protected data in it (the call looks there for whom something is protected)
awk -F: -v OFS=: -v home="$OUT/home" '$1 == "root" { $6 = home } { print }' /etc/passwd >"$OUT/passwd-db"
rm -rf "$OUT/home"; mkdir -p "$OUT/home/.local/share/wineexplorer/protect" && : >"$OUT/home/.local/share/wineexplorer/protect/S-1-5-21-0-0-0-1000"
mount --bind "$OUT/passwd" /usr/bin/passwd && mount --bind "$OUT/group" /etc/group && mount --bind "$OUT/passwd-db" /etc/passwd || { echo "FAIL no private passwd and group"; exit 1; }
[ -d /usr/local/libexec ] && LIBEXEC=/usr/local/libexec || LIBEXEC=/usr/local
mount -t tmpfs tmpfs $LIBEXEC && mkdir -p /usr/local/libexec/wineexplorer &&
    cp "$OUT/protect" /usr/local/libexec/wineexplorer/wex-protect-blank || { echo "FAIL no private wex-protect-blank"; exit 1; }

# the build's own commands for netapi32.dll as if wexaccounts.c had changed, with their two results elsewhere
NETAPI=dlls/netapi32/x86_64-windows
(cd "$W" && make --no-print-directory -n -W "$(sed -n 's/^srcdir *= *//p' Makefile | head -1)/dlls/netapi32/wexaccounts.c" $NETAPI/netapi32.dll) >"$OUT/netapi/make" 2>&1
sed -E "s#(^|[[:space:]])$NETAPI/wexaccounts\.o#\1$OUT/netapi/wexaccounts.o#g; s#-o $NETAPI/netapi32\.dll#-o $OUT/netapi/netapi32.dll#g;
    s#(-o $OUT/netapi/wexaccounts\.o)#-DWEX_NETAPI_LAB_TEST \1#" "$OUT/netapi/make" >"$OUT/netapi/commands"
if ! grep -q WEX_NETAPI_LAB_TEST "$OUT/netapi/commands" || ! (cd "$W" && bash -e "$OUT/netapi/commands") >>"$OUT/netapi/make" 2>&1; then
    tool_failed "netapi32.dll for the test" "$OUT/netapi/make"
fi
mount --bind "$OUT/netapi/netapi32.dll" "$W/$NETAPI/netapi32.dll" || { echo "FAIL no private netapi32.dll"; exit 1; }

export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1 TZ=UTC
export LC_ALL=C.UTF-8
# XDG_RUNTIME_DIR: WSL has a Wayland session of its own there, and the windows would go to it
unset WAYLAND_DISPLAY DISPLAY XDG_SESSION_ID XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID $BUSPID $FAKEPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; import -window root "$OUT/fail-$((++SHOT)).png"; }

start_bus() {   # start_bus VARIABLE=VALUE...: the stand-in for AccountsService, with these users
    kill $FAKEPID $BUSPID 2>/dev/null
    rm -f "$OUT/address" "$OUT/ready" "$OUT/commands"
    dbus-daemon --session --nofork --print-address=1 >"$OUT/address" 2>/dev/null & BUSPID=$!
    till 40 '[ -s "$OUT/address" ]' || { echo "FAIL no bus"; exit 1; }
    export DBUS_SYSTEM_BUS_ADDRESS=$(head -n1 "$OUT/address")
    env "$@" FAKE_COMMANDS="$OUT/commands" FAKE_GROUPFILE="$OUT/group" python3 "$SELF_DIR/accountsd-fake-bus.py" \
        "$DBUS_SYSTEM_BUS_ADDRESS" "$OUT/fake.log" >"$OUT/ready" 2>"$OUT/fake.err" & FAKEPID=$!
    till 80 'grep -q READY "$OUT/ready"' || { echo "FAIL the bus stand-in does not start"; cat "$OUT/fake.err"; exit 1; }
}
probe() { timeout 120 ./wine "Z:$OUT/probe.exe" "$@" 2>/dev/null | tr -d '\r'; return "${PIPESTATUS[0]}"; }
drive() {   # drive WHAT TITLE STEP...
    local what=$1 got; shift
    got=$(probe drive "$@") && pass "$what" || bad "$what: $got"
}
accounts() { (timeout 300 ./wine rundll32.exe "C:\\windows\\system32\\nusrmgr.cpl,UserAccounts_RunDLL" "$@" >/dev/null 2>&1 &); }   # accounts PAGE NAME
logged() { grep -qxF "$2" "$OUT/service.log" && pass "$1" || bad "$1: no '$2' in service.log"; }
bus_logged() { grep -F "$2" "$OUT/fake.log" | grep -qF "$3" && pass "$1" || bad "$1: no $2 with $3 in fake.log"; }
UA="User Accounts"
WINLOGON='HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'

start_bus FAKE_EXTRA=root:0:admin FAKE_ONLY=root,carol,dave,svc
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
# the prefix's own accounts service would own the pipe names first
lab_step reg-svc ./wine reg add 'HKLM\System\CurrentControlSet\Services\wexaccounts' /v Start /t REG_DWORD /d 4 /f
lab_step reg-pipe ./wine reg add 'HKLM\Software\WineExplorer\AccountsTest' /v Pipe /t REG_SZ /d '\\.\pipe\WexSession0\accounts' /f
./server/wineserver -k; sleep 2
(timeout 1800 ./wine "Z:$OUT/probe.exe" serve "Z:$OUT/commands" "Z:$OUT/service.log" root:admin carol dave >/dev/null 2>&1 &)
till 160 'grep -qx ready "$OUT/service.log" 2>/dev/null' || { echo "FAIL the accounts service stand-in does not start"; exit 1; }

(timeout 300 ./wine control.exe nusrmgr.cpl >/dev/null 2>&1 &)
till 80 'xdotool search --onlyvisible --name "^User Accounts$" >/dev/null 2>&1'; sleep 1; import -window root "$OUT/home.png"
drive "the applet shows the tasks and the accounts" "$UA" has:1010 has:1011 has:1012 has:1030 none:1001 shows:"Pick a task" close gone

# the tasks can be read with every theme, also when it changes while the window is there: Windows XP's blue on white, the theme's own
# colour for links in high contrast, the colour of the text on a dark window whose link colour is dark too
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1); themes=$SELF_DIR/../src/resources/themes
cp "$themes/Classic.theme" "$themes/HighContrastBlack.theme" "$themes/HighContrastWhite.theme" "$dir/"
sed 's/^Window=.*/Window=0 0 0/; s/^WindowText=.*/WindowText=255 255 255\nHotTrackingColor=0 0 128/' "$themes/Classic.theme" >"$dir/Dark.theme"
theme() { timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1; sleep 2; }
theme Classic; accounts 0
till 80 'xdotool search --onlyvisible --name "^User Accounts$" >/dev/null 2>&1'; sleep 1
for t in Classic HighContrastBlack HighContrastWhite Dark; do
    [ $t = Classic ] || theme $t
    import -window "$(xdotool search --onlyvisible --name '^User Accounts$' | tail -1)" "$OUT/colors-$t.png"
done
theme Classic; drive "the overview, to close it" "$UA" has:1011 close gone
python3 - "$OUT" "$dir" <<'PY' || FAIL=1
import re, sys
from PIL import Image
out, themes = sys.argv[1:]; bad = 0
def check(what, ok, value):
    global bad
    print(f"{'PASS' if ok else 'FAIL'} {what} ({value})"); bad |= not ok
def colour(theme, name): return tuple(int(v) for v in re.search(rf"^{name}=(\d+) (\d+) (\d+)", open(f"{themes}/{theme}.theme", errors="replace").read(), re.M | re.I).groups())
blue, green = (0, 51, 153), (60, 150, 60)
for theme in ("Classic", "HighContrastBlack", "HighContrastWhite", "Dark"):
    window, contrast = colour(theme, "Window"), theme.startswith("High")
    link = blue if theme == "Classic" else colour(theme, "HotTrackingColor" if contrast else "WindowText")
    im = Image.open(f"{out}/colors-{theme}.png").convert("RGB"); seen = {c: n for n, c in im.getcolors(1 << 24)}
    check(f"{theme}: the window's colour", seen.get(window, 0) * 3 > im.width * im.height, f"{seen.get(window, 0)} pixels")
    check(f"{theme}: the tasks' colour", seen.get(link, 0) > 100, f"{seen.get(link, 0)} pixels of {link}")
    if theme != "Classic": check(f"{theme}: no dark blue", seen.get(blue, 0) == 0, f"{seen.get(blue, 0)} pixels")
    if contrast: check(f"{theme}: no green", seen.get(green, 0) == 0, f"{seen.get(green, 0)} pixels")
sys.exit(bad)
PY

accounts 0
drive "a new account" "$UA" click:1011 has:1041 text:1040="Dora Doe" shows:doradoe click:1 has:1051 checked:1050 click:1051 checked:1051 click:1 has:1012 close gone
logged "it is a limited one without a password" "create doradoe (Dora Doe) type 0 blank"
accounts 10
drive "a name that exists is refused" "$UA" has:1041 text:1040="Carol C" click:1 box:"already exists" text:1040="Other" text:1041="9lives" click:1 box:"begins with a letter" close gone

# the logon name of a name with accents, of one in another alphabet and of one that begins with a digit, as at the first run; one
# that the system has already ("Games") gets a number
accounts 10
drive "a name with accents" "$UA" has:1041 text:1040="Jörg Müller" shows:jorgmuller close gone
accounts 10
drive "a name in another alphabet" "$UA" has:1041 text:1040="Юрий" shows:user close gone
accounts 10
drive "a name of the system, and digits first" "$UA" has:1041 text:1040="Games" shows:games2 text:1040="3 Musketeers" shows:musketeers close gone

accounts 2 doradoe
drive "another user's password" "$UA" shows:"Dora Doe" none:1015 click:1014 has:1043 text:1043=Secret-1 text:1044=Secret-2 click:1 box:"do not match" \
    text:1043=Secret-1 text:1044=Secret-1 click:1 has:1015 shows:"Password protected"
logged "it is a reset, with a hash" "password doradoe hash"
drive "changing it warns" "$UA" click:1014 shows:"can then no longer be opened" click:2 has:1013
drive "the name" "$UA" click:1013 has:1040 shows:"stays the same" text:1040="Dora D" click:1 has:1014 shows:"Dora D"
logged "the full name, not the logon name" "fullname doradoe (Dora D)"
drive "the type" "$UA" click:1017 has:1050 click:1050 checked:1050 click:1 has:1018 shows:"Computer administrator"
logged "she is an administrator" "type doradoe 1"
drive "the picture" "$UA" click:1016 has:1030 disabled:1 key:1030=36 enabled:1 click:1 has:1013
bus_logged "AccountsService has it, as a PNG" '"op": "SetIconFile", "user": "doradoe"' '"png": true'
drive "removing the password warns" "$UA" click:1015 shows:"at the logon screen only" shows:"can then no longer be opened" none:1042 click:1 has:1014 none:1015
logged "it is blank" "password doradoe blank"
import -window root "$OUT/account.png"
drive "deleting, the files stay" "$UA" click:1018 has:1057 has:1058 click:1057 shows:"stay on this computer" click:1 has:1012 close gone
logged "the account is gone" "delete doradoe"
accounts 2 carol
drive "deleting with the files" "$UA" shows:"Carol C" click:1018 has:1058 click:1058 shows:"cannot be undone" click:1 has:1012 close gone
logged "the account is gone, with its files" "delete carol remove"
bus_logged "AccountsService removes them" '"op": "DeleteUser", "uid": 50003' '"remove": true'
accounts 2 dave
drive "a user who is logged on is not deleted" "$UA" click:1018 shows:"is logged on" none:1057 none:1058 none:1 close gone

touch "$OUT/service.log.noblank"
accounts 0
drive "a computer without blank passwords asks for one" "$UA" click:1011 has:1041 text:1040="Eve" click:1 has:1051 click:1 has:1043 text:1043=Secret-3 text:1044=Secret-3 click:1 has:1012 close gone
logged "the account has it from the start" "create eve (Eve) type 0 hash"
logged "and is what the page had chosen, an administrator" "type eve 1"
rm -f "$OUT/service.log.noblank"
accounts 2 eve
drive "one of two administrators can become limited" "$UA" click:1017 has:1051 click:1051 click:1 has:1018 shows:"Limited account" close gone
touch "$OUT/service.log.delpending"
accounts 2 eve
drive "deleting with files still running shows pending text" "$UA" shows:"Eve" click:1018 has:1058 click:1058 shows:"cannot be undone" click:1 box:"is being deleted. Removing its files can take a while." has:1012 close gone
logged "the pending delete was sent with remove" "delete eve remove pending"
rm -f "$OUT/service.log.delpending"

# somebody else deletes the account while its password page is open, and the change fails: what is typed next must not go to another one
accounts 2 dave
drive "the password page of an account" "$UA" click:1014 has:1043 shows:"Dave"
echo '{"op": "delete", "name": "dave"}' >"$OUT/commands"; till 40 '[ ! -e "$OUT/commands" ]' || bad "the bus stand-in takes no commands"
touch "$OUT/service.log.pwlost"
drive "it is gone when the change fails: back to the overview" "$UA" text:1043=Secret-4 text:1044=Secret-4 click:1 box:"does not answer" has:1011 has:1012 none:1043 close gone
logged "it was asked for that account" "password dave lost"
grep -q '^password root' "$OUT/service.log" && bad "another account's password was changed" || pass "no other account was touched"
rm -f "$OUT/service.log.pwlost"
accounts 4 dave
drive "a page asked for an account that is not there: the overview" "$UA" has:1011 has:1012 none:1043 close gone

accounts 2 root
drive "the own account: no deletion; the only administrator stays one" "$UA" none:1018 click:1017 has:1050 disabled:1051 shows:"only computer administrator" click:2 has:1014 click:1014
drive "Change Password with a wrong old password" "Change Password" has:1542 text:1542=guess text:1543=new-secret text:1544=new-secret click:1 box:"old password is incorrect"
[ "$(cat "$OUT/pw/password")" = old-secret ] && pass "nothing was changed" || bad "the password was changed"
drive "Change Password" "Change Password" text:1542=old-secret text:1543=new-secret text:1544=new-secret click:1 box:"has been changed" gone
[ "$(cat "$OUT/pw/password")" = new-secret ] && grep -qx exchange "$OUT/pw/log" && pass "passwd got the old and the new password" || bad "passwd: $(cat "$OUT/pw/log")"

SEEN=$(wc -l <"$OUT/service.log")
calls() {   # calls WHAT LINE...: what was called since the last look, in this order
    local what=$1 got; shift
    got=$(tail -n +$((SEEN + 1)) "$OUT/service.log"); SEEN=$(wc -l <"$OUT/service.log")
    [ "$got" = "$(printf '%s\n' "$@")" ] && pass "$what" || bad "$what: $(echo "$got" | tr '\n' ',')"
}
has_password_again() { echo '{"op": "set", "name": "root", "blank": false}' >"$OUT/commands"; till 40 '[ ! -e "$OUT/commands" ]' || bad "the bus stand-in takes no commands"; }
ASK="cannot be kept"
drive "removing the own password asks for it" "$UA" click:1015 has:1042 none:1014 text:1042=guess click:1 box:"incorrect" has:1042
calls "a wrong one: nothing else is called" passwd
echo 3 >"$OUT/pw/protect"
drive "the saved passwords cannot be kept: No" "$UA" text:1042=new-secret click:1 no:"$ASK" has:1042 enabled:1
calls "nothing is called after No" passwd "protect user right" "protect user right"
echo 1 >"$OUT/pw/protect"
drive "the old password does not open them: No" "$UA" text:1042=new-secret click:1 no:"$ASK" has:1042 enabled:1
calls "nor then, and it is asked once" passwd "protect user right"
echo 0 >"$OUT/pw/protect"; touch "$OUT/service.log.pwfail"
drive "the accounts service refuses to remove it" "$UA" text:1042=new-secret click:1 box:"shorter than" has:1042
calls "the account has it still: taken back" passwd "protect user right" "password root refused" "protect undo user right"
rm -f "$OUT/service.log.pwfail"; touch "$OUT/service.log.pwlost"
drive "the accounts service does not answer" "$UA" text:1042=new-secret click:1 box:"does not answer" has:1042
calls "not taken back on a guess" passwd "protect user right" "password root lost"
rm -f "$OUT/service.log.pwlost"; touch "$OUT/service.log.pwbusy"
drive "it is removed, but the account does not look so yet" "$UA" text:1042=new-secret click:1 box:"may already be removed" has:1042
calls "not taken back, or the data would close" passwd "protect user right" "password root blank"
rm -f "$OUT/service.log.pwbusy"; touch "$OUT/service.log.pwlate"
drive "it is removed, but the answer is an error" "$UA" text:1042=new-secret click:1 box:"does not answer"
calls "not taken back either" passwd "protect user right" "password root blank"
rm -f "$OUT/service.log.pwlate"; has_password_again
drive "close" "$UA" close gone
echo 3 >"$OUT/pw/protect"; accounts 5 root
drive "the saved passwords cannot be kept: Yes" "$UA" has:1042 text:1042=new-secret click:1 yes:"$ASK" has:1014 none:1015 close gone
calls "the password goes, they stay as they are" passwd "protect user right" "protect user right" "password root blank"
echo 0 >"$OUT/pw/protect"; has_password_again; accounts 5 root
drive "removing the own password" "$UA" has:1042 text:1042=new-secret click:1 has:1014 none:1015 close gone
calls "checked, prepared, removed" passwd "protect user right" "password root blank"
[ "$(cat "$OUT/pw/password")" = new-secret ] && pass "checking it changed nothing" || bad "the check changed the password"

accounts 0
drive "the Welcome screen is turned off" "$UA" click:1012 checked:1055 checked:1056 enabled:1056 click:1055 disabled:1056 click:1 has:1011 close gone
./wine reg query "$WINLOGON" /v LogonType /reg:64 2>/dev/null | grep -q 0x0 && pass "LogonType is 0" || bad "LogonType is not 0"
grep -qE 'Secret|old-secret|new-secret|guess' "$OUT/service.log" "$OUT/fake.log" && bad "a password is in a log" || pass "no password in a log"

# a limited user, with a password and without
start_bus FAKE_EXTRA=root:0 FAKE_ONLY=root,dave,svc
accounts 0
drive "a limited user has the own password and picture only" "$UA" has:1014 enabled:1014 has:1016 none:1011 none:1012 none:1013 none:1015 none:1017 none:1018 none:1001 close gone
accounts 7 dave
drive "and nobody else's account" "$UA" has:1016 none:1051 shows:"Pick a task" close gone
start_bus FAKE_EXTRA=root:0 FAKE_ONLY=root,dave,svc FAKE_BLANK=root
accounts 0
drive "without a password: an administrator gives the first" "$UA" disabled:1014 enabled:1016 shows:"A computer administrator has to give it" close gone

# Ctrl+Alt+Delete; the pipes of the stand-in would lead every program's service calls to it
start_bus FAKE_EXTRA=root:0:admin FAKE_ONLY=root,dave,svc
./server/wineserver -k; sleep 2
taskmgr() { xdotool search --onlyvisible --name 'Task Manager$' >/dev/null 2>&1; }
(probe attention >/dev/null &)
drive "Windows Security with the classic logon" "Windows Security" shows:"You are logged on as" shows:"12/23/2026 8:09:10 AM" enabled:1536 enabled:1537 enabled:1535 click:1536
import -window root "$OUT/security.png"
drive "its Change Password" "Change Password" has:1542 click:2 gone
drive "its Task Manager" "Windows Security" click:1537 gone
till 80 taskmgr && pass "Task Manager opens" || bad "no Task Manager"
./server/wineserver -k; sleep 2

lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
(timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 240 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { bad "no taskbar"; echo "FAIL user-accounts-check"; exit 1; }
sleep 5; xdotool mousemove 900 500 click 1; sleep 1; xdotool key ctrl+alt+Delete
drive "Ctrl+Alt+Delete opens Windows Security" "Windows Security" has:1533
xdotool key Escape; drive "Esc closes it" "Windows Security" gone
taskmgr && bad "Task Manager is there too" || pass "and no Task Manager"
lab_step reg-welcome ./wine reg add "$WINLOGON" /v LogonType /t REG_DWORD /d 1 /f /reg:64
sleep 1; xdotool key ctrl+alt+Delete
till 80 taskmgr && pass "with the Welcome screen it opens Task Manager" || bad "with the Welcome screen: no Task Manager"
import -window root "$OUT/shell.png"

[ "$FAIL" = 0 ] && { echo "PASS user-accounts-check"; exit 0; }
echo "FAIL user-accounts-check"; exit 1
