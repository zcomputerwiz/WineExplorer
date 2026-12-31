#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# B304: wex-register-profiles.sh makes C:\users\<name>\AppData\Local\Temp in the machine root as root. This checks what it makes
# and, more, what it does not touch: a link, a file, a folder of the user's, a folder open to others at every step of the way,
# and a name that is swapped for a link while it runs. Then who can look into the folder, before and after setup's permission pass.
# Everything happens in a throw-away folder with throw-away accounts.
# Run as root: test_register_profiles_temp.sh [FOLDER], default /tmp.
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
script="$here/wex-register-profiles.sh"
T=$(mktemp -d "${1:-/tmp}/register-temp.XXXXXX") || exit 2
GROUP="wexrt$$"
OWN="wexrto$$"
OTHER="wexrtp$$"
BOB="wexrtb$$"
CAROL="wexrtc$$"
ADMINS="wexrta$$"
USR="wexrtu$$"
passed=0
swapper=

cleanup()
{
    [ -z "$swapper" ] || kill "$swapper" 2>/dev/null
    rm -rf --one-file-system "$T"
    userdel "$USR" 2>/dev/null
    userdel "$OWN" 2>/dev/null
    userdel "$OTHER" 2>/dev/null
    userdel "$CAROL" 2>/dev/null
    userdel "$BOB" 2>/dev/null
    groupdel "$CAROL" 2>/dev/null
    groupdel "$BOB" 2>/dev/null
    userdel "$ADMINS" 2>/dev/null
    groupdel "$GROUP" 2>/dev/null
}
trap cleanup EXIT
fail() { echo "FAIL: $*" >&2; [ ! -s "$T/out" ] || sed 's/^/    /' "$T/out" >&2; exit 1; }
ok() { passed=$((passed + 1)); echo "PASS: $*"; }

groupadd --system "$GROUP" && useradd --system --user-group --no-create-home --shell /usr/sbin/nologin "$ADMINS" &&
    useradd -M -N -s /bin/bash "$USR" && useradd -M -U -s /bin/bash "$OWN" && useradd -M -U -s /bin/bash "$OTHER" || fail "the throw-away accounts"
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
    mkdir -p "$M/drive_c/users" "$M/drive_c/windows/temp" "$OUTSIDE/AppData/Local"
    chown "root:$GROUP" "$M"
    chown -R "$owner:$GROUP" "$M/drive_c"
    chmod 2775 "$M" "$M/drive_c" "$M/drive_c/users" "$M/drive_c/windows" "$M/drive_c/windows/temp"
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
                mode=2775; [ "$d" != "$u" ] || mode=2770
                [ "$(stat -c '%F %a %U %G' "$M/drive_c/users/$d" 2>&1)" = "directory $mode $owner $GROUP" ] ||
                    fail "users/$d with the owner $owner, umask $umask: $(stat -c '%F %a %U %G' "$M/drive_c/users/$d" 2>&1)"
                if [ "$d" != "$u" ] && command -v getfacl >/dev/null; then
                    [ "$(getfacl -cp "$M/drive_c/users/$d")" = "$(getfacl -cp "$M/drive_c/users")" ] || fail "the ACL of users/$d"
                fi
            done
        done
        [ ! -s "$T/out" ] || fail "something was said about a good machine root"
    done
    runuser -u "$USR" -- mkdir "$M/drive_c/users/bob/AppData/Local/Temp/x" 2>/dev/null && fail "a user can write the folder"
    [ "$(stat -c '%F %U' "$M/drive_c/windows/temp/bob")" = "symbolic link root" ] &&
        [ "$(readlink -f "$M/drive_c/windows/temp/bob")" = "$(readlink -f "$M/drive_c/users/bob/AppData/Local/Temp")" ] || fail "the second name of the folder"
    runuser -u "$USR" -- ls "$M/drive_c/windows/temp/bob/" >/dev/null 2>&1 && fail "another account looks in by the second name"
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
        [ ! -d "$M/drive_c/users/bob" ] || chmod 2770 "$M/drive_c/users/bob"    # closed already: nothing at all is to change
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

# what has the place of the second name stays as it is, and is said
for kind in link file folder; do
    fresh root
    path="$M/drive_c/windows/temp/bob"
    case $kind in link) ln -s "$OUTSIDE" "$path" ;; file) echo text > "$path" ;; folder) install -d -m 755 -o "$USR" "$path" ;; esac
    before=$(state "$M/drive_c/windows"; state "$OUTSIDE")
    run bob || fail "the second name is a $kind: the registration failed"
    grep -q "no temporary folder for bob: $path is not the link" "$T/out" || fail "the second name is a $kind: nothing was said"
    [ "$before" = "$(state "$M/drive_c/windows"; state "$OUTSIDE")" ] || fail "the second name is a $kind: something was changed"
done
ok "the second name: another link, a file, a folder: said, and nothing touched"

# one account's bad folder does not keep the other's from being made
fresh root
install -d -m 755 -o "$USR" "$M/drive_c/users/bob"
run || fail "the run with one bad folder"
[ -d "$M/drive_c/users/alice/AppData/Local/Temp" ] && [ ! -e "$M/drive_c/users/bob/AppData" ] || fail "one bad folder"
ok "one account's bad folder leaves the others alone"

# who can look in. An elevated program has the user's number and the system group as its effective group, with the user's groups
# beside it; session 0's account has the system group only
as_user() { local who=$1; shift; runuser -u "$who" -- "$@" >/dev/null 2>&1; }
as_elevated() { local who=$1; shift; setpriv --reuid="$who" --regid="$GROUP" --groups="$(id -g "$who"),$(getent group "$GROUP" | cut -d: -f3)" "$@" >/dev/null 2>&1; }
as_session0() { setpriv --reuid="$ADMINS" --regid="$GROUP" --clear-groups "$@" >/dev/null 2>&1; }
who_looks_in() # what the check is about
{
    local d="$M/drive_c/users/$OWN" t="$M/drive_c/users/$OWN/AppData/Local/Temp"
    # as an elevated program leaves it: others may read the file itself
    as_elevated "$OWN" sh -c "umask 022; echo secret > '$t/left' && mkdir '$d/Desktop' && echo secret > '$d/Desktop/left'" || fail "$1: an elevated program of the user cannot write"
    as_elevated "$OWN" cat "$t/left" || fail "$1: an elevated program of the user cannot read"
    as_session0 sh -c "cat '$t/left' && echo more >> '$d/by-session0'" || fail "$1: session 0 cannot use it"
    as_user "$OWN" ls "$d" && as_user "$OWN" cat "$t/left" || fail "$1: the account itself cannot look in"
    as_user "$OWN" sh -c "echo x > '$d/x'" && fail "$1: the account itself, not elevated, can write"
    as_user "$OWN" mv "$d/AppData" "$d/gone" && fail "$1: the account itself, not elevated, can rename a folder"
    as_user "$OTHER" ls "$d" && fail "$1: another account can list the folder"
    as_user "$OTHER" cat "$t/left" && fail "$1: another account can read what an elevated program left in Temp"
    as_user "$OTHER" cat "$d/Desktop/left" && fail "$1: another account can read what an elevated program left beside Temp"
    as_user "$OTHER" ls "$M/drive_c/users/Public" || fail "$1: the shared folder is closed"
    rm -f "$t/left" "$d/by-session0"; rm -rf --one-file-system "$d/Desktop"
}
cat > "$T/map.own" <<EOF
WEXACCOUNTS 2 3 1030 11 22 33
$OWN $(id -u "$OWN") k4 active local 21 11 22 33 1029
$OTHER $(id -u "$OTHER") k5 active local 21 11 22 33 1030
$USR $(id -u "$USR") k6 active local 21 11 22 33 1031
EOF
# setup's permission pass itself, cut out of its script
sed -n "/<<'FIXPERMS'/,/^FIXPERMS\$/p" "$here/setup-machine-root.sh" | sed '1d;$d' > "$T/pass.py"
grep -q 'def in_tree' "$T/pass.py" || fail "the permission pass was not found in setup-machine-root.sh"
WEX_ACCOUNTS_MAP="$T/map.own"
for owner in root "$ADMINS"; do
    fresh "$owner"
    install -d -m 2775 -o "$owner" -g "$GROUP" "$M/drive_c/users/Public"
    run || fail "the run for the readers, owner $owner"
    [ ! -s "$T/out" ] || fail "something was said, owner $owner"
    who_looks_in "made new, owner $owner"
    ok "a new folder: elevated programs and session 0 use it, the account looks in, another account does not, owner $owner"
    [ "$(stat -c %a "$M/drive_c/users/$USR")" = 2770 ] && ! as_user "$USR" ls "$M/drive_c/users/$USR" ||
        fail "an account in a shared group: its group got in"
    before=$(getfacl -cp "$M/drive_c/users/$OWN")
    admins=$ADMINS; [ "$owner" != root ] || admins=
    python3 -I "$T/pass.py" "$M" "$GROUP" nobody "$admins" > "$T/out" 2>&1 || fail "the permission pass, owner $owner"
    [ "$before" = "$(getfacl -cp "$M/drive_c/users/$OWN")" ] || { getfacl -cp "$M/drive_c/users/$OWN" >&2; fail "the permission pass changed the folder, owner $owner"; }
    who_looks_in "after the permission pass, owner $owner"
    [ "$(stat -c '%a %U' "$M/drive_c/users/Public")" = "2775 $owner" ] || fail "the permission pass and the shared folder"
    ok "setup's permission pass leaves it so, owner $owner"

    # a folder of an older version, open to all, with something in it
    fresh "$owner"
    install -d -m 2775 -o "$owner" -g "$GROUP" "$M/drive_c/users/Public"
    for d in "$OWN" "$OWN/AppData" "$OWN/AppData/Local" "$OWN/AppData/Local/Temp"; do install -d -m 2775 -o "$owner" -g "$GROUP" "$M/drive_c/users/$d"; done
    as_user "$OTHER" ls "$M/drive_c/users/$OWN" || fail "the old folder is not open"
    printf 'S-1-5-21-11-22-33-1029 %s\n' "$OWN" > "$T/state"
    run || fail "the run with an old folder"
    who_looks_in "an old folder, owner $owner"
    before=$(state "$M"; getfacl -cp "$M/drive_c/users/$OWN")
    run || fail "the second run with an old folder"
    [ "$before" = "$(state "$M"; getfacl -cp "$M/drive_c/users/$OWN")" ] || fail "the second run with an old folder changed something"
    ok "a folder of an older version is closed at the next run, owner $owner"
    # what somebody closed further stays as it is
    chmod 2700 "$M/drive_c/users/$OWN"; before=$(getfacl -cp "$M/drive_c/users/$OWN")
    run; [ "$before" = "$(getfacl -cp "$M/drive_c/users/$OWN")" ] || fail "a folder that was closed further was opened"
    ok "a folder that somebody closed further stays closed, owner $owner"
done
# a permission pass still opens what root's umask closed: only folders that the system group can use are an account's
fresh root
( umask 077; mkdir -p "$M/drive_c/users/wexsetup/AppData" "$M/drive_c/users/Public" )
python3 -I "$T/pass.py" "$M" "$GROUP" nobody "$ADMINS" > "$T/out" 2>&1 || fail "the permission pass with root's own folders"
[ "$(stat -c %a "$M/drive_c/users/wexsetup" "$M/drive_c/users/Public" | tr '\n' ' ')" = "2775 2775 " ] || fail "root's own folders stayed closed"
ok "the permission pass still opens setup's own folders"

# the group's entry goes with the account: the next account may get the number of a deleted group
people() # NAME:active or NAME:tombstone ...: the map; an account has the same SID in every map
{
    local p n
    echo 'WEXACCOUNTS 2 3 1030 11 22 33' > "$T/map.people"
    for p in "$@"; do
        case ${p%:*} in "$BOB") n=1101 ;; "$CAROL") n=1102 ;; "$OWN") n=1103 ;; *) n=1104 ;; esac
        echo "${p%:*} $(id -u "${p%:*}" 2>/dev/null || echo 1999) k$n ${p#*:} local 21 11 22 33 $n" >> "$T/map.people"
    done
}
WEX_ACCOUNTS_MAP="$T/map.people"
for owner in root "$ADMINS"; do
    fresh "$owner"
    install -d -m 2775 -o "$owner" -g "$GROUP" "$M/drive_c/users/Public"
    setfacl -m "g:$OTHER:r-x" "$M/drive_c/users/Public"
    useradd -M -U -s /bin/bash "$BOB" || fail "the account bob"
    number=$(id -u "$BOB"); group=$(id -g "$BOB")
    people "$BOB:active" "$OWN:active"
    run || fail "the run with bob"
    d="$M/drive_c/users/$BOB"
    echo secret > "$d/AppData/Local/Temp/left"; chmod 644 "$d/AppData/Local/Temp/left"
    as_user "$BOB" cat "$d/AppData/Local/Temp/left" || fail "bob cannot look into his folder"
    own=$(getfacl -cp "$M/drive_c/users/$OWN"); public=$(getfacl -cp "$M/drive_c/users/Public"); was=$(getfacl -cpn "$d")
    # folders that are not ours to change, and a link to one that has such an entry
    install -d -m 750 -o "$USR" "$M/drive_c/users/theirs"; setfacl -m "g:$group:r-x" "$M/drive_c/users/theirs"
    install -d -m 750 "$OUTSIDE/there"; setfacl -m "g:$group:r-x" "$OUTSIDE/there"; ln -s "$OUTSIDE/there" "$M/drive_c/users/link"
    theirs=$(getfacl -cpn "$M/drive_c/users/theirs" "$OUTSIDE/there")

    userdel "$BOB"; groupdel "$BOB" 2>/dev/null
    groupadd -g "$group" "$CAROL" && useradd -M -u "$number" -g "$CAROL" -s /bin/bash "$CAROL" || fail "carol with bob's number"
    people "$BOB:tombstone" "$CAROL:active" "$OWN:active"
    as_user "$CAROL" cat "$d/AppData/Local/Temp/left" || fail "carol does not have what is to be taken from her"
    run "$CAROL" || fail "the run with carol"
    as_user "$CAROL" ls "$d" && fail "carol, with bob's number, can list his folder"
    as_user "$CAROL" cat "$d/AppData/Local/Temp/left" && fail "carol, with bob's number, can read what his elevated programs left"
    as_user "$CAROL" ls "$M/drive_c/users/$CAROL" || fail "carol cannot look into her own folder"
    [ "$(getfacl -cpn "$d")" = "$(grep -v "^group:$group:" <<<"$was")" ] || { getfacl -cpn "$d" >&2; fail "more than bob's entry changed"; }
    [ "$own" = "$(getfacl -cp "$M/drive_c/users/$OWN")" ] && [ "$public" = "$(getfacl -cp "$M/drive_c/users/Public")" ] || fail "another folder changed with bob's"
    [ "$theirs" = "$(getfacl -cpn "$M/drive_c/users/theirs" "$OUTSIDE/there")" ] || fail "a user's folder or one behind a link was changed"
    ok "bob is deleted: carol, who got his number, cannot look into his folder, owner $owner"
    before=$(state "$M"; getfacl -RcpP "$M/drive_c/users"); run
    [ "$before" = "$(state "$M"; getfacl -RcpP "$M/drive_c/users")" ] || fail "the run after that changed something"

    useradd -M -U -s /bin/bash "$BOB" || fail "bob again"
    people "$CAROL:active" "$BOB:active" "$OWN:active"
    run || fail "the run with bob again"
    as_user "$BOB" cat "$d/AppData/Local/Temp/left" || fail "bob, made again, cannot look into his folder"
    as_user "$BOB" sh -c "echo x > '$d/x'" && fail "bob, made again, can write"
    as_user "$CAROL" ls "$d" && fail "carol can look into the folder of bob, made again"
    ok "bob, made again under his name, has his entry back, owner $owner"

    # bob gets another name: his group and his folder keep the first one, and he can still look in
    usermod -l "$BOB"x "$BOB"; sed -i "s/^$BOB /${BOB}x /" "$T/map.people"
    before=$(state "$M"; getfacl -RcpP "$M/drive_c/users"); run
    [ "$before" = "$(state "$M"; getfacl -RcpP "$M/drive_c/users")" ] || fail "a rename changed the folders"
    as_user "$BOB"x cat "$d/AppData/Local/Temp/left" || fail "bob, renamed, cannot look into his folder"
    usermod -l "$BOB" "$BOB"x; sed -i "s/^${BOB}x /$BOB /" "$T/map.people"; run
    ok "bob, renamed, keeps his folder, owner $owner"

    # the group is no longer the account's own; the mask stays what it is
    chmod g-w "$d"; mask=$(getfacl -cp "$d" | grep '^mask')
    usermod -aG "$BOB" "$OTHER"; run
    as_user "$OTHER" ls "$d" && fail "another member of bob's group can look in"
    as_user "$BOB" ls "$d" && fail "the entry of a group with two members stayed"
    gpasswd -d "$OTHER" "$BOB" >/dev/null; run
    as_user "$BOB" ls "$d" || fail "bob does not have the entry again when his group is his own again"
    usermod -g "$BOB" "$CAROL"; run
    as_user "$CAROL" ls "$d" && fail "somebody with bob's group as the primary one can look in"
    [ "$mask" = "$(getfacl -cp "$d" | grep '^mask')" ] || fail "the mask changed"
    ok "a second member of bob's group, and one with it as the primary group, owner $owner"
    userdel "$CAROL"; userdel "$BOB" 2>/dev/null; groupdel "$CAROL" 2>/dev/null; groupdel "$BOB" 2>/dev/null
done
WEX_ACCOUNTS_MAP="$T/map"

# the account that the tree belongs to is the one that sysrun.conf names, not a fixed one
fresh "$ADMINS"
printf '#!/bin/sh\n[ "$1 $2" = "--print-value admins_user" ] || exit 1\n%s\n' "echo $ADMINS" > "$T/reader"; chmod +x "$T/reader"
sed "s#/usr/local/libexec/wineexplorer/wex-is-admin#$T/reader#" "$here/lib/wex-common.sh" > "$T/wex-common.sh"
env -u WEX_ADMINS_USER WEX_LIB_DIR="$T" bash "$script" bob > "$T/out" 2>&1 || fail "the run with sysrun.conf's account"
[ -d "$M/drive_c/users/bob/AppData/Local/Temp" ] || fail "the account that sysrun.conf names is not trusted"
printf '#!/bin/sh\nexit 1\n' > "$T/reader"
rm -rf --one-file-system "$M/drive_c/users/bob"
env -u WEX_ADMINS_USER WEX_LIB_DIR="$T" bash "$script" bob > "$T/out" 2>&1 || fail "the run with a refused sysrun.conf"
[ ! -e "$M/drive_c/users/bob" ] && grep -q 'belongs to uid' "$T/out" || fail "a refused sysrun.conf: somebody was trusted"
ok "admins_user is read from sysrun.conf, and a refused file names nobody"

# names that are no folder's
fresh root
cp "$T/map" "$T/map.names"
printf '.. 1200 k9 active local 21 11 22 33 1040\n. 1201 k10 active local 21 11 22 33 1041\npublic 1202 k11 active local 21 11 22 33 1042\n' >> "$T/map.names"
before=$(state "$M")
WEX_ACCOUNTS_MAP="$T/map.names" run .. . public || fail "the run with .., . and public"
[ "$before" = "$(state "$M")" ] && [ "$(grep -c 'no folder has the name' "$T/out")" = 3 ] || fail "an account called .., . or public"
ok "accounts called ., .. and public"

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
