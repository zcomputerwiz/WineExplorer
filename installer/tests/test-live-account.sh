#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The text mode clears the live system's account away (installer/textsetup/liveuser.c) and leaves every home folder alone: with "Leave the
# current file system intact" /home/wineuser can be a user's of the old system. The real functions, on a tree that is a throwaway overlay of
# this machine's root, with a mount namespace of its own. Root only; needs gcc; changes nothing of the machine it runs on.
set -uo pipefail
[ "$(id -u)" = 0 ] || { echo "FAIL: run as root" >&2; exit 1; }
HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
if [ "${WEX_LIVE_NS:-}" != 1 ]; then
    T=$(mktemp -d "${TMPDIR:-/tmp}/wex-live.XXXXXX"); trap 'rmdir "$T"' EXIT   # (what is in it is on a tmpfs of the namespace)
    WEX_LIVE_NS=1 T=$T unshare -m --propagation private bash "$0"; exit
fi
mount -t tmpfs -o mode=755 tmpfs "$T" || exit 1
failed=0
check() { local name=$1; shift; if "$@"; then echo "PASS: $name"; else echo "FAIL: $name" >&2; failed=1; fi; }

cat > "$T/driver.c" <<'EOF'
#include "liveuser.h"
int main(int argc, char **argv) { if (argc != 2) return 2; remove_live_files(argv[1]); remove_live_account(argv[1]); return 0; }
EOF
gcc -Wall -Wextra -Werror -I "$HERE/textsetup" "$T/driver.c" "$HERE/textsetup/liveuser.c" -o "$T/purge" || exit 1

mkdir "$T/up" "$T/work" "$T/root"; R=$T/root
mount -t overlay overlay -o "lowerdir=/,upperdir=$T/up,workdir=$T/work" "$R" || exit 1
account() {   # the live system's account, as the copy of /etc brings it
    local f
    for f in passwd shadow group gshadow; do grep -v '^wineuser:' "/etc/$f" > "$T/$f"; done
    echo 'wineuser:x:4243:4243:Wine User:/home/wineuser:/bin/bash' >> "$T/passwd"; echo 'wineuser:!:20000:0:99999:7:::' >> "$T/shadow"
    echo 'wineuser:x:4243:' >> "$T/group"; echo 'wineuser:!::' >> "$T/gshadow"
    for f in passwd shadow group gshadow; do cat "$T/$f" > "$R/etc/$f"; done
    mkdir -p "$R/etc/sudoers.d" "$R/etc/live" "$R/setup" "$R/var/lib/AccountsService/users"
    touch "$R/etc/sudoers.d/wineuser" "$R/etc/live/x" "$R/setup/x" "$R/var/lib/AccountsService/users/wineuser"
}
gone() { ! grep -q '^wineuser:' "$R/etc/passwd" "$R/etc/shadow" "$R/etc/group" "$R/etc/gshadow"; }
cleared() { [ ! -e "$R/etc/sudoers.d/wineuser" ] && [ ! -e "$R/etc/live" ] && [ ! -e "$R/setup" ] && [ ! -e "$R/var/lib/AccountsService/users/wineuser" ]; }
kept() { [ "$(cat "$R/home/wineuser/.wine/work.txt" 2>/dev/null)" = "a user's work" ] && [ "$(stat -c %u:%a "$R/home/wineuser" 2>/dev/null)" = 4243:700 ]; }

# the old system's /home/wineuser; the live account is logged on (a process of its number, seen in the target's /proc)
account; mkdir -p "$R/home/wineuser/.wine"; echo "a user's work" > "$R/home/wineuser/.wine/work.txt"; chown -R 4243:4243 "$R/home/wineuser"; chmod 700 "$R/home/wineuser"
mkdir -p "$R/proc"; mount --bind /proc "$R/proc"
setpriv --reuid 4243 --regid 4243 --clear-groups sleep 60 & P=$!
"$T/purge" "$R"
check "the live system's account is gone, also when it is logged on" gone
check "the live system's files are gone" cleared
check "a home folder of that name keeps its files, owner and mode" kept
kill "$P"; wait "$P" 2>/dev/null

# a formatted disk: there is no such folder, before and after
rm -rf --one-file-system "$R/home/wineuser"; account; "$T/purge" "$R"
check "without such a folder: the account is gone too" gone
check "and no folder is made" test ! -e "$R/home/wineuser"

# what that relies on: the copy brings no home folder of the live account, so live files never get into an old one
mkdir -p "$T/live/home/wineuser/.wine" "$T/live/etc"; touch "$T/live/home/wineuser/.wine/user.reg" "$T/live/etc/passwd"
python3 "$HERE/tools/mklayout.py" "$T/live" "$T/layout" > /dev/null
check "the layout has the live system's files and not its home folder" eval 'grep -q "^etc/passwd = " "$T/layout/layout.inf" && ! grep -q wineuser "$T/layout/layout.inf"'
check "nothing else in the text mode removes a home folder" eval '! grep -hE "home/|userdel" "$HERE"/textsetup/screens.c "$HERE"/textsetup/main.c | grep -E "rm |userdel"'
exit "$failed"
