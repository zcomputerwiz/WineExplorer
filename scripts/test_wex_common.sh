#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Unit tests for scripts/lib/wex-common.sh (no root needed).
# Tests wex_machine_root, wex_reg_section, and wex_prefix_needs_update.

set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
LIB="$HERE/lib/wex-common.sh"

if [ ! -f "$LIB" ]; then
    echo "FAIL: $LIB does not exist" >&2
    exit 1
fi

# Sourcing must have no side effects
output=$( . "$LIB" )
if [ -n "$output" ]; then
    echo "FAIL: sourcing $LIB produced output: $output" >&2
    exit 1
fi

. "$LIB"

TMPDIR=$(mktemp -d)
trap 'rm -rf -- "$TMPDIR"' EXIT

passed=0
failed=0

pass() {
    echo "PASS: $*"
    passed=$((passed + 1))
}

fail() {
    echo "FAIL: $*" >&2
    failed=$((failed + 1))
}

# ==============================================================================
# 1. wex_machine_root
# ==============================================================================

# 1a. Env override wins
res=$(WEX_MACHINE_ROOT="/custom/from_env" wex_machine_root)
if [ "$res" = "/custom/from_env" ]; then
    pass "wex_machine_root: env override"
else
    fail "wex_machine_root: expected '/custom/from_env', got '$res'"
fi

# 1b. Valid configuration file
CONF_VALID="$TMPDIR/valid.conf"
cat > "$CONF_VALID" <<'EOF'
group=wexsys
machine_root=/custom/machine/from_file
admin_group=wexadmins
EOF
chmod 644 "$CONF_VALID"

res=$(WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$CONF_VALID" wex_machine_root)
if [ "$res" = "/custom/machine/from_file" ]; then
    pass "wex_machine_root: valid file"
else
    fail "wex_machine_root: valid file expected '/custom/machine/from_file', got '$res'"
fi

# 1c. Duplicate key ignored -> default (/var/lib/wineexplorer/machine)
CONF_DUP="$TMPDIR/dup.conf"
cat > "$CONF_DUP" <<'EOF'
group=wexsys
machine_root=/custom/first
machine_root=/custom/second
EOF
chmod 644 "$CONF_DUP"

res=$(WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$CONF_DUP" wex_machine_root)
if [ "$res" = "/var/lib/wineexplorer/machine" ]; then
    pass "wex_machine_root: duplicate key ignored -> default"
else
    fail "wex_machine_root: duplicate key expected '/var/lib/wineexplorer/machine', got '$res'"
fi

# 1c2. A value that was cut off (no end of the line) is not taken; one that is followed by others is
printf 'group=wexsys\nmachine_root=/custom/mach' > "$TMPDIR/cut_root.conf"; chmod 644 "$TMPDIR/cut_root.conf"
res=$(WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$TMPDIR/cut_root.conf" wex_machine_root)
if [ "$res" = "/var/lib/wineexplorer/machine" ]; then
    pass "wex_machine_root: a value that was cut off is not taken"
else
    fail "wex_machine_root: a value that was cut off gave '$res'"
fi

# 1d. Unsafe mode ignored -> default
CONF_UNSAFE="$TMPDIR/unsafe.conf"
cat > "$CONF_UNSAFE" <<'EOF'
group=wexsys
machine_root=/custom/unsafe
EOF

# Test via mock stat with unsafe permissions (mode 666 / 664)
MOCK_BIN="$TMPDIR/mock_bin"
mkdir -p "$MOCK_BIN"
cat > "$MOCK_BIN/stat" <<'EOF'
#!/bin/sh
# Return UID 0 and unsafe permissions (mode 666 - writable by group and others)
echo "0 666"
EOF
chmod 755 "$MOCK_BIN/stat"

res=$(PATH="$MOCK_BIN:$PATH" WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$CONF_UNSAFE" wex_machine_root)
if [ "$res" = "/var/lib/wineexplorer/machine" ]; then
    pass "wex_machine_root: unsafe mode (666) ignored -> default"
else
    fail "wex_machine_root: unsafe mode (666) expected '/var/lib/wineexplorer/machine', got '$res'"
fi

# Group-writable (mode 664)
cat > "$MOCK_BIN/stat" <<'EOF'
#!/bin/sh
echo "0 664"
EOF
res=$(PATH="$MOCK_BIN:$PATH" WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$CONF_UNSAFE" wex_machine_root)
if [ "$res" = "/var/lib/wineexplorer/machine" ]; then
    pass "wex_machine_root: unsafe mode (664) ignored -> default"
else
    fail "wex_machine_root: unsafe mode (664) expected '/var/lib/wineexplorer/machine', got '$res'"
fi

# 1e. Missing or invalid file -> default
res=$(WEX_MACHINE_ROOT="" WEX_SYSRUN_CONF="$TMPDIR/nonexistent.conf" wex_machine_root)
if [ "$res" = "/var/lib/wineexplorer/machine" ]; then
    pass "wex_machine_root: nonexistent file -> default"
else
    fail "wex_machine_root: nonexistent file expected '/var/lib/wineexplorer/machine', got '$res'"
fi


# ==============================================================================
# 2. wex_reg_section
# ==============================================================================

REG="$TMPDIR/test.reg"
cat > "$REG" <<'EOF'
WINE REGISTRY Version 2
;; All keys relative to \\Machine

#arch=win64

[Software\\Vendor\\App] 1731234567
#time=1db33b1c5ac3a2e
"Version"="1.0.0"
"InstallDir"="C:\\Program Files\\App"
"MultiLine"=hex:01,02,03,04,\
  05,06

[Software\\Vendor\\App\\SubKey] 1731234567
"SubValue"="MustNotMatch"

[Software\\Vendor\\OtherApp] 1731234567
"OtherValue"="ShouldStopBeforeThis"

[Software] 1731234567
"RootVal"="1"
EOF

# 2a. Case-insensitive key match
out=$(wex_reg_section "$REG" 'software\vendor\app')
if grep -Fq '"Version"="1.0.0"' <<<"$out" && grep -Fq '"InstallDir"="C:\\Program Files\\App"' <<<"$out"; then
    pass "wex_reg_section: case-insensitive key match"
else
    fail "wex_reg_section: case-insensitive key did not match expected values: $out"
fi

# Case-insensitive with uppercase and doubled backslashes
out_upper=$(wex_reg_section "$REG" 'SOFTWARE\\VENDOR\\APP')
if grep -q '"Version"="1.0.0"' <<<"$out_upper"; then
    pass "wex_reg_section: uppercase and doubled backslashes match"
else
    fail "wex_reg_section: uppercase query failed: $out_upper"
fi

# Multi-line value preserved
if grep -q '05,06' <<<"$out"; then
    pass "wex_reg_section: continuation lines preserved"
else
    fail "wex_reg_section: multi-line continuation missing: $out"
fi

# 2b. Stops at the next key
if grep -q 'ShouldStopBeforeThis' <<<"$out"; then
    fail "wex_reg_section: did not stop at next key; output contains following section"
else
    pass "wex_reg_section: stops at next key"
fi

# 2c. Subkey with same prefix is not matched
if grep -q 'MustNotMatch' <<<"$out"; then
    fail "wex_reg_section: subkey with same prefix was matched"
else
    pass "wex_reg_section: subkey with same prefix not matched in section values"
fi

# Querying prefix key that has subkeys but no exact match
out_prefix=$(wex_reg_section "$REG" 'Software\Vendor')
if [ -z "$out_prefix" ]; then
    pass "wex_reg_section: prefix-only key returns empty"
else
    fail "wex_reg_section: prefix-only key returned unexpected output: $out_prefix"
fi

# Querying exact root key
out_root=$(wex_reg_section "$REG" 'Software')
if grep -q '"RootVal"="1"' <<<"$out_root" && ! grep -q '"Version"=' <<<"$out_root"; then
    pass "wex_reg_section: exact root key matched without subkeys"
else
    fail "wex_reg_section: exact root key output unexpected: $out_root"
fi

# 2d. .reg.lock shared locking
touch "$TMPDIR/.reg.lock"
out_locked=$(wex_reg_section "$REG" 'Software')
if grep -q '"RootVal"="1"' <<<"$out_locked"; then
    pass "wex_reg_section: read succeeds with .reg.lock present"
else
    fail "wex_reg_section: read failed with .reg.lock: $out_locked"
fi


# 2e. wex_reg_dword: names in any case, the exact name only, the number in decimal, nothing for what is not a DWORD or not there
printf '%s\n' 'WINE REGISTRY Version 2' '' '[Software\\Policies\\X] 1' '"AB"=dword:00000005' '"a"="text"' '"A"=dword:0000005a' '"big"=dword:ffffffff' '' \
    '[Software\\Policies\\X\\Y] 1' '"other"=dword:00000007' > "$TMPDIR/dword.reg"
res="$(wex_reg_dword "$TMPDIR/dword.reg" 'software\policies\x' ab) $(wex_reg_dword "$TMPDIR/dword.reg" 'Software\Policies\X' BIG)"
if [ "$res" = "5 4294967295" ]; then pass "wex_reg_dword: the number"; else fail "wex_reg_dword: got '$res'"; fi
if [ "$(wex_reg_dword "$TMPDIR/dword.reg" 'Software\Policies\X' a)" = 90 ]; then pass "wex_reg_dword: the DWORD, not a text of that name"; else fail "wex_reg_dword: a text"; fi
if ! res=$(wex_reg_dword "$TMPDIR/dword.reg" 'Software\Policies\X' other) && [ -z "$res" ] &&
   ! res=$(wex_reg_dword "$TMPDIR/dword.reg" 'Software\Policies' ab) && [ -z "$res" ] && ! res=$(wex_reg_dword "$TMPDIR/none.reg" X ab) && [ -z "$res" ]; then
    pass "wex_reg_dword: nothing from another key or no file"
else fail "wex_reg_dword: got '$res' from another key"; fi
# a key that is there twice, as text appended to a hive makes it: both parts count, the later value wins, as Wine loads it
printf '%s\n' '[X] 1' '"a"=dword:00000001' '' '[Y] 1' '"a"=dword:00000009' '' '[x] 2' '"b"=dword:00000002' '"A"=dword:00000003' > "$TMPDIR/twice.reg"
if [ "$(wex_reg_dword "$TMPDIR/twice.reg" X a) $(wex_reg_dword "$TMPDIR/twice.reg" X b)" = "3 2" ]; then pass "wex_reg_dword: a key twice in the file"
else fail "wex_reg_dword: a key twice in the file: $(wex_reg_section "$TMPDIR/twice.reg" X)"; fi
# a hive that wex-lastgood is putting back (the exclusive lock) is read afterwards
mkdir "$TMPDIR/locked"; printf '[X] 1\n"v"=dword:00000001\n' > "$TMPDIR/locked/system.reg"; : > "$TMPDIR/locked/.reg.lock"
if command -v flock >/dev/null 2>&1; then
    flock -x "$TMPDIR/locked/.reg.lock" sh -c 'sleep 1.5; printf "[X] 1\n\"v\"=dword:00000002\n" > "$1"' sh "$TMPDIR/locked/system.reg" &
    sleep 0.5
    if [ "$(wex_reg_dword "$TMPDIR/locked/system.reg" X v)" = 2 ]; then pass "wex_reg_dword: waits for the lock"; else fail "wex_reg_dword: does not wait for the lock"; fi
    wait
fi
# one reader: no other shipped script takes a key of a hive apart (wex-lastgood moves the whole control set, under its own lock)
if bad=$(grep -nE 'index\(l, (want|head)\)|awk .*system\.reg' "$HERE"/wex-*.sh "$HERE/../installer/scripts/"wex-*.sh 2>/dev/null); then
    fail "a hive is read without wex_reg_section: $bad"
else pass "the hives are read by wex_reg_section"; fi


# 2f. wex_accounts_records: both versions of the map; no system account, nobody or removed one
printf '%s\n' 'WEXACCOUNTS 1 3 1030 11 22 33' 'daemon 1 k1 active 21 11 22 33 1001' 'nobody 65534 k2 active 21 11 22 33 1002' \
    'bob 1001 k4 active 21 11 22 33 1029' 'gone 1002 k5 tombstone 21 11 22 33 1028' > "$TMPDIR/map1"
printf '%s\n' 'WEXACCOUNTS 2 3 1030 11 22 33' 'bob 1001 k4 active local 21 11 22 33 1029' 'LAB\alice 21100 k6 active domain 21 44 55 66 1107' \
    'LAB\old 21101 k7 tombstone domain 21 44 55 66 1108' > "$TMPDIR/map2"
if [ "$(wex_accounts_records "$TMPDIR/map1")" = "bob unknown S-1-5-21-11-22-33-1029" ] &&
   [ "$(wex_accounts_records "$TMPDIR/map2" | tr '\n' ';')" = 'bob local S-1-5-21-11-22-33-1029;LAB\alice domain S-1-5-21-44-55-66-1107;' ]; then
    pass "wex_accounts_records: versions 1 and 2"
else fail "wex_accounts_records: $(wex_accounts_records "$TMPDIR/map1"; wex_accounts_records "$TMPDIR/map2")"; fi
if bad=$(grep -n 'S-1-5-21-" \$(' "$HERE"/wex-*.sh "$HERE/../installer/scripts/"wex-*.sh 2>/dev/null); then
    fail "the accounts map is read without wex_accounts_records: $bad"
else pass "the accounts map is read by wex_accounts_records"; fi

# 2g. wex_wine_overrides: nothing asks for a download, whatever is installed; and every shipped place has overrides that are meant for it
W="$TMPDIR/winedata"; mkdir -p "$W/mono" "$W/gecko"
of() { WEX_WINE_DATA="$TMPDIR/none $W" wex_wine_overrides "$1"; }
res="$(of addons)|"; : > "$W/mono/wine-mono-11.3.0-x86.msi"; res="$res$(of addons)|"
: > "$W/gecko/wine-gecko-2.47.4-x86.msi"; res="$res$(of addons)|"; : > "$W/gecko/wine-gecko-2.47.4-x86_64.msi"; res="$res$(of addons)|$(of quiet)|"
rm "$W/mono/"*; res="$res$(of addons)"
quiet='mscoree,mshtml=;winemenubuilder.exe=d'
if [ "$res" = "$quiet|mshtml=;winemenubuilder.exe=d|mshtml=;winemenubuilder.exe=d|winemenubuilder.exe=d|$quiet|mscoree=;winemenubuilder.exe=d" ] &&
   ! wex_wine_overrides other 2>/dev/null; then pass "wex_wine_overrides"; else fail "wex_wine_overrides: $res"; fi
if [ -d "$HERE/../installer/systemd" ]; then
    # (a name of the DLL in a line that is no comment; the desktop session's own and the components' are without Mono and Gecko in them)
    res=$(cd "$HERE/.." && grep -nE '^[^#]*(mscoree|winemenubuilder)' scripts/wex-*.sh scripts/wine-explorer-*.sh scripts/setup-machine-root.sh scripts/setup-greeter.sh \
          scripts/wex-components.py installer/scripts/*.sh installer/systemd/*.service | sed 's/:[0-9]*:.*WINEDLLOVERRIDES/ /; s/^\([^ ]*\) [^a-z$]*/\1 /; s/["'"'"',].*winemenubuilder/ + winemenubuilder/; s/=d.*/=d/')
    want='scripts/wex-greeter.sh mscoree + winemenubuilder.exe=d
scripts/wine-explorer-session-common.sh winemenubuilder.exe=d
scripts/wex-components.py winemenubuilder.exe=d
installer/systemd/wex-session0-services.service appwiz.cpl + winemenubuilder.exe=d
installer/systemd/wex-session0-services.service mscoree + winemenubuilder.exe=d'
    if [ "$res" = "$want" ]; then pass "the overrides that are written out are the known ones"; else fail "overrides that wex_wine_overrides does not know: $res"; fi
    if grep -qF "\"WINEDLLOVERRIDES=$quiet\" /usr/local/bin/wex-domain-state.sh" "$HERE/../installer/systemd/wex-session0-services.service" &&
       grep -qF "WINEDLLOVERRIDES=\"$quiet\"" "$HERE/wex-greeter.sh"; then pass "the ones written out are the function's"; else fail "the ones written out differ from wex_wine_overrides quiet"; fi
fi

# ==============================================================================
# 3. wex_prefix_needs_update
# ==============================================================================

PFX="$TMPDIR/test_pfx"
mkdir -p "$PFX"
NTDLL_FILE="$TMPDIR/ntdll.so"
touch -d "2026-01-01 10:00:00" "$NTDLL_FILE"

# 3a. Prefix without .update-timestamp -> needs update (returns 0)
if WEX_NTDLL="$NTDLL_FILE" wex_prefix_needs_update "$PFX" ""; then
    pass "wex_prefix_needs_update: no .update-timestamp needs update"
else
    fail "wex_prefix_needs_update: expected 0 when .update-timestamp is missing"
fi

# 3b. Prefix timestamp newer than NTDLL -> up to date (returns 1)
touch -d "2026-01-02 10:00:00" "$PFX/.update-timestamp"
if WEX_NTDLL="$NTDLL_FILE" wex_prefix_needs_update "$PFX" "$TMPDIR/empty_machine"; then
    fail "wex_prefix_needs_update: expected 1 when prefix is newer than NTDLL"
else
    pass "wex_prefix_needs_update: prefix newer than NTDLL -> up to date"
fi

# 3c. NTDLL newer than prefix timestamp -> needs update (returns 0)
touch -d "2026-01-03 10:00:00" "$NTDLL_FILE"
if WEX_NTDLL="$NTDLL_FILE" wex_prefix_needs_update "$PFX" "$TMPDIR/empty_machine"; then
    pass "wex_prefix_needs_update: NTDLL newer than prefix -> needs update"
else
    fail "wex_prefix_needs_update: expected 0 when NTDLL is newer than prefix"
fi

# 3d. Machine root timestamp newer than prefix timestamp -> needs update (returns 0)
MACHINE_ROOT_TEST="$TMPDIR/test_machine"
mkdir -p "$MACHINE_ROOT_TEST"
touch -d "2026-01-04 10:00:00" "$PFX/.update-timestamp"
touch -d "2026-01-01 10:00:00" "$NTDLL_FILE"
touch -d "2026-01-05 10:00:00" "$MACHINE_ROOT_TEST/.update-timestamp"

if WEX_NTDLL="$NTDLL_FILE" wex_prefix_needs_update "$PFX" "$MACHINE_ROOT_TEST"; then
    pass "wex_prefix_needs_update: machine root newer than prefix -> needs update"
else
    fail "wex_prefix_needs_update: expected 0 when machine root timestamp is newer"
fi

# 3e. Prefix timestamp newer than both NTDLL and machine root -> up to date (returns 1)
touch -d "2026-01-06 10:00:00" "$PFX/.update-timestamp"
if WEX_NTDLL="$NTDLL_FILE" wex_prefix_needs_update "$PFX" "$MACHINE_ROOT_TEST"; then
    fail "wex_prefix_needs_update: expected 1 when prefix is newer than both"
else
    pass "wex_prefix_needs_update: prefix newer than both -> up to date"
fi

# 3f. wex_machine_links: the five machine folders, then the two shared hives (one list for setup and migration)
res=$(wex_machine_links | tr '\n' '|')
if [ "$res" = "drive_c/windows|drive_c/Program Files|drive_c/Program Files (x86)|drive_c/ProgramData|drive_c/users/Public|system.reg|userdef.reg|" ]; then
    pass "wex_machine_links: folders and hives"
else
    fail "wex_machine_links: got '$res'"
fi


# ==============================================================================
# 4. Domain-join detection: wex-domain-state.sh --joined
# ==============================================================================

DOMAIN_STATE_SCRIPT="$HERE/../installer/scripts/wex-domain-state.sh"
if [ -f "$DOMAIN_STATE_SCRIPT" ]; then
    FAKE_KT="$TMPDIR/fake.keytab"
    touch "$FAKE_KT"

    # Unjoined: no realm -> exits 1
    if WEX_KEYTAB="$FAKE_KT" bash "$DOMAIN_STATE_SCRIPT" --joined >/dev/null 2>&1; then
        fail "wex-domain-state.sh --joined: expected exit 1 when unjoined"
    else
        pass "wex-domain-state.sh --joined: unjoined exits 1"
    fi

    # Joined via mock testparm
    TESTPARM_BIN="$TMPDIR/testparm_bin"
    mkdir -p "$TESTPARM_BIN"
    cat > "$TESTPARM_BIN/testparm" <<'EOF'
#!/bin/sh
case "$*" in
    *security*) echo "ads" ;;
    *realm*) echo "ad.wexlab.example" ;;
    *workgroup*) echo "WEXLAB" ;;
esac
EOF
    chmod 755 "$TESTPARM_BIN/testparm"

    if PATH="$TESTPARM_BIN:$PATH" WEX_KEYTAB="$FAKE_KT" bash "$DOMAIN_STATE_SCRIPT" --joined >/dev/null 2>&1; then
        pass "wex-domain-state.sh --joined: joined exits 0"
    else
        fail "wex-domain-state.sh --joined: expected exit 0 when joined"
    fi

    # Missing keytab -> exits 1
    if PATH="$TESTPARM_BIN:$PATH" WEX_KEYTAB="$TMPDIR/nonexistent.keytab" bash "$DOMAIN_STATE_SCRIPT" --joined >/dev/null 2>&1; then
        fail "wex-domain-state.sh --joined: expected exit 1 when keytab is missing"
    else
        pass "wex-domain-state.sh --joined: missing keytab exits 1"
    fi
fi

# ==============================================================================
# B361: files are put in place whole; a sysrun.conf that was cut off is told from one that is wrong
# ==============================================================================
D="$TMPDIR/put"; mkdir "$D"; me="$(id -un):$(id -gn)"
printf 'old' > "$D/file"; printf 'new text\n' > "$TMPDIR/source"
if wex_put_file "$TMPDIR/source" "$D/file" 0640 "$me" && [ "$(cat "$D/file")" = "new text" ] && [ "$(stat -c '%a %U:%G' "$D/file")" = "640 $me" ]; then
    pass "wex_put_file: contents, owner and mode"
else fail "wex_put_file: $(stat -c '%a %U:%G' "$D/file")"; fi
printf 'target' > "$TMPDIR/target"; ln -sfn "$TMPDIR/target" "$D/link"
if wex_put_file "$TMPDIR/source" "$D/link" 0644 "$me" && [ ! -L "$D/link" ] && [ "$(cat "$TMPDIR/target")" = target ]; then
    pass "wex_put_file: a link is replaced, not followed"
else fail "wex_put_file: a link in the file's place was followed"; fi
# what fails leaves the old file and no rest
if wex_put_file "$TMPDIR/no such source" "$D/file" 0644 "$me" 2>/dev/null || wex_put_file "$TMPDIR/source" "$D/file" 0644 "no-such-account:no-such-group" 2>/dev/null; then
    fail "wex_put_file: a failure was reported as success"
elif [ "$(cat "$D/file")" = "new text" ] && [ "$(stat -c %a "$D/file")" = 640 ] && ! ls -A "$D" | grep '^\.wex-new' >/dev/null; then
    pass "wex_put_file: a failure leaves the old file and no rest"
else fail "wex_put_file: a failure changed the file or left a rest: $(ls -A "$D")"; fi
mkdir "$TMPDIR/stage"
if WEX_PUT_STAGE="$TMPDIR/stage" wex_put_file "$TMPDIR/source" "$D/staged" 0644 "$me" && [ -f "$D/staged" ] && [ -z "$(ls -A "$TMPDIR/stage")" ]; then
    pass "wex_put_file: made in another folder"
else fail "wex_put_file: WEX_PUT_STAGE"; fi
: > "$D/.wex-new.abc"; : > "$D/keep"; wex_put_clean "$D"
if [ ! -e "$D/.wex-new.abc" ] && [ -e "$D/keep" ]; then pass "wex_put_clean"; else fail "wex_put_clean: $(ls -A "$D")"; fi

C="$TMPDIR/cut.conf"; WHOLE="$TMPDIR/whole.conf"
# the lines that setup writes, taken from setup itself and run with these values
SYSRUN_WRITES=$(sed -n '/cat > "$SYSRUN_TMP\/sysrun\.conf" <<EOF/,/^        fi$/p' "$HERE/setup-machine-root.sh")
( SYSRUN_TMP="$TMPDIR"; MACHINE_GROUP=wexsys WINE_BIN=/usr/local/bin/wine WINESERVER_BIN=/usr/local/bin/wineserver MACHINE_ROOT=/var/lib/wineexplorer/machine
  ADMIN_GROUP=sudo ADMINS_USER=wexadmins BUILTIN_ADMIN=administrator SESSION0_ENABLE=1; eval "$SYSRUN_WRITES" )
mv "$TMPDIR/sysrun.conf" "$WHOLE"; chmod 644 "$WHOLE"
if [ "$(grep -c '^[a-z0-9_]*=' "$WHOLE")" -ge 10 ] && [ "$(tail -1 "$WHOLE")" = "session0_user=wexsys" ]; then pass "setup's own sysrun.conf ends with session0_user"
else fail "setup's own sysrun.conf is not as expected: $(cat "$WHOLE")"; fi
size=$(stat -c %s "$WHOLE"); wrong=
for n in $(seq 0 $((size - 1))); do   # cut anywhere
    head -c "$n" "$WHOLE" > "$C"; chmod 644 "$C"; wex_sysrun_conf_cut_off "$C" || wrong="$wrong $n"
done
if [ -z "$wrong" ]; then pass "a sysrun.conf cut off at any of its $size bytes is known as one"; else fail "not known as cut off at:$wrong"; fi
grep -vE '^(admins_user|builtin_administrator)=' "$WHOLE" | head -c 330 > "$C"   # pipefail: a short file, written at once
if wex_sysrun_conf_cut_off "$C"; then pass "cut off, without the lines that not every version writes"; else fail "a cut-off file of an older version is refused"; fi
{ head -c 200 "$WHOLE"; head -c 300 /dev/zero; } > "$C"
if wex_sysrun_conf_cut_off "$C"; then pass "cut off, the rest zero bytes"; else fail "zero bytes at the end are refused"; fi
refused() {   # refused NAME: $C is no accident
    if wex_sysrun_conf_cut_off "$C"; then fail "taken for cut off: $1"; else pass "refused: $1"; fi
}
cp "$WHOLE" "$C"; refused "a whole file"
sed 's/^admin_group=sudo$/admin_group=/' "$WHOLE" > "$C"; refused "a whole file with an empty value"
{ cat "$WHOLE"; echo "extra=1"; } > "$C"; refused "a line after the end"
printf 'group=wexsys\nadmin_group=everyone\n' > "$C"; refused "lines left out in the middle"
printf 'admin_group=everyone\n' > "$C"; refused "another first line"
printf 'group=wexsys\nloader=/tmp/x\nevil=1\n' > "$C"; refused "a line that setup does not write"
printf 'group=wexsys\ngroup=wexsys\n' > "$C"; refused "a line twice"
printf 'something else' > "$C"; refused "another text"
: > "$C"; chmod 664 "$C"; refused "empty, but the group can write it"
chmod 646 "$C"; refused "empty, but everybody can write it"
rm -f "$C"; : > "$TMPDIR/empty"; ln -s "$TMPDIR/empty" "$C"; refused "a link to an empty file"
rm -f "$C"; refused "no file"
if [ "$(id -u)" = 0 ]; then : > "$C"; chown nobody "$C"; chmod 644 "$C"; refused "empty, but another account's"; fi
# the whole decision, with the real reader: root only (the reader wants root's sysrun.conf in root's folder). WEX_TEST_READER names a built
# one; else it is built, which needs the Wine sources beside this repository's
READER_SRC="$HERE/../tools/wex-is-admin/wex-is-admin.c"
if [ "$(id -u)" = 0 ] && { [ -n "${WEX_TEST_READER:-}" ] || { [ -f "$HERE/../wine/server/accounts.c" ] && command -v cc >/dev/null 2>&1; }; }; then
    R=$(mktemp -d /var/lib/wex-common-test.XXXXXX); chmod 755 "$R"
    if { [ -n "${WEX_TEST_READER:-}" ] && install -m 755 "$WEX_TEST_READER" "$R/reader"; } || cc -O2 -o "$R/reader" "$READER_SRC" 2>"$TMPDIR/cc.log"; then
        # (the reader wants groups that exist: two that every Debian has)
        sed -e 's/^admin_group=.*/admin_group=daemon/' -e 's/^group=.*/group=bin/' "$WHOLE" > "$R/whole"; size=$(stat -c %s "$R/whole"); wrong=
        for n in $(seq 0 $((size - 1))); do
            head -c "$n" "$R/whole" > "$R/sysrun.conf"; chmod 644 "$R/sysrun.conf"
            [ "$(wex_sysrun_conf_decide "$R/reader" "$R/sysrun.conf")" = rebuild ] || wrong="$wrong $n"
        done
        # (at the end of a line before admin_group= the reader itself is content, and answers "sudo")
        grep -B99 '^machine_root=' "$R/whole" > "$R/sysrun.conf"; chmod 644 "$R/sysrun.conf"; valid=$("$R/reader" --print-group "$R/sysrun.conf") || valid=refused
        expected=sudo; getent group sudo >/dev/null || expected=refused
        if [ -z "$wrong" ] && [ "$valid" = "$expected" ]; then pass "a file cut off anywhere is rebuilt, also where the reader takes the rest for whole"
        else fail "not rebuilt when cut at:$wrong (the reader on a file without the group's line: $valid)"; fi
        cp "$R/whole" "$R/sysrun.conf"; chmod 644 "$R/sysrun.conf"
        if [ "$(wex_sysrun_conf_decide "$R/reader" "$R/sysrun.conf")" = "keep daemon" ]; then pass "a whole file keeps its group"; else fail "a whole file is not kept"; fi
        echo "group=again" >> "$R/sysrun.conf"
        if wex_sysrun_conf_decide "$R/reader" "$R/sysrun.conf" >/dev/null; then fail "a wrong whole file is taken"; else pass "a wrong whole file is refused"; fi
        # wex_sysrun_value: the same reader
        cp "$R/whole" "$R/sysrun.conf"; chmod 644 "$R/sysrun.conf"
        if [ "$(wex_sysrun_value admin_group "$R/sysrun.conf" "$R/reader")" = daemon ]; then pass "wex_sysrun_value: a value"; else fail "wex_sysrun_value: a value"; fi
        rc=0; wex_sysrun_value no_such_key "$R/sysrun.conf" "$R/reader" >/dev/null || rc=$?
        rc2=0; wex_sysrun_value group "$R/none/sysrun.conf" "$R/reader" >/dev/null || rc2=$?
        if [ "$rc $rc2" = "3 3" ]; then pass "wex_sysrun_value: status 3 without the key or the file"; else fail "wex_sysrun_value: status $rc, $rc2"; fi
        echo "admin_group=bin" >> "$R/sysrun.conf"; rc=0; out=$(wex_sysrun_value admin_group "$R/sysrun.conf" "$R/reader") || rc=$?
        if [ "$rc" = 1 ] && [ -z "$out" ]; then pass "wex_sysrun_value: a key twice is refused"; else fail "wex_sysrun_value: a key twice gave '$out', status $rc"; fi
        # root's step after session 0's start (wex-session0-switch.sh), with a process of nobody as session 0: a machine root of its own in
        # the file, and a file that the reader refuses, on which it does nothing
        runuser -u nobody -- sleep 60 & sleep 0.5; s0=$(pgrep -n -u nobody -x sleep); start=$(sed 's/.*) //' "/proc/$s0/stat" | cut -d' ' -f20)
        mkdir "$R/root"; printf '1 %s %s\n' "$s0" "$start" > "$R/root/session0.elevation"; chown nobody "$R/root/session0.elevation"
        sed -e "s|^machine_root=.*|machine_root=$R/root|" -e 's/^session0_user=.*/session0_user=nobody/' "$R/whole" > "$R/sysrun.conf"
        switch_step() {
            WEX_SWITCH_APPLIED="$R/applied" WEX_SYSRUN_CONF="$R/sysrun.conf" WEX_IS_ADMIN_HELPER="$R/reader" WEX_SESSION0_PID="$s0" WEX_SWITCH_NO_LOGIND=1 \
                bash "$HERE/wex-session0-switch.sh" 2>&1
        }
        out=$(switch_step)
        if [ -z "$out" ] && [ "$(cat "$R/applied" 2>/dev/null)" = 1 ]; then pass "wex-session0-switch: the machine root of sysrun.conf"
        else fail "wex-session0-switch: the machine root of sysrun.conf: '$out', applied '$(cat "$R/applied" 2>/dev/null)'"; fi
        echo "session0_user=nobody" >> "$R/sysrun.conf"; out=$(switch_step)
        if [ ! -e "$R/applied" ] && grep -q 'the file is refused; nothing to do' <<<"$out"; then pass "wex-session0-switch: a file with a key twice: nothing is done"
        else fail "wex-session0-switch: a file with a key twice: '$out'"; fi
        kill "$s0" 2>/dev/null; wait 2>/dev/null
        # setup without WEX_MACHINE_ROOT (the package's update) takes the root that the file names (a rollback, which finds no backup and
        # changes nothing)
        cp "$R/whole" "$R/sysrun.conf"; sed -i "s|^machine_root=.*|machine_root=$R/root|" "$R/sysrun.conf"; mkdir -m 755 "$R/backup"
        mkdir -m 700 "$R/backup/$(printf '%s' "$R/root" | sha256sum | cut -c1-16)"
        out=$(WEX_SYSRUN_CONF="$R/sysrun.conf" WEX_BACKUP_DIR="$R/backup" bash "$HERE/setup-machine-root.sh" rollback 2>&1) || true
        if grep -qF "machine root: $R/root ===" <<<"$out"; then pass "setup-machine-root: the machine root of sysrun.conf"
        else fail "setup-machine-root: the machine root of sysrun.conf: $out"; fi
        cp "$R/whole" "$R/sysrun.conf"; chmod 666 "$R/sysrun.conf"
        if wex_sysrun_conf_decide "$R/reader" "$R/sysrun.conf" >/dev/null; then fail "a file that others can write is taken"; else pass "a file that others can write is refused"; fi
    else fail "the reader does not build: $(tail -2 "$TMPDIR/cc.log")"; fi
    rm -rf -- "$R"
else echo "skipped: the decision with the real reader (needs root, and WEX_TEST_READER or cc and the Wine sources)"; fi
# one reader: no shipped script takes sysrun.conf apart by itself (setup's two loops over the old file come after the reader's answer)
if bad=$(grep -nE "(sed|awk|grep|cut) .*(sysrun\.conf|\\\$SYSRUN_CONF|\\\$CONF)\\b" "$HERE"/wex-*.sh "$HERE/setup-machine-root.sh" | grep -v ':[0-9]*: *#'); then
    fail "sysrun.conf is read without the shared reader: $bad"
else pass "sysrun.conf is read by the shared reader"; fi
if bad=$(grep -nE ':-/var/lib/wineexplorer/machine|hook WEX_MACHINE_ROOT /' "$HERE"/*.sh "$HERE/../installer/scripts/"*.sh 2>/dev/null | grep -v '/wex-lastgood\.sh:\|/test_\|{value:-'); then
    fail "a machine root that sysrun.conf does not change: $bad"
else pass "every script takes the machine root from sysrun.conf"; fi
# the join, the leave and Group Policy do nothing without a library, and with one that is older than they are
if [ -d "$HERE/../installer/scripts" ]; then
    A="$TMPDIR/alone"; mkdir -p "$A/etc/samba" "$A/bin" "$A/old" "$A/none"
    cp "$HERE/../installer/scripts/wex-domain-join.sh" "$HERE/../installer/scripts/wex-gpupdate.sh" "$A/bin/"
    sed 's/^wex_wine_overrides()/wex_no_such()/' "$LIB" > "$A/old/wex-common.sh"
    printf 'joined\n' > "$A/etc/samba/smb.conf"; printf 'first\n' > "$A/etc/samba/smb.conf.wex-pre-join"
    before=$(cd "$A/etc" && find . -type f -exec md5sum {} + | sort)
    for version in none old; do
        for call in "wex-domain-join.sh join ad.example --user a --password-stdin" "wex-domain-join.sh leave --force" "wex-gpupdate.sh" "wex-gpupdate.sh --logon alice"; do
            rc=0; out=$(WEX_LIB_DIR="$A/$version" WEX_JOIN_ETC="$A/etc" WEX_JOIN_NOROOT=1 WEX_JOIN_LOCK="$A/lock" WEX_GPO_LOCK="$A/lock" WEX_GPO_DUE="$A/due" WEX_GPO_STATE="$A/state" \
                WEX_NO_STATE_REFRESH=1 WEX_ACCOUNTS_MAP="$A/map" WEX_S0_RUN=/bin/false WEX_MACHINE_ROOT="$A/machine" timeout 20 bash "$A/bin/"$call 2>&1 </dev/null) || rc=$?
            if [ "$rc" = 1 ] && grep -q 'missing or older' <<<"$out" && [ "$(cd "$A/etc" && find . -type f -exec md5sum {} + | sort)" = "$before" ]; then
                pass "the library: $version: $call"
            else fail "the library: $version: $call: status $rc: $(tail -n 3 <<<"$out")"; fi
        done
    done
    res=$(printf 'op=leave\n' | WEX_LIB_DIR="$A/none" WEX_JOIN_ETC="$A/etc" WEX_JOIN_NOROOT=1 bash "$A/bin/wex-domain-join.sh" serve) || true
    if grep -qx 'status=31' <<<"$res" && grep -q '^message=.*missing or older' <<<"$res"; then pass "the library: the join service answers"; else fail "the library: the join service answers '$res'"; fi
fi
# the packages' scripts set up the machine root that sysrun.conf names, and setup tells the units about it
PACKAGE="$HERE/../installer/package-wine.sh"
if [ -f "$PACKAGE" ]; then
    P="$TMPDIR/package"; mkdir -p "$P/other/drive_c/windows/system32" "$P/lib"
    printf 'group=wexsys\nmachine_root=%s/other\n' "$P" > "$P/sysrun.conf"; printf 'group=wexsys\nmachine_root=%s/none\n' "$P" > "$P/none.conf"; chmod 644 "$P/"*.conf
    printf '#!/bin/sh\necho "setup $*"\n' > "$P/setup"; chmod 755 "$P/setup"
    script() {   # FIRST LINE: a script of the package from there to its end, with the paths of this test
        sed -n "$1,/^EOF\$/p" "$PACKAGE" | sed -e '/^cat > /d' -e '/^EOF$/d' -e '/^if .*fc-cache/,/^fi$/d' -e "s|/usr/local/lib/wineexplorer|$P/lib|g" -e "s|/usr/local/bin/wex-setup-machine.sh|$P/setup|g"
    }
    script '/STAGE_WINE\/DEBIAN\/postinst" <</' > "$P/wine.postinst"
    { echo '. "$LIB"'; script '/^systemctl start wexksmtuned/' | sed 1d; } > "$P/session.postinst"
    sed -i "s|/etc/systemd/system/|$P/units/|" "$P/"*.postinst
    for package in wine session; do
        cp "$LIB" "$P/lib/"
        res="$(LIB="$LIB" WEX_MACHINE_ROOT= WEX_SYSRUN_CONF="$P/sysrun.conf" sh "$P/$package.postinst" configure)|$(LIB="$LIB" WEX_MACHINE_ROOT= WEX_SYSRUN_CONF="$P/none.conf" sh "$P/$package.postinst" configure)"
        mkdir -p "$P/units/wex-session0.service.d"; : > "$P/units/wex-session0.service.d/machine-root.conf"
        res="$res$(LIB="$LIB" WEX_MACHINE_ROOT= WEX_SYSRUN_CONF="$P/none.conf" sh "$P/$package.postinst" configure)"; rm -r "$P/units"
        if [ "$res" = "setup --update|setup --update" ]; then pass "the $package package's script: the machine root of sysrun.conf"; else fail "the $package package's script: '$res'"; fi
    done
    rm "$P/lib/wex-common.sh"
    if WEX_SYSRUN_CONF="$P/none.conf" sh "$P/wine.postinst" configure > "$P/out" 2>&1; then pass "the wine package's script without the session package"
    else fail "the wine package's script without the session package: $(cat "$P/out")"; fi

    sed -n '/^machine_root_dropin()/,/^if own_machine/p' "$HERE/setup-machine-root.sh" | sed '$d' > "$P/dropins.sh"
    sed -n '/^unit_machine_root()/,/^}/p' "$HERE/setup-machine-root.sh" >> "$P/dropins.sh"
    dropins() {   # MACHINE_ROOT: what is written, and whether systemd is told
        ( MACHINE_ROOT=$1; die() { echo "Error: $*"; exit 1; }; systemctl() { echo "$*"; }
          . "$P/dropins.sh"; UNIT_DROPINS="$P/units"; machine_root_dropins; [ "$(unit_machine_root)" = "$1" ] || echo "read back as $(unit_machine_root)"
          cat "$P/units/wex-session0.service.d/machine-root.conf" 2>/dev/null || true ) | tr '\n' '|'
    }
    res="$(dropins /var/lib/wineexplorer/machine) $(dropins '/srv/a%b "c\d') $(dropins '/srv/a%b "c\d') $(dropins /var/lib/wineexplorer/machine)"
    text='[Unit]|RequiresMountsFor="/srv/a%%b \"c\\d"|[Service]|Environment="WINEPREFIX=/srv/a%%b \"c\\d"|'
    if [ "$res" = " daemon-reload|$text $text daemon-reload|" ] && [ ! -e "$P/units/wex-session0.service.d/machine-root.conf" ]; then
        pass "session 0's unit: a drop-in for another machine root, none for the default one"
    else fail "session 0's unit: $res"; fi
fi
if ! grep -q '^RequiresMountsFor=/var/lib/wineexplorer/machine$' "$HERE/../installer/systemd/wex-session0.service"; then
    fail "session 0's unit does not wait for the file system of the machine root"
else pass "session 0's unit waits for the file system of the machine root"; fi
# nothing that a power cut could leave half written: setup and the package's script have no other way to write
if bad=$(grep -nE '^\s*(\[.*\|\| *)?install -m|^\s*mv -- |> */etc/|> *"?\$SYSRUN_(CONF|DIR)' "$HERE/setup-machine-root.sh"); then
    fail "setup-machine-root.sh writes in place: $bad"
else pass "setup-machine-root.sh writes no file of the system in place"; fi
if [ ! -f "$HERE/../installer/package-wine.sh" ]; then echo "skipped: no package-wine.sh beside these scripts"
elif bad=$(sed -n '/STAGE_SESSION\/DEBIAN\/postinst/,/^EOF$/p' "$HERE/../installer/package-wine.sh" | grep -nE '>>? */etc/pam|sed -i.*pam'); then
    fail "the package's script writes PAM files in place: $bad"
else pass "the package's script writes no PAM file in place"; fi

# Summary
echo ""
echo "=== Test Summary: $passed passed, $failed failed ==="
if [ "$failed" -gt 0 ]; then
    exit 1
fi
exit 0
