#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# B304: wex-register-profiles.sh makes C:\users\<name>\AppData\Local\Temp in the machine root as root. This checks what it makes
# and, more, what it does not touch: a link, a file, a folder of the user's, a folder open to others at every step of the way,
# and a name that is swapped for a link while it runs. Everything happens in a throw-away folder with throw-away accounts.
# Run as root: test_register_profiles_temp.sh [FOLDER], default /tmp.
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
script="$here/wex-register-profiles.sh"
T=$(mktemp -d "${1:-/tmp}/register-temp.XXXXXX")
GROUP="wexrt$$"
ADMINS="wexrta$$"
USR="wexrtu$$"
passed=0
swapper=

cleanup()
{
    [ -z "$swapper" ] || kill "$swapper" 2>/dev/null
    rm -rf "$T"
    userdel "$USR" 2>/dev/null
    userdel "$ADMINS" 2>/dev/null
    groupdel "$GROUP" 2>/dev/null
}
trap cleanup EXIT
fail() { echo "FAIL: $*" >&2; [ ! -s "$T/out" ] || sed 's/^/    /' "$T/out" >&2; exit 1; }
ok() { passed=$((passed + 1)); echo "PASS: $*"; }

groupadd --system "$GROUP" && useradd --system --user-group --no-create-home --shell /usr/sbin/nologin "$ADMINS" &&
    useradd -M -N -s /bin/bash "$USR" || fail "the throw-away accounts"
chmod 755 "$T"
M="$T/machine"
OUTSIDE="$T/outside"

cat > "$T/s0run" <<'EOF'
#!/bin/bash
exit 0
EOF
chmod +x "$T/s0run"
cat > "$T/map" <<'EOF'
WEXACCOUNTS 2 3 1030 11 22 33
bob 1001 k4 active local 21 11 22 33 1029
LAB\alice 1100 k6 active domain 21 44 55 66 1107
EOF
export WEX_S0_RUN="$T/s0run" WEX_MACHINE_ROOT="$M" WEX_ACCOUNTS_MAP="$T/map" WEX_REGISTERED_STATE="$T/state" WEX_ADMINS_USER="$ADMINS"
unset WEX_REGISTER_TEST

# OWNER: a machine root as setup leaves it, and a folder of root's outside that must stay as it is
fresh()
{
    local owner=$1
    rm -rf "$M" "$OUTSIDE" "$T/state"
    mkdir -p "$M/drive_c/users" "$OUTSIDE/AppData/Local"
    chown "root:$GROUP" "$M"
    chown -R "$owner:$GROUP" "$M/drive_c"
    chmod 2775 "$M" "$M/drive_c" "$M/drive_c/users"
    if command -v setfacl >/dev/null; then
        setfacl -R -m "g:$GROUP:rwx,d:u::rwx,d:g::rwx,d:g:$GROUP:rwx,d:o::r-x" "$M/drive_c"
    fi
    chmod 750 "$OUTSIDE"
    echo mine > "$OUTSIDE/file"
}
state() { find "$1" -printf '%P %y %m %u %g %l\n' | sort; }
run() { bash "$script" "$@" > "$T/out" 2>&1; }

for owner in root "$ADMINS"; do
    for umask in 022 077; do
        fresh "$owner"
        ( umask "$umask"; run ) || fail "the run with an empty users folder of $owner"
        for u in bob alice; do
            for d in "$u" "$u/AppData" "$u/AppData/Local" "$u/AppData/Local/Temp"; do
                [ "$(stat -c '%F %a %U %G' "$M/drive_c/users/$d" 2>&1)" = "directory 2775 $owner $GROUP" ] ||
                    fail "users/$d with the owner $owner, umask $umask: $(stat -c '%F %a %U %G' "$M/drive_c/users/$d" 2>&1)"
                if command -v getfacl >/dev/null; then
                    [ "$(getfacl -cp "$M/drive_c/users/$d")" = "$(getfacl -cp "$M/drive_c/users")" ] || fail "the ACL of users/$d"
                fi
            done
        done
        [ ! -s "$T/out" ] || fail "something was said about a good machine root"
    done
    runuser -u "$USR" -- mkdir "$M/drive_c/users/bob/AppData/Local/Temp/x" 2>/dev/null && fail "a user can write the folder"
    ok "the folders are made like their neighbours, owner $owner"
    before=$(state "$M")
    run || fail "the second run"
    [ "$before" = "$(state "$M")" ] || fail "the second run changed something"
    ok "a second run changes nothing, owner $owner"
done

# an account that is registered already (the state file says so) gets the folder too
fresh root
printf 'S-1-5-21-11-22-33-1029 bob\nS-1-5-21-44-55-66-1107 alice\n' > "$T/state"
run || fail "the run with registered accounts"
[ -d "$M/drive_c/users/bob/AppData/Local/Temp" ] && [ -d "$M/drive_c/users/alice/AppData/Local/Temp" ] || fail "registered accounts got no folder"
ok "accounts that are registered already"

# bad COMPONENT KIND: what is in the place of a component; nothing below or behind it may be made or changed
steps=(drive_c users bob AppData Local Temp)
for ((i = 0; i < ${#steps[@]}; i++)); do
    path="$M"
    for ((j = 0; j <= i; j++)); do parent="$path"; path="$path/${steps[j]}"; done
    for kind in link dangling file fifo folder open group; do
        fresh root
        # the way to the component is good
        install -d -m 2775 -o root -g "$GROUP" "$parent"
        case $parent in */bob/AppData/Local) for d in "$M/drive_c/users/bob" "$M/drive_c/users/bob/AppData" "$parent"; do
            chown "root:$GROUP" "$d"; chmod 2775 "$d"; done ;; esac
        rm -rf "$path"
        case $kind in
            link) ln -s "$OUTSIDE" "$path"; chown -h "$USR" "$path" ;;
            dangling) ln -s "$OUTSIDE/new" "$path"; chown -h "$USR" "$path" ;;
            file) echo text > "$path"; chown "$USR" "$path" ;;
            fifo) mkfifo "$path"; chown "$USR" "$path" ;;
            folder) install -d -m 755 -o "$USR" "$path" ;;
            open) install -d -m 777 -o root -g "$GROUP" "$path" ;;
            group) install -d -m 775 -o root -g users "$path" ;;
        esac
        before=$(state "$M"; state "$OUTSIDE")
        timeout 60 bash "$script" bob > "$T/out" 2>&1 || fail "${steps[i]} is a $kind: the registration failed"
        grep -q "no temporary folder for bob: $path" "$T/out" || fail "${steps[i]} is a $kind: nothing was said about $path"
        [ "$before" = "$(state "$M"; state "$OUTSIDE")" ] || { diff <(echo "$before") <(state "$M"; state "$OUTSIDE") >&2; fail "${steps[i]} is a $kind: something was made or changed"; }
        [ ! -e "$OUTSIDE/new" ] || fail "a folder was made through a dangling link"
        grep -q ' bob$' "$T/state" || fail "${steps[i]} is a $kind: the profile was not registered"
    done
    ok "${steps[i]}: a link, a dangling link, a file, a pipe, a user's folder, a folder others may write: said, and nothing touched"
done

# one account's bad folder does not keep the other's from being made
fresh root
install -d -m 755 -o "$USR" "$M/drive_c/users/bob"
run || fail "the run with one bad folder"
[ -d "$M/drive_c/users/alice/AppData/Local/Temp" ] && [ ! -e "$M/drive_c/users/bob/AppData" ] || fail "one bad folder"
ok "one account's bad folder leaves the others alone"

# names that are no folder's
fresh root
cp "$T/map" "$T/map.names"
printf '.. 1200 k9 active local 21 11 22 33 1040\n. 1201 k10 active local 21 11 22 33 1041\n' >> "$T/map.names"
before=$(state "$M")
WEX_ACCOUNTS_MAP="$T/map.names" run .. . || fail "the run with .. and ."
[ "$before" = "$(state "$M")" ] && [ "$(grep -c 'no folder has the name' "$T/out")" = 2 ] || fail "an account called .. or ."
ok "accounts called . and .."

# a program with the system group swaps AppData between a folder of root's and a link while the script runs: whatever the
# script meets, it makes nothing outside
fresh root
run bob || fail "before the swapping"
rm -rf "$M/drive_c/users/bob/AppData/Local/Temp"
( cd "$M/drive_c/users/bob" && exec setpriv --reuid="$USR" --regid="$GROUP" --clear-groups python3 -I - "$OUTSIDE" <<'EOF'
import ctypes, os, sys
os.symlink(sys.argv[1] + '/AppData', 'other')
libc = ctypes.CDLL(None)
while libc.renameat2(-100, b'AppData', -100, b'other', 2) == 0:    # RENAME_EXCHANGE: there is always one of the two
    pass
sys.exit('the names cannot be exchanged')
EOF
) &
swapper=$!
before=$(state "$OUTSIDE")
for i in $(seq 1 100); do [ ! -L "$M/drive_c/users/bob/AppData" ] || break; sleep 0.1; done
[ "$i" -lt 100 ] || fail "nothing is swapped"
made=0
stopped=0
for i in $(seq 1 60); do
    run bob || fail "the run while a name is swapped"
    [ "$before" = "$(state "$OUTSIDE")" ] || fail "something was made or changed outside while a name was swapped"
    if [ -s "$T/out" ]; then stopped=$((stopped + 1)); else made=$((made + 1)); fi
    rmdir "$M"/drive_c/users/bob/*/Local/Temp 2>/dev/null
done
kill -0 "$swapper" 2>/dev/null || fail "the swapping ended early"
[ "$made" -gt 0 ] && [ "$stopped" -gt 0 ] || fail "60 runs met only one of the two: $made made the folder, $stopped stopped"
kill "$swapper" 2>/dev/null; wait "$swapper" 2>/dev/null; swapper=
[ "$before" = "$(state "$OUTSIDE")" ] || fail "outside after the swapping"
ok "a name swapped while the script runs (60 runs: $made made the folder, $stopped stopped)"

echo "ALL PASS ($passed)"
