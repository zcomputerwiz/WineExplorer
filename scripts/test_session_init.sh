#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Prefix initialization, its update, and the end of its Wine server: no Wine, services, or installed templates needed.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FIXTURE=$(mktemp -d)
trap 'rm -rf -- "$FIXTURE"' EXIT
export HOME="$FIXTURE/home"
export WINEPREFIX="$HOME/.wine"
export WEX_SKEL_PFX="$FIXTURE/skel/.wine"
mkdir -p "$HOME" "$WEX_SKEL_PFX/drive_c/windows" "$WEX_SKEL_PFX/dosdevices"
echo template > "$WEX_SKEL_PFX/user.reg"
echo complete > "$WEX_SKEL_PFX/drive_c/windows/marker"
ln -s ../drive_c "$WEX_SKEL_PFX/dosdevices/c:"
. "$SCRIPT_DIR/wine-explorer-session-common.sh"

fail() { echo "FAIL: $*" >&2; exit 1; }
complete_prefix()
{
    diff -r -- "$WEX_SKEL_PFX" "$WINEPREFIX" || fail 'prefix differs from template'
    [ -L "$WINEPREFIX/dosdevices/c:" ] || fail 'template symlink lost'
    [ ! -e "$WINEPREFIX/.wine" ] || fail 'template nested in prefix'
}

wex_init_prefix
complete_prefix
echo 'fresh_init=PASS'

# Start again with user data from an interrupted first logon.
rm -rf -- "$WINEPREFIX"
mkdir -p "$WINEPREFIX"
echo preserve > "$WINEPREFIX/user-data"
old_inode=$(stat -c %i "$WINEPREFIX")
wex_init_prefix
complete_prefix
backups=("$WINEPREFIX".backup-*/prefix)
[ "${#backups[@]}" -eq 1 ] || fail 'expected one dated backup'
[ "$(cat "${backups[0]}/user-data")" = preserve ] || fail 'backup lost user data'
[ "$(stat -c %i "${backups[0]}")" = "$old_inode" ] || fail 'interrupted prefix was not moved aside'
echo 'interrupted_init=PASS'

# A good prefix must keep its inode, contents, and metadata.
echo personal > "$WINEPREFIX/user.reg"
echo untouched > "$WINEPREFIX/user-data"
before=$(find "$WINEPREFIX" -printf '%P %i %m %T@ %l\n' | sort)
wex_init_prefix
after=$(find "$WINEPREFIX" -printf '%P %i %m %T@ %l\n' | sort)
[ "$before" = "$after" ] || fail 'good prefix metadata changed'
[ "$(cat "$WINEPREFIX/user.reg")" = personal ] || fail 'good prefix registry changed'
[ "$(cat "$WINEPREFIX/user-data")" = untouched ] || fail 'good prefix data changed'
echo 'existing_good_prefix=PASS'

# A template with a key of stored descriptors that the account cannot read (root's 0600 on a machine; mode 000 here, which
# also stops its owner unless that is root) and DPAPI keys: the first logon copies neither, and does not fail at them
rm -rf -- "$WINEPREFIX" "$WINEPREFIX".backup-*
head -c 32 /dev/urandom > "$WEX_SKEL_PFX/wexsd.key"; chmod 000 "$WEX_SKEL_PFX/wexsd.key"
mkdir -p "$WEX_SKEL_PFX/wex/protect"; echo secret > "$WEX_SKEL_PFX/wex/protect/key"; chmod 000 "$WEX_SKEL_PFX/wex/protect/key"
wex_init_prefix || fail 'the first logon failed at the template key'
[ ! -e "$WINEPREFIX/wexsd.key" ] && [ ! -e "$WINEPREFIX/wex" ] || fail 'the template key or DPAPI keys were copied'
diff -r -x wexsd.key -x wex -- "$WEX_SKEL_PFX" "$WINEPREFIX" || fail 'prefix differs from template'
[ "$(stat -c %a "$WEX_SKEL_PFX")" = "$(stat -c %a "$WINEPREFIX")" ] || fail 'the prefix did not take the template mode'
echo 'template_key_not_copied=PASS'

# --strip removes them from the template, also when its hives are links (the system role's template)
STRIP="$FIXTURE/strip"; mkdir -p "$STRIP/drive_c"; ln -s "$WEX_SKEL_PFX/user.reg" "$STRIP/user.reg"
: > "$STRIP/wexsd.key"; mkdir -p "$STRIP/wex/protect"
bash "$SCRIPT_DIR/personalize-prefix.sh" --strip "$STRIP" || fail 'personalize-prefix --strip failed'
[ ! -e "$STRIP/wexsd.key" ] && [ ! -e "$STRIP/wex" ] && [ -L "$STRIP/user.reg" ] || fail '--strip left the key, the DPAPI keys, or changed a linked hive'
echo 'strip_removes_template_key=PASS'
chmod -R u+rwX "$WEX_SKEL_PFX"

# An update to another version and back while the account did not log on: wineboot leaves the stamp alone, because wine.inf's time is
# the one it has. The account is updated once, not at every logon.
mkdir -p "$FIXTURE/bin" "$FIXTURE/machine"
cat > "$FIXTURE/bin/wine" <<'SH'
#!/bin/sh
echo "$*" >> "$CALLS"
exit "${WINEBOOT_STATUS:-0}"
SH
cat > "$FIXTURE/bin/wineserver" <<'SH'
#!/bin/sh
echo "wineserver $*" >> "$CALLS"
[ "$1" != "${SERVER_ENDS:-}" ] || touch "$CALLS.ended"
if [ "$1" = -w ] && [ -n "${SERVER_ENDS:-}" ]; then while [ ! -e "$CALLS.ended" ]; do sleep 0.1; done; fi
SH
chmod +x "$FIXTURE/bin/wine" "$FIXTURE/bin/wineserver"
export CALLS="$FIXTURE/calls" WEX_MACHINE_ROOT="$FIXTURE/machine" WEX_NTDLL="$FIXTURE/none" WEXMODE=safe USER="${USER:-tester}"
WINE="$FIXTURE/bin/wine"
echo 1790000000 | tee "$WINEPREFIX/.update-timestamp" > "$FIXTURE/machine/.update-timestamp"
touch -d '2026-01-01' "$WINEPREFIX/.update-timestamp"
updates() { grep -c 'wineboot.exe -u' "$CALLS" || true; }
WINEBOOT_STATUS=1 wex_prepare_prefix > /dev/null 2>&1
[ "$(updates)" = 1 ] || fail 'the update was not made'
wex_prepare_prefix > /dev/null 2>&1
[ "$(updates)" = 2 ] || fail 'an update that failed was not made again'
wex_prepare_prefix > /dev/null 2>&1
[ "$(updates)" = 2 ] || fail 'the account is updated again at every logon'
echo 'update_once=PASS'

# A server that hangs is killed after the wait, so that the next call does not wait as long again.
: > "$CALLS"
SERVER_ENDS=-k WEX_SERVER_WAIT=1 wex_stop_wine 2> "$FIXTURE/said" || fail 'a server that was killed is gone'
[ "$(tr '\n' ',' < "$CALLS")" = 'wineserver -k2,wineserver -w,wineserver -k,wineserver -w,' ] || fail "calls: $(cat "$CALLS")"
grep -q 'did not stop within 1 seconds' "$FIXTURE/said" || fail 'nothing said about it'
: > "$CALLS"
WEX_SERVER_WAIT=1 wex_stop_wine || fail 'a server that ends'
[ "$(tr '\n' ',' < "$CALLS")" = 'wineserver -k2,wineserver -w,' ] || fail "a server that ends was killed: $(cat "$CALLS")"
echo 'hanging_server=PASS'
echo 'OK: session prefix initialization'
