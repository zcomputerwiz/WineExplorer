#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# WineExplorer: pam-auth-update for our packages and the domain join, such that a power cut in the middle is made good by the
# next run (docs/UPDATE_POWER_CUT.md). Runs as root.
#
#   wex-pam-update.sh package           pam-auth-update --package
#   wex-pam-update.sh enable NAME...    the same, and these profiles are put in
#   wex-pam-update.sh remove NAME...    the same, and these profiles are taken out
#
# pam-auth-update replaces /etc/pam.d/common-auth, -account, -password, -session, -session-noninteractive one after the other,
# and after each one its own record of it in /var/lib/pam. Two gaps outlast a restart, and the next run says nothing about them:
#   1. The file is new and its record is old. The next run takes the difference for an administrator's change and leaves all five
#      files alone, for good. The new record is still there under its first name (auth.new), while common-auth.pam-new has gone:
#      only this gap looks so. When the new record has its content, the second rename is done here. After a power cut it is mostly
#      empty: ext4 writes the data of a renamed file at once, that of auth.new only later. Then common-auth of before the run comes
#      back, from a copy that was on the disk before the run began: file and record are the old ones, and the run starts again.
#   2. /var/lib/pam/seen, the list of the profiles that were offered, is written before the first file. After a cut there our
#      profile counts as offered and not wanted, and is never put in. So a mark is on the disk while it is put in the first time;
#      when a run finds the mark, it asks for the profile by name. The mark goes after a run that ended well: an administrator who
#      switches the profile off later is not overruled.
# Never --force: that would overwrite an administrator's changes; pam-auth-update leaves all files alone when it finds some, and that
# is no error here. Its status says nothing when it was killed (debconf, which runs it, ends with 0 then), so the files are looked at.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
CONF=/etc/pam.d
SAVED=/var/lib/pam
OURS=wexprotect
MARK=$SAVED/.wex-first-$OURS
BEFORE=$SAVED/.wex-before
TYPES='auth account password session session-noninteractive'

say() { echo "wex-pam-update: $*" >&2; }
usage() { echo "usage: wex-pam-update.sh package | enable NAME... | remove NAME..." >&2; exit 2; }
offered() { grep -qxF -- "$OURS" "$SAVED/seen" 2>/dev/null; }
in_place() { for t in auth password session; do grep -q "^[^#]*pam_$OURS" "$CONF/common-$t" 2>/dev/null || return 1; done; }
unfinished() { for t in $TYPES; do [ ! -e "$CONF/common-$t.pam-new" ] && [ ! -e "$SAVED/$t.new" ] || return 0; done; return 1; }
no_copies() { for t in $TYPES; do rm -f -- "$BEFORE-$t"; done; }
# a run that did not end well. When it left nothing unfinished, file and record belong together: the copies go, so that they are never older than a record
ended() { unfinished || no_copies; exit "$1"; }
stopped() { say "pam-auth-update was stopped in the middle; the next run finishes it"; ended 1; }

to_disk() {
    for t in $TYPES; do
        for f in "$CONF/common-$t" "$SAVED/$t"; do [ ! -f "$f" ] || sync -- "$f" || return 1; done
    done
    [ ! -f "$SAVED/seen" ] || sync -- "$SAVED/seen" || return 1
    sync -- "$CONF" "$SAVED"
}

# what a run that is over needs no longer
done_with() { no_copies; rm -f -- "$MARK"; sync -- "$SAVED"; }

mode=${1:-}; [ $# = 0 ] || shift
case $mode in package) [ $# = 0 ] || usage ;; enable | remove) [ $# != 0 ] || usage ;; *) usage ;; esac
ours_goes=
for n in "$@"; do
    case $n in -* | *[!A-Za-z0-9._-]*) usage ;; esac
    [ "$mode $n" != "remove $OURS" ] || ours_goes=1
done

# one at a time: a second run (setup beside a join) would take the first one's unfinished files for a cut. A run takes seconds; the
# join's unit is ended after 300 s, so it must not wait that long here
exec 9> /run/wex-pam-update.lock && flock -w 60 9 || { say "another run does not end"; exit 1; }

# what an earlier run left
for t in $TYPES; do
    f=$CONF/common-$t; r=$SAVED/$t
    if [ -e "$r.new" ] && [ ! -e "$f.pam-new" ]; then
        if [ -s "$r.new" ]; then
            mv -fT -- "$r.new" "$r" || exit 1
            say "finished an interrupted change of common-$t"
        elif [ "$f" -nt "$r.new" ]; then    # (the program writes the file before the record)
            say "a change of common-$t was interrupted, and the file was changed since: it is left alone"
        elif [ -s "$BEFORE-$t" ]; then
            new=$CONF/.wex-new.common-$t
            cp -p -- "$BEFORE-$t" "$new" && sync -- "$new" && mv -fT -- "$new" "$f" && sync -- "$CONF" || exit 1
            say "took back an interrupted change of common-$t"
        else
            say "a change of common-$t was interrupted, and there is no copy from before it: pam-auth-update will leave the files alone"
        fi
    fi
    # what never came into its place
    rm -f -- "$f.pam-new" "$r.new"
done

# what this run may need: the files as they are now, and the mark, on the disk before it begins
for t in $TYPES; do
    rm -f -- "$BEFORE-$t"
    [ ! -f "$CONF/common-$t" ] || { cp -p -- "$CONF/common-$t" "$BEFORE-$t" && sync -- "$BEFORE-$t"; } || exit 1
done
if [ -n "$ours_goes" ] || [ ! -f "/usr/share/pam-configs/$OURS" ]; then rm -f -- "$MARK"
elif ! offered; then : > "$MARK" && sync -- "$MARK" || exit 1; fi
sync -- "$SAVED" || exit 1

[ $# = 0 ] || set -- "--$mode" "$@"
[ ! -e "$MARK" ] || set -- "$@" --enable "$OURS"
out=$(DEBIAN_FRONTEND=noninteractive pam-auth-update --package "$@" 2>&1); status=$?
[ -z "$out" ] || printf '%s\n' "$out" >&2
[ $status = 0 ] || ended $status
case $out in *"Local modifications to /etc/pam.d"*) done_with; exit 0 ;; esac    # (it wrote nothing)
! unfinished || stopped
# offered, but not in all three files: stopped between two of them
[ ! -e "$MARK" ] || in_place || ! offered || stopped
to_disk || exit 1
done_with
