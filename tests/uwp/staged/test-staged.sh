#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Two versions of an application's package, one of them only staged, and an update that is cut off at any of its steps
# (docs/uwp/PACKAGE_UPDATES.md): which version starts, what the package functions say, and what the next run of wexappx cleans up.
#
#   test-staged.sh WINE_BUILD_DIR WEXAPPX_EXE WEXAPPX_STOP_EXE RUN_DIR
#
# WEXAPPX_STOP_EXE is wexappx built with WEXAPPX_TEST_STOP (build-stop.sh), which ends at the step that the variable WEXAPPX_STOP names, or waits at the
# one that WEXAPPX_WAIT names. RUN_DIR must not exist; its fresh prefix is the only one touched. Needs the MinGW compilers.
# STAGED_ARCH=x86: the application is a 32-bit one (default x64).
# STAGED_OLD_SERVER=1: the Wine server does not know the rule for two registered packages; what needs it is left out.
if [ -z "${WEX_OWN_DISPLAY:-}" ]; then
  exec env -u WAYLAND_DISPLAY WEX_OWN_DISPLAY=1 xvfb-run -a -s '-screen 0 1280x800x24' bash "$0" "$@"
fi
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1"); wexappx=$(readlink -f "$2"); stopper=$(readlink -f "$3"); run=$4
test -x "$build/wine" -a -f "$wexappx" -a -f "$stopper" || exit 1
test ! -e /etc/wineexplorer || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"; run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver" WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
wine() { timeout --kill-after=10s 120s "$build/wine" "$@" 2>> "$run/errors.log" | tr -d '\r'; return "${PIPESTATUS[0]}"; }
# is WANT what the command says?
want() { local what=$1 want=$2 got; shift 2; got=$("$@"); if [ "$got" = "$want" ]; then note "PASS $what"; else note "FAIL $what: want [$want], got [$got]"; overall=1; fi; }

arch=${STAGED_ARCH:-x64}; case $arch in x64) cc=x86_64-w64-mingw32-gcc;; x86) cc=i686-w64-mingw32-gcc;; *) exit 1;; esac
"$cc" -O2 -mwindows -o "$run/app.exe" "$here/staged-app.c" -lkernel32 2> "$run/cc.log" || { cat "$run/cc.log"; exit 1; }
for m in x86_64:64 i686:32; do
  "${m%:*}-w64-mingw32-gcc" -O2 -municode -o "$run/probe${m#*:}.exe" "$here/staged-probe.c" -lole32 -luuid -lkernel32 2>> "$run/cc.log" || { cat "$run/cc.log"; exit 1; }
done
python3 - "$run" "$arch" <<'EOF'
import sys, zipfile
run, arch = sys.argv[1:]
types = '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>'
def make(file, name, version, extra='', app=True, framework=False):
    apps = ('<Applications><Application Id="App" Executable="app.exe" EntryPoint="Windows.FullTrustApplication"><uap:VisualElements DisplayName="Staged" '
            'Description="Staged" BackgroundColor="transparent" Square150x150Logo="logo.png" Square44x44Logo="logo.png"/></Application></Applications>'
            '<Capabilities><rescap:Capability Name="runFullTrust"/></Capabilities>') if app else ''
    manifest = f'''<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10" xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
 xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities" IgnorableNamespaces="uap rescap">
<Identity Name="{name}" Publisher="CN=WexStaged" Version="{version}" ProcessorArchitecture="{arch}"/>
<Properties><DisplayName>Staged</DisplayName><PublisherDisplayName>WineExplorer contributors</PublisherDisplayName><Logo>logo.png</Logo>{'<Framework>true</Framework>' if framework else ''}</Properties>
<Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.19045.0"/>{extra}</Dependencies>
<Resources><Resource Language="en-us"/></Resources>{apps}</Package>'''
    with zipfile.ZipFile(f'{run}/{file}.appx', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('AppxManifest.xml', manifest)
        z.writestr('%5BContent_Types%5D.xml', types)
        z.writestr('logo.png', b'\x89PNG')
        z.writestr('version.txt', version)
        if app: z.write(f'{run}/app.exe', 'app.exe')
for v in 1, 2, 3: make(f'v{v}', 'Wex.Staged', f'{v}.0.0.0')
for v in 1, 2: make(f'fw{v}', 'Wex.Staged.Fw', f'{v}.0.0.0', app=False, framework=True)
make('needs', 'Wex.Staged', '4.0.0.0', '<PackageDependency Name="Wex.Staged.Fw" MinVersion="2.0.0.0" Publisher="CN=WexStaged"/>')
EOF

wine wineboot -i > /dev/null || { note 'FAIL wineboot'; exit 1; }
mkdir -- "$WINEPREFIX/drive_c/staged"
sys32="$WINEPREFIX/drive_c/windows/system32"; cp "$wexappx" "$sys32/wexappx.exe"; cp "$stopper" "$sys32/wexappx-stop.exe"
wine reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f > /dev/null
catalog="$WINEPREFIX/appx-catalog"; store="$WINEPREFIX/drive_c/users/$USER/AppData/Local/WineExplorer/WindowsApps"
hold="$WINEPREFIX/drive_c/staged/hold"

put() { wine wexappx install --development "${@:1:$#-1}" "Z:$run/${!#}.appx" > "$run/last.txt"; echo $?; }
register() { wine wexappx register "$@" > "$run/last.txt"; echo $?; }
cut_off() { WEXAPPX_STOP=$1 wine wexappx-stop "${@:2}" > "$run/last.txt"; echo $?; }
menu() { wine wexappx menu > /dev/null; }
drop() { wine wexappx uninstall "$1" > "$run/last.txt"; echo $?; }
# the versions of the package in short: "1", "2 (3)" with the staged ones in brackets
versions() { local r s; r=$(ls "$catalog" | sed -n 's/^Wex\.Staged_\([0-9]\)\..*\.wexappx$/\1/p' | sort | tr '\n' ' '); s=$(ls "$catalog" | sed -n 's/^Wex\.Staged_\([0-9]\)\..*\.wexstaged$/\1/p' | sort | tr '\n' ' ')
  echo "$r${s:+(${s% })}" | sed 's/ $//'; }
folders() { ls "$store" 2>/dev/null | sed -n 's/^Wex\.Staged_\([0-9]\)\..*/\1/p' | sort | tr '\n' ' ' | sed 's/ $//'; }
listed() { wine wexappx list | sed -n 's/^Wex\.Staged_\([0-9]\)\..*/\1/p' | tr '\n' ' ' | sed 's/ $//'; }
family() { wine "Z:$run/probe$1.exe" family "$fam" | sed 's/Wex\.Staged_\([0-9]\)\.0\.0\.0_x[0-9]*__[0-9a-z]*/\1/g' | paste -sd'|'; }
package() { wine "Z:$run/probe$1.exe" package "$2"; }
# PackageManager's searches: "manager 64 FAMILY", "manager 32 FULLNAME object"
manager() { wine "Z:$run/probe$1.exe" "${3:-manager}" "$2" | sed 's/Wex\.Staged_\([0-9]\)\.0\.0\.0_x[0-9]*__[0-9a-z]*/\1/g; s/Wex\.Staged\.Fw_\([0-9]\)\.0\.0\.0_x[0-9]*__[0-9a-z]*/fw\1/g' | paste -sd'|'; }
# into a file: a program that stays has the output open, and a pipe would wait for its end
start() { timeout --kill-after=10s 120s "$build/wine" "Z:$run/probe64.exe" start "$fam!App" > "$run/start.txt" 2>> "$run/errors.log" < /dev/null; tr -d '\r' < "$run/start.txt" | sed 's/Wex\.Staged_\([0-9]\)\.0\.0\.0_x[0-9]*__[0-9a-z]*/\1/'; }
running() { grep -alZ 'app\.exe' /proc/[0-9]*/cmdline 2>/dev/null | while read -r -d '' f; do { tr '\0' '\n' < "${f%cmdline}environ"; } 2>/dev/null | grep -qxF "WINEPREFIX=$WINEPREFIX" && echo x; done | wc -l; }
let_go() { rm -f "$hold"; for _ in $(seq 40); do [ "$(running)" = 0 ] && break; sleep 0.25; done; }
fresh() { let_go; for f in "$catalog"/Wex.Staged_*; do [ -e "$f" ] && { f=$(basename "$f"); drop "${f%.wex*}" > /dev/null; }; done; rm -f "$catalog"/Wex.Staged_*; rm -rf "$store"/Wex.Staged_*; }

want 'version 1 is installed' 0 put v1
one=$(ls "$catalog" | sed -n 's/^\(Wex\.Staged_1.*\)\.wexappx$/\1/p'); fam="Wex.Staged_${one##*_}"; two=${one/_1.0.0.0_/_2.0.0.0_}; three=${one/_1.0.0.0_/_3.0.0.0_}
[ -n "$one" ] || { note 'FAIL no package'; "$WINESERVER" -k; exit 1; }
want 'version 1 starts' 'start 1' start

note '== version 2 is staged (the answers are those of Windows 10 22H2)'
want 'staging it' 0 put --beside v2
want 'the records' '1 (2)' versions
want 'staging it again' 0 put --beside v2
want 'the installed version starts' 'start 1' start
for w in 64 32; do
  want "the family, $w bit" 'get 0: 1|find 0: 1' family $w
  want "the installed one, $w bit" 'path 0 staged 0 open 0' package $w "$one"
  want "the staged one, $w bit" 'path 1168 staged 0 open 1168' package $w "$two"
  want "one that is not there, $w bit" 'path 1168 staged 1168 open 1168' package $w "$three"
done
for w in 64 32; do
  want "the package manager, $w bit" 'user 0: 1|all 0: 1|name 0: 1' manager $w "$fam"
  want "the object of the installed one, $w bit" 'object 0: 1 framework 0 needs display Staged in 1' manager $w "$one" object
  want "of the staged one, $w bit" 'object 0: none' manager $w "$two" object
  want "of one that is not there, $w bit" 'object 0: none' manager $w "$three" object
  want "of a name that is none, $w bit" 'object 0: none' manager $w nonsense object
  want "the package manager's answers, $w bit (Windows 11)" 'types 0 0: 0|types 1 0: 1|types 2 0: 0|types 4 0: 0|types 8 0: 0|types 3 0: 1|types ffffffff 0: 1|no user 80070539:|another user 80070005:|empty family 80070057:|no family 0: 0|empty publisher 80070057:|publisher in small letters 0: 0|NAME in capitals 0: 1|empty full name 80070057|everybody'"'"'s, for an ordinary user 80070005:|the own ones 0: 1' \
    manager $w "$fam" answers
done
want 'the list' 1 listed
want 'the list of the staged ones' "$two" wine wexappx list --staged
touch "$hold"; want 'version 1 runs' 'start 1' start
want 'registering while it runs: the package is in use (15618)' $((15618 & 255)) register "$two"
want 'nothing has changed' '1 (2)' versions
want 'by force' 0 register --end-programs "$two"
want 'the program was ended' 0 running
want 'only version 2 is left' 2 versions
want 'and its files' 2 folders
rm -f "$hold"; want 'version 2 starts' 'start 2' start
want 'registering it again is no error' 0 register "$two"
want 'one that is not staged is' $((15601 & 255)) register "$three"
want 'staging an older one is no error' 0 put --beside v1
want 'and it is not kept' '2|2' eval 'echo "$(versions)|$(folders)"'
want 'staging version 3' 0 put --beside v3
want 'registering the family' 0 register "$fam"
want 'version 3' '3|3' eval 'echo "$(versions)|$(folders)"'
fresh; put v1 > /dev/null; put --beside v2 > /dev/null; put --beside v3 > /dev/null
want 'one version is staged at most, the newest' '1 (3)|1 3' eval 'echo "$(versions)|$(folders)"'
want 'an older one is no error' 0 put --beside v2
want 'and is not kept' '1 (3)|1 3' eval 'echo "$(versions)|$(folders)"'
want 'an update from a file to another version than the staged one' 0 put v2
want 'and nothing is staged any more' '2|2' eval 'echo "$(versions)|$(folders)"'
fresh; put v1 > /dev/null; put --beside v2 > /dev/null
want 'the installed version is removed' 0 drop "$one"
want 'and the staged one goes with it' '|' eval 'echo "$(versions)|$(folders)"'

note '== other ways out of the staged state'
fresh; put v1 > /dev/null; put --beside v2 > /dev/null
want 'an installation of what is staged' 0 put v2
want 'takes its place' '2|2' eval 'echo "$(versions)|$(folders)"'
fresh; put v1 > /dev/null; put --beside v2 > /dev/null
want 'a staged package is removed' 0 drop "$two"
want 'and the installed one stays' '1|1' eval 'echo "$(versions)|$(folders)"'
fresh; put --beside v2 > /dev/null
want 'staged alone' '(2)' versions
want 'it does not start' 'start 0x80270254' start
want 'registering it' 0 register "$two"
want 'it starts' 'start 2' start
fresh; put fw2 > /dev/null; put --beside needs > /dev/null; four=${one/_1.0.0.0_/_4.0.0.0_}; fw=$(ls "$catalog" | sed -n 's/^\(Wex\.Staged\.Fw_2.*\)\.wexappx$/\1/p'); drop "$fw" > /dev/null
want 'a framework that is gone since the staging' $((15603 & 255)) register "$four"
want 'nothing has changed' '(4)' versions
put fw2 > /dev/null; want 'with it' 0 register "$four"

note '== two versions of a framework stay beside each other'
put fw1 > /dev/null; ffam=${fam/Wex.Staged_/Wex.Staged.Fw_}
want 'both are there' 'get 0: 2' eval 'wine "Z:$run/probe64.exe" family "$ffam" | head -1 | sed "s/Wex.Staged.Fw[^ ]*/x/g; s/ x x$/ 2/"'
for w in 64 32; do
  want "the package manager gives both, $w bit" 'user 0: fw1 fw2|all 0: fw1 fw2|name 0: fw1 fw2' eval 'manager $w "$ffam" | sed "s/fw2 fw1/fw1 fw2/g"'
  want "a framework, $w bit" 'object 0: fw2 framework 1 needs display Staged in fw2' manager $w "$fw" object
  want "what the application needs, $w bit" 'object 0: 4 framework 0 needs fw2 display Staged in 4' manager $w "$four" object
done
want 'the application that needs one starts' 'start 4' start

note '== an update is cut off'
# after the step: the records, and what counts; then the menu run of the next logon
for s in '1:1 (2):1:1 (2)' '2:1 (2):1:1 (2)' '3:1 2 (2):2:2' '4:1 2:2:2' '5:2:2:2'; do
  IFS=: read -r n records counts after <<< "$s"
  fresh; put v1 > /dev/null; put --beside v2 > /dev/null
  want "step $n" 99 cut_off "$n" register "$two"
  want "step $n: the records" "$records" versions
  for w in 64 32; do want "step $n: the family, $w bit" "get 0: $counts|find 0: $counts" family $w; done
  want "step $n: the package manager" "user 0: $counts|all 0: $counts|name 0: $counts" manager 64 "$fam"
  want "step $n: the list" "$counts" listed
  [ -n "${STAGED_OLD_SERVER:-}" ] || want "step $n: what starts" "start $counts" start
  menu
  want "step $n: after the menu run" "$after" versions
  want "step $n: what starts then" "start $counts" start
done
fresh; put v1 > /dev/null; want 'an ordinary update is cut off' 99 cut_off 3 install --development "Z:$run/v2.appx"
want 'both are registered' '1 2' versions
want 'removing the new version takes the old one with it' 0 drop "$two"
want 'nothing is left' '|' eval 'echo "$(versions)|$(folders)"'

note '== while a program of the old version runs'
fresh; put v1 > /dev/null; put --beside v2 > /dev/null; touch "$hold"; start > /dev/null
WEXAPPX_STOP=3 wine wexappx-stop register "$two" > /dev/null
want 'it is in use, nothing happens' '1 (2)' versions
let_go; WEXAPPX_STOP=3 wine wexappx-stop register "$two" > /dev/null; want 'cut off' '1 2 (2)' versions
if [ -z "${STAGED_OLD_SERVER:-}" ]; then
  # a program of the old version, as if it had been started just before: with the new record away for a moment
  mv "$catalog/$two.wexappx" "$run/kept"; touch "$hold"; want 'version 1 runs' 'start 1' start; mv "$run/kept" "$catalog/$two.wexappx"
  menu
  want 'the menu run ends no program' 1 running
  want 'and leaves its version' '1 2' versions
  want 'version 2 starts' 'start 2' start
  let_go; menu
  want 'the next run takes it away' '2|2' eval 'echo "$(versions)|$(folders)"'
fi

note '== the application is started while its new version is being registered, or an update is being installed'
if [ -z "${STAGED_OLD_SERVER:-}" ]; then
  flags="$WINEPREFIX/drive_c/staged"
  for what in register install; do
    for s in 1:1 2:1 3:2 4:2 5:2; do
      IFS=: read -r n version <<< "$s"
      fresh; rm -f "$flags/go" "$flags/waiting"; put v1 > /dev/null; touch "$hold"
      if [ $what = register ]; then
        put --beside v2 > /dev/null; WEXAPPX_WAIT=$n wine wexappx-stop register "$two" > "$run/last.txt" & job=$!
      else
        WEXAPPX_WAIT=$n wine wexappx-stop install --development "Z:$run/v2.appx" > "$run/last.txt" & job=$!
      fi
      for _ in $(seq 200); do [ -e "$flags/waiting" ] && break; sleep 0.1; done
      want "$what, step $n: what starts there" "start $version" start
      touch "$flags/go"; wait $job; want "$what, step $n: it succeeds" 0 echo $?
      want "$what, step $n: the program goes on" 1 running
      want "$what, step $n: the next start" 'start 2' start
      menu
      # a program of version 1 still runs in the first two cases: its version stays as long as that
      [ $version = 1 ] && left='1 2' || left=2
      want "$what, step $n: the records" "$left" versions
      let_go; menu
      want "$what, step $n: when it has ended" '2|2' eval 'echo "$(versions)|$(folders)"'
    done
  done
  # and at any time: one of the two versions runs, and nothing ends it; at the end only version 2 is left
  first=0; second=0; refused=0; bad=0
  for pause in 0 0.05 0.1 0.15 0.2 0.25 0.3 0.35 0.4 0.5 0.6 0.8; do
    fresh; put v1 > /dev/null; put --beside v2 > /dev/null; touch "$hold"
    register "$two" > "$run/code.txt" & registration=$!
    sleep $pause; got=$(start); wait $registration; code=$(cat "$run/code.txt")
    case "$got/$code" in
      'start 1/0') first=$((first+1));;                        # it was started before the step that counts, and goes on
      'start 2/0') second=$((second+1));;
      "start 1/$((15618 & 255))") refused=$((refused+1));;     # it was running already: the registration says so
      *) bad=$((bad+1)); note "     $pause s: $got, registration $code";;
    esac
    [ "$(running)" = 1 ] || { bad=$((bad+1)); note "     $pause s: $got, registration $code, then $(running) programs"; }
    let_go; register "$two" > /dev/null; menu
    [ "$(versions)|$(folders)" = '2|2' ] || { bad=$((bad+1)); note "     $pause s: at the end $(versions)|$(folders)"; }
  done
  want "version 1 $first times, version 2 $second times, in use $refused times, anything else" 0 echo $bad
fi

note '== back to an older version (--any-version)'
for n in 1 2 3 4 5; do
  fresh; put v1 > /dev/null; put v2 > /dev/null
  cut_off $n install --development --any-version "Z:$run/v1.appx" > /dev/null
  case $n in 1|2) counts=2;; *) counts=1;; esac
  want "step $n: the family" "get 0: $counts|find 0: $counts" family 64
  [ -n "${STAGED_OLD_SERVER:-}" ] || want "step $n: what starts" "start $counts" start
  menu
  want "step $n: after the menu run" "$counts" versions
  want "step $n: what starts then" "start $counts" start
done
# version 1 was still there, because it ran, and comes back: its program ends after the look at what was cut off (step 6)
fresh; put v1 > /dev/null; put --beside v2 > /dev/null; WEXAPPX_STOP=3 wine wexappx-stop register "$two" > /dev/null
if [ -z "${STAGED_OLD_SERVER:-}" ]; then
  mv "$catalog/$two.wexappx" "$run/kept"; touch "$hold"; start > /dev/null; mv "$run/kept" "$catalog/$two.wexappx"
  rm -f "$flags/go" "$flags/waiting"
  WEXAPPX_WAIT=6 WEXAPPX_STOP=3 wine wexappx-stop install --development --any-version "Z:$run/v1.appx" > "$run/last.txt" & job=$!
  for _ in $(seq 200); do [ -e "$flags/waiting" ] && break; sleep 0.1; done
  let_go; touch "$flags/go"; wait $job; want 'version 1 comes back while it is still there, cut off' 99 echo $?
  want 'both are there' '1 2' versions
  want 'version 1 counts' 'start 1|get 0: 1|find 0: 1' eval 'echo "$(start)|$(family 64)"'
  menu; want 'and stays' '1|1' eval 'echo "$(versions)|$(folders)"'
fi
fresh; put v2 > /dev/null
want 'the Start menu has one entry' 1 eval 'find "$WINEPREFIX/drive_c/users/$USER/AppData/Roaming/Microsoft/Windows/Start Menu" -name "*.lnk" | grep -ci staged'

note '== packages of every user: cut off, and finished by the next deployment of an administrator'
fresh; ucatalog=$catalog; ustore=$store
catalog="$WINEPREFIX/drive_c/ProgramData/WineExplorer/appx-catalog"; store="$WINEPREFIX/drive_c/Program Files/WindowsApps"; mkdir -p "$catalog" "$store"
want 'version 1 for every user' 0 put --all-users v1
want 'it starts' 'start 1' start
want 'version 2, cut off' 99 cut_off 3 install --development --all-users "Z:$run/v2.appx"
want 'both are registered' '1 2' versions
for w in 64 32; do want "the family, $w bit" 'get 0: 2|find 0: 2' family $w; done
[ -n "${STAGED_OLD_SERVER:-}" ] || want 'version 2 starts' 'start 2' start
menu; want 'a user leaves it as it is' '1 2' versions
want 'the next deployment' 0 put --all-users v2
want 'finishes it' '2|2' eval 'echo "$(versions)|$(folders)"'
wine wexappx uninstall --all-users "$two" > /dev/null; want 'removed' '|' eval 'echo "$(versions)|$(folders)"'
catalog=$ucatalog; store=$ustore

note '== records that others have written'
fresh; put v1 > /dev/null; cp "$catalog/$one.wexappx" "$run/one"; put v2 > /dev/null; cp "$catalog/$two.wexappx" "$run/two"
text() { iconv -f UTF-16LE -t UTF-8 "$1"; }
plain() { text "$1" | grep -v '^x-replaces'; }
lay() { fresh; mkdir -p "$store/$one" "$store/$two"; cp "$run/app.exe" "$store/$one/"; cp "$run/app.exe" "$store/$two/"
  { plain "$run/one"; [ -z "$1" ] || printf 'x-replaces\t%s\n' "$1"; } | iconv -t UTF-16LE > "$catalog/$one.wexappx"
  { plain "$run/two"; [ -z "$2" ] || printf 'x-replaces\t%s\n' "$2"; } | iconv -t UTF-16LE > "$catalog/$two.wexappx"; }
if [ -z "${STAGED_OLD_SERVER:-}" ]; then
  lay '' ''; want 'two that do not know of each other: none starts' 'start 0xd0000035' start; want 'and both are listed' 'get 0: 1 2|find 0: 1 2' family 64
  lay "$two" "$one"; want 'two that name each other: none starts' 'start 0xd0000035' start; want 'and both are listed' 'get 0: 1 2|find 0: 1 2' family 64
  menu; want 'and neither is taken away' '1 2' versions
  lay "$two" ''; want 'the older one takes the place of the newer one' 'start 1' start
  lay '' "Other.Package_1.0.0.0_${arch}__${one##*_}"; want 'a line about another family: the record is corrupt and says nothing' 'start 0xd0000035' start
  lay '' "$one"; for i in 3 4 5 6 7 8 9; do cp "$catalog/$one.wexappx" "$catalog/${one/_1.0.0.0_/_$i.0.0.0_}.wexappx"; done
  want 'more versions than are looked at' 'start 0xd0000035' start
fi
lay '' "$one"; plain "$run/two" | sed 's/_2\.0\.0\.0_/_3.0.0.0_/' | iconv -t UTF-16LE > "$catalog/$three.wexstaged"; mkdir -p "$store/$three"
want 'an old version that is only still there is removed' 0 drop "$one"
want 'and what is staged stays, as the installed version does' '2 (3)|2 3' eval 'echo "$(versions)|$(folders)"'
want 'the installed one is removed' 0 drop "$two"
want 'and the staged one with it' '|' eval 'echo "$(versions)|$(folders)"'
lay '' "$two"; rm "$catalog/$one.wexappx"; want 'a record that names itself is corrupt' 'path 1168 staged 1168 open 1168' package 64 "$two"

"$WINESERVER" -k; "$WINESERVER" -w
note "$(grep -c '^PASS' "$run/summary.txt") passed, $(grep -c '^FAIL' "$run/summary.txt") failed"
exit $overall
