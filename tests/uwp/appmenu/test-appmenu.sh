#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The Start menu entries of packaged applications ("wexappx menu", src/programs/wexappx/menu.c): packages made here are
# installed, changed and removed in a new prefix, and the user's Programs folder is looked at after each step.
#
#   test-appmenu.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist; its fresh prefix is the only one touched. No application is started and no display is needed.
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
export LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8
unset DISPLAY WAYLAND_DISPLAY
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 120s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
trap '"$WINESERVER" -k; "$WINESERVER" -w' EXIT

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/" || exit 1
"$WINESERVER" -w
home="$WINEPREFIX/drive_c/users/$USER"
programs="$home/AppData/Roaming/Microsoft/Windows/Start Menu/Programs"
data="$home/AppData/Local/WineExplorer/AppMenu"
mkdir -p "$programs"
switch() { w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d "$1" /f; }
# the shortcuts that are not there from the start
ls "$programs" | sort > "$run/before.txt"
links() { ls "$programs" | sort | comm -13 "$run/before.txt" - | tr '\n' ';'; }
states() { iconv -f UTF-16LE -t UTF-8 "$data/list" 2>/dev/null | sed 1d | cut -f"${1:-1}" | tr '\n' ';'; }
is() { if [ "$1" = "$2" ]; then check 0 "$3"; else check 1 "$3"; note "     expected $2"; note "     got      $1"; fi; }
menu() { w "$run/menu.log" wexappx menu; check $? "${1:-menu}: exit code"; }

python3 -I "$here/make-package.py" "$build/programs/notepad/x86_64-windows/notepad.exe" 1 "$run/v1.appx" || exit 1
python3 -I "$here/make-package.py" "$build/programs/notepad/x86_64-windows/notepad.exe" 2 "$run/v2.appx" || exit 1
install() { w "$run/install-$1.log" wexappx install --development "Z:$run/$1.appx"; check $? "install $1"; tr -d '\r' < "$run/install-$1.log" | sed -n 's/^Installed //p'; }

menu "nothing installed, switch off"
is "$(links)" "" "no entry without a package"
[ ! -e "$data/list" ]; check $? "no list without a package"

switch 1
echo "the user's own" > "$programs/Menu Test.lnk"
install v1 > "$run/v1.txt"; cat "$run/v1.txt" | grep -v '^WexTest' ; v1=$(grep '^WexTest' "$run/v1.txt")
is "$(links)" "A B c.lnk;Menu Test (2).lnk;Menu Test (3).lnk;Menu Test.lnk;" "one entry for each application, none for the hidden one"
is "$(cat "$programs/Menu Test.lnk")" "the user's own" "a file of that name is left alone"
LC_ALL=C grep -aqP "s\x00h\x00e\x00l\x00l\x00:\x00A\x00p\x00p\x00s\x00F\x00o\x00l\x00d\x00e\x00r\x00\\\\\x00W\x00e\x00x\x00T\x00e\x00s\x00t\x00" "$programs/A B c.lnk"; check $? "the shortcut names the application"
python3 -I "$here/check-icon.py" "$data"/*'!One_1.0.0.0.ico' 16,24,32,48 ff0000; check $? "icon of the pictures without a plate"
python3 -I "$here/check-icon.py" "$data"/*'!Two_1.0.0.0.ico' 16,24,32 00ff00 0000ff; check $? "icon of a tile, on its color"
[ "$(ls "$data"/*.ico | wc -l)" = 2 ]; check $? "no icon without a picture"

stamp() { stat -c '%n %y %i' "$programs"/* "$data"/* | md5sum; }
before=$(stamp); menu "second run"; is "$(stamp)" "$before" "a second run touches nothing"

# a list that somebody else has written: a path in the place of an application, and lines that are there twice
touch "$home/AppData/victim_1.0.ico"
python3 -I - "$data/list" <<'EOF'
import sys
lines = open(sys.argv[1], encoding='utf-16-le').read().split('\n')
one = next(line for line in lines if '!One\t' in line)
lines[-1:] = ['\t'.join(('shown', '1.0', 'en-US', '..\\..\\..\\victim', 'Victim.lnk')), one, one.replace('WexTest', 'WexFake'),
              '\t'.join(('shown', '..\\x', 'en-US', one.split('\t')[3] + 'x', 'x.lnk')), '']
open(sys.argv[1], 'w', encoding='utf-16-le', newline='').write('\n'.join(lines))
EOF
before=$(links); menu "list of somebody else"; is "$(links)" "$before" "lines that cannot be ours change no entry"
[ -e "$home/AppData/victim_1.0.ico" ]; check $? "and no file elsewhere"
is "$(states 4 | tr ';' '\n' | grep -c .)" 3 "and are gone from the list"

# what cannot be told is not the user's wish
mv "$programs/A B c.lnk" "$run/kept.lnk"; mkdir "$programs/A B c.lnk"
w "$run/menu.log" wexappx menu; [ $? != 0 ]; check $? "a shortcut that cannot be read: the run says so"
is "$(states)" "shown;shown;shown;" "and nothing is taken for deleted"
rmdir "$programs/A B c.lnk"; mv "$run/kept.lnk" "$programs/A B c.lnk"; menu "readable again"

rm "$programs/A B c.lnk"
mv "$programs/Menu Test (3).lnk" "$programs/My name.lnk"
menu "deleted and renamed"
is "$(links)" "Menu Test (2).lnk;Menu Test.lnk;My name.lnk;" "deleted and renamed entries stay so"
[ -e "$(ls "$data"/*'!Two_1.0.0.0.ico' 2>/dev/null)" ]; check $? "a renamed shortcut keeps its picture"

install v2 > "$run/v2.txt"; cat "$run/v2.txt" | grep -v '^WexTest'; v2=$(grep '^WexTest' "$run/v2.txt")
is "$(links)" "Menu Test.lnk;My name.lnk;New Name.lnk;" "a newer version: the new name, and still nothing the user deleted"
is "$(ls "$data" | grep -c 'One_1.0.0.0')" 0 "the icon of the older version is gone"
[ -e "$(ls "$data"/*'!One_2.0.0.0.ico' 2>/dev/null)" ]; check $? "the icon of the newer version is there"
w "$run/list.log" wexappx list; is "$(tr -d '\r' < "$run/list.log")" "$v2" "the older version is gone"

switch 0; menu "switch off"
is "$(links)" "Menu Test.lnk;My name.lnk;" "without the compatibility the entries are away"
switch 1; menu "switch on"
is "$(links)" "Menu Test.lnk;My name.lnk;New Name.lnk;" "and with it they are back"

rm "$data/list"; menu "list lost"
is "$(links | tr ';' '\n' | grep -c 'New Name')" 1 "without the list the shortcut is found, not made twice"

manifest="$home/AppData/Local/WineExplorer/WindowsApps/$v2/AppxManifest.xml"
cp "$manifest" "$run/manifest.xml"; echo '<Package' > "$manifest"; before=$(links)
menu "manifest damaged"; is "$(links)" "$before" "entries of a package that cannot be read stay"
cp "$run/manifest.xml" "$manifest"

w "$run/uninstall-v2.log" wexappx uninstall "$v2"; check $? "uninstall v2"
is "$(links)" "Menu Test.lnk;My name.lnk;" "after the removal only the user's files are left"
is "$(ls "$data")" "list" "and no icon"
is "$(states)" "" "and an empty list"
is "$(cat "$programs/Menu Test.lnk")" "the user's own" "the user's file is still the same"
note "RESULT $([ $overall = 0 ] && echo passed || echo failed)"
exit $overall
