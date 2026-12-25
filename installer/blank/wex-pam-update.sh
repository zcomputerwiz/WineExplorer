#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# WineExplorer: pam-auth-update for our packages, such that a power cut in the middle is made good by the next run
# (docs/UPDATE_POWER_CUT.md). Runs as root.
#
#   wex-pam-update.sh package    pam-auth-update --package
#   wex-pam-update.sh remove     pam-auth-update --package --remove wexprotect
#
# pam-auth-update replaces /etc/pam.d/common-auth, -account, -password, -session, -session-noninteractive one after the other,
# and after each one its own record of it in /var/lib/pam. Two gaps outlast a restart, and the next run says nothing about them:
#   1. The file is new and its record is old. The next run takes the difference for an administrator's change and leaves all five
#      files alone, for good. The new record is still there under its first name (auth.new), while common-auth.pam-new has gone:
#      only this gap looks so. The second rename is done here. It changes nothing that an administrator wrote.
#   2. /var/lib/pam/seen, the list of the profiles that were offered, is written before the first file. After a cut there our
#      profile counts as offered and not wanted, and is never put in. So a mark is on the disk while it is put in the first time;
#      when a run finds the mark, it asks for the profile by name. The mark goes after a run that ended well: an administrator who
#      switches the profile off later is not overruled.
# Never --force: that would overwrite an administrator's changes. The status of pam-auth-update says nothing when it was killed (debconf, which runs it,
# ends with 0 then), so the files are looked at.
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
CONF=/etc/pam.d
SAVED=/var/lib/pam
OURS=wexprotect
MARK=$SAVED/.wex-first-$OURS
TYPES='auth account password session session-noninteractive'

to_disk() {
    set --
    for t in $TYPES; do set -- "$@" "$CONF/common-$t" "$SAVED/$t"; done
    for f in "$@" "$SAVED/seen"; do [ ! -f "$f" ] || sync -- "$f" || return 1; done
    sync -- "$CONF" "$SAVED"
}

case ${1:-} in package | remove) ;; *) echo "usage: wex-pam-update.sh package|remove" >&2; exit 2 ;; esac

offered() { grep -qxF -- "$OURS" "$SAVED/seen" 2>/dev/null; }
in_place() { for t in auth password session; do grep -q "^[^#]*pam_$OURS" "$CONF/common-$t" 2>/dev/null || return 1; done; }
stopped() { echo "wex-pam-update: pam-auth-update was stopped in the middle; the next run finishes it" >&2; exit 1; }

for t in $TYPES; do
    if [ -s "$SAVED/$t.new" ] && [ ! -e "$CONF/common-$t.pam-new" ]; then
        mv -fT -- "$SAVED/$t.new" "$SAVED/$t" || exit 1
        echo "wex-pam-update: finished an interrupted change of common-$t" >&2
    fi
    # what never came into its place
    rm -f -- "$CONF/common-$t.pam-new" "$SAVED/$t.new"
done

DEBIAN_FRONTEND=noninteractive
export DEBIAN_FRONTEND
if [ "$1" = remove ]; then
    pam-auth-update --package --remove "$OURS" || exit $?
else
    if [ -f "/usr/share/pam-configs/$OURS" ] && ! offered; then
        : > "$MARK" && sync -- "$MARK" "$SAVED" || exit 1
    fi
    if [ -f "$MARK" ] && [ -f "/usr/share/pam-configs/$OURS" ]; then
        pam-auth-update --package --enable "$OURS" || exit $?
    else
        pam-auth-update --package || exit $?
    fi
fi
for t in $TYPES; do [ ! -e "$CONF/common-$t.pam-new" ] && [ ! -e "$SAVED/$t.new" ] || stopped; done
# offered, but not in all three files: stopped between two of them. (Not offered: pam-auth-update left an administrator's changes alone, before it wrote anything)
[ ! -e "$MARK" ] || in_place || ! offered || stopped
to_disk || exit 1
if [ -e "$MARK" ]; then rm -f -- "$MARK"; sync -- "$SAVED"; fi
exit 0
