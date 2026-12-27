#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# setup-machine-root.sh on a machine whose machine root is not the default one (OS-138, C2): when sysrun.conf does not say any more where it is, and
# when session 0 still runs on another root, setup stops before it has changed anything. /etc, /var, /usr/local and /lib are throwaway overlays in
# a mount namespace of the test's own, and systemctl is a stand-in that writes down what it is asked. Root only.
set -uo pipefail
[ "$(id -u)" = 0 ] || { echo "FAIL: run as root" >&2; exit 1; }
HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
if [ "${WEX_ROOT_CHANGE_NS:-}" != 1 ]; then
    T=$(mktemp -d "${TMPDIR:-/tmp}/wex-root-change.XXXXXX"); trap 'rmdir "$T"' EXIT
    WEX_ROOT_CHANGE_NS=1 T=$T unshare -mpf --mount-proc --kill-child --propagation private bash "$0"; exit
fi
mount -t tmpfs -o mode=755 tmpfs "$T" || exit 1
for d in etc var usr/local usr/lib/systemd srv; do
    k=${d////_}; mkdir -p "$T/$k.u" "$T/$k.w"; mount -t overlay overlay -o "lowerdir=/$d,upperdir=$T/$k.u,workdir=$T/$k.w" "/$d" || exit 1
done
mount -t tmpfs tmpfs /run; mkdir -p /run/systemd/system
failed=0 passed=0
pass() { echo "PASS: $*"; passed=$((passed + 1)); }
fail() { echo "FAIL: $*" >&2; failed=$((failed + 1)); }
mkdir "$T/bin"
cat > "$T/bin/systemctl" <<'EOF'
#!/bin/bash
echo "$*" >> "$T/calls"
case "$1" in
    is-active) cat "$T/active"; grep -qx active "$T/active" ;;
    show) cat "$T/pid" ;;
esac
EOF
chmod 755 "$T/bin/systemctl"; export T PATH="$T/bin:$PATH"
DEFAULT=/var/lib/wineexplorer/machine OTHER='/srv/other root'
CONF=/etc/wineexplorer/sysrun.conf DROPIN=/etc/systemd/system/wex-session0.service.d/machine-root.conf
mkdir -p "$OTHER/drive_c/windows/system32" /etc/wineexplorer "${DROPIN%/*}"; chmod 755 /etc/wineexplorer
conf() { printf '# Written by setup\ngroup=wexsys\nloader=/usr/local/bin/wine\nntdll=/n\nwineserver=/w\nmachine_root=%s\nadmin_group=sudo\nadmins_user=wexadmins\nsession0_socket=/s\nsession0_user=wexsys\n' "$1"; }
dropin() { printf '[Service]\nEnvironment="WINEPREFIX=%s"\n' "$1"; }
disk() { (cd "$T" && find etc.u var.u usr_local.u usr_lib_systemd.u srv.u -exec stat -c '%n %F %a %U %Y %s' {} + | sort); }
setup() {   # [VAR=VALUE...] ACTION: setup's words in $OUT, its status, and what it changed in $CHANGED
    : > "$T/calls"; local before; before=$(disk)
    OUT=$(env WEX_SKIP_WINEBOOT=1 WEX_ACCOUNTS_AUTOSYNC=0 "${@:1:$#-1}" timeout 60 bash "$HERE/setup-machine-root.sh" "${@: -1}" 2>&1 < /dev/null); RC=$?
    CHANGED=$(diff <(echo "$before") <(disk) | grep '^[<>]' | sed -n 1,5p; grep -E '^(restart|start|stop|enable|daemon-reload)' "$T/calls" | sed -n 1,5p)
}
refused() {   # NAME TEXT...: it stopped, said every TEXT, and changed nothing
    local name=$1 text; shift
    for text in "$@"; do grep -qF -- "$text" <<<"$OUT" || { fail "$name: status $RC, and it does not say '$text': $(tail -n 3 <<<"$OUT")${CHANGED:+; changed: $CHANGED}"; return; }; done
    if [ "$RC" != 0 ] && [ -z "$CHANGED" ]; then pass "$name"; else fail "$name: status $RC, changed: $CHANGED"; fi
}

# ---- sysrun.conf does not name the root any more ------------------------------------------------------------------------------------
echo inactive > "$T/active"; echo 0 > "$T/pid"
for state in missing "cut off" "group-writable" "a key twice" "a link"; do
    for action in --update rollback; do
        dropin "$OTHER" > "$DROPIN"; rm -f "$CONF"
        case "$state" in
            missing) ;;
            "cut off") conf "$OTHER" | head -c 70 > "$CONF" ;;
            "group-writable") conf "$OTHER" > "$CONF"; chmod 664 "$CONF" ;;
            "a key twice") { conf "$OTHER"; echo "machine_root=$DEFAULT"; } > "$CONF" ;;
            "a link") conf "$OTHER" > /etc/wineexplorer/x; ln -s x "$CONF" ;;
        esac
        setup "$action"; refused "sysrun.conf $state, $action: setup stops and names both roots" "$OTHER" "$DEFAULT" "Nothing was changed"
    done
done
# a whole one, and one that was cut off behind the root's line, name it: setup goes on (here the roll-back, which finds no backup)
rm -f "$CONF" /etc/wineexplorer/x; mkdir -p -m 755 /var/lib/wineexplorer/backup
mkdir -m 700 "/var/lib/wineexplorer/backup/$(printf '%s' "$OTHER" | sha256sum | cut -c1-16)" "/var/lib/wineexplorer/backup/$(printf '%s' "$DEFAULT" | sha256sum | cut -c1-16)"
for state in whole "cut off behind it"; do
    dropin "$OTHER" > "$DROPIN"; conf "$OTHER" > "$CONF"; [ "$state" = whole ] || { conf "$OTHER" | head -c 130 > "$CONF"; grep -q '^machine_root=' "$CONF" || fail "the test's own cut"; }
    setup rollback
    if grep -qF "machine root: $OTHER ===" <<<"$OUT"; then pass "sysrun.conf $state: setup goes on with its root"; else fail "sysrun.conf $state: $OUT"; fi
done
# the default root without a sysrun.conf and without a drop-in (a new machine) is no question
rm -f "$DROPIN" "$CONF"; setup rollback
if grep -qF "machine root: $DEFAULT ===" <<<"$OUT"; then pass "a new machine: the default root"; else fail "a new machine: $OUT"; fi

# ---- session 0 runs on another root ---------------------------------------------------------------------------------------------------
env -i "WINEPREFIX=$OTHER" sleep 300 & echo $! > "$T/pid"; echo active > "$T/active"
dropin "$OTHER" > "$DROPIN"; conf "$OTHER" > "$CONF"
mkdir -p /srv/new "$DEFAULT/drive_c/windows/system32"
for new in /srv/new "$DEFAULT"; do
    setup WEX_MACHINE_ROOT="$new" --update; refused "session 0 runs on another root than $new" "$OTHER" "$new" "stop session 0 first"
done
setup rollback
if grep -qF "machine root: $OTHER ===" <<<"$OUT"; then pass "session 0 runs on the same root: setup goes on"; else fail "session 0 runs on the same root: $OUT"; fi
echo inactive > "$T/active"; mkdir -m 700 "/var/lib/wineexplorer/backup/$(printf '%s' /srv/new | sha256sum | cut -c1-16)"; setup WEX_MACHINE_ROOT=/srv/new rollback
if grep -qF "machine root: /srv/new ===" <<<"$OUT"; then pass "session 0 is stopped: another root can be set up"; else fail "session 0 is stopped: $OUT"; fi

# ---- session 0 on its way up or down (B81): setup waits until it is one or the other -----------------------------------------------------------
sed -n '/^session0_state()/,/^if own_machine/p' "$HERE/setup-machine-root.sh" | sed '$d' > "$T/settled.sh"
settled() {   # STATE NEXT...: the states that session 0 has one after the other, each when something was asked of it
    printf '%s\n' "$@" > "$T/states"; : > "$T/calls"
    OUT=$(cat > "$T/run.sh" <<'EOF'
die() { echo "Error: $*"; exit 1; }
sleep() { sed -i 1d "$T/states"; }
timeout() { shift; "$@"; }
systemctl() {
    case "$1" in
        is-active) head -n 1 "$T/states"; [ "$(head -n 1 "$T/states")" = active ] ;;
        *) echo "$*" >> "$T/calls"; [ "$(wc -l < "$T/states")" -lt 2 ] || sed -i 1d "$T/states"; [ "$(head -n 1 "$T/states")" = active ] || [ "$1" = stop ] ;;
    esac
}
. "$T/settled.sh"; session0_settled
EOF
        bash -euo pipefail "$T/run.sh" 2>&1); RC=$?
    STATE=$(head -n 1 "$T/states")
}
is_settled() {   # NAME STATE CALLS
    if [ -s "$T/settled.sh" ] && [ "$RC" = 0 ] && [ "$STATE" = "$2" ] && [ "$(tr '\n' '|' < "$T/calls")" = "$3" ]; then pass "session 0 $1"
    else fail "session 0 $1: status $RC, it is $STATE after '$(tr '\n' '|' < "$T/calls")': $OUT"; fi
}
settled active; is_settled "runs: nothing to wait for" active ""
settled inactive; is_settled "does not run: nothing to wait for" inactive ""
settled activating active; is_settled "is starting: its start is waited for" active "start wex-session0.service|"
settled activating failed; is_settled "is starting and fails" failed "start wex-session0.service|"
settled activating activating inactive; is_settled "starts again and again: stopped" inactive "start wex-session0.service|stop wex-session0.service|"
settled deactivating deactivating inactive; is_settled "is stopping: waited for, not started again" inactive ""
settled deactivating activating active; is_settled "is restarting: both are waited for" active "start wex-session0.service|"
# (and the decision comes after it)
if [ "$(grep -n '^if own_machine; then session0_settled' "$HERE/setup-machine-root.sh" | cut -d: -f1)" -lt "$(grep -n 'is-active --quiet wex-session0.service' "$HERE/setup-machine-root.sh" | head -n 1 | cut -d: -f1)" ] 2>/dev/null &&
   grep -q '^After=.*wex-session0.service' "$HERE/../installer/systemd/wex-setup.service"; then pass "setup decides after that, and its unit starts after session 0"
else fail "setup decides about session 0 before it is settled"; fi

# ---- the units of session 0 that dpkg has replaced are read again before its restart, once, and only then -------------------------------------
sed -n '/^session0_units_current()/,/^}/p' "$HERE/setup-machine-root.sh" > "$T/current.sh"
for case in "yes yes 1" "yes no 1" "no yes 1" "no no 0" "- - 0"; do
    read -r one two wanted <<< "$case"; : > "$T/calls"
    ONE=$one TWO=$two bash -euo pipefail -c '
        systemctl() {
            case "$*" in
                "show -p NeedDaemonReload --value wex-session0.service") echo "$ONE" ;;
                "show -p NeedDaemonReload --value wex-session0-services.service") echo "$TWO" ;;
                *) echo "$*" >> "$T/calls" ;;
            esac
        }
        . "$T/current.sh"; session0_units_current' 2>/dev/null; RC=$?
    if [ "$RC" = 0 ] && [ "$(grep -cx daemon-reload "$T/calls")" = "$wanted" ] && [ "$(wc -l < "$T/calls")" = "$wanted" ]; then pass "NeedDaemonReload of session 0's units $one, $two: $wanted reload(s)"
    else fail "NeedDaemonReload of session 0's units $one, $two: status $RC, $(tr '\n' '|' < "$T/calls")"; fi
done

# ---- a path that sysrun.conf cannot hold ------------------------------------------------------------------------------------------------
for path in $'/srv/a\nb' $'/srv/a\tb' $'/srv/\303\244' $'/srv/a\177'; do
    setup WEX_MACHINE_ROOT="$path" --update; refused "the machine root $(printf '%q' "$path")" "plain ASCII"
done

echo
echo "=== Test Summary: $passed passed, $failed failed ==="
[ "$failed" = 0 ]
