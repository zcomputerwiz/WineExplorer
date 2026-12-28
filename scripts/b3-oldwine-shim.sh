#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# test_b3_machine_root.sh: a stand-in for wine in a first installation. "wineboot.exe -i" makes the machine root's
# minimum and, as a Wine from before the 1276 fix did, root's server's key of stored descriptors beside the hives
# (owner B3_KEY_OWNER, mode 0600). Every other call does nothing.
for a in "$@"; do
    case "$a" in -i) init=1 ;; esac
done
case "$*" in *wineboot.exe*) ;; *) exit 0 ;; esac
[ "${init:-0}" = 1 ] || exit 0
mkdir -p "$WINEPREFIX/drive_c/windows/system32" "$WINEPREFIX/drive_c/windows/syswow64"
: > "$WINEPREFIX/system.reg"; : > "$WINEPREFIX/userdef.reg"; : > "$WINEPREFIX/user.reg"
(umask 077; head -c 32 /dev/urandom > "$WINEPREFIX/wexsd.key")
chown "${B3_KEY_OWNER:-root}" "$WINEPREFIX/wexsd.key"
exit 0
