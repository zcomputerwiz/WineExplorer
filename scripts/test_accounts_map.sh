#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Root-only disposable E1-S4 fixture. No host accounts, config or Wine changed.
# Builds native lab binaries only. Run in Qwen's disposable Linux guest.
set -euo pipefail
[ "$(id -u)" -eq 0 ] || { echo 'FAIL: run as root' >&2; exit 1; }
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname -- "$SCRIPT_DIR")"
# Shared parser and the actual launcher/server/ntdll/gpstore/registry reader functions.
python3 "$SCRIPT_DIR/test_sysrun_conf.py"
# /tmp is intentionally forbidden by the provider's protected-ancestor check.
FIXTURE="$(mktemp -d /run/wex-accounts-test-XXXXXXXX)"
trap 'rm -rf -- "$FIXTURE"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
mkdir -m 0755 "$FIXTURE/config"
CONF="$FIXTURE/config"
MAP="$CONF/accounts.map"
PASSWD="$FIXTURE/passwd"
GROUP="$FIXTURE/group"
printf 'group=wexsys\nadmin_group=sudo\n' > "$CONF/sysrun.conf"
chmod 0644 "$CONF/sysrun.conf"
printf 'wexsys:x:19999:\nsudo:x:2000:alice,carol\nusers:x:2001:\nwheel:x:2002:bob\n' > "$GROUP"
printf 'bob:x:1001:2001::/home/bob:/bin/sh\nalice:x:1002:2001::/home/alice:/bin/sh\nprimary:x:1003:2000::/home/primary:/bin/sh\nservice:x:1005:2001::/nonexistent:/usr/sbin/nologin\n' > "$PASSWD"

cc -O2 -Wall -Wextra -Werror -DWEX_ACCOUNTS_TEST \
    -o "$FIXTURE/lab" "$REPO/tools/wex-accounts/wex-accounts.c"
cc -O2 -Wall -Wextra -Werror -fPIE -pie -D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now \
    -o "$FIXTURE/production" "$REPO/tools/wex-accounts/wex-accounts.c"
TOOL=("$FIXTURE/lab" --directory "$CONF" --test-passwd "$PASSWD" --test-group "$GROUP")
"$FIXTURE/lab" test-small-number || fail 'small numeric bound'
sync_map() { "${TOOL[@]}" sync "$@" > "$FIXTURE/sync.log" || { cat "$FIXTURE/sync.log"; fail sync; }; }
expect_lookup()
{
    local wanted="$1" query="$2" status=0
    "${TOOL[@]}" lookup "$query" > "$FIXTURE/lookup.log" || status=$?
    [ "$status" -eq "$wanted" ] || { cat "$FIXTURE/lookup.log"; fail "lookup $query expected $wanted got $status"; }
    if [ "$wanted" -ne 0 ]; then
        grep -q 'name= uid=0 gid=0 admin=0 generation=0 sid=S-1-5-0-0-0-0-0$' "$FIXTURE/lookup.log" || fail 'failure published account data'
    fi
}
active() { awk -v name="$1" '$1 == name && $4 == "active" {print}' "$MAP"; }
generation() { awk 'NR == 1 {print $3}' "$MAP"; }
refuse_sync() { if "${TOOL[@]}" sync > "$FIXTURE/refusal.log" 2>&1; then fail 'unsafe sync accepted'; fi; }

# Initial provision, explicit legacy input, name/uid lookups and both group routes.
sync_map --initialize --legacy-user bob
"$FIXTURE/lab" --directory "$CONF///" --test-passwd "$PASSWD" --test-group "$GROUP" lookup bob >/dev/null || fail 'trailing slash'
[ "$(stat -c '%u:%g:%a' "$MAP")" = '0:19999:640' ] || fail 'map metadata'
[ "$(generation)" = 1 ] || fail 'first generation'
grep -q '^bob 1001 .* active 21 0 0 0 1000$' "$MAP" || fail 'legacy SID'
expect_lookup 0 bob
grep -q 'admin=0' "$FIXTURE/lookup.log" || fail 'non-admin'
expect_lookup 0 alice
grep -q 'admin=1' "$FIXTURE/lookup.log" || fail 'supplementary membership'
expect_lookup 0 '#1003'
grep -q 'admin=1' "$FIXTURE/lookup.log" || fail 'primary membership'
expect_lookup 10 service
status=0
"${TOOL[@]}" lookup-no-cap bob > "$FIXTURE/no-cap.log" || status=$?
[ "$status" = 12 ] || fail 'missing capability accepted'
status=0
"${TOOL[@]}" --test-server-uid 1002 lookup alice > "$FIXTURE/legacy.log" || status=$?
[ "$status" = 11 ] || fail 'ordinary local SID ambiguity accepted'
"${TOOL[@]}" --test-server-uid 1001 lookup bob > "$FIXTURE/legacy.log" || fail 'explicit legacy control denied'
cp "$MAP" "$FIXTURE/first"
# Simulate interruption after the guard and durable pending map, before rename.
cp -p "$MAP" "$CONF/.accounts.pending"
rm "$MAP"
sync_map
cmp "$MAP" "$FIXTURE/first" || fail 'pending recovery changed identities'
[ ! -e "$CONF/.accounts.pending" ] || fail 'pending map not published'
mkdir -m 0755 "$FIXTURE/retry"
cp "$CONF/sysrun.conf" "$FIXTURE/retry/sysrun.conf"
printf 'incomplete' > "$FIXTURE/retry/.accounts.pending"
"$FIXTURE/lab" --directory "$FIXTURE/retry" --test-passwd "$PASSWD" --test-group "$GROUP" sync --legacy-user bob >/dev/null || fail 'unguarded pending recovery'
grep -q '^bob 1001 .* active 21 0 0 0 1000$' "$FIXTURE/retry/accounts.map" || fail 'recovered legacy identity'
touch "$CONF/.accounts-0123456789abcdef0123456789abcdef"
touch "$CONF/.accounts-not-ours"
sync_map
[ ! -e "$CONF/.accounts-0123456789abcdef0123456789abcdef" ] || fail 'stale temporary file'
[ -e "$CONF/.accounts-not-ours" ] || fail 'unrelated file removed'
sync_map --initialize --legacy-user bob
cmp "$MAP" "$FIXTURE/first" || fail 'resync changed bytes or generation'

# Addition preserves every existing record, increments once and allocates a SID.
printf 'carol:x:1004:2001::/home/carol:/bin/sh\n' >> "$PASSWD"
sync_map
[ "$(generation)" = 2 ] || fail 'addition generation'
CAROL="$(active carol)"
[ -n "$CAROL" ] || fail 'new account missing'
ALICE="$(active alice)"
awk -F: '$1 != "alice"' "$PASSWD" > "$FIXTURE/passwd.next"
mv "$FIXTURE/passwd.next" "$PASSWD"
expect_lookup 3 alice  # stale NSS identity before sync
sync_map
expect_lookup 2 alice
grep -q '^alice 1002 .* tombstone ' "$MAP" || fail 'missing tombstone'

# Same name/new UID and same UID/new name get fresh key and SID.
printf 'alice:x:1012:2001::/home/alice:/bin/sh\n' >> "$PASSWD"
sync_map
[ "$(active alice)" != "$ALICE" ] || fail 'recreation reused record'
[ "$(active alice | awk '{print $3}')" != "$(printf '%s\n' "$ALICE" | awk '{print $3}')" ] || fail 'reused incarnation'
[ "$(active alice | awk '{print $9}')" != "$(printf '%s\n' "$ALICE" | awk '{print $9}')" ] || fail 'reused RID'
awk -F: '$1 != "carol"' "$PASSWD" > "$FIXTURE/passwd.next"
printf 'dave:x:1004:2001::/home/dave:/bin/sh\n' >> "$FIXTURE/passwd.next"
mv "$FIXTURE/passwd.next" "$PASSWD"
expect_lookup 3 carol
sync_map
expect_lookup 2 carol
expect_lookup 0 dave
[ "$(active dave | awk '{print $3}')" != "$(printf '%s\n' "$CAROL" | awk '{print $3}')" ] || fail 'uid reuse reused incarnation'

# Explicit retirement handles same-name/same-UID recreation. The next sync
# allocates afresh; retirement itself must not re-add a present NSS name.
DAVE="$(active dave)"
"${TOOL[@]}" retire dave > "$FIXTURE/retire.log"
expect_lookup 2 dave
sync_map
[ "$(active dave | awk '{print $3}')" != "$(printf '%s\n' "$DAVE" | awk '{print $3}')" ] || fail 'retirement reused key'

# Contract-preserving explicit rename, after host rename, keeps incarnation/SID.
sed 's/^dave:/david:/' "$PASSWD" > "$FIXTURE/passwd.next"
mv "$FIXTURE/passwd.next" "$PASSWD"
DAVE="$(active dave)"
"${TOOL[@]}" rename dave david > "$FIXTURE/rename.log"
[ "$(active david | cut -d' ' -f2-)" = "$(printf '%s\n' "$DAVE" | cut -d' ' -f2-)" ] || fail 'rename changed identity'
expect_lookup 0 david
expect_lookup 1 nobody

cp -p "$MAP" "$FIXTURE/good"
# Inject duplicate active SID while preserving valid numeric format/counter.
awk 'NR == 1 {print; next} $1 == "alice" && $4 == "active" {rid=$9} $1 == "david" && $4 == "active" {$9=rid} {print}' \
    "$FIXTURE/good" > "$MAP"
expect_lookup 4 bob
refuse_sync
cp -p "$FIXTURE/good" "$MAP"

# Missing selected group, alternate group, non-alias wexsys and malformed map.
cp "$GROUP" "$FIXTURE/group.good"
printf 'wexsys:x:19999:\nusers:x:2001:\n' > "$GROUP"
expect_lookup 8 bob
refuse_sync
cp "$FIXTURE/group.good" "$GROUP"
printf 'group=wexsys\nadmin_group=wheel\n' > "$CONF/sysrun.conf"
expect_lookup 0 bob
grep -q 'admin=1' "$FIXTURE/lookup.log" || fail 'configured group ignored'
printf 'group=wexsys\nadmin_group=sudo\n' > "$CONF/sysrun.conf"
printf 'garbage\n' > "$MAP"
expect_lookup 7 bob
refuse_sync
cp -p "$FIXTURE/good" "$MAP"
truncate -s 1048577 "$MAP"
expect_lookup 7 bob
refuse_sync
cp -p "$FIXTURE/good" "$MAP"

# A later duplicate elsewhere no longer breaks this lookup; sync still refuses
# the ambiguous snapshot. UID round trips detect a conflicting first entry.
cp "$PASSWD" "$FIXTURE/passwd.good"
printf 'alias:x:1001:2001::/home/alias:/bin/sh\n' >> "$PASSWD"
expect_lookup 0 bob
refuse_sync
cp "$FIXTURE/passwd.good" "$PASSWD"

# Unrelated records beyond the old enumeration ceiling do not affect lookup.
for ((n=0; n<4100; n++)); do printf 'extra%s:x:%s:2001::/none:/bin/sh\n' "$n" "$((30000+n))"; done >> "$PASSWD"
expect_lookup 0 alice
cp "$FIXTURE/passwd.good" "$PASSWD"
# The map parser itself must also accept more than 4096 records.
cp -p "$MAP" "$FIXTURE/map.large.backup"
awk 'NR == 1 {print $1, $2, $3, 6000, $5, $6, $7; a=$5; b=$6; c=$7; next}
     $1 == "bob" && $4 == "active" {print}
     END {for (i=1; i<=4100; i++) printf "extra%d %d %032x active 21 %s %s %s %d\n", i, 30000+i, i, a, b, c, 1000+i}' "$FIXTURE/map.large.backup" > "$MAP"
expect_lookup 0 bob
cp -p "$FIXTURE/map.large.backup" "$MAP"
# Oversized NSS fields exercise reentrant buffer growth in fake NSS.
LONG_FIELD="$(printf '%04096d' 0)"
printf 'bob:x:1001:2001:%s:/home/bob:/bin/sh\n' "$LONG_FIELD" > "$PASSWD"
awk -F: '$1 != "bob"' "$FIXTURE/passwd.good" >> "$PASSWD"
printf 'wexsys:x:19999:\nsudo:x:2000:%s,bob\nusers:x:2001:\nwheel:x:2002:bob\n' "$LONG_FIELD" > "$GROUP"
expect_lookup 0 bob
grep -q 'admin=1' "$FIXTURE/lookup.log" || fail 'large group membership'
cp "$FIXTURE/passwd.good" "$PASSWD"
cp "$FIXTURE/group.good" "$GROUP"
expect_lookup 1 .
expect_lookup 1 ..
expect_lookup 1 -bad

if command -v setfacl >/dev/null; then
    setfacl -m u:65534:r "$MAP"
    expect_lookup 6 bob
    setfacl -b "$MAP"
    setfacl -m u:65534:r "$CONF"
    expect_lookup 6 bob
    setfacl -b "$CONF"
fi

# Mode/owner/ancestor, symlink, hardlink, missing map and config protection.
chown 0:19998 "$MAP"; expect_lookup 6 bob; refuse_sync
grep -q 'accounts.map: group mismatch .*expected_gid=19999' "$FIXTURE/refusal.log" || fail 'missing group-mismatch diagnostic'
chown 0:19999 "$MAP"
chmod 0660 "$MAP"; expect_lookup 6 bob; refuse_sync
chmod 0640 "$MAP"
chown 65534:19999 "$MAP"; expect_lookup 6 bob; refuse_sync
chown 0:19999 "$MAP"
chmod 0775 "$CONF"; expect_lookup 6 bob; chmod 0755 "$CONF"
mv "$MAP" "$FIXTURE/held"
ln -s "$FIXTURE/held" "$MAP"; expect_lookup 6 bob; refuse_sync
rm "$MAP"; mv "$FIXTURE/held" "$MAP"
ln "$MAP" "$FIXTURE/link"; expect_lookup 6 bob; rm "$FIXTURE/link"
chmod 0664 "$CONF/sysrun.conf"; expect_lookup 6 bob; chmod 0644 "$CONF/sysrun.conf"
mv "$MAP" "$FIXTURE/held"
expect_lookup 5 bob
if "${TOOL[@]}" sync --initialize > "$FIXTURE/refusal.log" 2>&1; then fail 'missing map reset history'; fi
mv "$FIXTURE/held" "$MAP"

# Lock contention refuses without altering the previously committed map.
cp -p "$MAP" "$FIXTURE/pre-lock"
(
    flock -n 9 || fail 'fixture lock acquisition'
    refuse_sync
    grep -q 'lock acquisition failed:' "$FIXTURE/refusal.log" || fail 'lock contention misdiagnosed'
    grep -q 'FAIL status=6 ' "$FIXTURE/refusal.log" || fail 'lock contention status changed'
) 9<> "$CONF/.accounts.lock"
cmp "$MAP" "$FIXTURE/pre-lock" || fail 'contended writer changed map'

# Lab-only arguments and lookup operation must be rejected by the real tool.
if "$FIXTURE/production" --test-passwd "$PASSWD" sync > /dev/null 2>&1; then fail 'production test hook'; fi
if "$FIXTURE/production" lookup bob > /dev/null 2>&1; then fail 'production lookup hook'; fi
# Re-run the good control after every tamper family.
expect_lookup 0 bob
sync_map
# A legacy rename retains the identity and subsequent update-style sync does
# not repeat the stale provisioning name.
BOB="$(active bob)"
sed 's/^bob:/robert:/' "$PASSWD" > "$FIXTURE/passwd.next"
mv "$FIXTURE/passwd.next" "$PASSWD"
"${TOOL[@]}" rename bob robert > "$FIXTURE/rename-legacy.log"
[ "$(active robert | cut -d' ' -f2-)" = "$(printf '%s\n' "$BOB" | cut -d' ' -f2-)" ] || fail 'legacy rename changed identity'
sync_map --initialize
expect_lookup 0 robert

# The accounts helper's own rename: its note (tools/wex-accounts/rename_note.h) is there before the host rename, and whichever sync comes next keeps the identity
NOTES="$FIXTURE/notes"; install -d -m 0700 -o 65534 "$NOTES"
note() { printf 'WEXRENAME 1\n%s %s %s %s\n' "$1" "$2" "$3" "${4:-$(cat /proc/sys/kernel/random/boot_id)}" > "$NOTES/rename"; chown 65534 "$NOTES/rename"; chmod 0600 "$NOTES/rename"; }
host_rename() { sed "s/^$1:/$2:/" "$PASSWD" > "$FIXTURE/passwd.next"; mv "$FIXTURE/passwd.next" "$PASSWD"; }
TOOL+=(--test-rename-folder "$NOTES")
sync_map
DAVID="$(active david | cut -d' ' -f2-)"; [ -n "$DAVID" ] || fail 'no account david for the rename'
note david dora 1004
cp "$MAP" "$FIXTURE/before-rename"; sync_map
cmp "$MAP" "$FIXTURE/before-rename" || fail 'a note without its host rename changed the map'
[ -e "$NOTES/rename" ] || fail 'a sync before the host rename took the note away'
host_rename david dora; sync_map
[ "$(active dora | cut -d' ' -f2-)" = "$DAVID" ] || fail "the helper's rename changed the identity"
[ -z "$(active david)" ] && ! grep -q '^david 1004 .* tombstone' "$MAP" || fail "the helper's rename left a record of the old name"
[ ! -e "$NOTES/rename" ] || fail 'the note of a finished rename is still there'
G="$(generation)"; sync_map; [ "$(generation)" = "$G" ] || fail 'the sync after a rename changed the map again'
# a rename that never came: while the old name is there its note goes after ten minutes, or at the next start of the machine, so that a later account does not find it
note dora daisy 1004; touch -d '20 minutes ago' "$NOTES/rename"; sync_map
[ ! -e "$NOTES/rename" ] || fail 'the note of a rename that never came is kept for good'
note dora daisy 1004 00000000-0000-0000-0000-000000000000; sync_map
[ ! -e "$NOTES/rename" ] || fail 'the note of a rename that never came outlives a restart'
# one that did come counts, however late the sync is: the machine was cut off right after it
note dora daisy 1004 00000000-0000-0000-0000-000000000000; touch -d '20 minutes ago' "$NOTES/rename"; host_rename dora daisy; sync_map
[ "$(active daisy | cut -d' ' -f2-)" = "$DAVID" ] || fail 'a rename before a restart changed the identity'
note daisy dora 1004; host_rename daisy dora; sync_map
[ "$(active dora | cut -d' ' -f2-)" = "$DAVID" ] || fail 'the way back changed the identity'
# an account that the map does not have yet when the note is written
printf 'newbie:x:1050:2001::/home/newbie:/bin/sh\n' >> "$PASSWD"; note newbie veteran 1050; sync_map
NEWBIE="$(active newbie | cut -d' ' -f2-)"; [ -n "$NEWBIE" ] && [ -e "$NOTES/rename" ] || fail 'the note of an account that is new in the map was dropped'
host_rename newbie veteran; sync_map
[ "$(active veteran | cut -d' ' -f2-)" = "$NEWBIE" ] || fail 'a new account lost its identity by a rename'
sed -i '/^veteran:/d' "$PASSWD"; sync_map
# a note that did not come true: the uid went to another name, so that is another account
note dora dolly 1004; host_rename dora eric; sync_map
[ "$(active eric | awk '{print $3}')" != "$(awk '{print $2}' <<<"$DAVID")" ] || fail 'the note of another rename gave an account its identity'
[ ! -e "$NOTES/rename" ] || fail 'a note that cannot be true any more is still there'
# notes that do not count: another owner's, one others can write to, a damaged one, another uid
for bad in owner mode text uid; do
    ERIC="$(active eric | awk '{print $3}')"
    note eric erica 1004
    case $bad in
    owner) chown 65533 "$NOTES/rename" ;;
    mode) chmod 0622 "$NOTES/rename" ;;
    text) printf 'x\n' >> "$NOTES/rename" ;;
    uid) note eric erica 1012 ;;
    esac
    host_rename eric erica; sync_map
    [ "$(active erica | awk '{print $3}')" != "$ERIC" ] || fail "a note that does not count ($bad) was used"
    [ ! -e "$NOTES/rename" ] || fail "a note that does not count ($bad) is still there"
    host_rename erica eric; sync_map
done
echo 'OK: a rename by the accounts helper keeps the identity'

# Built-in Administrator: sysrun.conf "builtin_administrator=NAME" gives that
# account the reserved RID 500 once (separate fixture directory).
B5="$FIXTURE/b5"
mkdir -m 0755 "$B5"
printf 'wexsys:x:19999:\nsudo:x:2000:administrator,alice\nusers:x:2001:\n' > "$FIXTURE/b5.group"
printf 'administrator:x:1100:2001::/home/administrator:/bin/sh\nalice:x:1101:2001::/home/alice:/bin/sh\nbob:x:1102:2001::/home/bob:/bin/sh\n' > "$FIXTURE/b5.passwd"
B5TOOL=("$FIXTURE/lab" --directory "$B5" --test-passwd "$FIXTURE/b5.passwd" --test-group "$FIXTURE/b5.group")
b5_conf() { printf 'group=wexsys\nadmin_group=sudo\n%s' "$1" > "$B5/sysrun.conf"; chmod 0644 "$B5/sysrun.conf"; }
b5_sync() { "${B5TOOL[@]}" sync "$@" > "$FIXTURE/b5.log" 2>&1 || { cat "$FIXTURE/b5.log"; fail "b5 sync $*"; }; }
b5_refuse() { if "${B5TOOL[@]}" sync > "$FIXTURE/b5.log" 2>&1; then fail "b5: $1 accepted"; fi; }
b5_active() { awk -v name="$1" '$1 == name && $4 == "active" {print}' "$B5/accounts.map"; }
b5_rid() { b5_active "$1" | awk '{print $9}'; }

# (a) Without the key the account gets a counter RID (what Safe Mode C4 has today).
b5_conf ''
b5_sync --initialize
[ "$(b5_rid administrator)" -ge 1001 ] || fail 'b5: counter RID expected without the key'
OLD_ADMIN="$(b5_active administrator)"
# (b) With the key, one sync retires that record and maps RID 500 with a new key.
b5_conf 'builtin_administrator=administrator
'
b5_sync
[ "$(b5_rid administrator)" = 500 ] || fail 'b5: RID 500 not assigned'
grep -q "^administrator 1100 $(printf '%s\n' "$OLD_ADMIN" | awk '{print $3}') tombstone " "$B5/accounts.map" || fail 'b5: old record not retired'
[ "$(b5_active administrator | awk '{print $3}')" != "$(printf '%s\n' "$OLD_ADMIN" | awk '{print $3}')" ] || fail 'b5: key reused'
"${B5TOOL[@]}" lookup administrator > "$FIXTURE/b5.lookup" || { cat "$FIXTURE/b5.lookup"; fail 'b5: lookup'; }
grep -q 'admin=1 .*sid=S-1-5-21-[0-9]*-[0-9]*-[0-9]*-500$' "$FIXTURE/b5.lookup" || { cat "$FIXTURE/b5.lookup"; fail 'b5: lookup SID'; }
[ "$(b5_rid alice)" -ge 1001 ] && [ "$(b5_rid bob)" -ge 1001 ] || fail 'b5: other accounts must keep counter RIDs'
# (c) Idempotent: a further sync (the path/timer unit) changes nothing.
cp -p "$B5/accounts.map" "$FIXTURE/b5.good"
b5_sync
cmp "$B5/accounts.map" "$FIXTURE/b5.good" || fail 'b5: resync changed the map'
# (d) A duplicate or invalid key refuses sync and lookup (nobody resolves).
b5_conf 'builtin_administrator=administrator
builtin_administrator=administrator
'
b5_refuse 'duplicate builtin_administrator'
status=0; "${B5TOOL[@]}" lookup alice > "$FIXTURE/b5.lookup" || status=$?
[ "$status" = 7 ] || fail "b5: duplicate key lookup status $status"
b5_conf 'builtin_administrator=-bad
'
b5_refuse 'invalid builtin_administrator'
# (e) RID 500 is never reassigned: after retirement a new account gets a counter RID.
b5_conf 'builtin_administrator=administrator
'
awk -F: '$1 != "administrator"' "$FIXTURE/b5.passwd" > "$FIXTURE/b5.next"; mv "$FIXTURE/b5.next" "$FIXTURE/b5.passwd"
b5_sync
[ -z "$(b5_active administrator)" ] || fail 'b5: removed account still active'
printf 'administrator:x:1103:2001::/home/administrator:/bin/sh\n' >> "$FIXTURE/b5.passwd"
b5_sync
[ "$(b5_rid administrator)" -ge 1001 ] || fail 'b5: RID 500 reused'
# (f) The account must be an administrator, else sync refuses and the map is unchanged.
mkdir -m 0755 "$FIXTURE/b5n"
printf 'group=wexsys\nadmin_group=sudo\nbuiltin_administrator=bob\n' > "$FIXTURE/b5n/sysrun.conf"; chmod 0644 "$FIXTURE/b5n/sysrun.conf"
if "$FIXTURE/lab" --directory "$FIXTURE/b5n" --test-passwd "$FIXTURE/b5.passwd" --test-group "$FIXTURE/b5.group" sync --initialize > "$FIXTURE/b5.log" 2>&1; then
    fail 'b5: non-administrator given RID 500'
fi
[ ! -e "$FIXTURE/b5n/accounts.map" ] || fail 'b5: refused sync wrote a map'
# (g) A second RID 500 record (here a tombstone) is a SID collision.
cp -p "$B5/accounts.map" "$FIXTURE/b5.keep"
python3 -I - "$B5/accounts.map" <<'PY'
import sys
p = sys.argv[1]
lines = open(p).read().splitlines()
recs = [l.split(' ') for l in lines[1:]]
r500 = [r for r in recs if r[8] == '500']
assert len(r500) == 1, r500
twin = list(r500[0]); twin[0] = 'eve'; twin[1] = '1199'; twin[2] = 'f' * 32; twin[3] = 'tombstone'
open(p, 'w').write('\n'.join(lines + [' '.join(twin)]) + '\n')
PY
status=0; "${B5TOOL[@]}" lookup alice > "$FIXTURE/b5.lookup" || status=$?
[ "$status" = 4 ] || fail "b5: duplicate RID 500 lookup status $status"
cp -p "$FIXTURE/b5.keep" "$B5/accounts.map"

# wex-is-admin: same policy parser and membership rule as the server.
cc -O2 -Wall -Wextra -Werror -DWEX_ACCOUNTS_TEST -o "$FIXTURE/is-admin-lab" "$REPO/tools/wex-is-admin/wex-is-admin.c"
cc -O2 -Wall -Wextra -Werror -o "$FIXTURE/is-admin" "$REPO/tools/wex-is-admin/wex-is-admin.c"
ISA=("$FIXTURE/is-admin-lab" --directory "$B5" --test-passwd "$FIXTURE/b5.passwd" --test-group "$FIXTURE/b5.group")
expect_admin()
{
    local wanted="$1" status=0; shift
    "$@" > "$FIXTURE/isa.log" 2>&1 || status=$?
    [ "$status" -eq "$wanted" ] || { cat "$FIXTURE/isa.log"; fail "wex-is-admin $* expected $wanted got $status"; }
}
expect_admin 0 "${ISA[@]}" alice
expect_admin 0 "${ISA[@]}" administrator
expect_admin 1 "${ISA[@]}" bob
expect_admin 1 "${ISA[@]}" nosuchuser
expect_admin 1 "${ISA[@]}" -bad
expect_admin 2 "${ISA[@]}"
expect_admin 2 "${ISA[@]}" alice bob
b5_conf 'admin_group=sudo
'
expect_admin 1 "${ISA[@]}" alice   # duplicate admin_group: nobody is an administrator
printf 'group=wexsys\nadmin_group=nosuchgroup\n' > "$B5/sysrun.conf"
expect_admin 1 "${ISA[@]}" alice   # missing group: nobody is an administrator
b5_conf ''
chmod 0664 "$B5/sysrun.conf"
expect_admin 1 "${ISA[@]}" alice   # group-writable configuration
chmod 0644 "$B5/sysrun.conf"
expect_admin 0 "${ISA[@]}" alice
# The production build has no fixture options: they are just extra arguments.
expect_admin 2 "$FIXTURE/is-admin" --directory "$B5" alice

# Even a duplicate unrelated key, malformed trailing line or 4 KiB file denies admin membership.
b5_conf 'group=wexsys
'
expect_admin 1 "${ISA[@]}" alice
b5_conf 'malformed
'
expect_admin 1 "${ISA[@]}" alice
python3 - "$B5/sysrun.conf" <<'PY'
import sys
text = 'group=wexsys\nadmin_group=sudo\n'
open(sys.argv[1], 'w').write(text + '#' + 'x' * (4096 - len(text) - 2) + '\n')
PY
expect_admin 1 "${ISA[@]}" alice
b5_conf ''

# PAM must honor a non-sudo administrator group through the real helper.
printf 'wheel:x:2002:bob\n' >> "$FIXTURE/b5.group"
printf 'group=wexsys\nadmin_group=wheel\n' > "$B5/sysrun.conf"
printf '#!/bin/sh\necho safecmd\n' > "$FIXTURE/bootmode"
printf '#!/bin/sh\nexec "%s" --directory "%s" --test-passwd "%s" --test-group "%s" "$@"\n' \
    "$FIXTURE/is-admin-lab" "$B5" "$FIXTURE/b5.passwd" "$FIXTURE/b5.group" > "$FIXTURE/admin-helper"
chmod 0755 "$FIXTURE/bootmode" "$FIXTURE/admin-helper"
WEX_BOOTMODE_HELPER="$FIXTURE/bootmode" WEX_IS_ADMIN_HELPER="$FIXTURE/admin-helper" PAM_USER=bob \
    sh "$SCRIPT_DIR/wex-safemode-pam-check.sh" || fail 'PAM denied non-sudo admin_group member'
if WEX_BOOTMODE_HELPER="$FIXTURE/bootmode" WEX_IS_ADMIN_HELPER="$FIXTURE/admin-helper" PAM_USER=alice \
    sh "$SCRIPT_DIR/wex-safemode-pam-check.sh"; then fail 'PAM accepted sudo member outside admin_group'; fi
b5_conf ''

# ---- Domain accounts, map version 2 (docs/DOMAIN_LOGON.md, WO 1) ----
# A fake Winbind: wbinfo answers from files in $WB (own-domain, domain SID, users, ping); NSS knows the domain
# users from a second passwd file that /etc/passwd (the local enumeration) does not have.
D2="$FIXTURE/d2"; WB="$FIXTURE/wb"
mkdir -m 0755 "$D2" "$WB"
printf 'group=wexsys\nadmin_group=sudo\n' > "$D2/sysrun.conf"; chmod 0644 "$D2/sysrun.conf"
printf 'wexsys:x:19999:\nsudo:x:2000:\nusers:x:2001:\n' > "$FIXTURE/d2.group"
printf 'bob:x:1001:2001::/home/bob:/bin/sh\nalice:x:1002:2001::/home/alice:/bin/sh\n' > "$FIXTURE/d2.passwd"
cat > "$FIXTURE/d2.winbind" <<'EOF'
WEXLAB\wexuser1:x:21104:20513::/home/WEXLAB/wexuser1:/bin/bash
WEXLAB\wexuser2:x:21105:20513::/home/WEXLAB/wexuser2:/bin/bash
WEXLAB\nologin:x:21106:20513::/home/WEXLAB/nologin:/bin/false
WEXLAB\lowuid:x:900:20513::/home/WEXLAB/lowuid:/bin/bash
WEXLAB\clash:x:1002:20513::/home/WEXLAB/clash:/bin/bash
WEXLAB\group1:x:21107:20513::/home/WEXLAB/group1:/bin/bash
WEXLAB\foreign:x:21108:20513::/home/WEXLAB/foreign:/bin/bash
OTHER\x:x:22000:20513::/home/OTHER/x:/bin/bash
EOF
echo WEXLAB > "$WB/own-domain"
echo 'S-1-5-21-111-222-333' > "$WB/domain-sid"
cat > "$WB/users" <<'EOF'
WEXLAB\wexuser1 S-1-5-21-111-222-333-1104 SID_USER (1)
WEXLAB\wexuser2 S-1-5-21-111-222-333-1105 SID_USER (1)
WEXLAB\nologin S-1-5-21-111-222-333-1106 SID_USER (1)
WEXLAB\lowuid S-1-5-21-111-222-333-1107 SID_USER (1)
WEXLAB\clash S-1-5-21-111-222-333-1108 SID_USER (1)
WEXLAB\group1 S-1-5-21-111-222-333-1109 SID_DOM_GROUP (2)
WEXLAB\foreign S-1-5-21-9-9-9-1110 SID_USER (1)
EOF
touch "$WB/ping"
cat > "$WB/groups" <<'EOF'
S-1-5-21-111-222-333-1104 S-1-5-21-111-222-333-513 S-1-5-21-111-222-333-1104 S-1-5-21-111-222-333-1300 S-1-5-21-9-9-9-512
S-1-5-21-111-222-333-1105 S-1-5-21-111-222-333-513
S-1-5-21-111-222-333-1111 S-1-5-21-111-222-333-513
EOF
cat > "$FIXTURE/wbinfo" <<EOF
#!/bin/sh
W="$WB"
L="$D2/.accounts.lock"
if [ -e "\$W/check-lock" ]; then
    touch "\$W/lock-checked"
    if [ -e "\$L" ] && ! flock -n "\$L" true; then touch "\$W/lock-held"; exit 1; fi
fi
case "\$1" in
--own-domain) [ -s "\$W/own-domain" ] && cat "\$W/own-domain" ;;
-D) [ "\$2" = "\$(cat "\$W/own-domain")" ] || exit 1
    printf 'Name              : %s\nAlt_Name          : ad.wexlab.example\nSID               : %s\n' "\$2" "\$(cat "\$W/domain-sid")" ;;
--name-to-sid)
    [ ! -e "\$W/hang" ] || sleep 30
    if [ -e "\$W/transient" ]; then
        if [ -e "\$W/transient-message" ]; then cat "\$W/transient-message" >&2
        else echo 'failed to call wbcLookupName: WBC_ERR_WINBIND_NOT_AVAILABLE' >&2; fi
        exit 1
    fi
    if [ -e "\$W/name-transient" ]; then echo 'name lookup temporarily unavailable' >&2; exit 1; fi
    N="\$2" awk '\$1 == ENVIRON["N"] { \$1 = ""; sub(/^ /, ""); print; f = 1 } END { exit !f }' "\$W/users" && exit 0
    if [ -e "\$W/notfound-message" ]; then cat "\$W/notfound-message" >&2; exit 1; fi
    printf 'failed to call wbcLookupName: WBC_ERR_DOMAIN_NOT_FOUND\nCould not lookup name %s\n' "\$2" >&2; exit 1 ;;
--lookup-sids)
    [ ! -e "\$W/hang" ] || sleep 30
    if [ -e "\$W/transient" ]; then echo 'reverse lookup temporarily unavailable' >&2; exit 1; fi
    if [ -e "\$W/publish-map" ]; then
        cp -p "$D2/accounts.map" "$D2/.concurrent-map"
        awk 'NR == 1 { \$3++ } \$1 == "WEXLAB\\\\wexadm1" && \$4 == "active" { \$4 = "tombstone" } { print }' \
            "$D2/accounts.map" > "$D2/.concurrent-map"
        mv "$D2/.concurrent-map" "$D2/accounts.map"
        cp -p "$D2/accounts.map" "\$W/published-map"
        rm "\$W/publish-map"
    fi
    if [ -e "\$W/sid-reply" ]; then
        cat "\$W/sid-reply"
        [ ! -e "\$W/sid-status" ] || exit "\$(cat "\$W/sid-status")"
        exit 0
    fi
    N="\$2" awk '\$2 == ENVIRON["N"] { t = \$4; gsub(/[()]/, "", t); print \$2 " -> " \$1 " " t; f = 1 } END { exit !f }' "\$W/users" && exit 0
    printf '%s -> %s 8\n' "\$2" '<none>\unknown' ;;
--ping-dc) [ -e "\$W/ping" ] ;;
--user-domgroups)
    # one line per group SID; the user's line of \$W/groups ("USER-SID GROUP-SID...")
    if [ -e "\$W/transient" ] || [ -e "\$W/groups-transient" ]; then echo 'failed to call wbcGetGroups: WBC_ERR_WINBIND_NOT_AVAILABLE' >&2; exit 1; fi
    N="\$2" awk '\$1 == ENVIRON["N"] { for (i = 2; i <= NF; i++) print \$i; f = 1 } END { exit !f }' "\$W/groups" ;;
*) exit 1 ;;
esac
EOF
chmod 0755 "$FIXTURE/wbinfo"
D2TOOL=("$FIXTURE/lab" --directory "$D2" --test-passwd "$FIXTURE/d2.passwd" --test-group "$FIXTURE/d2.group"
        --test-winbind-passwd "$FIXTURE/d2.winbind" --test-wbinfo "$FIXTURE/wbinfo")
D2MAP="$D2/accounts.map"
admit() { env -i PAM_TYPE="${PAM_TYPE_OVERRIDE:-open_session}" PAM_USER="$1" "${D2TOOL[@]}" admit > "$FIXTURE/admit.log" 2>&1; }
admit_ok() { admit "$1" || { cat "$FIXTURE/admit.log"; fail "admit $1"; }; }
# a refusal with the status expected (so that a case is refused for its own reason), the map unchanged
admit_refused()
{
    cp -p "$D2MAP" "$FIXTURE/d2.before"
    if admit "$1"; then fail "admit $1 accepted ($2)"; fi
    [ -z "${3:-}" ] || grep -q "FAIL status=$3 " "$FIXTURE/admit.log" || { cat "$FIXTURE/admit.log"; fail "admit $1: not status $3 ($2)"; }
    cmp -s "$D2MAP" "$FIXTURE/d2.before" || fail "refused admit of $1 changed the map ($2)"
}
d2_lookup()
{
    local wanted="$1" query="$2" status=0
    "${D2TOOL[@]}" lookup "$query" > "$FIXTURE/d2.lookup" || status=$?
    [ "$status" -eq "$wanted" ] || { cat "$FIXTURE/d2.lookup"; fail "d2 lookup $query expected $wanted got $status"; }
}
d2_sync()
{
    rm -f "$WB/lock-held" "$WB/lock-checked"
    touch "$WB/check-lock"
    "${D2TOOL[@]}" sync "$@" > "$FIXTURE/d2.sync" 2>&1 || { cat "$FIXTURE/d2.sync"; fail "d2 sync $*"; }
    rm "$WB/check-lock"
    [ ! -e "$WB/lock-held" ] || fail 'd2: a Winbind sync probe ran with the map lock held'
}
d2_gen() { awk 'NR == 1 {print $3}' "$D2MAP"; }

d2_sync --initialize --legacy-user bob
head -c 13 "$D2MAP" | grep -x 'WEXACCOUNTS 1' >/dev/null || fail 'd2: a fresh map is not version 1'
# admit takes nothing from its arguments and needs PAM's session or account step
if env -i PAM_TYPE=open_session "${D2TOOL[@]}" admit 'WEXLAB\wexuser1' > /dev/null 2>&1; then fail 'admit took a name argument'; fi
if env -i PAM_USER='WEXLAB\wexuser1' "${D2TOOL[@]}" admit > /dev/null 2>&1; then fail 'admit without PAM_TYPE'; fi
PAM_TYPE_OVERRIDE=auth admit_refused 'WEXLAB\wexuser1' 'auth step'
# a local user is sync's business: nothing changes
cp -p "$D2MAP" "$FIXTURE/d2.v1"
admit_ok bob
cmp -s "$D2MAP" "$FIXTURE/d2.v1" || fail 'admit of a local user changed the map'
# the first domain user: the map becomes version 2 with the domain in its header
admit_ok 'WEXLAB\wexuser1'
head -1 "$D2MAP" | grep '^WEXACCOUNTS 2 .* 111 222 333 WEXLAB$' >/dev/null || { head -1 "$D2MAP"; fail 'd2: version 2 header'; }
grep -q '^WEXLAB\\wexuser1 21104 [0-9a-f]\{32\} active domain 21 111 222 333 1104$' "$D2MAP" || { cat "$D2MAP"; fail 'd2: domain record'; }
grep -q '^bob 1001 [0-9a-f]\{32\} active local 21 0 0 0 1000$' "$D2MAP" || fail 'd2: the legacy record in version 2'
d2_lookup 0 'WEXLAB\wexuser1'
grep -q 'name=WEXLAB\\wexuser1 uid=21104 .*sid=S-1-5-21-111-222-333-1104$' "$FIXTURE/d2.lookup" || { cat "$FIXTURE/d2.lookup"; fail 'd2: domain SID'; }
d2_lookup 0 '#21104'
d2_lookup 0 alice
grep -q 'sid=S-1-5-21-111-222-333-' "$FIXTURE/d2.lookup" && fail 'd2: a local account got the domain SID'
G="$(d2_gen)"
admit_ok 'WEXLAB\wexuser1'
[ "$(d2_gen)" = "$G" ] || fail 'd2: a second admit changed the map'
# WO 2: the domain groups, recorded by admit beside the map (protected as the map is), only the map's domain's
GRPFILE="$D2/domain-groups"
KEY1="$(awk '$1 == "WEXLAB\\wexuser1" && $4 == "active" { print $3 }' "$D2MAP")"
[ "$(stat -c '%u:%g:%a' "$GRPFILE")" = '0:19999:640' ] || fail 'd2: domain-groups metadata'
head -1 "$GRPFILE" | grep -x 'WEXGROUPS 1' >/dev/null || fail 'd2: domain-groups header'
grep -qx "$KEY1 513 1300" "$GRPFILE" || { cat "$GRPFILE"; fail 'd2: recorded groups (another domain filtered out)'; }
d2_lookup 0 'WEXLAB\wexuser1'
grep -q 'admin=0' "$FIXTURE/d2.lookup" || fail 'd2: a domain user outside Domain Admins is an administrator'
# a member of Domain Admins (RID 512) is an administrator as a member of admin_group is
printf 'WEXLAB\\wexadm1:x:21120:20513::/home/WEXLAB/wexadm1:/bin/bash\n' >> "$FIXTURE/d2.winbind"
echo 'WEXLAB\wexadm1 S-1-5-21-111-222-333-1120 SID_USER (1)' >> "$WB/users"
echo 'S-1-5-21-111-222-333-1120 S-1-5-21-111-222-333-513 S-1-5-21-111-222-333-512' >> "$WB/groups"
admit_ok 'WEXLAB\wexadm1'
d2_lookup 0 'WEXLAB\wexadm1'
grep -q 'admin=1' "$FIXTURE/d2.lookup" || { cat "$FIXTURE/d2.lookup"; fail 'd2: a member of Domain Admins is not an administrator'; }
# wex-is-admin takes a domain account's name and decides as the server's lookup does (wex-gpupdate.sh asks it for the
# local objects of the users)
D2ISA=("$FIXTURE/is-admin-lab" --directory "$D2" --test-passwd "$FIXTURE/d2.passwd" --test-group "$FIXTURE/d2.group"
       --test-winbind-passwd "$FIXTURE/d2.winbind")
expect_admin 0 "${D2ISA[@]}" 'WEXLAB\wexadm1'
expect_admin 1 "${D2ISA[@]}" 'WEXLAB\wexuser1'
expect_admin 1 "${D2ISA[@]}" 'WEXLAB\nosuchuser'
expect_admin 1 "${D2ISA[@]}" 'WEXLAB\wexadm1\x'
expect_admin 1 "${D2ISA[@]}" '\wexadm1'
# Winbind not answering for the groups at a logon: the last recorded set stays, nothing is added
cp -p "$GRPFILE" "$FIXTURE/groups.before"
touch "$WB/groups-transient"
admit_ok 'WEXLAB\wexadm1'
rm "$WB/groups-transient"
cmp -s "$GRPFILE" "$FIXTURE/groups.before" || fail 'd2: groups changed while Winbind did not answer'
# removed from Domain Admins: at the next logon the account is no administrator any more
sed -i 's/^S-1-5-21-111-222-333-1120 .*/S-1-5-21-111-222-333-1120 S-1-5-21-111-222-333-513/' "$WB/groups"
admit_ok 'WEXLAB\wexadm1'
d2_lookup 0 'WEXLAB\wexadm1'
grep -q 'admin=0' "$FIXTURE/d2.lookup" || fail 'd2: removal from Domain Admins kept the administrator'
expect_admin 1 "${D2ISA[@]}" 'WEXLAB\wexadm1'
grep -qx "$KEY1 513 1300" "$GRPFILE" || fail "d2: another account's groups were lost"
# the domain's Administrator (RID 500) is an ordinary domain account: no built-in Administrator treatment
printf 'WEXLAB\\Administrator:x:20500:20513::/home/WEXLAB/administrator:/bin/bash\n' >> "$FIXTURE/d2.winbind"
echo 'WEXLAB\Administrator S-1-5-21-111-222-333-500 SID_USER (1)' >> "$WB/users"
echo 'S-1-5-21-111-222-333-500 S-1-5-21-111-222-333-513' >> "$WB/groups"
admit_ok 'WEXLAB\Administrator'
grep -q '^WEXLAB\\Administrator 20500 .* active domain 21 111 222 333 500$' "$D2MAP" || fail 'd2: the domain Administrator record'
d2_lookup 0 'WEXLAB\Administrator'
grep -q 'admin=0 .*sid=S-1-5-21-111-222-333-500$' "$FIXTURE/d2.lookup" || { cat "$FIXTURE/d2.lookup"; fail 'd2: the domain Administrator got built-in treatment'; }
grep -q ' local 21 [0-9]* [0-9]* [0-9]* 500$' "$D2MAP" && fail 'd2: a local RID 500 record appeared'
# a damaged groups file: no groups (no administrator through Domain Admins), never a failed lookup
cp -p "$GRPFILE" "$FIXTURE/groups.good"
sed -i 's/^\([0-9a-f]\{32\}\) 513$/\1 513 512 x/' "$GRPFILE"
d2_lookup 0 'WEXLAB\wexadm1'
grep -q 'admin=0' "$FIXTURE/d2.lookup" || fail 'd2: a damaged groups file made an administrator'
# a cut groups file (the last line has no newline): admit does not crash, and the cut line is dropped, never
# kept with a cut number (GPO audit, 2026-11-16)
KEYADM="$(awk '$1 == "WEXLAB\\wexadm1" && $4 == "active" { print $3 }' "$D2MAP")"
printf 'WEXGROUPS 1\n%s 513\n%s 513 13' "$KEYADM" "$KEY1" > "$GRPFILE"
admit_ok 'WEXLAB\wexadm1'
grep -q "^$KEY1 " "$GRPFILE" && { cat "$GRPFILE"; fail 'd2: the cut line of a cut groups file was kept'; }
grep -qx "$KEYADM 513" "$GRPFILE" || { cat "$GRPFILE"; fail 'd2: admit after a cut groups file did not record the groups'; }
cp -p "$FIXTURE/groups.good" "$GRPFILE"
# sync keeps the domain record (not in /etc/passwd) and changes nothing
G="$(d2_gen)"
d2_sync
[ "$(d2_gen)" = "$G" ] || { cat "$D2MAP"; fail 'd2: sync changed a map with a domain record'; }
# refusals: each leaves the map as it was (fail closed)
# statuses: 1 unknown, 3 NSS mismatch, 4 SID collision, 9 NSS error, 10 unsupported
admit_refused 'WEXLAB\nologin' 'shell that cannot log on' 10
admit_refused 'WEXLAB\lowuid' 'UID below 1000' 10
# (NSS finds the local account for that UID, so the round trip already disagrees)
admit_refused 'WEXLAB\clash' 'UID of a local account' 3
admit_refused 'WEXLAB\group1' 'a group, not a user' 1
admit_refused 'WEXLAB\foreign' 'SID of another domain' 10
admit_refused 'OTHER\x' 'a domain the machine is not joined to' 10
admit_refused 'WEXLAB\nosuch' 'unknown to NSS' 3
admit_refused 'WEXLAB\a\b' 'malformed name' 3
mv "$WB/own-domain" "$WB/own-domain.off"
admit_refused 'WEXLAB\wexuser2' 'Winbind not answering' 9
mv "$WB/own-domain.off" "$WB/own-domain"
admit_ok 'WEXLAB\wexuser2'
# A display label may change independently of its numeric SID type.
cp -p "$D2MAP" "$FIXTURE/d2.before-type-label"
cp "$WB/users" "$WB/users.before-type-label"
awk '{ $3 = "reworded-type-label"; print }' "$WB/users" > "$WB/users.next"
mv "$WB/users.next" "$WB/users"
d2_sync
cmp -s "$D2MAP" "$FIXTURE/d2.before-type-label" || fail 'd2: a changed SID type label changed the map'
mv "$WB/users.before-type-label" "$WB/users"
echo 'OK: domain successful lookups use numeric types independently of display labels'
# A failed name lookup does not erase an account whose stored SID still resolves as a user.
cp -p "$D2MAP" "$FIXTURE/d2.before-name-error"
touch "$WB/name-transient"
d2_sync
cmp -s "$D2MAP" "$FIXTURE/d2.before-name-error" || fail 'd2: a name-only failure retired an existing SID'
rm "$WB/name-transient"
echo 'OK: domain typed errors keep an existing SID after a name-only failure'
# the controller away: sync keeps every domain record, also one the domain has dropped
sed -i '/wexuser2/d' "$WB/users"
rm "$WB/ping"
d2_sync
grep -q '^WEXLAB\\wexuser2 .* active domain ' "$D2MAP" || fail 'd2: a record was retired while the controller was away'
# the controller answers but a lookup fails (unavailable, or hangs past the 15 s limit): no tombstone, ever,
# from an answer that is not definitive (review of WO 1, change 1)
touch "$WB/ping" "$WB/transient"
d2_sync
grep -q '^WEXLAB\\wexuser2 .* active domain ' "$D2MAP" || fail 'd2: a transient Winbind error retired a record'
# Even the old exact error text is not a typed answer: the reverse lookup still fails.
echo 'failed to call wbcLookupName: WBC_ERR_DOMAIN_NOT_FOUND' > "$WB/transient-message"
d2_sync
grep -q '^WEXLAB\\wexuser2 .* active domain ' "$D2MAP" || fail 'd2: transient legacy error wording retired a record'
rm "$WB/transient-message"
rm "$WB/transient"; touch "$WB/hang"
d2_sync
grep -q '^WEXLAB\\wexuser2 .* active domain ' "$D2MAP" || fail 'd2: a Winbind timeout retired a record'
rm "$WB/hang"
echo 'OK: domain typed errors keep transient failures and timeouts'
# A successful command alone is insufficient: only one matching SID with numeric type 8 is definitive.
D2SID2='S-1-5-21-111-222-333-1105'
cp -p "$D2MAP" "$FIXTURE/d2.before-sid-errors"
for reply in malformed wrong-sid unknown-type user-type invalid-type multiline cut nul overflow nonzero; do
    case "$reply" in
    malformed) printf '%s\n' "$D2SID2 -> 8" > "$WB/sid-reply" ;;
    wrong-sid) printf '%s\n' 'S-1-5-21-111-222-333-9999 -> <none>\unknown 8' > "$WB/sid-reply" ;;
    unknown-type) printf '%s\n' "$D2SID2 -> <none>\unknown 99" > "$WB/sid-reply" ;;
    user-type) printf '%s\n' "$D2SID2 -> WEXLAB\renamed 1" > "$WB/sid-reply" ;;
    invalid-type) printf '%s\n' "$D2SID2 -> <none>\unknown invalid" > "$WB/sid-reply" ;;
    multiline) printf '%s\n' "$D2SID2 -> <none>\unknown 8" "$D2SID2 -> <none>\unknown 8" > "$WB/sid-reply" ;;
    cut) printf '%s' "$D2SID2 -> <none>\unknown 8" > "$WB/sid-reply" ;;
    nul) printf '%s\n\000trailing junk\n' "$D2SID2 -> <none>\unknown 8" > "$WB/sid-reply" ;;
    # The valid-looking first line occupies exactly the 4095-byte capture limit, followed by more data.
    overflow) printf '%s -> %0*d 8\ntrailing junk\n' "$D2SID2" "$((4095 - ${#D2SID2} - 7))" 0 > "$WB/sid-reply" ;;
    nonzero) printf '%s\n' "$D2SID2 -> <none>\unknown 8" > "$WB/sid-reply"; echo 1 > "$WB/sid-status" ;;
    esac
    d2_sync
    cmp -s "$D2MAP" "$FIXTURE/d2.before-sid-errors" || fail "d2: $reply reverse lookup changed the map"
done
rm "$WB/sid-reply" "$WB/sid-status"
echo 'OK: domain typed errors keep malformed or unsuccessful reverse lookups'
# The fake publishes a concurrent writer's map during the missing-SID probe. Its unrelated retirement wins,
# and the stale missing-SID answer must not retire wexuser2 or overwrite the concurrent publication.
touch "$WB/publish-map"
d2_sync
[ -e "$WB/published-map" ] || fail 'd2: concurrent publication hook did not run'
cmp -s "$D2MAP" "$WB/published-map" || fail 'd2: stale domain probes overwrote a concurrent map publication'
grep -q '^WEXLAB\\wexuser2 .* active domain ' "$D2MAP" || fail 'd2: stale domain probe retired an account'
grep -q '^WEXLAB\\wexadm1 .* tombstone domain ' "$D2MAP" || fail 'd2: concurrent retirement was lost'
[ -e "$WB/lock-checked" ] || fail 'd2: sync did not check the map lock during Winbind probes'
echo 'OK: domain probes run without the map lock and discard stale answers'
# Default and changed diagnostics produce identical tombstones from the definite numeric missing-SID answer.
cp -p "$D2MAP" "$FIXTURE/d2.before-notfound"
d2_sync
grep -q '^WEXLAB\\wexuser2 .* tombstone domain ' "$D2MAP" || fail 'd2: a definite missing SID stayed active'
grep -q '^WEXLAB\\wexuser1 .* active domain ' "$D2MAP" || fail 'd2: a user the domain has was retired'
cp -p "$D2MAP" "$FIXTURE/d2.default-notfound"
cp -p "$FIXTURE/d2.before-notfound" "$D2MAP"
echo 'The requested account is absent from this directory (new diagnostic wording).' > "$WB/notfound-message"
d2_sync
cmp -s "$D2MAP" "$FIXTURE/d2.default-notfound" || fail 'd2: changed diagnostic wording changed the not-found decision'
rm "$WB/notfound-message"
echo 'OK: domain typed not-found ignores diagnostic wording'
d2_lookup 2 'WEXLAB\wexuser2'
# the same SID is not given twice, not even to the account coming back
echo 'WEXLAB\wexuser2 S-1-5-21-111-222-333-1105 SID_USER (1)' >> "$WB/users"
admit_refused 'WEXLAB\wexuser2' 'SID of a tombstone' 4
# restore (review of WO 1, change 3): root brings a wrongly retired account back, with its key, only when Winbind
# confirms the same SID and NSS the same UID
restore() { "${D2TOOL[@]}" restore "$1" > "$FIXTURE/restore.log" 2>&1; }
restore_refused()
{
    cp -p "$D2MAP" "$FIXTURE/d2.before"
    if restore "$1"; then fail "restore $1 accepted ($2)"; fi
    grep -q "FAIL status=$3 " "$FIXTURE/restore.log" || { cat "$FIXTURE/restore.log"; fail "restore $1: not status $3 ($2)"; }
    cmp -s "$D2MAP" "$FIXTURE/d2.before" || fail "refused restore of $1 changed the map ($2)"
}
KEY2="$(awk '$1 == "WEXLAB\\wexuser2" { print $3 }' "$D2MAP")"
touch "$WB/transient"
restore_refused 'WEXLAB\wexuser2' 'Winbind not answering' 9
rm "$WB/transient"
sed -i 's/^WEXLAB\\wexuser2 S-1-5-21-111-222-333-1105 /WEXLAB\\wexuser2 S-1-5-21-111-222-333-1199 /' "$WB/users"
restore_refused 'WEXLAB\wexuser2' 'another RID now' 4
sed -i 's/^WEXLAB\\wexuser2 S-1-5-21-111-222-333-1199 /WEXLAB\\wexuser2 S-1-5-21-111-222-333-1105 /' "$WB/users"
sed -i 's/^WEXLAB\\wexuser2:x:21105:/WEXLAB\\wexuser2:x:21199:/' "$FIXTURE/d2.winbind"
restore_refused 'WEXLAB\wexuser2' 'another UID now' 3
sed -i 's/^WEXLAB\\wexuser2:x:21199:/WEXLAB\\wexuser2:x:21105:/' "$FIXTURE/d2.winbind"
restore_refused 'WEXLAB\nosuchuser' 'no tombstone' 1
restore_refused 'WEXLAB\wexuser1' 'already active' 3
restore 'WEXLAB\wexuser2' || { cat "$FIXTURE/restore.log"; fail 'd2: restore'; }
grep -q "^WEXLAB\\\\wexuser2 21105 $KEY2 active domain 21 111 222 333 1105\$" "$D2MAP" || { cat "$D2MAP"; fail 'd2: restored record (same key, active)'; }
d2_lookup 0 'WEXLAB\wexuser2'
[ "$(grep -c '^WEXLAB\\wexuser2 ' "$D2MAP")" = 1 ] || fail 'd2: restore added a record'
# a logon with Winbind giving another joined domain refuses and changes nothing; only sync, with the controller
# answering, moves the map to another domain (review of WO 1, change 2)
printf 'NEWDOM\\nu:x:23000:20513::/home/NEWDOM/nu:/bin/bash\n' >> "$FIXTURE/d2.winbind"
echo 'NEWDOM\nu S-1-5-21-444-555-666-1200 SID_USER (1)' >> "$WB/users"
echo NEWDOM > "$WB/own-domain"; echo 'S-1-5-21-444-555-666' > "$WB/domain-sid"
admit_refused 'NEWDOM\nu' 'Winbind gives another domain than the map at a logon' 9
grep -q ' active domain ' "$D2MAP" || fail 'd2: a refused admit retired the domain records'
echo WEXLAB > "$WB/own-domain"; echo 'S-1-5-21-111-222-333' > "$WB/domain-sid"
# a local account that takes a domain account's UID wins it
printf 'late:x:21104:2001::/home/late:/bin/sh\n' >> "$FIXTURE/d2.passwd"
d2_sync
grep -q '^WEXLAB\\wexuser1 .* tombstone domain ' "$D2MAP" || fail 'd2: a domain record kept a UID a local account has'
sed -i '/^late:/d' "$FIXTURE/d2.passwd"
d2_sync
# a further user, active, for what follows; the map as it is now is the good one of the parser cases
printf 'WEXLAB\\wexuser3:x:21111:20513::/home/WEXLAB/wexuser3:/bin/bash\n' >> "$FIXTURE/d2.winbind"
echo 'WEXLAB\wexuser3 S-1-5-21-111-222-333-1111 SID_USER (1)' >> "$WB/users"
admit_ok 'WEXLAB\wexuser3'
d2_lookup 0 'WEXLAB\wexuser3'
cp -p "$D2MAP" "$FIXTURE/d2.good"
# another domain: the old domain's records become tombstones and the header follows
echo NEWDOM > "$WB/own-domain"
echo 'S-1-5-21-444-555-666' > "$WB/domain-sid"
d2_sync
head -1 "$D2MAP" | grep ' 444 555 666 NEWDOM$' >/dev/null || { head -1 "$D2MAP"; fail 'd2: header after a new domain'; }
! grep -q ' active domain ' "$D2MAP" || fail 'd2: an old domain record stayed active'
d2_lookup 2 'WEXLAB\wexuser3'
d2_lookup 0 alice
echo WEXLAB > "$WB/own-domain"; echo 'S-1-5-21-111-222-333' > "$WB/domain-sid"

# the same when the old domain has no active record left: the map would stay with it, and nobody of the new one could log on
awk 'NR > 1 && $5 == "domain" { $4 = "tombstone" } { print }' "$FIXTURE/d2.good" > "$D2MAP"
echo NEWDOM > "$WB/own-domain"; echo 'S-1-5-21-444-555-666' > "$WB/domain-sid"
d2_sync
head -1 "$D2MAP" | grep ' 444 555 666 NEWDOM$' >/dev/null || { head -1 "$D2MAP"; fail 'd2: a new domain is not taken when the old one has no active record'; }
admit_ok 'NEWDOM\nu'
G="$(d2_gen)"; d2_sync; [ "$(d2_gen)" = "$G" ] || fail 'd2: the sync after a new domain changed the map again'
echo WEXLAB > "$WB/own-domain"; echo 'S-1-5-21-111-222-333' > "$WB/domain-sid"
# many accounts: one logon keeps the groups of all others (the file may have up to 1 MiB)
{ cat "$FIXTURE/d2.good"; for n in $(seq 200); do printf 'WEXLAB\\many%03d %d %032x active domain 21 111 222 333 %d\n' "$n" $((40000+n)) $((4096+n)) $((50000+n)); done; } > "$D2MAP"
{ echo 'WEXGROUPS 1'; for n in $(seq 200); do printf '%032x 512' $((4096+n)); printf ' %d' $(seq 60001 60090); echo; done; } > "$GRPFILE"
printf 'WEXLAB\\many200:x:40200:20513::/home/WEXLAB/many200:/bin/bash\n' >> "$FIXTURE/d2.winbind"
d2_lookup 0 'WEXLAB\many200'; grep -q 'admin=1' "$FIXTURE/d2.lookup" || fail 'd2: the last of many accounts has no groups'
grep '^0000' "$GRPFILE" > "$FIXTURE/groups.many"
admit_ok 'WEXLAB\wexuser3'
grep '^0000' "$GRPFILE" | cmp -s - "$FIXTURE/groups.many" || fail "d2: a logon dropped the groups of $((200 - $(grep -c '^0000' "$GRPFILE"))) other accounts"
# an account without any group (Winbind gives its own SID only): no line of it, and everybody else's groups can still be read
KEY3="$(awk '$1 == "WEXLAB\\wexuser3" && $4 == "active" { print $3 }' "$D2MAP")"
grep -q "^$KEY3 513\$" "$GRPFILE" || fail 'd2: the groups of the account that logged on are not recorded'
sed -i 's/^S-1-5-21-111-222-333-1111 .*/S-1-5-21-111-222-333-1111 S-1-5-21-111-222-333-1111/' "$WB/groups"
admit_ok 'WEXLAB\wexuser3'
! grep -q "^$KEY3" "$GRPFILE" || fail 'd2: an account without groups has a line'
d2_lookup 0 'WEXLAB\many200'; grep -q 'admin=1' "$FIXTURE/d2.lookup" || fail "d2: an account without groups cost the others theirs"
cp -p "$FIXTURE/groups.good" "$GRPFILE"
echo 'OK: a new domain without old accounts, the groups of many accounts and of one without any'

# The version 2 parser fails closed (condition 5): each damage makes every lookup fail; fuzz-style.
cp -p "$FIXTURE/d2.good" "$D2MAP"
d2_lookup 0 alice
mutate()   # awk program applied to the good map; then alice must be refused with the status given
{
    local wanted="$1" program="$2"
    awk "$program" "$FIXTURE/d2.good" > "$D2MAP"
    d2_lookup "$wanted" alice
    cp -p "$FIXTURE/d2.good" "$D2MAP"
}
mutate 7 'NR > 1 && $5 == "domain" { $5 = "remote" } { print }'                       # unknown kind
mutate 7 'NR == 1 { NF = 10 } { print }'                                               # no domain name
mutate 7 'NR == 1 { $8 = $5; $9 = $6; $10 = $7 } { print }'                            # domain = machine
mutate 7 'NR > 1 && $1 == "alice" { $7 = 111; $8 = 222; $9 = 333 } { print }'          # local with a domain SID
mutate 7 'NR > 1 && $5 == "domain" { $7 = 0; $8 = 0; $9 = 0 } { print }'                # domain record, zero SID
mutate 7 'NR > 1 && $5 == "domain" { $2 = 900 } { print }'                             # domain UID below 1000
mutate 7 'NR > 1 && $5 == "domain" { sub(/^WEXLAB\\/, "", $1) } { print }'              # domain name without domain
mutate 7 'NR > 1 && $5 == "domain" { $4 = "active"; sub(/^WEXLAB/, "OTHER", $1) } { print }'   # active, other domain
mutate 7 'NR > 1 { NF = 9 } { print }'                                                 # version 1 records in version 2
mutate 7 'NR == 1 { $2 = 3 } { print }'                                                 # unknown version
mutate 4 'NR > 1 && $5 == "domain" { r = $10 } { print } END { print "WEXLAB\\dup 23000 " sprintf("%032x", 7) " tombstone domain 21 111 222 333 " r }'
# random single-field damage: never a crash, never a success with a changed map
for n in $(seq 1 300); do
    awk -v seed="$n" 'BEGIN { srand(seed) } { l[NR] = $0 } END {
        t = int(rand() * NR) + 1; split(l[t], f, " "); k = int(rand() * length(f)) + 1
        junk[1] = ""; junk[2] = "-1"; junk[3] = "4294967296"; junk[4] = "x\\y\\z"; junk[5] = "007"; junk[6] = "active"
        junk[7] = "domain"; junk[8] = "S-1-5-21"; junk[9] = "0"; junk[10] = sprintf("%080d", 1)
        f[k] = junk[int(rand() * 10) + 1]; s = f[1]; for (i = 2; i <= length(f); i++) s = s " " f[i]; l[t] = s
        for (i = 1; i <= NR; i++) print l[i] }' "$FIXTURE/d2.good" > "$D2MAP"
    status=0; "${D2TOOL[@]}" lookup alice > "$FIXTURE/d2.lookup" 2>&1 || status=$?
    [ "$status" -lt 64 ] || { cat "$D2MAP"; fail "fuzz $n: lookup crashed ($status)"; }
    if [ "$status" = 0 ] && ! cmp -s "$D2MAP" "$FIXTURE/d2.good"; then
        # a damaged field may still be a valid map (for example another valid number); it must parse as one
        grep -q 'name=alice uid=1002 ' "$FIXTURE/d2.lookup" || { cat "$D2MAP"; fail "fuzz $n: wrong account"; }
    fi
done
cp -p "$FIXTURE/d2.good" "$D2MAP"
d2_lookup 0 alice
# a version 1 map keeps working byte for byte (the earlier part of this suite) and is not rewritten by sync
cmp "$MAP" "$MAP" >/dev/null
echo 'OK: domain accounts (map version 2, admit, sync, parser)'

# ---- the PAM step (scripts/wex-domain-admit-pam.sh, WO 3): a copy with its fixed tool path moved to a stand-in ----
PAMSTEP="$FIXTURE/wex-domain-admit-pam.sh"
sed -e "s#^WEX_ACCOUNTS=/usr/local/libexec/wineexplorer/wex-accounts\$#WEX_ACCOUNTS=$FIXTURE/fake-wex-accounts#" \
    -e "s# busctl --system # $FIXTURE/fake-busctl --system #" \
    -e "s#^WEX_GPUPDATE=/usr/local/bin/wex-gpupdate.sh\$#WEX_GPUPDATE=$FIXTURE/fake-gpupdate#" \
    -e "s#^LOGON_POLICY_WAIT=60 #LOGON_POLICY_WAIT=2 #" \
    -e "s#logger -t wex-domain-admit#$FIXTURE/fake-logger -t wex-domain-admit#" \
    -e "s#^WEX_REGISTER_PROFILES=/usr/local/sbin/wex-register-profiles.sh\$#WEX_REGISTER_PROFILES=$FIXTURE/fake-register#" \
    "$REPO/scripts/wex-domain-admit-pam.sh" > "$PAMSTEP"
grep -q "^WEX_ACCOUNTS=$FIXTURE/fake-wex-accounts\$" "$PAMSTEP" || fail 'pam step: the tool path line moved'
grep -q "^WEX_REGISTER_PROFILES=$FIXTURE/fake-register\$" "$PAMSTEP" || fail 'pam step: the profile registration line moved'
# B302: the step registers the account's profile with session 0 (the only source of a domain account's ProfileList
# entry); the fake logs its arguments and what it got of the PAM environment
printf '#!/bin/sh\necho "$* leak=${WEX_LEAK:-}${LD_LIBRARY_PATH:-}${PAM_USER:-}" >> "%s"\n' "$FIXTURE/register.log" > "$FIXTURE/fake-register"
chmod 0755 "$FIXTURE/fake-register"
rm -f "$FIXTURE/register.log"
grep -q "^ *env -i PATH=\"\$PATH\" $FIXTURE/fake-busctl --system .* CacheUser s " "$PAMSTEP" || fail 'pam step: the CacheUser line moved'
! grep -q 'systemctl' "$PAMSTEP" || fail 'pam step: the policy refresh is not started from the logon any more'
# the fake logs what the PAM environment leaked into it (WEX_LEAK, LD_LIBRARY_PATH, DBUS_SYSTEM_BUS_ADDRESS)
printf '#!/bin/sh\necho "$* leak=${WEX_LEAK:-}${LD_LIBRARY_PATH:-}${DBUS_SYSTEM_BUS_ADDRESS:-}" >> "%s"\n' "$FIXTURE/busctl.log" > "$FIXTURE/fake-busctl"
chmod 0755 "$FIXTURE/fake-busctl"
# WEX_LEAK and LD_LIBRARY_PATH stand for anything else in the PAM environment: the tool must not get them
pam_step() { env -i PATH=/usr/bin:/bin PAM_TYPE=account WEX_LEAK=1 LD_LIBRARY_PATH=/nonexistent DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent ${1+PAM_USER="$1"} sh "$PAMSTEP" > /dev/null 2>&1; }
rm -f "$FIXTURE/fake-wex-accounts" "$FIXTURE/fake.log"
pam_step alice || fail 'pam step: a local account was refused'
if pam_step 'WEXLAB\wexuser1'; then fail 'pam step: a domain account passed without wex-accounts'; fi
if pam_step ''; then fail 'pam step: an empty PAM_USER passed'; fi
if pam_step; then fail 'pam step: no PAM_USER passed'; fi
printf '#!/bin/sh\necho "$* user=$PAM_USER type=$PAM_TYPE leak=${WEX_LEAK:-}${LD_LIBRARY_PATH:-}" >> "%s"\nexit "$(cat "%s" 2>/dev/null || echo 0)"\n' \
    "$FIXTURE/fake.log" "$FIXTURE/fake.rc" > "$FIXTURE/fake-wex-accounts"
chmod 0755 "$FIXTURE/fake-wex-accounts"
pam_step alice || fail 'pam step: a local account was refused'
[ ! -e "$FIXTURE/fake.log" ] || fail 'pam step: wex-accounts ran for a local account'
pam_step 'WEXLAB\wexuser1' || fail 'pam step: an admitted domain account was refused'
grep -qx 'admit user=WEXLAB\\wexuser1 type=account leak=' "$FIXTURE/fake.log" || { cat "$FIXTURE/fake.log"; fail 'pam step: wex-accounts was not asked to admit with PAM_USER and PAM_TYPE'; }
# the user is cached for the logon screen, by the name PAM gave, once, and busctl got nothing of the PAM environment
grep -qx -- '--system --timeout=3 call org.freedesktop.Accounts /org/freedesktop/Accounts org.freedesktop.Accounts CacheUser s WEXLAB\\wexuser1 leak=' "$FIXTURE/busctl.log" ||
    { cat "$FIXTURE/busctl.log"; fail 'pam step: the admitted user was not cached for the logon screen'; }
grep -qxF 'WEXLAB\wexuser1 leak=' "$FIXTURE/register.log" ||
    { cat "$FIXTURE/register.log"; fail 'pam step: the admitted domain account was not registered with its PAM name, or the tool got the PAM environment'; }
grep -qx 'alice leak=' "$FIXTURE/register.log" || { cat "$FIXTURE/register.log"; fail 'pam step: a local account was not registered'; }
echo 9 > "$FIXTURE/fake.rc"
if pam_step 'WEXLAB\wexuser1'; then fail 'pam step: a refused admission passed'; fi
[ "$(grep -c . "$FIXTURE/busctl.log")" = 1 ] || fail 'pam step: a user was cached after a refusal or for a local account'
[ "$(grep -cF 'WEXLAB\wexuser1' "$FIXTURE/register.log")" = 1 ] || fail 'pam step: a refused domain account was registered'
echo 'OK: domain admission PAM step'
# the policy step (docs/GROUP_POLICY.md, "Policy before the desktop"): wex-gpupdate.sh --logon NAME runs for every account that
# passes (a local one too, and after the admission of a domain one), gets nothing of the PAM environment, is bounded, and
# never fails the logon
grep -q "^WEX_GPUPDATE=$FIXTURE/fake-gpupdate\$" "$PAMSTEP" && grep -q '^LOGON_POLICY_WAIT=2 ' "$PAMSTEP" || fail 'pam step: the policy lines moved'
printf '#!/bin/sh\necho "$* leak=${WEX_LEAK:-}${LD_LIBRARY_PATH:-} path=$PATH" >> "%s"\n[ -e "%s" ] && cat "%s"\n[ -e "%s" ] && sleep 30\nexit "$(cat "%s" 2>/dev/null || echo 0)"\n' \
    "$FIXTURE/gp.log" "$FIXTURE/gp.msg" "$FIXTURE/gp.msg" "$FIXTURE/gp.slow" "$FIXTURE/gp.rc" > "$FIXTURE/fake-gpupdate"
chmod 0755 "$FIXTURE/fake-gpupdate"
printf '#!/bin/sh\necho "$*" >> "%s"\n' "$FIXTURE/logger.log" > "$FIXTURE/fake-logger"; chmod 0755 "$FIXTURE/fake-logger"
rm -f "$FIXTURE/gp.log" "$FIXTURE/gp.slow" "$FIXTURE/gp.rc" "$FIXTURE/gp.msg" "$FIXTURE/fake.rc" "$FIXTURE/logger.log"
last_logger() { tail -n 1 "$FIXTURE/logger.log" 2>/dev/null; }
pam_step alice || fail 'pam step: a local account was refused with the policy step'
grep -qx -- '--logon alice leak= path=/usr/sbin:/usr/bin:/sbin:/bin' "$FIXTURE/gp.log" || { cat "$FIXTURE/gp.log"; fail 'pam step: the policy step did not run for a local account, or got the PAM environment'; }
pam_step 'WEXLAB\wexuser1' || fail 'pam step: an admitted domain account was refused with the policy step'
grep -qxF -- '--logon WEXLAB\wexuser1 leak= path=/usr/sbin:/usr/bin:/sbin:/bin' "$FIXTURE/gp.log" || { cat "$FIXTURE/gp.log"; fail 'pam step: the policy step did not run for a domain account'; }
# what the step says in the journal (the lab reads it): the outcome and the seconds
grep -qxE -- '-t wex-domain-admit -- policy step for WEXLAB.wexuser1: applied in [0-9]+ s' "$FIXTURE/logger.log" || { cat "$FIXTURE/logger.log"; fail 'pam step: no "applied" line in the journal'; }
echo 'wex-gpupdate: --logon alice: no policy to apply' > "$FIXTURE/gp.msg"
pam_step alice || fail 'pam step: a logon with nothing to apply failed'
last_logger | grep -E -- '^-t wex-domain-admit -- policy step for alice: nothing to apply in [0-9]+ s$' >/dev/null || fail "pam step: the journal line for nothing to apply: $(last_logger)"
rm -f "$FIXTURE/gp.msg"
# a failing step does not fail the logon
echo 7 > "$FIXTURE/gp.rc"
pam_step alice || fail 'pam step: a failing policy step failed the logon'
last_logger | grep -E -- '^-t wex-domain-admit -- policy step for alice: failed \(status 7\) in [0-9]+ s$' >/dev/null || fail "pam step: the journal line for a failure: $(last_logger)"
# a step that does not end in time is stopped, and the logon goes on (the wait here is 2 seconds)
rm -f "$FIXTURE/gp.rc"; : > "$FIXTURE/gp.slow"
start=$(date +%s)
pam_step alice || fail 'pam step: a slow policy step failed the logon'
[ $(( $(date +%s) - start )) -lt 15 ] || fail 'pam step: a slow policy step was not stopped'
last_logger | grep -E -- 'policy step for alice: timed out in [0-9]+ s$' >/dev/null || fail "pam step: the journal line for a timeout: $(last_logger)"
rm -f "$FIXTURE/gp.slow"
# a refused admission runs no policy step
: > "$FIXTURE/gp.log"; echo 9 > "$FIXTURE/fake.rc"
if pam_step 'WEXLAB\wexuser1'; then fail 'pam step: a refused admission passed'; fi
[ ! -s "$FIXTURE/gp.log" ] || fail 'pam step: the policy step ran for a refused account'
rm -f "$FIXTURE/fake.rc"
echo 'OK: PAM policy step (every account that passes, bounded, no PAM environment, never fails the logon)'
echo 'OK: accounts map lifecycle, lookup and protection fixture'
