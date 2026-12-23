#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# test_password_exchange.sh: how wexhost changes the user's own password (src/dlls/wexhost/password.c), without Wine.
#   1. with scripts/fake-passwd.sh in passwd's place: every way the exchange can end
#   2. as root, with the machine's own passwd and PAM: an account in a copy of /etc that only this script sees (a mount
#      namespace), so the machine is not changed. Skipped with a note where that is not possible.
# Last line: password_exchange=PASS or =FAIL.
SRC=$(cd "$(dirname "$0")/.." && pwd)

if [ "$1" = real ]; then   # inside the namespace: real DIR
    dir=$2 user=wexpwtest
    cp -a /etc "$dir/etc" && mount --bind "$dir/etc" /etc || { echo "SKIP no private /etc"; exit 0; }
    useradd -M -d "$dir" -s /bin/sh $user && echo "$user:First-Pass-1" | chpasswd || { echo "SKIP cannot make an account"; exit 0; }
    chage -m 0 $user
    chmod 755 "$dir"
    try() { printf "$1" | runuser -u $user -- "$dir/exchange-real"; }
    before=$(getent shadow $user)
    [ "$(try 'First-Pass-1\n')" = done ] && [ "$(getent shadow $user)" = "$before" ] && echo "ok real: the check says right and changes nothing" ||
        echo "FAIL real: the check of the right password"
    [ "$(try 'not-this-one\nSecond-Pass-2\n')" = wrong ] && [ "$(getent shadow $user)" = "$before" ] && echo "ok real: a wrong old password" ||
        echo "FAIL real: a wrong old password"
    out=$(try 'First-Pass-1\nab\n')
    case $out in refused*) echo "ok real: a short password is refused ($out)" ;; *) echo "FAIL real: a short password: $out" ;; esac
    [ "$(try 'First-Pass-1\nSecond-Pass-2\n')" = done ] && [ "$(getent shadow $user)" != "$before" ] && echo "ok real: changed" ||
        echo "FAIL real: the change"
    [ "$(try 'First-Pass-1\n')" = wrong ] && [ "$(try 'Second-Pass-2\n')" = done ] && echo "ok real: the new password counts" ||
        echo "FAIL real: the new password does not count"
    exit 0
fi

OUT=$(mktemp -d) || exit 2
trap 'rm -rf "$OUT"' EXIT
FAIL=0
cp "$SRC/scripts/fake-passwd.sh" "$OUT/passwd" && chmod 755 "$OUT/passwd"
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -DPASSWD_WAIT_MS=3000 -DPASSWD_PROGRAM="\"$OUT/passwd\"" \
    -o "$OUT/exchange" "$SRC/scripts/password-exchange-test.c" || { echo "password_exchange=FAIL (build)"; exit 1; }

check() {   # check NAME MODE INPUT RESULT PASSWORD-AFTER [LOG]
    local got after
    printf 'old-secret' > "$OUT/password"; echo "$2" > "$OUT/mode"; rm -f "$OUT/log"
    got=$(printf "$3" | "$OUT/exchange" 2>"$OUT/errors"); after=$(cat "$OUT/password")
    if [ "$got" = "$4" ] && [ "$after" = "$5" ] && { [ -z "$6" ] || grep -qxF "$6" "$OUT/log"; } && [ ! -s "$OUT/errors" ]; then echo "ok $1"
    else echo "FAIL $1: '$got', the password is now '$after', log '$(cat "$OUT/log" 2>/dev/null)'"; cat "$OUT/errors"; FAIL=1; fi
}
check "a change"                          normal 'old-secret\nnew-secret\n' done new-secret exchange
check "the check of the right password"   normal 'old-secret\n' done old-secret no-answer
check "the check of a wrong password"     normal 'guess\n' wrong old-secret wrong-old
check "a wrong old password"              normal 'guess\nnew-secret\n' wrong old-secret wrong-old
check "an empty old password"             normal '\nnew-secret\n' wrong old-secret wrong-old
check "a new password that is too short"  short  'old-secret\nab\n' 'refused: You must choose a longer password.' old-secret
check "a password too new to be changed"  young  'old-secret\nnew-secret\n' 'refused: You must wait longer to change your password.' old-secret young
check "the prompts of a domain account"   domain 'old-secret\nnew-secret\n' done new-secret exchange
check "a passwd that says nothing"        mute   'old-secret\nnew-secret\n' 'no service' old-secret mute
check "a passwd that ends in the middle"  crash  'old-secret\nnew-secret\n' refused old-secret crash
check "a passwd that does not answer"     hang   'old-secret\nnew-secret\n' 'no service' old-secret
check "a passwd killed after both new passwords"  kill-after 'old-secret\nnew-secret\n' uncertain old-secret kill-after
check "a passwd hanging after both new passwords" hang-after 'old-secret\nnew-secret\n' uncertain old-secret hang-after

have_tools() { local t; for t in passwd useradd chpasswd chage runuser unshare; do command -v $t >/dev/null || return 1; done; }
if [ "$(id -u)" != 0 ] || ! have_tools; then
    echo "note: the part with the real passwd needs root and Debian's account tools: skipped"
elif cc -O1 -Wall -Wextra -DPASSWD_WAIT_MS=60000 -DPASSWD_PROGRAM='"/usr/bin/passwd"' -o "$OUT/exchange-real" "$SRC/scripts/password-exchange-test.c"; then
    mkdir "$OUT/real"; mv "$OUT/exchange-real" "$OUT/real/"; chmod 755 "$OUT"
    unshare --mount --propagation private bash "$SRC/scripts/test_password_exchange.sh" real "$OUT/real" > "$OUT/real.log" 2>&1
    cat "$OUT/real.log"
    grep -q '^FAIL' "$OUT/real.log" && FAIL=1
    grep -qE '^(ok|SKIP)' "$OUT/real.log" || { echo "FAIL the part with the real passwd did not run"; FAIL=1; }
else FAIL=1; fi

[ $FAIL = 0 ] && { echo "password_exchange=PASS"; exit 0; }
echo "password_exchange=FAIL"; exit 1
