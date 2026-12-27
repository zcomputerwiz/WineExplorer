#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Last Known Good Configuration (docs/SAFE_MODE.md). XP keeps a copy of HKLM\SYSTEM\CurrentControlSet, the settings
# of drivers and services, from the last start that succeeded. "Last Known Good Configuration" in the Advanced Options
# menu goes back to that copy and keeps the settings it replaces as the failed control set; installed programs, user
# settings and files stay as they are. WineExplorer does the same with the machine registry, where Wine keeps the
# control set in System\ControlSet001 (System\CurrentControlSet links to it).
#
#   wex-lastgood save      wex-startup-check, once a start counts as successful: copy the control set
#   wex-lastgood restore   the Advanced Options menu, before any Wine program runs: put the copy back
#   wex-lastgood status    exit status 0 when there is a copy to go back to
#
# Installed as /usr/local/sbin/wex-lastgood. The WEX_* variables let scripts/test_safemode.py use other paths.
set -u
# This is the way back when a start fails, also after an update that was cut off, whose files can be from two versions
# (docs/UPDATE_POWER_CUT.md). So nothing here needs the shared library (scripts/lib/wex-common.sh): it is asked for the
# machine root when it can be read as a whole, else that is the default one; put_ready is a copy of its wex_put_ready,
# and scripts/test_put_whole.sh compares the two.
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do
    # (tried in a shell of its own first: an error in a file that is read with "." ends the shell)
    if [ -r "$wex_lib" ] && ( . "$wex_lib" && command -v wex_machine_root ) >/dev/null 2>&1; then . "$wex_lib"; break; fi
done
command -v wex_machine_root >/dev/null 2>&1 || wex_machine_root() { echo "${WEX_MACHINE_ROOT:-/var/lib/wineexplorer/machine}"; }
umask 077
machine=${WEX_LASTGOOD_MACHINE:-$(wex_machine_root)}
state=${WEX_LASTGOOD_DIR:-/var/lib/wineexplorer/lastgood}
system_reg=$machine/system.reg
saved=$state/controlset.reg
failed=$state/failed-controlset.reg
lock=$machine/.reg.lock

# Before R4c (2026-11-23) Wine's user servers saved system.reg in place, under an exclusive flock on the machine root's
# .reg.lock; since then only session 0 writes it, into a new file that it renames, and takes no lock. Where the lock file
# is left the copy is taken under a shared lock and the restore under an exclusive one, which the readers of
# wex-common.sh (wex_reg_section) wait for. Neither goes on without the lock: a half-written registry would become the
# copy to go back to, or be put in place of the whole one. A save that does not get it is left out (the copy of an
# earlier start stays); a restore was asked for by the user, so it waits longer before it gives up.
save_wait=${WEX_LASTGOOD_SAVE_WAIT:-120}
restore_wait=${WEX_LASTGOOD_RESTORE_WAIT:-600}

lock_registry() {   # lock_registry -s|-x SECONDS WHAT: status 1, with a line that WHAT is left out, when it does not get the lock
    [ -e "$lock" ] || return 0
    # (tried in a shell of its own first: an exec that cannot open the file ends the shell)
    if ! ( exec 9<"$lock" ) 2>/dev/null; then
        echo "$3: the registry's lock $lock cannot be opened"
        return 1
    fi
    exec 9<"$lock"
    flock "$1" -w "$2" 9
    status=$?
    [ "$status" -ne 0 ] || return 0
    unlock_registry
    if [ "$status" -eq 1 ]; then
        echo "$3: the machine registry stayed locked for $2 seconds"
    else
        echo "$3: the machine registry could not be locked (flock: status $status)"
    fi
    return 1
}

unlock_registry() {
    exec 9<&-
}

# A key is its "[...]" line and every line up to the next one: Wine indents continuation lines, so only key lines
# start with "[". WANT=1 prints the keys of the control set, WANT=0 everything else (the file's header included).
control_set() {
    awk -v want="$1" '
        /^\[/ { in_set = (tolower($0) ~ /^\[system\\\\controlset001(\]|\\\\)/) }
        in_set == want + 0 { print }
    ' "$2"
}

# NEW, a finished file in DEST's folder, takes the place of DEST: after a power cut there is the old file or the new one,
# whole (B361)
put_ready() {   # put_ready NEW DEST
    sync -- "$1" && mv -fT -- "$1" "$2" && sync -- "$(dirname -- "$2")"
}

has_keys() {
    [ -s "$1" ] && grep -q '^\[' "$1"
}

save() {
    [ -s "$system_reg" ] || { echo "no machine registry at $system_reg"; return 1; }
    mkdir -p "$state"
    rm -f "$state"/*.tmp*   # what a cut left
    new=$(mktemp "$saved.tmp.XXXXXX") || return 1
    lock_registry -s "$save_wait" "the control set is not saved this time" || { rm -f "$new"; return 1; }
    control_set 1 "$system_reg" > "$new" || { unlock_registry; rm -f "$new"; return 1; }
    unlock_registry
    if ! has_keys "$new"; then
        rm -f "$new"
        echo "the machine registry has no control set"
        return 1
    fi
    put_ready "$new" "$saved" || { rm -f "$new"; return 1; }
    echo "saved the control set ($(grep -c '^\[' "$saved") keys) as the last known good configuration"
}

restore() {
    has_keys "$saved" || { echo "there is no last known good configuration in $state"; return 1; }
    [ -s "$system_reg" ] || { echo "no machine registry at $system_reg"; return 1; }
    lock_registry -x "$restore_wait" "the control set is not put back" || return 1
    replace_control_set
    status=$?
    unlock_registry
    return "$status"
}

replace_control_set() {   # restore's work, under the lock
    rm -f "$system_reg".lastgood-* "$state"/*.tmp*   # what a cut left
    # (on the disk before the registry changes, so that a cut never leaves neither of the two)
    new=$(mktemp "$failed.tmp.XXXXXX") || return 1
    control_set 1 "$system_reg" > "$new" && put_ready "$new" "$failed" || { rm -f "$new"; return 1; }
    new=$(mktemp "$system_reg.lastgood-XXXXXX") || return 1
    # The new file has the owner, the mode and the ACLs; prefixes link to system.reg by name, so a rename keeps them.
    cp -a --attributes-only "$system_reg" "$new" || { rm -f "$new"; return 1; }
    # The saved keys go where the control set was.
    if ! awk -v saved="$saved" '
            function put_saved(    line) {
                while ((getline line < saved) > 0) print line
                done = 1
            }
            /^\[/ {
                in_set = (tolower($0) ~ /^\[system\\\\controlset001(\]|\\\\)/)
                if (in_set && !done) put_saved()
            }
            !in_set { print }
            END { if (!done) put_saved() }
        ' "$system_reg" > "$new"; then
        rm -f "$new"
        return 1
    fi
    put_ready "$new" "$system_reg" || { rm -f "$new"; return 1; }
    echo "went back to the last known good configuration ($(grep -c '^\[' "$saved") keys); the replaced control" \
         "set is in $failed"
}

case "${1:-}" in
    save) save ;;
    restore) restore ;;
    status) has_keys "$saved" ;;
    *) echo "usage: wex-lastgood save|restore|status" >&2; exit 2 ;;
esac
