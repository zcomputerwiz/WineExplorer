#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# fake-passwd.sh: a stand-in for passwd(1), for test_password_exchange.sh and user-accounts-check.sh. It asks and answers as
# Debian's passwd does with PAM's pam_unix (the prompts on standard error without a line end, the rest with one).
# DIR (the folder of this file, or FAKE_PASSWD_DIR) holds its state: password (the password now), mode (what it does), and it
# writes log: one line per run, "exchange" when it got the right old password and the new one twice.
# Modes: normal; short (refuses a new password under six characters, as pam_unix does); young (the old password is right, but
# too new to be changed); domain (winbind's prompts); mute (says nothing and ends); hang (never answers); crash (ends after
# the first new password); kill-after (killed after both new passwords); hang-after (never answers after both new passwords);
# close-after (closes its output after both new passwords, and does not end).
DIR=${FAKE_PASSWD_DIR:-$(cd "$(dirname "$(readlink -f "$0")")" && pwd)}
mode=$(cat "$DIR/mode" 2>/dev/null || echo normal)
log() { echo "$*" >> "$DIR/log"; }
end() { log "$1"; echo "passwd: Authentication token manipulation error" >&2; echo "passwd: password unchanged" >&2; exit 10; }
ask() { printf '%s' "$1" >&2; IFS= read -r REPLY || end "no-answer"; }
OLD="Current password: "; NEW="New password: "; AGAIN="Retype new password: "
case $mode in
    mute) log mute; exit 1 ;;
    hang) sleep 60; exit 1 ;;
    domain) OLD="(current) NT password: "; NEW="Enter new NT password: "; AGAIN="Retype new NT password: " ;;
esac
echo "Changing password for $(id -un)."
ask "$OLD"
[ "$REPLY" = "$(cat "$DIR/password")" ] || end "wrong-old"
[ "$mode" != young ] || { echo "You must wait longer to change your password." >&2; end "young"; }
for _ in 1 2 3; do
    ask "$NEW"; first=$REPLY
    [ "$mode" != crash ] || { log crash; exit 1; }
    ask "$AGAIN"
    [ "$mode" != kill-after ] || { log kill-after; kill -9 $$; }
    [ "$mode" != hang-after ] || { log hang-after; sleep 60; exit 1; }
    [ "$mode" != close-after ] || { log close-after; exec sleep 60 >/dev/null 2>&1; }
    [ "$REPLY" = "$first" ] || { echo "Sorry, passwords do not match." >&2; continue; }
    if [ "$mode" = short ] && [ ${#first} -lt 6 ]; then echo "You must choose a longer password." >&2; continue; fi
    printf '%s' "$first" > "$DIR/password"
    log exchange
    echo "passwd: password updated successfully"
    exit 0
done
end "refused"
