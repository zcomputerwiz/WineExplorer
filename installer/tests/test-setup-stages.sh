#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# An installation after the text mode, with the power cut at every step of its two runners (wex-gui-setup.sh, wex-oobe.sh; OS-138,
# docs/UPDATE_POWER_CUT.md): the machine "starts" again until the logon screen comes, and then everything has to be there, once: the answers,
# the machine root, one account, the choice about updates, and nothing of the installation's own. Then the first part of
# setup-machine-root.sh, which moves the template into the machine root, in the same way.
#
# The runners are the real ones. setup.exe, oobe.exe, Wine, Xorg, systemctl and reboot are stand-ins; the first two write the stage when their
# sources do. Each start is a PID and mount namespace of its own, with /etc, /var, /usr/local and /home on a throwaway overlay that lasts
# until the installation is finished; a cut kills the namespace. Root only; changes nothing of the machine it runs on.
#   test-setup-stages.sh [every N-th step, 1]     WEX_STAGES_TREE: another tree to test
set -uo pipefail
[ "$(id -u)" = 0 ] || { echo "FAIL: run as root" >&2; exit 1; }
TREE=${WEX_STAGES_TREE:-$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)}
STRIDE=${1:-1}
if [ "${WEX_STAGES_NS:-}" != 1 ]; then
    T=$(mktemp -d "${TMPDIR:-/tmp}/wex-stages.XXXXXX"); trap 'rmdir "$T"' EXIT   # (what is in it is on a tmpfs of the namespace)
    WEX_STAGES_NS=1 WEX_STAGES_TREE=$TREE T=$T unshare -m --propagation private bash "$0" "$STRIDE"; exit
fi
mount -t tmpfs -o mode=755 tmpfs "$T" || exit 1
failed=0 passed=0
pass() { echo "PASS: $*"; passed=$((passed + 1)); }
fail() { echo "FAIL: $*" >&2; failed=$((failed + 1)); }

# ---- the stand-ins ----------------------------------------------------------------------------------------------------------
mkdir -m 755 "$T/bin" "$T/fake"; mkdir -m 777 "$T/state"
cat > "$T/bin/step" <<'EOF'
#!/bin/bash
# a step of the runner, then the program itself; at step $CUT the power goes (the outer script kills everything)
name=${0##*/}; S=$STAGES_STATE
n=$(( $(cat "$S/count") + 1 )); echo "$n" > "$S/count"
if [ "$n" = "$CUT" ]; then all="$name $*"; echo "$n ${all:0:90}" > "$S/cut"; exec /bin/sleep 1000; fi
[ "$name" != su ] || name=runuser
case "$BREAK $name $*" in "cp cp "*/system.reg" "*/machine/) echo "cp: error writing '/var/lib/wineexplorer/machine/system.reg': No space left on device" >&2; exit 1 ;; esac
if [ "$(id -u)" = 0 ]; then echo "$name $*"; else echo "$name $* uid=$(id -u)"; fi >> "$S/steps"
[ "$name" != sync ] || exit 0   # (what is on the disk is not seen here, and the whole machine's disks would have to wait)
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin exec "$name" "$@"
EOF
for f in mv cp rm ln chown chmod sync find useradd userdel usermod mktemp install su; do ln -s step "$T/bin/$f"; done
stub() { { echo '#!/bin/bash'; echo 'S=$STAGES_STATE'; cat; } > "$T/$1"; }
for f in plymouth xset chvt xhost xdpyinfo xdotool logger; do echo 'exit 0' | stub "bin/$f"; done
echo 'exit 1' | stub bin/pidof
echo 'exec /bin/sleep 0.03' | stub bin/sleep
echo 'touch "$S/reboot"; exec /bin/sleep 1000' | stub bin/reboot
stub bin/Xorg <<'EOF'
[ "$BREAK" != Xorg ] || exit 1
touch "$S/xorg"; echo 0 >&3; trap 'rm -f "$S/xorg"; exit 0' TERM; while :; do /bin/sleep 0.02; done
EOF
stub bin/systemctl <<'EOF'
case "$*" in
    "--no-block start wex-setup-screen@"*)
        echo "screen ${3##*@}" >> "$S/log"
        [ "${3##*@}" != failed.service ] || { cp /run/wex-setup-failure "$S/failure"; [ ! -e "$S/xorg" ] || echo "BAD the text screen comes while Xorg runs" >> "$S/log"; } ;;
    "stop wex-setup-screen@starting.service") echo "screen away" >> "$S/log" ;;
    "restart display-manager.service")
        [ ! -e /etc/wineexplorer/setup/stage ] || echo "BAD the logon screen starts with the stage file there" >> "$S/log"
        [ ! -e "$S/xorg" ] || echo "BAD the logon screen starts while the installation's Xorg runs" >> "$S/log"
        echo "logon screen" >> "$S/log"; touch "$S/logon" ;;
esac
EOF
stub fake/wine <<'EOF'
W=/etc/wineexplorer/setup P=$WINEPREFIX
prefix() {   # as Wine makes one: a program file that is there is kept, also an empty one
    mkdir -p "$P/drive_c/windows/system32"
    [ -e "$P/drive_c/windows/system32/kernel32.dll" ] || echo dll > "$P/drive_c/windows/system32/kernel32.dll"
    [ -e "$P/system.reg" ] || echo "WINE REGISTRY Version 2 system" > "$P/system.reg"
}
case "$*" in
    "wineboot -i")
        [ ! -L "$P/system.reg" ] || echo "BAD wineboot in the machine root's template" >> "$S/log"
        tail -n 1 "$S/log" | grep -qx "screen starting.service" || echo "BAD nothing on the screen while Wine starts for the first time" >> "$S/log"
        prefix ;;
    "wineboot -u")
        [ "$BREAK" != wineboot ] || { echo "wine: could not load ntdll.so"; exit 1; }
        [ ! -L "$P/system.reg" ] || echo "BAD wineboot in the machine root's template" >> "$S/log"
        prefix; mkdir -p "$P/drive_c/Program Files/Common Files" "$P/drive_c/Program Files (x86)" "$P/drive_c/ProgramData" "$P/drive_c/users/Public"
        echo x > "$P/drive_c/Program Files/Common Files/x"
        for h in system userdef user; do echo "WINE REGISTRY Version 2 $h" > "$P/$h.reg"; done ;;
    *setup.exe*)
        [ "$(tail -n 1 "$S/log")" = "screen away" ] || echo "BAD the text screen is in front of setup.exe" >> "$S/log"
        echo "setup.exe" >> "$S/log"; [ "$BREAK" != setup.exe ] || exit 0
        [ ! -L "$P/system.reg" ] || { echo "BAD setup.exe in the machine root's template" >> "$S/log"; exit 1; }
        prefix; printf 'RegisteredOwner=Test\n' > "$W/owner"; printf 'WORK\n' > "$W/workgroup"; printf '00000407\n' > "$W/keyboard"
        [ "$SETUP_WRITES_STAGE" != 1 ] || { echo oobe > "$W/stage"; }
        /bin/sleep 0.1; touch "$W/stage-gui-done" ;;
    *oobe.exe*)
        echo "oobe.exe" >> "$S/log"; [ "$BREAK" != oobe.exe ] || exit 0
        [ -L "$P/system.reg" ] && [ -e "$P/system.reg" ] || echo "BAD oobe.exe with a template that is not the machine root's" >> "$S/log"
        echo off > "$W/automatic-updates"
        name=alice; ! grep -qx alice "$S/accounts" 2>/dev/null || name=alice2
        echo "$name" >> "$S/accounts"
        [ "$OOBE_REMOVES_STAGE" != 1 ] || rm -f "$W/stage" "$W/stage-oobe"
        /bin/sleep 0.1; touch "$W/stage-oobe-done" ;;
esac
EOF
echo 'exit 0' | stub fake/wineserver
echo 'echo "strip" >> "$S/log"' | stub fake/wex-personalize-prefix
echo '[ "$1" != --oobe-coordinator ] || exec /bin/sleep 1000' | stub fake/wex-components
# the machine root: what the real script does as far as the runners see it, in its order; "complete" is its last word
stub fake/wex-setup-machine.sh <<'EOF'
R=/var/lib/wineexplorer/machine P=/etc/skel/.wine
stage() { [ "$(cat /etc/wineexplorer/setup/stage)" != oobe ] || echo "BAD the stage is oobe while the machine root is made" >> "$S/log"; }
stage; mkdir -p "$R/drive_c"; echo "machine root" >> "$S/log"
[ "$BREAK" != machine ] || { echo "cp: error writing '$R/x': No space left on device" >&2; exit 1; }
if [ ! -d "$R/drive_c/windows/system32" ]; then
    [ -d "$P/drive_c/windows/system32" ] || { echo "BAD no template to make the machine root from" >> "$S/log"; exit 1; }
    cp "$P/system.reg" "$P/user.reg" "$R/"; mv -T "$P/drive_c/windows" "$R/drive_c/windows"
fi
rm -rf "$P/drive_c/windows"; ln -sfn "$R/drive_c/windows" "$P/drive_c/windows"; ln -sfn "$R/system.reg" "$P/system.reg"
chown -R root:root "$P"; stage; sync; cp "$R/system.reg" "$R/complete"
EOF
chmod 755 "$T/bin/step" "$T/bin/"* "$T/fake/"*
export STAGES_STATE="$T/state" SETUP_WRITES_STAGE=0 OOBE_REMOVES_STAGE=0
! grep -q 'setup\\\\stage"' "$TREE/src/programs/setup/setup.c" || SETUP_WRITES_STAGE=1
! grep -q 'setup\\\\stage"' "$TREE/src/programs/oobe/oobe.c" || OOBE_REMOVES_STAGE=1

cat > "$T/start.sh" <<'EOF'
#!/bin/bash
for d in etc var usr/local home; do
    k=${d////_}; mount -t overlay overlay -o "lowerdir=/$d,upperdir=$T/disk/$k.u,workdir=$T/disk/$k.w" "/$d" || { echo "no overlay for /$d" >&2; exit 98; }
done
mount -t tmpfs tmpfs /run
export PATH="$T/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" WEX_LIB_DIR="$TREE/scripts/lib"
if [ -n "${1:-}" ]; then . "$1"; exit; fi
[ -e /etc/wineexplorer/setup/stage ] || { touch "$STAGES_STATE/logon"; exit 0; }     # (the units' conditions: the logon screen starts by itself)
bash "$TREE/installer/scripts/wex-gui-setup.sh"; echo "gui runner: $?"
[ -e /etc/wineexplorer/setup/stage ] || exit 0
bash "$TREE/installer/scripts/wex-oobe.sh"; echo "oobe runner: $?"
EOF
export T TREE CUT BREAK= WEX_DEBUG_SERIAL="$T/state/serial"
start() {   # a start of the machine with $CUT, until it is cut, restarts or has nothing more to do
    rm -f "$T/state/cut" "$T/state/reboot" "$T/state/xorg"; echo 0 > "$T/state/count"; chmod 666 "$T/state/count"
    unshare -pmf --mount-proc --kill-child --propagation private bash "$T/start.sh" "$@" >> "$T/state/out" 2>&1 < /dev/null &
    local pid=$! i
    for ((i = 0; i < 3000; i++)); do
        [ ! -e "$T/state/cut" ] && [ ! -e "$T/state/reboot" ] && kill -0 "$pid" 2>/dev/null || break
        /bin/sleep 0.02
    done
    [ "$i" -lt 3000 ] || echo "BAD a start that does not end" >> "$T/state/log"
    { kill -KILL "$pid"; wait "$pid"; } 2>/dev/null
}
disk() {   # STAGE: a disk after the text mode, in that stage
    rm -rf "$T/disk" "$T/state/"*; : > "$T/state/log"; : > "$T/state/accounts"; : > "$T/state/out"; : > "$T/state/steps"; : > "$T/state/serial"; chmod 666 "$T/state/"*
    mkdir -p "$T/disk/"{etc,var,usr_local,home}.{u,w} "$T/disk/etc.u/wineexplorer/setup" "$T/disk/etc.u/skel/.wine" "$T/disk/usr_local.u/"{bin,lib,libexec} "$T/disk/var.u/lib/wineexplorer"
    # (nothing of an installation, or of another test, that this machine has shows through: opaque folders)
    python3 -I -c 'import os, sys
for d in sys.argv[1:]: os.setxattr(d, "trusted.overlay.opaque", b"y")' "$T/disk/etc.u/wineexplorer" "$T/disk/etc.u/skel" "$T/disk/usr_local.u/"{bin,lib,libexec} "$T/disk/var.u/lib/wineexplorer" || exit 1
    chmod 755 "$T/disk/"*.u; cp "$T/fake/"* "$T/disk/usr_local.u/bin/"
    printf '%s' "$1" > "$T/disk/etc.u/wineexplorer/setup/stage"; echo 'AdminPassword=x' > "$T/disk/etc.u/wineexplorer/setup/unattend.sif"
}
E="$T/disk/etc.u" M="$T/disk/var.u/lib/wineexplorer/machine"
finish() {   # starts without a cut until the logon screen comes
    local n; CUT=0
    for ((n = 1; n <= 5; n++)); do [ -e "$T/state/logon" ] || start; done
}
wrong() {   # what is not as it has to be at the end
    grep BAD "$T/state/log" | sort -u
    ! grep -q '^machine root' "$T/state/log" || grep -q '^screen working' "$T/state/log" || echo "nothing on the screen while the machine's files are made"
    [ -e "$T/state/logon" ] || echo "the logon screen never comes (stage '$(cat "$E/wineexplorer/setup/stage" 2>/dev/null)')"
    [ ! -e "$E/wineexplorer/setup/stage" ] && [ -z "$(ls -A "$E/wineexplorer/setup" 2>/dev/null)" ] || echo "left in setup/: $(ls -A "$E/wineexplorer/setup")"
    ! grep -q '^wexsetup:' "$E/passwd" 2>/dev/null || echo "the account wexsetup is left"
    [ "$(cat "$T/state/accounts")" = alice ] || echo "accounts: $(tr '\n' ' ' < "$T/state/accounts")"
    [ -e "$M/complete" ] && [ -s "$M/drive_c/windows/system32/kernel32.dll" ] && [ -e "$M/system.reg" ] || echo "the machine root is not complete"
    [ -L "$E/skel/.wine/system.reg" ] && [ -L "$E/skel/.wine/drive_c/windows" ] || echo "the template is not linked"
    [ -z "$(find "$E/skel/.wine" ! -user root -print -quit)" ] || echo "the template belongs to somebody else"
    grep -q 'Unattended-Upgrade "0"' "$E/apt/apt.conf.d/20auto-upgrades" 2>/dev/null || echo "the choice about updates is lost"
    [ "$(cat "$E/wineexplorer/owner" "$E/wineexplorer/workgroup" "$E/wineexplorer/keyboard" 2>/dev/null)" = $'RegisteredOwner=Test\nWORK\n00000407' ] || echo "the answers are lost"
}
report() {   # NAME: the case is done
    local bad; bad=$(wrong | tr '\n' ';')
    if [ -z "$bad" ]; then return 0; fi
    echo "  $1: $bad"; return 1
}

# ---- every step -------------------------------------------------------------------------------------------------------------
# (the steps are counted from the start of the machine; WHICH start is cut: the first, with GUI-mode Setup, or the second, with OOBE)
for which in 1 2; do
    cuts=0 bad=0; list=
    for ((step = 1; step < 400; step += STRIDE)); do
        disk gui
        if [ "$which" = 2 ]; then CUT=0; start; fi
        CUT=$step; start
        if [ ! -e "$T/state/cut" ]; then break; fi
        at="cut at step $(cat "$T/state/cut")"; stage=$(cat "$E/wineexplorer/setup/stage" 2>/dev/null || echo none)
        asked=$(grep -c '^setup.exe' "$T/state/log"); cuts=$((cuts + 1))
        finish
        ok=1; line=$(report "$at, stage $stage") || ok=0
        if [ "$stage" != gui ] && [ "$(grep -c '^setup.exe' "$T/state/log")" != "$asked" ]; then ok=0; line="$line  $at: setup.exe asked again after the stage $stage"; fi
        [ "$ok" = 1 ] || { bad=$((bad + 1)); list="$list$line"$'\n'; }
    done
    if [ "$which" = 1 ]; then what="GUI-mode Setup"; else what="OOBE"; fi
    if [ $((cuts * STRIDE)) -lt 20 ]; then fail "$what: only $cuts cuts: $(tail -5 "$T/state/out")"
    elif [ "$bad" = 0 ]; then pass "$what: the installation finishes after each of $cuts cuts"
    else fail "$what: $bad of $cuts cuts end badly, for example:"$'\n'"$(head -12 <<<"$list" | cut -c1-300)"; fi
    echo "  ($SECONDS s)"
done

# ---- what an older version left -----------------------------------------------------------------------------------------------
old() {   # NAME: the disk as it is now has to come to its end
    finish; local line
    if line=$(report "$1") && { [ -z "${2:-}" ] || [ "$(grep -c '^setup.exe' "$T/state/log")" = "$2" ]; }; then pass "$1"
    else fail "$1: $line; setup.exe $(grep -c '^setup.exe' "$T/state/log") times"; fi
}
answers() { printf 'RegisteredOwner=Test\n' > "$E/wineexplorer/$1owner"; printf 'WORK\n' > "$E/wineexplorer/$1workgroup"; printf '00000407\n' > "$E/wineexplorer/$1keyboard"; }
template() {   # own|linked
    local P="$E/skel/.wine"; mkdir -p "$P/drive_c/users"
    if [ "$1" = own ]; then mkdir -p "$P/drive_c/windows/system32"; echo dll > "$P/drive_c/windows/system32/kernel32.dll"; echo x > "$P/system.reg"; echo x > "$P/user.reg"
    else mkdir -p "$M/drive_c/windows/system32"; echo dll > "$M/drive_c/windows/system32/kernel32.dll"; echo x > "$M/system.reg"; echo x > "$P/user.reg"
         ln -s /var/lib/wineexplorer/machine/system.reg "$P/system.reg"; ln -s /var/lib/wineexplorer/machine/drive_c/windows "$P/drive_c/windows"; fi
}
disk $'gui\n'; old "the old stage gui"
disk $'oobe\n'; answers setup/; template own; old "oobe from an old setup.exe, no machine root yet" 0
disk $'oobe\n'; answers ""; template linked; old "oobe from an old setup.exe, the machine root begun" 0
disk $'oobe\n'; answers ""; template linked; touch "$E/wineexplorer/setup/stage-oobe" "$M/complete"; old "the old stage oobe" 0
disk ""; old "an empty stage, nothing made yet"
# setup.exe's first start was cut while Wine made the template, and the template's wineboot was
disk $'gui\n'; mkdir -p "$E/skel/.wine/drive_c/windows/system32"; : > "$E/skel/.wine/drive_c/windows/system32/kernel32.dll"; old "an empty kernel32.dll in the template, in gui" 1
disk $'machine\n'; answers setup/; template own; : > "$E/skel/.wine/drive_c/windows/system32/kernel32.dll"; old "an empty kernel32.dll in the template, in machine" 0
disk ""; answers ""; template linked; old "an empty stage, the machine root begun" 0

# ---- the power went after oobe.exe was done, before the runner's sync: the new account's files have names and no contents ------------------
# (the user does it, not root, who would follow a link that comes in the way: "runuser" and what root runs are written down)
for stage in oobe cleanup; do      # (in "cleanup" the runner had synced: nothing is touched)
    disk gui; CUT=0; start; H="$T/disk/home.u/alice"
    { grep -v '^alice:' "$E/passwd"; echo "alice:x:4242:4242::/home/alice:/bin/bash"; } > "$T/state/passwd"; cat "$T/state/passwd" > "$E/passwd"
    # (and the prefix has a file of the user's: with "Leave the current file system intact" it can be the old system's)
    mkdir -p "$H/.wine/drive_c"; echo "alice's work" > "$H/.wine/drive_c/work.txt"; : > "$H/.wine/user.reg"; : > "$H/.bashrc"; echo "alice's" > "$H/.profile"; chown -R 4242:4242 "$H"
    echo "the template's" | tee "$E/skel/.bashrc" > "$E/skel/.profile"
    echo "$stage" > "$E/wineexplorer/setup/stage"; touch "$E/wineexplorer/setup/stage-oobe-done"; echo off > "$E/wineexplorer/setup/automatic-updates"
    echo alice > "$T/state/accounts"; finish; line=$(wrong | tr '\n' ';')
    if [ "$stage" = oobe ]; then
        [ ! -e "$H/.wine" ] || line="$line the empty user.reg is left;"
        aside=("$H"/.wine.backup-*)
        [ "${#aside[@]}" = 1 ] && [ "$(cat "${aside[0]}/prefix/drive_c/work.txt" 2>/dev/null)" = "alice's work" ] || line="$line the user's file in the prefix is gone;"
        ! grep -E '^(mv|mktemp|chown|cp) .*/home/alice' "$T/state/steps" | grep -v '^[a-z]* .*uid=4242$' >/dev/null || line="$line root works in the home folder: $(grep -E '^(mv|mktemp|chown|cp) .*/home/alice' "$T/state/steps" | head -n 1);"
        [ "$(stat -c %u:%g "${aside[0]}" 2>/dev/null)" = 4242:4242 ] || line="$line the prefix that was put aside is not the user's;"
        [ "$(cat "$H/.bashrc" "$H/.profile")" = "the template's"$'\n'"alice's" ] && [ "$(stat -c %u "$H/.bashrc")" = 4242 ] || line="$line .bashrc is '$(cat "$H/.bashrc")' of $(stat -c %u "$H/.bashrc");"
    else [ -e "$H/.wine/user.reg" ] && [ ! -s "$H/.bashrc" ] || line="$line files of an account that were on the disk are touched;"; fi
    if [ -z "$line" ]; then pass "an account whose files are empty, found in $stage"; else fail "an account whose files are empty, found in $stage: $line"; fi
done

# ---- a step that fails ----------------------------------------------------------------------------------------------------------
# the stage stays, no restart by itself, no logon screen, and the reason is on the screen, in the journal and on the serial port; once the cause
# is gone the next start finishes the installation
for case in "setup.exe|gui|GUI-mode Setup ended before it was done." "Xorg|gui|Setup Xorg did not signal readiness on display :0." \
            "wineboot|machine|Template prefix generation failed (status 1)." "machine|machine|cp: error writing '/var/lib/wineexplorer/machine/x': No space left on device" \
            "oobe.exe|oobe|OOBE ended before it was done."; do
    IFS='|' read -r what stage reason <<< "$case"; CUT=0
    disk gui; if [ "$stage" = oobe ]; then start; fi
    BREAK=$what; start; BREAK=
    line=
    [ "$(cat "$E/wineexplorer/setup/stage" 2>/dev/null)" = "$stage" ] || line="$line the stage is '$(cat "$E/wineexplorer/setup/stage" 2>/dev/null)';"
    [ ! -e "$T/state/reboot" ] || line="$line it restarts by itself;"
    [ ! -e "$T/state/logon" ] || line="$line the logon screen comes;"
    [ "$(head -n 1 "$T/state/failure" 2>/dev/null)" = "$reason" ] || line="$line the screen says '$(cat "$T/state/failure" 2>/dev/null)';"
    grep -qF "Setup could not complete the installation: $reason" "$T/state/out" && grep -qF "$reason" "$T/state/serial" || line="$line not in the journal or on the serial port;"
    finish; line="$line$(wrong | tr '\n' ';')"
    if [ -z "$line" ]; then pass "$what fails in the stage $stage: said, and the next start goes on"; else fail "$what fails in the stage $stage:$line"; fi
done

# ---- the machine root from the template: the real script -------------------------------------------------------------------------
cat > "$T/machine.sh" <<'EOF'
export WEX_SKIP_WINEBOOT=1 WEX_SYSRUN_ENABLE=0 WEX_SESSION0=0 WEX_ELEVATION=0 WEX_THEME_DATA_DIR=/none WEX_FONT_RES_DIR=/none WEX_SESSION0_USER=nobody WEX_MACHINE_GROUP=wexstages
bash "$TREE/scripts/setup-machine-root.sh" && touch "$STAGES_STATE/logon"
EOF
promoted() {
    local C="$M/drive_c" P="$PLACE"
    [ -e "$T/state/logon" ] || { echo "setup fails: $(tail -n 2 "$T/state/out" | tr '\n' ' ')"; return; }
    [ "$(cat "$C/windows/system32/kernel32.dll" "$C/Program Files/Common Files/x" "$C/Program Files (x86)/y" "$C/ProgramData/z" "$C/users/Public/p" 2>/dev/null | tr '\n' ' ')" = "dll x y z p " ] ||
        echo "files are missing"
    for h in system userdef user; do [ "$(head -1 "$M/$h.reg" 2>/dev/null)" = "WINE REGISTRY Version 2 $h" ] || echo "$h.reg is not the template's"; done
    for d in windows "Program Files" "Program Files (x86)" ProgramData users/Public; do
        [ -L "$P/drive_c/$d" ] || echo "the template's $d is no link"
        [ ! -e "$C/$d/${d##*/}" ] && [ ! -L "$C/$d/${d##*/}" ] || echo "$d is in itself"
    done
    [ -L "$P/system.reg" ] || echo "the template's system.reg is no link"
}
whole_template() {
    disk machine; local P="$PLACE"
    mkdir -p "$P/drive_c/windows/system32" "$P/drive_c/Program Files/Common Files" "$P/drive_c/Program Files (x86)" "$P/drive_c/ProgramData" "$P/drive_c/users/Public"
    echo dll > "$P/drive_c/windows/system32/kernel32.dll"; echo x > "$P/drive_c/Program Files/Common Files/x"; echo y > "$P/drive_c/Program Files (x86)/y"
    echo z > "$P/drive_c/ProgramData/z"; echo p > "$P/drive_c/users/Public/p"
    for h in system userdef user; do echo "WINE REGISTRY Version 2 $h" > "$P/$h.reg"; done
}
# (the test's /etc and /var are two file systems, where the windows folder is copied; in the usual one it is renamed)
for place in "two file systems" "one file system"; do
if [ "$place" = "one file system" ]; then PLACE="$T/disk/var.u/lib/skel/.wine"; export WEX_SKEL_PFX=/var/lib/skel/.wine; else PLACE="$E/skel/.wine"; fi
# what is copied is on the disk (sync does nothing here, so its place among the steps is looked at) before its source goes or the windows folder
# gets its name; and between two file systems mv is no rename
whole_template; CUT=0; start "$T/machine.sh"
line=$(awk -v two="$([ "$place" = "two file systems" ] && echo 1)" '
    /^(cp|mv) / && /\/machine\// { if ($0 ~ /drive_c\/windows$/ && $1 == "mv") { if (dirty) print "the windows folder gets its name before the copies are on the disk"; done = 1 } else if (!done) { dirty = 1; seen = 1 } }
    /^mv / && two && /\.wine\/drive_c\// { print "mv between file systems: " $0 }
    /^sync -f/ { dirty = 0 }
    /^rm / && /\.wine\/drive_c\/(Program|users\/Public)/ && !/Desktop/ && dirty { print "a source goes before its copy is on the disk: " $0 }
    END { if (!seen || !done) print "no copies were seen" }' "$T/state/steps")
if [ -z "$line" ]; then pass "setup-machine-root.sh, $place: a source goes after its copy is on the disk"; else fail "setup-machine-root.sh, $place: $line"; fi
cuts=0 bad=0 linked=0; list=
for ((step = 1; step < 400; step += STRIDE)); do
    whole_template; CUT=$step; start "$T/machine.sh"
    # (until the template is linked, and three steps on: the many files after that are made whole, each by itself)
    [ -e "$T/state/cut" ] && [ "$linked" -lt 3 ] || break
    [ ! -L "$PLACE/system.reg" ] || linked=$((linked + 1))
    cuts=$((cuts + 1)); at=$(cat "$T/state/cut"); : > "$T/state/out"; CUT=0; start "$T/machine.sh"
    line=$(promoted | tr '\n' ';'); [ -z "$line" ] || { bad=$((bad + 1)); list="$list  cut at step $at: $line"$'\n'; }
done
if [ $((cuts * STRIDE)) -lt 20 ]; then fail "setup-machine-root.sh, $place: only $cuts cuts: $(tail -5 "$T/state/out")"
elif [ "$bad" = 0 ]; then pass "setup-machine-root.sh, $place: the machine root is the template's after each of $cuts cuts"
else fail "setup-machine-root.sh, $place: $bad of $cuts cuts end badly, for example:"$'\n'"$(head -8 <<<"$list" | cut -c1-300)"; fi
done

# ---- the real script fails, under the real runner: the screen has the reason, not what the script says after it ------------------------------
unset WEX_SKEL_PFX; disk gui; CUT=0
{ echo '#!/bin/bash'; cat "$T/machine.sh"; } | sed 's/ && touch .*//' > "$T/disk/usr_local.u/bin/wex-setup-machine.sh"
BREAK=cp; start; BREAK=
line=$(head -n 1 "$T/state/failure" 2>/dev/null)
if [ "$line" = "cp: error writing '/var/lib/wineexplorer/machine/system.reg': No space left on device" ] && [ "$(cat "$E/wineexplorer/setup/stage")" = machine ]; then
    pass "a full disk in setup-machine-root.sh: the screen shows cp's reason"
else fail "a full disk in setup-machine-root.sh: the screen shows '$line', stage $(cat "$E/wineexplorer/setup/stage"): $(tail -n 3 "$T/state/out")"; fi

echo
echo "=== Test Summary: $passed passed, $failed failed ==="
[ "$failed" = 0 ]
