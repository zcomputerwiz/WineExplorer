#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-system-properties.sh: every line of System Properties > General is what the system says, none is fixed text (B409).
# As Windows 10, as Windows XP with its service pack, with a registered owner and organization, and with nothing in the
# registry to show; with WineExplorer's own version, at 144 DPI too; each with the 64-bit and the 32-bit sysdm.cpl. Before that
# WexReleaseGet alone with good and broken release files. Xvfb, no shell, no VM; about two minutes.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11sp-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11sp-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb import
mkdir -p "$OUT" "$TOOLS"; rm -f "$OUT/display" "$OUT"/slow-*.txt
for b in x86_64 i686; do
    $b-w64-mingw32-gcc -O2 -o "$TOOLS/system-properties-$b.exe" "$SELF_DIR/../system-properties-probe.c" -lgdi32 -luser32 -ladvapi32 >"$OUT/build.log" 2>&1 ||
        tool_failed system-properties-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
[ -s "$OUT/display" ] || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
RC=0
NT='HKLM\Software\Microsoft\Windows NT\CurrentVersion'
CPU='HKLM\Hardware\Description\System\CentralProcessor\0'
page()      # NAME: the page in both widths, and a picture of the 64-bit one
{
    local b
    for b in x86_64 i686; do
        [ $b = i686 ] || (sleep 5; import -window root "$OUT/$1.png") &
        timeout 90 ./wine "Z:$TOOLS/system-properties-$b.exe" "$1-$b" 4000 2>>"$OUT/probe.err" | tr -d '\r' | tee -a "$OUT/page.txt" >"$OUT/$1-$b.txt"
        cat "$OUT/$1-$b.txt"
        grep -q "^DONE $1-$b 0 wrong" "$OUT/$1-$b.txt" || { RC=1; echo "FAIL $1-$b"; }
    done
}
value()     # NAME KEY VALUE [DATA]: sets it, or takes it away
{
    if [ $# = 4 ]; then lab_step "$1" ./wine reg add "$2" /v "$3" /t REG_SZ /d "$4" /f; else lab_step "$1" ./wine reg delete "$2" /v "$3" /f; fi >/dev/null 2>&1
}
# WexReleaseGet: the file, and what comes of it (error 2: no file, 13: not a release file)
export WEX_RELEASE_FILE="$OUT/release"
P='PACKAGE_VERSION="1.0+wex20261226164800.02a58c38e717-1"'
release()   # WHAT WANT: $OUT/release read in both widths
{
    local b got
    for b in x86_64 i686; do
        got=$(timeout 60 ./wine "Z:$TOOLS/system-properties-$b.exe" --release 2>>"$OUT/probe.err" | tr -d '\r')
        [ "$got" = "$2" ] && echo "PASS release $1 $b: $got" || { RC=1; echo "FAIL release $1 $b: \"$got\", not \"$2\""; }
    done
}
lines() { printf '%s\n' "$@" >"$OUT/release"; }
rm -f "$OUT/release"; release missing "2|"
good=('NAME="WineExplorer"' 'VERSION="1.0"' 'STAGE="Preview"' 'BUILD="1276"' "$P")
lines "${good[@]}"; release good "0|WineExplorer 1.0 Preview (Build 1276)"
printf '%s' "$(cat "$OUT/release")" >"$OUT/release"; release no-last-newline "0|WineExplorer 1.0 Preview (Build 1276)"
lines "# a comment" "" "FUTURE=1" "${good[@]}"; release unknown-lines "0|WineExplorer 1.0 Preview (Build 1276)"
lines 'NAME="WineExplorer"' 'VERSION="1.0"' 'STAGE=""' 'BUILD="1300"' "$P"; release no-stage "0|WineExplorer 1.0 (Build 1300)"
lines "${good[@]:0:3}" "$P"; release no-build "0|WineExplorer 1.0 Preview (02a58c38)"
lines "${good[@]:0:3}" 'BUILD="12x6"' "$P"; release build-no-number "0|WineExplorer 1.0 Preview (02a58c38)"
lines "${good[@]:0:3}" 'BUILD="12345678901234567890"' "$P"; release build-too-long "0|WineExplorer 1.0 Preview (02a58c38)"
lines "${good[@]:0:3}" 'PACKAGE_VERSION="1.0-1"'; release no-commit "0|WineExplorer 1.0 Preview"
lines NAME=WineExplorer VERSION=1.0 STAGE=Preview BUILD=1276; release no-quotes "0|WineExplorer 1.0 Preview (Build 1276)"
lines "${good[@]:0:2}" 'STAGE="Preview' 'BUILD=1276"'; release half-quotes "0|WineExplorer 1.0"
lines 'NAME="WineExplorer' 'VERSION="1.0"'; release name-half-quoted "13|"
lines 'NAME="WineExplorer"' 'VERSION="$(id)"'; release shell-characters "13|"
lines "NAME=\"$(printf '%040d' 0)\"" 'VERSION="1.0"'; release name-too-long "13|"
{ lines "${good[@]}"; head -c 5000 /dev/zero | tr '\0' '#' >>"$OUT/release"; }; release file-too-long "13|"
{ lines "${good[@]}"; printf '\0' >>"$OUT/release"; }; release zero-byte "13|"
: >"$OUT/release"; release empty "13|"
rm -f "$OUT/release"; mkdir "$OUT/release"; release directory "13|"; rmdir "$OUT/release"
mkfifo "$OUT/release"; release pipe "13|"; rm -f "$OUT/release"

page windows10
lines "${good[@]}"
export WANT_RELEASE="WineExplorer 1.0 Preview (Build 1276)"
page release
value owner "$NT" RegisteredOwner 'Ada Example'; value organization "$NT" RegisteredOrganization 'Example Ltd.'
lab_step winxp ./wine winecfg /v winxp64 >/dev/null 2>&1
page windowsxp      # four lines, and Wine's own version is the fifth
grep -q '^PASS windowsxp-x86_64 system 3: "Service Pack' "$OUT/page.txt" || { RC=1; echo "FAIL windowsxp: no line with the service pack"; }
for v in RegisteredOwner RegisteredOrganization ProductId ProductName; do value "no-$v" "$NT" $v; done
value no-speed "$CPU" '~MHz'
unset WANT_RELEASE; rm -f "$OUT/release"
page nothing
lines "${good[@]:0:3}" "$P"
export WANT_RELEASE="WineExplorer 1.0 Preview (02a58c38)"
lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 144 /f >/dev/null 2>&1
./server/wineserver -k; ./server/wineserver -w
page dpi144-commit
lines "${good[@]}"; WANT_RELEASE="WineExplorer 1.0 Preview (Build 1276)"
page dpi144
[ $RC = 0 ] && echo "PASS x11 system-properties" || echo "FAIL x11 system-properties"
exit $RC
