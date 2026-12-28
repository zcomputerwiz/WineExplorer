#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Unprivileged unit tests: no Wine, Xorg, users or system configuration are changed.
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
for script in installer/scripts/wex-setup-common.sh installer/scripts/wex-gui-setup.sh \
              installer/scripts/wex-oobe.sh installer/package-wine.sh installer/tests/test-setup-common.sh; do
    bash -n "$ROOT/$script"
done
export WEX_LIB_DIR="$ROOT/scripts/lib"
source "$ROOT/installer/scripts/wex-setup-common.sh"

fail() { echo "FAIL: $*" >&2; exit 1; }
scratch=$(mktemp -d)
WEX_SETUP_LAST="$scratch/last" WEX_SETUP_LOG="$scratch/log"
X_PID=""
cleanup() {
    if [ -n "$X_PID" ]; then
        kill "$X_PID" 2>/dev/null || true
        wait "$X_PID" 2>/dev/null || true
    fi
    rm -rf -- "$scratch"
}
trap cleanup EXIT

# The stage: what the file says; and with any other content the one that can begin again, written down for the other runner.
mkdir -p "$scratch/stage/setup" "$scratch/skel"
stage_is() {   # WANTED MESSAGE: the answer, and the file afterwards
    [ "$(WEX_SETUP_ETC="$scratch/stage" WEX_SKEL_PFX="$scratch/skel" WEX_MACHINE_ROOT="$scratch/machine" wex_setup_stage 2>/dev/null)" = "$1" ] || fail "stage: $2"
    [ -z "$1" ] || [ "$(cat "$scratch/stage/setup/stage")" = "$1" ] || fail "stage: $2 (the file)"
}
stage_is "" "no file"
[ ! -e "$scratch/stage/setup/stage" ] || fail "stage: a file was made for a finished installation"
for template in own linked; do
    [ "$template" = own ] || ln -s /machine/system.reg "$scratch/skel/system.reg"
    for stage in gui machine cleanup; do printf '%s\n' "$stage" > "$scratch/stage/setup/stage"; stage_is "$stage" "$stage, the template $template"; done
    # "oobe" is the runner's with the file beside it, else it is from a setup.exe that wrote it too early
    printf 'oobe\n' > "$scratch/stage/setup/stage"; stage_is machine "oobe from an old setup.exe, the template $template"
    WEX_SETUP_ETC="$scratch/stage" wex_setup_set_stage oobe; stage_is oobe "the runner's oobe, the template $template"; rm "$scratch/stage/setup/stage-oobe"
    if [ "$template" = own ]; then wanted=gui; else wanted=machine; fi
    for content in '' 'oo' '\0\0\0\0' 'something else\n'; do
        printf "$content" > "$scratch/stage/setup/stage"
        stage_is "$wanted" "content '$content', the template $template"
        # (the other runner, later: GUI-mode Setup has linked the template meanwhile)
        ln -sf /machine/system.reg "$scratch/skel/system.reg"; stage_is "$wanted" "the second runner"
        [ "$template" = linked ] || rm "$scratch/skel/system.reg"
    done
done
rm "$scratch/skel/system.reg"; mkdir -p "$scratch/machine/drive_c/windows/system32"; : > "$scratch/stage/setup/stage"
stage_is machine "no content, the template's windows folder is in the machine root, and the links are not made yet"

# The template that "gui" begins with is new: only that path goes, never through a link and never the machine root's own.
new_template() { WEX_SKEL_PFX="$scratch/new/.wine" WEX_MACHINE_ROOT="$scratch/new-machine" wex_setup_new_template; }
mkdir -p "$scratch/new/.wine/drive_c" "$scratch/kept/drive_c"; touch "$scratch/new/.bashrc" "$scratch/kept/file"
new_template; [ ! -e "$scratch/new/.wine" ] && [ -e "$scratch/new/.bashrc" ] || fail "the template is not made new"
ln -s "$scratch/kept" "$scratch/new/.wine"; new_template
[ ! -L "$scratch/new/.wine" ] && [ -e "$scratch/kept/file" ] || fail "the template's removal followed a link"
mkdir "$scratch/new/.wine"; ln -s /machine/system.reg "$scratch/new/.wine/system.reg"; new_template
[ -L "$scratch/new/.wine/system.reg" ] || fail "the machine root's template was removed"
mv "$scratch/new" "$scratch/real"; rm "$scratch/real/.wine/system.reg"; ln -s "$scratch/real" "$scratch/new"; new_template
[ -d "$scratch/real/.wine" ] || fail "the template's removal followed a link to its folder"

# Resolution selection, including both tool failures.
xdpyinfo() { printf '%s\n' '  dimensions:    1920x1080 pixels (508x285 millimeters)'; }
xdotool() { fail "xdotool must be a fallback"; }
[ "$(wex_setup_resolution)" = 1920x1080 ] || fail "xdpyinfo resolution"
xdpyinfo() { return 1; }
xdotool() { printf '%s\n' '1280 720'; }
[ "$(wex_setup_resolution)" = 1280x720 ] || fail "xdotool resolution"
xdotool() { return 1; }
[ "$(wex_setup_resolution)" = 1024x768 ] || fail "default resolution"
unset -f xdpyinfo xdotool

# Exercise the real find/prune traversal against a private tree. chown only logs its arguments.
mkdir -p "$scratch/bin" "$scratch/etc/setup" "$scratch/etc/component-licenses"
touch "$scratch/etc/setup/stage" "$scratch/etc/component-licenses/vendor.txt"
for name in prefetch.conf owner workgroup sysrun.conf accounts.map .hidden; do
    touch "$scratch/etc/$name"
done
printf '%s\n' '#!/bin/bash' 'printf "%s\n" "$*" >> "$CHOWN_LOG"' > "$scratch/bin/chown"
printf '%s\n' '#!/bin/bash' 'printf "chgrp %s\n" "$*" >> "$CHOWN_LOG"' > "$scratch/bin/chgrp"
chmod +x "$scratch/bin/chown" "$scratch/bin/chgrp"
export CHOWN_LOG="$scratch/chown.log"
# the files stand for ones an older runner gave to wexsetup: -user/-group wexsetup match this test's own user
self_user=$(id -un) self_group=$(id -gn)
old_path=$PATH
export PATH="$scratch/bin:$PATH"
id() { return "$user_exists"; }
useradd() { printf '%s\n' "useradd $*" >> "$scratch/users.log"; }
usermod() { printf '%s\n' "usermod $*" >> "$scratch/users.log"; }
mkdir() { [ "$*" = '-p /etc/skel/.wine' ] || fail "unexpected mkdir: $*"; }
chmod() { :; }
find() {
    local arg
    local -a args=()
    for arg in "$@"; do
        case "$arg" in
            /etc/wineexplorer*) arg="$scratch/etc${arg#/etc/wineexplorer}" ;;
        esac
        if [ "$arg" = wexsetup ]; then
            case "${args[${#args[@]}-1]}" in -user) arg=$self_user ;; -group) arg=$self_group ;; esac
        fi
        args+=("$arg")
    done
    command find "${args[@]}"
}
for user_exists in 1 0; do
    : > "$CHOWN_LOG"
    wex_setup_prepare_user
    [ "$(grep wexsetup:wexsetup "$CHOWN_LOG")" = '-R wexsetup:wexsetup /var/lib/wexsetup /etc/wineexplorer/setup /etc/skel/.wine' ] ||
        fail "setup ownership scope"
    # The repair must cover existing configuration and nested licenses, without taking setup back.
    # Owner and group are repaired separately (only what wexsetup has), so a file's own group stays.
    root_calls=$(grep -- '^-h root --' "$CHOWN_LOG")
    group_calls=$(grep -- '^chgrp -h root --' "$CHOWN_LOG")
    for name in prefetch.conf owner workgroup sysrun.conf accounts.map .hidden component-licenses/vendor.txt; do
        [[ "$root_calls" == *"$scratch/etc/$name"* ]] || fail "root ownership repair missed $name"
        [[ "$group_calls" == *"$scratch/etc/$name"* ]] || fail "group repair missed $name"
    done
    [[ "$root_calls$group_calls" != *"$scratch/etc/setup"* ]] || fail "root repair traversed setup"
    ! grep -q 'root:root' "$CHOWN_LOG" || fail "owner and group were set together"
done
grep -Fxq 'useradd -r -m -d /var/lib/wexsetup -s /usr/sbin/nologin -G audio,video,render,users,adm wexsetup' "$scratch/users.log" ||
    fail "new setup account"
grep -Fxq 'usermod -a -G adm wexsetup' "$scratch/users.log" || fail "existing setup account"
unset -f id useradd usermod mkdir chmod find

# Run the actual su command body in a subshell with fake Wine, preserving positional arguments.
# Like util-linux su, which takes options anywhere before "--": everything after the user must come after "--", or
# an argument such as setup.exe's -newsetup is read as su's own options.
su() {
    [ "$1 $2 $3" = '-s /bin/bash -c' ] || fail "su options"
    local body=$4
    [ "$5 $6" = '-- wexsetup' ] || fail "su: the user and the program's arguments must follow --"
    shift 7
    (eval "$body")
}
function /usr/local/bin/wine {
    printf '%s\n' "$DISPLAY" "$WINEPREFIX" "$WINEDLLOVERRIDES" "$WINEDEBUG" "$@" > "$scratch/wine.log"
    [ "$wine_result" = done ] && touch "$DONE_FILE"
    return 0
}
wineserver() { printf '%s\n' "$*" >> "$scratch/wineserver.log"; [ "$*" != -w ] || [ "$desktop" = Setup ]; }
timeout() { printf '%s ' "$1" >> "$scratch/wineserver.log"; shift; "$@"; }
# Reap the fake child at a polling point, avoiding real sleeps and scheduling races in the test.
sleep() { wait "$WINE_PID" 2>/dev/null || true; }
# Mono and Gecko are on when their files are there, and never ask for a download when they are not
command mkdir -p "$scratch/data/mono" "$scratch/data/gecko"; export WEX_WINE_DATA="$scratch/data"
for desktop in Setup OOBE; do
    overrides='mscoree,mshtml=;winemenubuilder.exe=d'
    if [ "$desktop" = OOBE ]; then
        overrides=winemenubuilder.exe=d
        touch "$scratch/data/mono/wine-mono-1-x86.msi" "$scratch/data/gecko/wine-gecko-1-x86.msi" "$scratch/data/gecko/wine-gecko-1-x86_64.msi"
    fi
    if [ "$desktop" = Setup ]; then
        label='GUI-mode Setup'; app=setup.exe; args=(-newsetup)
    else
        label=OOBE; app=oobe.exe; args=()
    fi
    wine_result=done
    wex_setup_run "$label" "$desktop" "$scratch/done" 1600x900 "$app" "${args[@]}" 'argument with spaces;literal'
    [ -f "$scratch/done" ] || fail "$desktop completion"
    expected=$(printf '%s\n' :0 /etc/skel/.wine "$overrides" -all explorer "/desktop=$desktop,1600x900" \
        "$app" "${args[@]}" 'argument with spaces;literal')
    [ "$(cat "$scratch/wine.log")" = "$expected" ] || fail "$desktop command/environment"

    # The previous done file must be removed: an early exit must fail even on a retry.
    wine_result=exit
    if wex_setup_run "$label" "$desktop" "$scratch/done" 1600x900 "$app" "${args[@]}" 2> "$scratch/error"; then
        fail "$desktop accepted an exit without completion"
    fi
    [ ! -f "$scratch/done" ] || fail "$desktop kept a stale done file"
    grep -Fxq "$label exited without completion; preserving setup for retry." "$scratch/error" || fail "$desktop diagnostic"
done
# the server gets five minutes to save the registry; -k, which kills it after 10 s, only when it is still there then (as in the OOBE case)
[ "$(cat "$scratch/wineserver.log")" = "$(printf '%s\n' -k2 '300 -w' -k2 '300 -w' -k)" ] || fail "wineserver completion cleanup"
# A program that writes the file and ends after the look for the file and before the look for the program is done, not closed.
kill() { touch "$DONE_FILE"; return 1; }
wex_setup_run OOBE OOBE "$scratch/done" 1600x900 oobe.exe 2> "$scratch/error" || fail "a program that was done counts as closed: $(cat "$scratch/error")"
unset -f kill
unset -f su /usr/local/bin/wine wineserver sleep timeout

# Reusing a server must check readiness too; an unavailable server must not be killed.
pidof() { return 0; }
xset() { return "$xset_result"; }
chvt() { :; }
xhost() { :; }
sleep() { :; }
xset_result=0
wex_setup_start_xorg
[ -z "$X_PID" ] && [ "$DISPLAY" = :0 ] || fail "reused Xorg ownership/display"
[ "$XAUTHORITY" = /var/lib/wexsetup/.Xauthority ] || fail "Xauthority"
xset_result=1
if wex_setup_start_xorg 2> "$scratch/error"; then fail "unready existing Xorg accepted"; fi
[ -z "$X_PID" ] || fail "claimed an existing Xorg"
unset -f sleep

# Fake Xorg sends a displayfd event (or EOF); only an owned sleep process is launched and killed.
printf '%s\n' '#!/bin/bash' \
    '[ "$*" = ":0 vt7 -nolisten tcp -noreset -keeptty -s 0 -dpms -verbose 3 -displayfd 3" ] || exit 2' \
    '[ "$XORG_EVENT" != eof ] || exit 1' \
    '[ "$XORG_EVENT" != hang ] || exec sleep 60' \
    '[ "$XORG_EVENT" != slow ] || { sleep 17; XORG_EVENT=0; }' \
    'printf "%s\n" "$XORG_EVENT" >&3' 'exec sleep 60' > "$scratch/bin/Xorg"
chmod +x "$scratch/bin/Xorg"
pidof() { return 1; }
xset_result=0
export XORG_EVENT=0
wex_setup_start_xorg
[ -n "$X_PID" ] && kill -0 "$X_PID" || fail "owned Xorg PID"
kill "$X_PID"
wait "$X_PID" 2>/dev/null || true
X_PID=""
for XORG_EVENT in 1 eof; do
    if wex_setup_start_xorg 2> "$scratch/error"; then fail "bad Xorg readiness accepted: $XORG_EVENT"; fi
    [ -z "$X_PID" ] || fail "failed Xorg not cleaned up"
done
# A server that hangs is given up; one that is slow is not (a hard disk: 16 s, when the limit was 15)
XORG_EVENT=hang
if WEX_SETUP_XORG_WAIT=1 wex_setup_start_xorg 2> "$scratch/error"; then fail "a hanging Xorg was accepted"; fi
[ -z "$X_PID" ] || fail "a hanging Xorg not cleaned up"
XORG_EVENT=slow
wex_setup_start_xorg 2> "$scratch/error" || fail "a slow Xorg ended the installation: $(cat "$scratch/error")"
kill "$X_PID"; wait "$X_PID" 2>/dev/null || true
X_PID=""
export PATH=$old_path

# Publishing owner/workgroup staged by setup.exe (root only: it changes ownership). A link or a file with a second
# name in the staging directory is refused and never read; a regular file becomes root's 0644.
if [ "$(id -u)" = 0 ]; then
    export WEX_SETUP_ETC="$scratch/pub"
    command mkdir -p "$WEX_SETUP_ETC/setup"
    printf 'secret\n' > "$scratch/secret"; command chmod 600 "$scratch/secret"
    printf 'RegisteredOwner=Owner\n' > "$WEX_SETUP_ETC/setup/owner"; command chown nobody "$WEX_SETUP_ETC/setup/owner"
    wex_setup_publish owner || fail "regular staged file refused"
    [ "$(stat -c '%U:%G:%a' "$WEX_SETUP_ETC/owner")" = root:root:644 ] && [ ! -e "$WEX_SETUP_ETC/setup/owner" ] ||
        fail "published file is $(stat -c '%U:%G:%a' "$WEX_SETUP_ETC/owner")"
    ln -s "$scratch/secret" "$WEX_SETUP_ETC/setup/workgroup"
    if wex_setup_publish workgroup 2>/dev/null; then fail "a staged link was published"; fi
    [ ! -e "$WEX_SETUP_ETC/workgroup" ] || fail "a staged link reached the published file"
    ln "$scratch/secret" "$WEX_SETUP_ETC/setup/workgroup"
    if wex_setup_publish workgroup 2>/dev/null; then fail "a staged hard link was published"; fi
    [ ! -e "$WEX_SETUP_ETC/workgroup" ] && [ "$(stat -c %a "$scratch/secret")" = 600 ] || fail "a hard link's target changed"
    wex_setup_publish workgroup || fail "nothing staged must leave the published file alone"
    # a power cut after the first of its two renames: the setting is on its way, and gets there the next time
    printf '00000407\n' > "$WEX_SETUP_ETC/.keyboard.publish"
    wex_setup_publish keyboard && [ "$(cat "$WEX_SETUP_ETC/keyboard")" = 00000407 ] && [ ! -e "$WEX_SETUP_ETC/.keyboard.publish" ] || fail "a setting that was on its way is lost"
    unset WEX_SETUP_ETC
    echo 'PASS: staged settings published only as regular files'
else
    echo 'NOTE: publishing cases skipped (not root)'
fi

# Converting published owner file into a UTF-16LE .reg file (hostile characters, Cyrillic, line injection).
python3 - "$scratch" "$ROOT/installer/scripts/wex-setup-common.sh" <<'PYEOF'
import pathlib, subprocess, sys
scratch = pathlib.Path(sys.argv[1])
common_sh = sys.argv[2]
owner = scratch / 'owner_test'
out_reg = scratch / 'owner_test.reg'
owner.write_text(
    'RegisteredOwner=Иван "O\\"Reilly" \\ %PATH% $(id)\n'
    '[HKEY_LOCAL_MACHINE\\Software\\Evil]\n'
    'BadKey=BadVal\n'
    'RegisteredOrganization=ООО "Рога\\Копыта"\n',
    encoding='utf-8',
)
subprocess.run(
    ['bash', '-c', 'source "$1" && wex_setup_owner_reg "$2" "$3"', 't',
     common_sh, str(owner), str(out_reg)],
    check=True,
)
raw = out_reg.read_bytes()
assert raw.startswith(b'\xff\xfe'), 'missing UTF-16LE BOM'
text = raw[2:].decode('utf-16-le')
assert 'Software\\Evil' not in text and 'BadKey' not in text, 'injected line leaked'
assert r'Иван \"O\\\"Reilly\" \\ %PATH% $(id)' in text, text
assert r'ООО \"Рога\\Копыта\"' in text, text
PYEOF
echo 'PASS: setup runner syntax and shared helpers (all privileged commands faked)'
