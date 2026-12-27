#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Self-test of scripts/wex-register-profiles.sh (B221) with a fake wex-s0-run and fake accounts maps (version 1 and 2).
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
script="$here/../../scripts/wex-register-profiles.sh"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL: $*"; exit 1; }

# the fake: every call of reg.exe is one line of the log (the arguments after "reg.exe")
cat > "$T/s0run" <<'EOF'
#!/bin/bash
while [ $# -gt 0 ] && [ "$1" != reg.exe ]; do shift; done
shift
echo "$*" >> "$WEX_FAKE_LOG"
EOF
chmod +x "$T/s0run"
export WEX_S0_RUN="$T/s0run" WEX_FAKE_LOG="$T/log" WEX_MACHINE_ROOT="$T/machine" WEX_REGISTER_TEST=1
mkdir -p "$T/machine/drive_c/users"
run() { : > "$T/log"; rm -f "$T/state"; WEX_REGISTERED_STATE="$T/state" bash "$script" "$@"; }
count() { grep -c -- "$1" "$T/log"; }

# version 1: name uid key status 21 a b c rid
cat > "$T/map1" <<'EOF'
WEXACCOUNTS 1 3 1030 11 22 33
daemon 1 k1 active 21 11 22 33 1001
nobody 65534 k2 active 21 11 22 33 1002
administrator 1000 k3 active 21 11 22 33 500
bob 1001 k4 active 21 11 22 33 1029
gone 1002 k5 tombstone 21 11 22 33 1028
EOF
export WEX_ACCOUNTS_MAP="$T/map1"
run || fail "v1 run failed"
[ "$(count ProfileImagePath)" = 2 ] || { cat "$T/log"; fail "v1: want the 2 users (administrator, bob)"; }
grep -q 'ProfileList\\S-1-5-21-11-22-33-1029 /v ProfileImagePath /t REG_EXPAND_SZ /d %SystemDrive%\\users\\bob /f' "$T/log" ||
    { cat "$T/log"; fail "v1: bob's entry"; }
grep -q 'S-1-5-21-11-22-33-500 /v ProfileImagePath .*users\\administrator' "$T/log" || fail "v1: administrator's entry"
grep -q 'daemon\|-1001\|-1002\|-1028' "$T/log" && fail "v1: a system account, nobody or a tombstone was registered"
[ "$(count '/v Flags')" = 2 ] && [ "$(count '/v State')" = 2 ] || fail "v1: Flags and State"
[ -d "$T/machine/drive_c/users/bob/AppData/Local/Temp" ] && [ -d "$T/machine/drive_c/users/administrator/AppData/Local/Temp" ] ||
    fail "v1: the temporary folders (B304; scripts/test_register_profiles_temp.sh, as root, has the rest)"
[ "$(ls "$T/machine/drive_c/users" | wc -l)" = 2 ] || fail "v1: folders of others"
echo "PASS: v1 map, all accounts"

# one name
run bob || fail "run bob"
[ "$(count ProfileImagePath)" = 1 ] && grep -q 'users\\bob' "$T/log" || fail "run bob: only bob"
echo "PASS: one name"

# version 2: name uid key status kind 21 a b c rid; a domain account is LAB\alice, its folder alice
cat > "$T/map2" <<'EOF'
WEXACCOUNTS 2 3 1030 11 22 33
bob 1001 k4 active local 21 11 22 33 1029
LAB\alice 1100 k6 active domain 21 44 55 66 1107
EOF
export WEX_ACCOUNTS_MAP="$T/map2"
run 'LAB\alice' || fail "run LAB\\alice"
[ "$(count ProfileImagePath)" = 1 ] || { cat "$T/log"; fail "LAB\\alice: one entry (a backslash escape in the name must not drop it)"; }
grep -q 'S-1-5-21-44-55-66-1107 /v ProfileImagePath .*users\\alice /f' "$T/log" || { cat "$T/log"; fail "LAB\\alice: entry"; }
run || fail "v2 all"
[ "$(count ProfileImagePath)" = 2 ] || fail "v2: both accounts"
echo "PASS: v2 map, LAB\\alice"

# an account that has a folder keeps it, also one that was renamed (alice was oldalice before): its files are there
bs='\\'
cat > "$T/machine/system.reg" <<EOF
WINE REGISTRY Version 2

[Software${bs}Microsoft${bs}Windows NT${bs}CurrentVersion${bs}ProfileList${bs}S-1-5-21-11-22-33-1029] 1
"Flags"=dword:00000000
"ProfileImagePath"=str(2):"%SystemDrive%${bs}users${bs}bob"

[Software${bs}Microsoft${bs}Windows NT${bs}CurrentVersion${bs}ProfileList${bs}S-1-5-21-44-55-66-1107] 1
"ProfileImagePath"=str(2):"%SystemDrive%${bs}users${bs}oldalice"
EOF
run || fail "run with system.reg"
[ "$(count ProfileImagePath)" = 0 ] || { cat "$T/log"; fail "an account that has a folder was registered again"; }
[ -d "$T/machine/drive_c/users/oldalice/AppData/Local/Temp" ] && [ -d "$T/machine/drive_c/users/bob/AppData/Local/Temp" ] || fail "the temporary folder is not in the account's own"
echo "PASS: present entries left alone, a renamed account's too"

# the plain form that wineboot writes, and an entry that session 0 has and its saved registry has not (it is asked before anything is written)
cp "$T/machine/system.reg" "$T/system.reg.keep"; cp "$T/s0run" "$T/s0run.keep"
sed -i "s/^\"ProfileImagePath\"=str(2):\"%SystemDrive%${bs}${bs}users${bs}${bs}oldalice\"/\"ProfileImagePath\"=\"C:${bs}${bs}users${bs}${bs}oldalice\"/" "$T/machine/system.reg"
grep -q '^"ProfileImagePath"="C:' "$T/machine/system.reg" || fail "the plain form is not in the test's registry"
run || fail "the run with the plain form"
[ "$(count ProfileImagePath)" = 0 ] || { cat "$T/log"; fail "a folder in the plain form was taken for none"; }
rm "$T/machine/system.reg"
cat > "$T/s0run" <<'EOF'
#!/bin/bash
while [ $# -gt 0 ] && [ "$1" != reg.exe ]; do shift; done
shift
echo "$*" >> "$WEX_FAKE_LOG"
case "$*" in 'query '*-1107) printf '\r\nHKEY_LOCAL_MACHINE\\x\r\n    Flags    REG_DWORD    0x0\r\n    ProfileImagePath    REG_EXPAND_SZ    %%SystemDrive%%\\Users\\OldAlice\r\n' ;; esac
EOF
run || fail "the run without a saved registry"
grep -q 'S-1-5-21-44-55-66-1107 /v' "$T/log" && { cat "$T/log"; fail "session 0's own entry was overwritten"; }
grep -qx 'S-1-5-21-44-55-66-1107 OldAlice' "$T/state" && [ -d "$T/machine/drive_c/users/OldAlice/AppData/Local/Temp" ] || fail "session 0's own entry was not taken"
# session 0 does not answer: that is not "none", so nothing is written, and the next run asks again
cat > "$T/s0run" <<'EOF'
#!/bin/bash
while [ $# -gt 0 ] && [ "$1" != reg.exe ]; do shift; done
shift
echo "$*" >> "$WEX_FAKE_LOG"
[ "$1" != query ] || sleep 20
EOF
WEX_REGISTER_ASK=1 run 'LAB\alice' 2>/dev/null && fail "no answer from session 0, and the run says that all is well"
[ "$(count ProfileImagePath)" = 0 ] && [ ! -s "$T/state" ] || { cat "$T/log"; fail "an account got a folder although session 0 had not answered"; }
# session 0 cannot be reached (wex-s0-run's own error): not "none" either; reg.exe's 1 is
for status in 125 126 1; do
    printf '%s\n' '#!/bin/bash' 'while [ $# -gt 0 ] && [ "$1" != reg.exe ]; do shift; done' 'shift' 'echo "$*" >> "$WEX_FAKE_LOG"' \
        "[ \"\$1\" != query ] || exit $status" > "$T/s0run"
    run 'LAB\alice' 2>/dev/null; rc=$?
    if [ "$status" = 1 ]; then [ "$rc" = 0 ] && [ "$(count ProfileImagePath)" = 1 ] || { cat "$T/log"; fail "an account without a folder did not get one"; }
    else [ "$rc" != 0 ] && [ "$(count ProfileImagePath)" = 0 ] && [ ! -s "$T/state" ] || { cat "$T/log"; fail "status $status of the question was taken for no folder"; }
    fi
done
mv "$T/system.reg.keep" "$T/machine/system.reg"; mv "$T/s0run.keep" "$T/s0run"; rm -rf "$T/machine/drive_c/users/OldAlice"
echo "PASS: the plain form, and an entry that is not saved yet"

# a new account with the name that the renamed one had: another folder, with the computer's name, and the next one with a number
HOST=$(uname -n); HOST=${HOST%%.*}; HOST=${HOST^^}
cp "$T/map2" "$T/map4"; export WEX_ACCOUNTS_MAP="$T/map4"
echo 'oldalice 1300 k10 active local 21 11 22 33 1050' >> "$T/map4"
run || fail "the run with the old name again"
[ "$(count ProfileImagePath)" = 1 ] && grep -qF "S-1-5-21-11-22-33-1050 /v ProfileImagePath /t REG_EXPAND_SZ /d %SystemDrive%\\users\\oldalice.$HOST /f" "$T/log" ||
    { cat "$T/log"; fail "the new account has the renamed one's folder"; }
grep -qxF "S-1-5-21-11-22-33-1050 oldalice.$HOST" "$T/state" && [ -d "$T/machine/drive_c/users/oldalice.$HOST/AppData/Local/Temp" ] || fail "the new account's folder"
sed -i 's/^oldalice 1300/newname 1300/' "$T/map4"; echo 'OLDALICE 1301 k11 active local 21 11 22 33 1051' >> "$T/map4"
: > "$T/log"; WEX_REGISTERED_STATE="$T/state" bash "$script" || fail "the run with the old name a third time"
[ "$(count ProfileImagePath)" = 1 ] && grep -qF "users\\OLDALICE.$HOST.000 /f" "$T/log" || { cat "$T/log"; fail "the third account with the name"; }
export WEX_ACCOUNTS_MAP="$T/map2"
echo "PASS: the old name again"

# a second run in the same boot (state file) writes nothing even though system.reg has not caught up
: > "$T/log"; rm -f "$T/machine/system.reg"; rm -f "$T/state"
WEX_REGISTERED_STATE="$T/state" bash "$script" >/dev/null || fail "first of two"
: > "$T/log"
WEX_REGISTERED_STATE="$T/state" bash "$script" >/dev/null || fail "second of two"
[ ! -s "$T/log" ] || fail "second run wrote again"
echo "PASS: state file"

# an account added while the run is going is served by the same run (the map is read again after a pass)
cat > "$T/s0run" <<'EOF'
#!/bin/bash
while [ $# -gt 0 ] && [ "$1" != reg.exe ]; do shift; done
shift
echo "$*" >> "$WEX_FAKE_LOG"
grep -q late "$WEX_ACCOUNTS_MAP" || echo 'late 1200 k9 active local 21 11 22 33 1040' >> "$WEX_ACCOUNTS_MAP"
EOF
cp "$T/map2" "$T/map3"; export WEX_ACCOUNTS_MAP="$T/map3"
run || fail "late account run"
grep -q 'S-1-5-21-11-22-33-1040 /v ProfileImagePath' "$T/log" || { cat "$T/log"; fail "the account made meanwhile was not registered"; }
echo "PASS: account made during the run"
