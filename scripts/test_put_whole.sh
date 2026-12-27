#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# A power cut in the middle of a write (B361, docs/UPDATE_POWER_CUT.md): every script that replaces a file of the machine is stopped at each
# of its steps, before the step, in the middle of what it writes, and after it. Then what never reached the disk is lost, and the file must be
# the old one or the new one, whole. Stand-ins for the programs that the scripts use (awk, cat, chmod, cp, iconv, mktemp, mv, rm, sed, sync)
# count the steps, end the script (SIGKILL to its process group) and keep the list of what sync has written. The Python writers
# (scripts/wexcommon.py and the programs that use it) are stopped at each fsync and rename in the same way.
#
# "Lost" is the bad case that a file system may bring: a file that was renamed over another one without a sync first is empty afterwards.
# Needs no root and changes nothing outside a temporary folder. WEX_PUT_SCRIPTS names another scripts folder to test.
set -uo pipefail
HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
S=${WEX_PUT_SCRIPTS:-$HERE}
T=$(mktemp -d "${TMPDIR:-/tmp}/wex-put-whole.XXXXXX")
trap 'rm -rf -- "$T"' EXIT
failed=0 passed=0
pass() { echo "PASS: $*"; passed=$((passed + 1)); }
fail() { echo "FAIL: $*" >&2; failed=$((failed + 1)); }
export WEX_LIB_DIR="$S/lib"

# ---- the stand-ins --------------------------------------------------------------------------------------------------
mkdir "$T/bin"
cat > "$T/bin/step" <<'EOF'
#!/bin/bash
# one step of the script under test: CUT_AT is "N before", "N half" or "N after"; the folder CUT_DIR has the counter and the lists
name=${0##*/}
PATH=$CUT_PATH; export PATH
n=$(( $(cat "$CUT_DIR/count") + 1 )); echo "$n" > "$CUT_DIR/count"
read -r at when <<<"$CUT_AT"
cut() { echo "$n $name $*" > "$CUT_DIR/cut"; kill -KILL 0; }   # (the script and all of its parts are one process group)
[ "$n.$when" != "$at.before" ] || cut before
case "$name" in
    sync)   # what is on the disk now, by inode: a rename keeps it
        for f in "$@"; do case "$f" in -*) ;; *) [ ! -f "$f" ] || stat -c %i -- "$f" >> "$CUT_DIR/synced" ;; esac; done ;;
    mv)
        src=${*: -2:1} dest=${*: -1}
        [ ! -f "$src" ] || grep -qx "$(stat -c %i -- "$src")" "$CUT_DIR/synced" || printf '%s\n' "$dest" >> "$CUT_DIR/unsynced" ;;
    awk|cat|iconv|sed)   # the ones that write what the file will hold
        if [ "$n.$when" = "$at.half" ]; then
            "$name" "$@" > "$CUT_DIR/half"; head -c $(( $(stat -c %s "$CUT_DIR/half") / 2 )) "$CUT_DIR/half"; cut half
        fi ;;
esac
"$name" "$@"; rc=$?
[ "$n.$when" != "$at.after" ] || cut after
exit "$rc"
EOF
chmod +x "$T/bin/step"
for f in awk cat chmod cp iconv mktemp mv rm sed sync; do ln -s step "$T/bin/$f"; done

run_cut() {   # "N WHEN" COMMAND...: COMMAND in $D, cut there; then what never reached the disk is lost
    local at=$1; shift
    C="$T/control"; rm -rf "$C"; mkdir "$C"; echo 0 > "$C/count"; : > "$C/synced"; : > "$C/unsynced"
    # (the braces: the shell's own word about a killed program goes nowhere)
    { CUT_AT=$at CUT_DIR=$C CUT_PATH=$PATH PATH="$T/bin:$PATH" setsid -w "$@" > "$C/out" 2>&1 < /dev/null; } 2>/dev/null
    if [ -e "$C/cut" ]; then
        while IFS= read -r lost; do [ ! -f "$lost" ] || : > "$lost"; done < "$C/unsynced"
        return 0
    fi
    return 1
}

# whole NAME FILE COMMAND...: $FRESH (a function) makes the folder $D anew; FILE in it is what COMMAND replaces
whole() {
    local name=$1 file=$2 n when old new steps=0 bad=; shift 2
    rm -rf "$D"; mkdir "$D"; "$FRESH"; old=$({ md5sum < "$file"; } 2>/dev/null) || old=none
    if run_cut "0 never" "$@"; then fail "$name: a run without a cut was cut"; return; fi
    new=$({ md5sum < "$file"; } 2>/dev/null) || new=none
    if [ "$old" = "$new" ] || [ "$new" = none ]; then fail "$name: the command changed nothing: $(tail -3 "$T/control/out")"; return; fi
    if [ -s "$T/control/unsynced" ]; then bad=" renamed before it was on the disk: $(tr '\n' ' ' < "$T/control/unsynced")"; fi
    for n in $(seq 1 200); do
        for when in before half after; do
            rm -rf "$D"; mkdir "$D"; "$FRESH"
            run_cut "$n $when" "$@" || { [ "$when" = half ] && continue; break 2; }
            steps=$((steps + 1))
            now=$({ md5sum < "$file"; } 2>/dev/null) || now=none
            [ "$now" = "$old" ] || [ "$now" = "$new" ] || bad="$bad $(cat "$T/control/cut") ($(stat -c %s "$file" 2>/dev/null || echo no file) bytes);"
        done
    done
    if [ -n "$bad" ]; then fail "$name:$bad"; elif [ "$steps" -lt 4 ]; then fail "$name: only $steps cuts"
    else pass "$name: the old file or the new one after each of $steps cuts"; fi
}

D="$T/work"
hive() {   # a machine registry whose control set has the value $1
    printf 'WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\A] 1\n"x"="1"\n\n'
    printf '[System\\\\ControlSet001] 1\n"value"="%s"\n\n[System\\\\ControlSet001\\\\Services\\\\S] 1\n"Start"=dword:00000002\n\n[System\\\\Setup] 1\n"y"="2"\n' "$1"
}

# ---- the library ------------------------------------------------------------------------------------------------------
if grep -q '^wex_put_output()' "$S/lib/wex-common.sh"; then
    FRESH=fresh_lib; fresh_lib() { printf 'the old text\n' > "$D/file"; chmod 640 "$D/file"; }
    whole "wex_put_output" "$D/file" sh -c '. "$1/lib/wex-common.sh"; wex_put_output "$2" 0644 sed s/old/new/ "$2"' sh "$S" "$D/file"
    whole "wex_put_file" "$D/file" sh -c '. "$1/lib/wex-common.sh"; echo a new text > "$2.src"; wex_put_file "$2.src" "$2" 0644 "$3"' sh "$S" "$D/file" "$(id -u):$(id -g)"
    . "$S/lib/wex-common.sh"
    rm -rf "$D"; mkdir "$D"; fresh_lib
    # a command that fails, the rights, a link, a folder of the same name, a missing folder
    ! wex_put_output "$D/file" 0644 sh -c 'echo half; exit 3' && [ "$(cat "$D/file")" = "the old text" ] && [ "$(ls -A "$D")" = file ] &&
        pass "wex_put_output: a command that fails changes nothing" || fail "wex_put_output: a command that fails: $(ls -A "$D"; cat "$D/file")"
    if command -v setfacl >/dev/null 2>&1 && setfacl -m u:65534:r "$D/file" 2>/dev/null; then acl=$(getfacl -cn "$D/file" 2>/dev/null); else acl=; fi
    wex_put_output "$D/file" 0600 echo new && [ "$(cat "$D/file")" = new ] && [ "$(stat -c %a "$D/file")" = 640 ] &&
        { [ -z "$acl" ] || [ "$(getfacl -cn "$D/file" 2>/dev/null)" = "$acl" ]; } &&
        pass "wex_put_output: the mode${acl:+ and the ACL} of the old file" || fail "wex_put_output: rights $(stat -c %A "$D/file")"
    if [ "$(id -u)" = 0 ]; then
        chown 65534:65534 "$D/file"; wex_put_output "$D/file" 0600 echo newer && [ "$(stat -c %u:%g "$D/file")" = 65534:65534 ] &&
            pass "wex_put_output: the owner of the old file" || fail "wex_put_output: owner $(stat -c %u:%g "$D/file")"
    fi
    wex_put_output "$D/other" 0604 echo new && [ "$(stat -c %a "$D/other")" = 604 ] && pass "wex_put_output: MODE for a new file" || fail "wex_put_output: MODE"
    echo target > "$D/target"; ln -s target "$D/link"
    wex_put_output "$D/link" 0644 echo new && [ ! -L "$D/link" ] && [ "$(cat "$D/target")" = target ] &&
        pass "wex_put_output: a link is replaced, not followed" || fail "wex_put_output: a link was followed"
    mkdir "$D/folder"
    ! wex_put_output "$D/folder" 0644 echo new 2>/dev/null && [ -z "$(ls -A "$D/folder")" ] &&
        pass "wex_put_output: nothing is moved into a folder of that name" || fail "wex_put_output: moved into a folder"
    mkdir "$D/stage"
    WEX_PUT_STAGE="$D/stage" wex_put_output "$D/file" 0644 sh -c 'ls -A "$1"' sh "$D/stage" && grep -q '^\.wex-new\.' "$D/file" && [ -z "$(ls -A "$D/stage")" ] &&
        pass "wex_put_output: made in WEX_PUT_STAGE" || fail "wex_put_output: WEX_PUT_STAGE: $(cat "$D/file")"
    ! ls -A "$D" | grep '^\.wex-new' >/dev/null && pass "wex_put_output: no rest" || fail "wex_put_output: a rest: $(ls -A "$D")"
    # wex-lastgood has a copy on purpose: the two are the same
    body() { sed -n "/^$1()/,/^}/p" "$2" | sed '1d;$d;s/^ *//'; }
    [ -n "$(body wex_put_ready "$S/lib/wex-common.sh")" ] && [ "$(body wex_put_ready "$S/lib/wex-common.sh")" = "$(body put_ready "$S/wex-lastgood.sh")" ] &&
        pass "wex-lastgood's put_ready is wex_put_ready" || fail "wex-lastgood's put_ready differs from wex_put_ready"
fi

# ---- the scripts --------------------------------------------------------------------------------------------------------
FRESH=fresh_lastgood
fresh_lastgood() { mkdir "$D/machine" "$D/state"; hive now > "$D/machine/system.reg"; : > "$D/machine/.reg.lock"; hive saved | grep -A2 '^\[System\\\\ControlSet001' > "$D/state/controlset.reg"; }
whole "wex-lastgood save" "$D/state/controlset.reg" env WEX_LASTGOOD_MACHINE="$D/machine" WEX_LASTGOOD_DIR="$D/state" sh "$S/wex-lastgood.sh" save
whole "wex-lastgood restore" "$D/machine/system.reg" env WEX_LASTGOOD_MACHINE="$D/machine" WEX_LASTGOOD_DIR="$D/state" sh "$S/wex-lastgood.sh" restore
whole "wex-lastgood restore, the replaced set" "$D/state/failed-controlset.reg" \
    env WEX_LASTGOOD_MACHINE="$D/machine" WEX_LASTGOOD_DIR="$D/state" sh "$S/wex-lastgood.sh" restore

# the way back works without the library, and with one that an update left broken
cp "$S/wex-lastgood.sh" "$T/wex-lastgood.sh"; mkdir "$T/broken"
for broken in none "" "wex_machine_root() { if" "exit 3"; do
    rm -rf "$D"; mkdir "$D"; fresh_lastgood; rm -f "$T/broken/wex-common.sh"
    [ "$broken" = none ] || printf '%s' "$broken" > "$T/broken/wex-common.sh"
    if env WEX_LIB_DIR="$T/broken" WEX_MACHINE_ROOT="$D/machine" WEX_LASTGOOD_DIR="$D/state" sh "$T/wex-lastgood.sh" restore > "$T/out" 2>&1 &&
       grep -q '^"value"="saved"$' "$D/machine/system.reg" && [ -z "$(find "$D" -name '*.tmp*' -o -name '*.lastgood-*')" ]; then
        pass "wex-lastgood restore, the library: '$broken'"
    else fail "wex-lastgood restore, the library: '$broken': $(cat "$T/out")"; fi
done

FRESH=fresh_locale
fresh_locale() {
    printf '# a comment\n# de_DE.UTF-8 UTF-8\n# en_US.UTF-8 UTF-8\nfr_FR.UTF-8 UTF-8\n' > "$D/locale.gen"; printf 'en_US.UTF-8 UTF-8\n' > "$D/SUPPORTED"
    mkdir "$D/bin"; printf '#!/bin/sh\nexit 0\n' > "$D/bin/locale-gen"; printf '#!/bin/sh\necho C\n' > "$D/bin/locale"; command chmod +x "$D/bin/"*
}
whole "wex-locale-gen" "$D/locale.gen" sh -c 'PATH=$2/bin:$PATH WEX_LOCALE_GEN=$2/locale.gen WEX_LOCALE_SUPPORTED=$2/SUPPORTED sh "$1/wex-locale-gen.sh" en_US.UTF-8' sh "$S" "$D"

FRESH=fresh_dmrc
fresh_dmrc() {
    mkdir "$D/home" "$D/bin"; printf '[Desktop]\nLanguage=en_US\nSession=wine-explorer-wayland\n' > "$D/home/.dmrc"
    printf '#!/bin/sh\nexit 1\n' > "$D/bin/busctl"; printf '#!/bin/sh\necho normal\n' > "$D/bin/bootmode"; command chmod +x "$D/bin/"*
}
whole "wex-session-choice --fallback" "$D/home/.dmrc" sh -c 'PATH=$2/bin:$PATH HOME=$2/home USER=somebody WEX_BOOTMODE_HELPER=$2/bin/bootmode sh "$1/wex-session-choice.sh" --fallback wine-explorer' sh "$S" "$D"

# without the library, and with a broken one, the account's choice still reaches AccountsService (busctl here writes down what it is asked)
cp "$S/wex-session-choice.sh" "$T/wex-session-choice.sh"
for broken in none "" "wex_put_output() { if" "exit 3"; do
    rm -rf "$D"; mkdir "$D"; fresh_dmrc; rm -f "$T/broken/wex-common.sh"
    [ "$broken" = none ] || printf '%s' "$broken" > "$T/broken/wex-common.sh"
    printf '#!/bin/sh\necho "$*" >> "%s/calls"\ncase "$*" in *FindUserByName*) echo "o \\"/user\\"" ;; esac\n' "$D" > "$D/bin/busctl"
    cp "$D/home/.dmrc" "$T/dmrc"
    if PATH="$D/bin:$PATH" HOME="$D/home" USER=somebody WEX_LIB_DIR="$T/broken" WEX_BOOTMODE_HELPER="$D/bin/bootmode" \
           sh "$T/wex-session-choice.sh" --fallback wine-explorer > "$T/out" 2>&1 &&
       grep -q 'SetXSession s wine-explorer$' "$D/calls" && grep -q 'the next logon of somebody starts wine-explorer' "$T/out" && cmp -s "$T/dmrc" "$D/home/.dmrc"; then
        pass "wex-session-choice --fallback, the library: '$broken'"
    else fail "wex-session-choice --fallback, the library: '$broken': $(cat "$T/out")"; fi
done

FRESH=fresh_log
fresh_log() { mkdir "$D/windir"; printf 'Service Pack 3\r\nLoaded driver x\r\n' > "$D/windir/ntbtlog.txt"; printf 'loop 1 0 - Live 0x0\n' > "$D/modules"; }
# (only the conversion replaces the file; the lines of this start are appended, so the new file is not one fixed text: cut off at the append)
sed '/^\[ -s "\$log" \] || printf/,$d' "$S/wex-bootlog.sh" > "$T/wex-bootlog.sh"
whole "wex-bootlog's conversion" "$D/windir/ntbtlog.txt" env WEX_BOOTLOG_WINDIR="$D/windir" WEX_BOOTLOG_SYSTEM_REG="$D/none" WEX_BOOTLOG_MODULES="$D/modules" sh "$T/wex-bootlog.sh"

FRESH=fresh_prefix
fresh_prefix() {
    mkdir "$D/prefix"
    printf 'WINE REGISTRY Version 2\n\n[Environment] 1\n"TEMP"="C:\\\\users\\\\wexsetup\\\\Temp"\n\n[Software\\\\X] 1\n"a"="b"\n' > "$D/prefix/user.reg"
}
whole "personalize-prefix, the first logon" "$D/prefix/user.reg" bash "$S/personalize-prefix.sh" "$D/prefix" alice
whole "personalize-prefix --strip" "$D/prefix/user.reg" bash "$S/personalize-prefix.sh" --strip "$D/prefix"

# setup's own edits of the machine hive, taken from it: the switch of the enforced elevation is there with its value or not at all
{ echo 'set -euo pipefail; [ ! -r "$WEX_LIB_DIR/wex-common.sh" ] || . "$WEX_LIB_DIR/wex-common.sh"; die() { echo "Error: $*" >&2; exit 1; }; pgrep() { return 1; }'
  echo 'MACHINE_ROOT=$1 BACKUP_DIR=$2 S0_CLIENT=0 ELEVATION_ENABLE=1'
  sed -n '/^if \[ -f "\$MACHINE_ROOT\/system\.reg" \]; then$/,/^fi$/p' "$S/setup-machine-root.sh"; } > "$T/setup-hive.sh"
FRESH=fresh_setup
fresh_setup() { mkdir "$D/machine" "$D/backup"; hive now > "$D/machine/system.reg"; chmod 660 "$D/machine/system.reg"; }
whole "setup: the elevation switch" "$D/machine/system.reg" bash "$T/setup-hive.sh" "$D/machine" "$D/backup"
rm -rf "$D"; mkdir "$D"; fresh_setup; { hive now; printf '\n[Software\\\\Wine\\\\Elevation]\n"Helper"="C:\\\\windows\\\\system32\\\\consent.exe"\n'; } > "$T/expected"
bash "$T/setup-hive.sh" "$D/machine" "$D/backup" > "$T/out" 2>&1 && bash "$T/setup-hive.sh" "$D/machine" "$D/backup" >> "$T/out" 2>&1 && cmp "$T/expected" "$D/machine/system.reg" &&
    [ "$(stat -c %a "$D/machine/system.reg")" = 660 ] && [ -z "$(ls -A "$D/backup")" ] && pass "setup: the elevation switch, once" || fail "setup: the elevation switch: $(cat "$T/out"; tail -4 "$D/machine/system.reg")"

# the installation's stage: GUI-mode Setup's last word. A start after the cut begins GUI-mode Setup again or OOBE, never neither
SETUP_COMMON="$S/../installer/scripts/wex-setup-common.sh"
if [ -f "$SETUP_COMMON" ]; then
    line=$(grep -E '^wex_setup_set_stage oobe$|> /etc/wineexplorer/setup/stage$' "$S/../installer/scripts/wex-gui-setup.sh")
    printf '. "$1"; WEX_SETUP_ETC=$2; %s\n' "${line//\/etc\/wineexplorer/\$2}" > "$T/stage.sh"
    FRESH=fresh_stage
    fresh_stage() { mkdir -p "$D/etc/setup"; echo gui > "$D/etc/setup/stage"; }
    whole "GUI-mode Setup: the stage" "$D/etc/setup/stage" bash "$T/stage.sh" "$SETUP_COMMON" "$D/etc"
fi

# the file functions of the join, taken from it
JOIN="$S/../installer/scripts/wex-domain-join.sh"
if [ -f "$JOIN" ]; then
    { echo '[ ! -r "$WEX_LIB_DIR/wex-common.sh" ] || . "$WEX_LIB_DIR/wex-common.sh"; ETC=$1'
      sed -n '/^# one file.s first version is kept once/,/^nsswitch_has/p;/^set_netbios_name()/,/^}/p' "$JOIN"; echo 'shift; "$@"'; } > "$T/join.sh"
    FRESH=fresh_etc
    fresh_etc() {
        mkdir -p "$D/etc/samba"; printf 'passwd:         files systemd\ngroup:          files systemd\nshadow:         files\n' > "$D/etc/nsswitch.conf"
        printf '[global]\n    workgroup = A\n    netbios name = OLD\n' > "$D/etc/samba/smb.conf"; printf '[global]\n    workgroup = FIRST\n' > "$D/etc/samba/smb.conf.wex-pre-join"
    }
    whole "the join: nsswitch.conf" "$D/etc/nsswitch.conf" bash "$T/join.sh" "$D/etc" nsswitch_add
    whole "the join: smb.conf, the new name" "$D/etc/samba/smb.conf" bash "$T/join.sh" "$D/etc" set_netbios_name NEW
    whole "the join: a file's first copy" "$D/etc/nsswitch.conf.wex-pre-join" bash "$T/join.sh" "$D/etc" keep_first "$D/etc/nsswitch.conf"
fi

# ---- Python -------------------------------------------------------------------------------------------------------------
cat > "$T/cut.py" <<'EOF'
"""cut.py SCRIPTS FOLDER: every writer is run in a child process that ends at each fsync and rename; then what was renamed without an fsync
is empty. The file must be the old one or the new one."""
import importlib.util
import os
import sys
from pathlib import Path

scripts, folder = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
sys.path.insert(0, str(scripts))


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, scripts / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def child(write, cut):
    """WRITE in a child that ends before step CUT (None: never). Returns whether it was cut; empties what was never written out."""
    lost = folder / 'lost'
    lost.write_text('')
    pid = os.fork()
    if not pid:
        steps, synced = 0, set()
        fsync, replace = os.fsync, os.replace

        def step():
            nonlocal steps
            steps += 1
            if steps == cut:
                os._exit(77)

        def cut_fsync(fd):
            step()
            fsync(fd)
            synced.add(os.fstat(fd).st_ino)

        def cut_replace(source, target, **more):
            step()
            if os.stat(source).st_ino not in synced:
                with open(lost, 'a') as out:
                    out.write(str(target) + '\n')
            replace(source, target, **more)
        os.fsync, os.replace = cut_fsync, cut_replace
        try:
            write()
            step()   # after the last one
        except BaseException as error:
            print(repr(error), file=sys.stderr)
            os._exit(1)
        os._exit(0)
    status = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
    if status not in (0, 77):
        raise SystemExit(f'the writer failed: {status}')
    if status == 77:
        for name in lost.read_text().split('\n')[:-1]:
            open(name, 'w').close()
    return status == 77


failed = 0


def whole(name, target, write):
    global failed
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)

    def content():
        return target.read_bytes() if target.exists() else None
    target.write_text('the old file\n')
    old = content()
    child(write, None)
    new, bad, cut = content(), [], 0
    if (folder / 'lost').read_text():
        bad.append('renamed before it was on the disk')
    while True:
        target.write_text('the old file\n')
        cut += 1
        if not child(write, cut):
            break
        if content() not in (old, new):
            bad.append(f'cut {cut}: {len(content())} bytes')
    rest = sorted(p.name for p in target.parent.iterdir() if p.name.endswith('.tmp'))
    if new == old:
        bad.append('nothing was written')
    if cut < 4:
        bad.append(f'only {cut - 1} steps')
    failed += bool(bad)
    print(f'FAIL: {name}: {"; ".join(bad)} {rest}' if bad else f'PASS: {name}: the old file or the new one after each of {cut - 1} cuts')


import wexcommon  # noqa: E402
whole('wexcommon.atomic_write', folder / 'a/file', lambda: wexcommon.atomic_write(folder / 'a/file', 'new\n'))

os.environ['WEX_BOOTMODE_STATE_DIR'] = str(folder / 'run')
advanced = load('advanced', 'wex-advanced-options.py')
whole('wex-advanced-options write_state', folder / 'run/bootmode', lambda: advanced.write_state('bootmode', 'safe'))
(folder / 'outside').write_text('outside\n')
os.symlink(folder / 'outside', folder / 'run/bootmode.tmp')   # (the unfinished file had this name before)
advanced.write_state('bootmode', 'safe')
if (folder / 'outside').read_text() != 'outside\n':
    failed += 1
    print('FAIL: write_state followed a link')
else:
    print('PASS: write_state follows no link')

regional = load('regional', 'wex-apply-regional.py')
whole('wex-apply-regional', folder / 'etc/keyboard', lambda: regional.atomic_write(folder / 'etc/keyboard', 'new\n'))
(folder / 'etc/link').symlink_to('keyboard')   # as Debian's /etc/default/locale
regional.atomic_write(folder / 'etc/link', 'through the link\n', allowed_symlink_root=folder / 'etc')
if not (folder / 'etc/link').is_symlink() or (folder / 'etc/keyboard').read_text() != 'through the link\n':
    failed += 1
    print('FAIL: wex-apply-regional: a link inside /etc')
else:
    print('PASS: wex-apply-regional: a link inside /etc stays, its file is written')

components = load('components', 'wex-components.py')
whole('wex-components atomic_json', folder / 'c/x.json', lambda: components.atomic_json(folder / 'c/x.json', {'a': 1}))
if os.getuid() == 0:   # (the folder of the receipts must be root's)
    components.MACHINE = folder / 'm/machine'
    for suffix in ('json', 'sha256'):
        whole('wex-components receipt, .' + suffix, folder / ('m/component-receipts/v.' + suffix),
              lambda: components.publish_component_receipt('v', 'digest', {'a': 1}))
sys.exit(1 if failed else 0)
EOF
mkdir "$T/py"
if out=$(python3 -B -I "$T/cut.py" "$S" "$T/py" 2>&1); then :; else failed=$((failed + 1)); fi
echo "$out"
passed=$((passed + $(grep -c '^PASS' <<<"$out")))

echo
echo "=== Test Summary: $passed passed, $failed failed ==="
[ "$failed" = 0 ]
