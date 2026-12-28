#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Another version of a package that is installed: what takes whose place, what is refused, and that the data stays. The answers are
# Windows' (docs/uwp/PACKAGE_UPDATES.md).
#
#   [S=WINE_SOURCE_DIR SIGNED=DIR] test-updates.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist; its fresh prefix is the only one touched. The application is Wine's ping, which needs no display. The calls of
# PackageManager are tried when S and SIGNED are given: signed packages of docs/uwp/PACKAGE_UPDATES.md (a1, a1b, a1x86, a2) and test.cer.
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
unset DISPLAY WAYLAND_DISPLAY
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 120s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
is() { if [ "$1" = "$2" ]; then check 0 "$3"; else check 1 "$3"; note "     expected $2"; note "     got      $1"; fi; }
trap '"$WINESERVER" -k; "$WINESERVER" -w' EXIT
count() { local n=0 f; for f in /proc/[0-9]*; do
  { tr '\0' ' ' < "$f/cmdline" | grep -iF '\app.exe' >/dev/null && tr '\0' '\n' < "$f/environ" | grep -xF "WINEPREFIX=$WINEPREFIX" >/dev/null && n=$((n+1)); } 2>/dev/null; done; echo $n; }

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/" || exit 1
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f
ping="$build/programs/ping/x86_64-windows/ping.exe"
make() { python3 -I "$here/make-package.py" "$1" "$2" "$run/$3.appx" ${4:+"$4"} || exit 1; }
make "$ping" 1 v1; make "$build/programs/hostname/x86_64-windows/hostname.exe" 1 v1other; make "$ping" 1 v1x86 x86
make "$ping" 2 v2; make "$ping" 2 v2x86 x86; make "$ping" 3 v3x86 x86; make "$ping" 1 f1 framework; make "$ping" 2 f2 framework
store="$WINEPREFIX/drive_c/users/$USER/AppData/Local/WineExplorer/WindowsApps"
data="$WINEPREFIX/drive_c/users/$USER/AppData/Local/Packages"
installed() { w "$run/list.log" wexappx list; tr -d '\r' < "$run/list.log" | sed -n 's/^WexTest\.\([A-Za-z]*\)_\([0-9]\)\.0\.0\.0_\([a-z0-9]*\)__.*/\1 \2 \3/p' | sort | tr '\n' ';'; }
# the exit code is Windows' error; the shell only sees its low byte
low() { echo $(($1 & 255)); }
in_use=$(low 15618) lower=$(low 15622) exists=$(low 15611) conflict=$(low 15603)
add() { local file=$1 expected=$2 result=$3 name=$4; shift 4; w "$run/add.log" wexappx install --development "$@" "Z:$run/$file.appx"; is "$? $(installed)" "$expected $result" "$name"
  { echo "== $name"; cat "$run/add.log"; } >> "$run/all.log"; }
start_it() { w "$run/start.log" start "shell:AppsFolder\\$family!One" -n 300 127.0.0.1; sleep 3; is "$(count)" 1 "the application runs"; }
relation() { w "$run/query.log" wexappx query "Z:$run/$1.appx" "Z:$run/query.txt"; iconv -f UTF-16LE -t UTF-8 "$run/query.txt" | tr -d '\r' | sed -n 's/^installed=//p;s/^relation=//p' | tr '\n' ' '; }

is "$(relation v1)" "" "the question before the installation"
add v1 0 "Menu 1 x64;" "version 1"
family=$(tr -d '\r' < "$run/add.log" | sed -n 's/^Application: \(.*\)!One$/\1/p')
mkdir -p "$data/$family/LocalState"; echo kept > "$data/$family/LocalState/kept.txt"
add v1 0 "Menu 1 x64;" "the same file again"
add v1other $exists "Menu 1 x64;" "the same version with other contents"
add v1x86 $conflict "Menu 1 x64;" "the same version for another processor"
is "$(relation v1)/$(relation v2)/$(relation v1x86)" "1.0.0.0 same /1.0.0.0 older /1.0.0.0 other " "what the installer window is told"
start_it
add v1 $in_use "Menu 1 x64;" "the same file while it runs"
add v2 $in_use "Menu 1 x64;" "version 2 while version 1 runs"
is "$(count)" 1 "it still runs"
is "$(find "$store" -maxdepth 1 -name '.staging*' | wc -l)" 0 "nothing is left of what was refused"
add v2 0 "Menu 2 x64;" "version 2 while version 1 runs, with the end of its programs" --end-programs
is "$(count)" 0 "it has ended"
is "$(ls "$store")" "$(ls "$store" | grep _2.0.0.0_x64)" "only the files of version 2 are there"
is "$(cat "$data/$family/LocalState/kept.txt" 2>&1)" kept "the data of version 1 is there"
add v1 $lower "Menu 2 x64;" "version 1 after version 2"
add v1x86 $lower "Menu 2 x64;" "version 1 for another processor after version 2"
add v2x86 $conflict "Menu 2 x64;" "version 2 for another processor after version 2"
is "$(relation v1)" "2.0.0.0 newer " "the installer window is told of the higher version"
add v3x86 0 "Menu 3 x86;" "version 3 for another processor"
add v1 0 "Menu 1 x64;" "version 1 after version 3, any version" --any-version
start_it
add v2 $in_use "Menu 1 x64;" "version 2 while version 1 runs, any version" --any-version
add v2 0 "Menu 1 x64;" "version 2 staged beside version 1, which stays the installed one" --beside
is "$(count)" 1 "it still runs"
add v2 $in_use "Menu 1 x64;" "version 2 once more while version 1 runs"
add v2 0 "Menu 2 x64;" "and with the end of its programs" --end-programs
is "$(cat "$data/$family/LocalState/kept.txt" 2>&1)" kept "the data is still there"
add f1 0 "Frame 1 x64;Menu 2 x64;" "framework 1"
add f2 0 "Frame 1 x64;Frame 2 x64;Menu 2 x64;" "framework 2 beside it"
full=$(ls "$store" | grep Menu_2); w "$run/uninstall.log" wexappx uninstall "$full"; check $? "removal"
mkdir "$store/$full" "$store/.staging-1-2"; echo old > "$store/$full/old.txt"; echo old > "$store/.staging-1-2/old.txt"
add v2 0 "Frame 1 x64;Frame 2 x64;Menu 2 x64;" "files that a removal left behind"
[ ! -e "$store/$full/old.txt" ] && [ ! -e "$store/.staging-1-2" ]; check $? "are gone, and those of an installation that was cut off"
# a removal and, before it is over, the installation of the same version: its files must not go with the old ones
for pause in 0 0.05 0.1 0.2 0.4; do
  start_it
  w "$run/uninstall.log" wexappx uninstall "$full" & removal=$!
  sleep $pause; w "$run/add.log" wexappx install --development --end-programs "Z:$run/v2.appx"; code=$?; wait $removal
  # which of the two comes first is open; installed means that the files are there
  state=$(installed); files=$(find "$store/$full" -type f 2>/dev/null | wc -l)
  case "$state" in *"Menu 2 x64;"*) [ "$files" -gt 2 ];; *) [ "$files" = 0 ];; esac; check $? "removal and installation $pause s apart: installation $code, $files files, $state"
  case "$state" in *Menu*) ;; *) w "$run/add.log" wexappx install --development "Z:$run/v2.appx";; esac
done

# the calls of programs, with signed packages (the ones of the measurement on Windows): a program cannot install others
if [ -n "${S:-}" ] && [ -n "${SIGNED:-}" ]; then
  for a in x86_64 i686; do
    api="$run/addpackage-$a.exe"
    "$build/tools/winegcc/winegcc" -b $a-w64-mingw32 --cc-cmd="$a-w64-mingw32-gcc" --wine-objdir "$build" -nodefaultlibs -isystem "$S/include/msvcrt" -I"$S/include" -I"$build/include" \
      -D_UCRT -municode -o "$api" "$here/addpackage.c" -lwinecrt0 -lcombase -lole32 -lcrypt32 -luser32 -lucrtbase -lkernel32 -lntdll > "$run/build-$a.log" 2>&1 || { head -20 "$run/build-$a.log"; note "FAIL build $a"; exit 1; }
    w "$run/trust.log" "$api" trust "Z:$SIGNED/test.cer"; check $? "$a: the certificate"
    call() { w "$run/api.log" "$api" "$1" "$2" "file:///Z:$SIGNED/$3.appx"; w "$run/list.log" wexappx list
      is "$(tr -d '\r' < "$run/api.log") $(tr -d '\r' < "$run/list.log" | sed -n 's/^WineExplorer\.UpdApp_\([0-9]\)\.0\.0\.0_\([a-z0-9]*\)__.*/\1 \2/p' | sort | tr '\n' ';')" "$4 $5" "$a: $6"; }
    call add 0 a1 00000000 "1 x64;" "version 1"
    call add 0 a1 00000000 "1 x64;" "the same file again"
    call add 0 a1b 80073cfb "1 x64;" "the same version with other contents"
    call add 0 a1x86 80073cf3 "1 x64;" "the same version for another processor"
    w "$run/start.log" start "shell:AppsFolder\\$(tr -d '\r' < "$run/list.log" | sed -n 's/^\(WineExplorer\.UpdApp\)_.*__\(.*\)$/\1_\2/p' | head -1)!App"; sleep 3
    call add 0 a2 80073d02 "1 x64;" "version 2 while version 1 runs"
    call add 1 a2 00000000 "2 x64;" "version 2 while version 1 runs, ForceApplicationShutdown"
    call add 0 a1 80073d06 "2 x64;" "version 1 after version 2"
    call add 0x40000 a1 00000000 "1 x64;" "version 1 after version 2, ForceUpdateFromAnyVersion"
    call stage 0 a2 00000000 "1 x64;" "version 2 staged beside version 1"
    call add 0 a2 00000000 "2 x64;" "version 2 added"
    # a staged package becomes the installed one (docs/uwp/PACKAGE_UPDATES.md)
    register() { w "$run/api.log" "$api" register "$1" "$full2"; w "$run/list.log" wexappx list
      is "$(tr -d '\r' < "$run/api.log") $(tr -d '\r' < "$run/list.log" | sed -n 's/^WineExplorer\.UpdApp_\([0-9]\)\.0\.0\.0_\([a-z0-9]*\)__.*/\1 \2/p' | sort | tr '\n' ';')" "$2 $3" "$a: $4"; }
    full2=$(tr -d '\r' < "$run/list.log" | grep '^WineExplorer\.UpdApp_2')
    call add 0x40000 a1 00000000 "1 x64;" "version 1 again"
    register 0 80070002 "1 x64;" "the registration of version 2, which is not staged"
    call stage 0 a2 00000000 "1 x64;" "it is staged"
    w "$run/start.log" start "shell:AppsFolder\\$(sed 's/_.*__/_/' <<< "$full2")!App"; sleep 3
    register 0 80073d02 "1 x64;" "the registration while version 1 runs"
    register 0x40 00000000 "2 x64;" "and with ForceTargetApplicationShutdown"
    # staged and then provisioned for every user, from the same file
    machine="$WINEPREFIX/drive_c/ProgramData/WineExplorer/appx-catalog"; mkdir -p "$machine" "$WINEPREFIX/drive_c/Program Files/WindowsApps" "$run/gone"
    family2=$(sed 's/_.*__/_/' <<< "$full2"); all() { w "$run/list-all.log" wexappx list --all-users; tr -d '\r' < "$run/list-all.log" | sed -n 's/^WineExplorer\.UpdApp_\([0-9]\).*/\1/p' | tr '\n' ';'; }
    staged() { w "$run/list-staged.log" wexappx list --staged; tr -d '\r' < "$run/list-staged.log" | sed -n 's/^WineExplorer\.UpdApp_\([0-9]\).*/\1/p' | tr '\n' ';'; }
    call add 0x40000 a1 00000000 "1 x64;" "version 1 for this user"
    cp "$SIGNED/a2.appx" "$run/gone/"
    w "$run/api.log" "$api" stage 0 "file:///Z:$run/gone/a2.appx"; is "$(tr -d '\r' < "$run/api.log") $(staged)" "00000000 2;" "$a: version 2 is staged from a file"
    mv "$run/gone/a2.appx" "$run/gone/away"
    w "$run/api.log" "$api" provision 0 "$family2"; is "$(tr -d '\r' < "$run/api.log") $(all) $(staged)" "80070490  " "$a: provisioned after the file is gone: an error, and nothing for every user"
    w "$run/list.log" wexappx list; is "$(tr -d '\r' < "$run/list.log" | sed -n 's/^WineExplorer\.UpdApp_\([0-9]\).*/\1/p' | tr '\n' ';')" "2;" "$a: but this user has it"
    mv "$run/gone/away" "$run/gone/a2.appx"; call add 0x40000 a1 00000000 "1 x64;" "version 1 again, for this user"
    w "$run/api.log" "$api" stage 0 "file:///Z:$run/gone/a2.appx"
    w "$run/api.log" "$api" provision 0 "$family2"; is "$(tr -d '\r' < "$run/api.log") $(all) $(staged)" "00000000 2; " "$a: provisioned: every user has it, and it is no longer staged"
    w "$run/api.log" "$api" provision 0 "$family2\" --end-programs"; is "$(tr -d '\r' < "$run/api.log")" "80070057" "$a: a name that would be more than a name"
    w "$run/uninstall.log" wexappx uninstall --all-users "$full2"; call add 0 a2 00000000 "2 x64;" "version 2 for this user"
    w "$run/uninstall.log" wexappx uninstall "$(tr -d '\r' < "$run/list.log" | grep '^WineExplorer\.UpdApp_')"; check $? "$a: removal"
  done
fi
note "RESULT $([ $overall = 0 ] && echo passed || echo failed)"
exit $overall
