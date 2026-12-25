#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Which token a packaged program gets from ActivateApplication (acttest.c), on a WoW64 Wine build, x64 and x86: builds
# the test with MinGW, installs its package in a fresh prefix and runs it from an ordinary and from an elevated program.
#
#   run-activation.sh WINE_BUILD_DIR RUN_DIR
#
# RUN_DIR must not exist. Prints PASS/FAIL lines; overall=0 when everything passed.
set -uo pipefail
here=$(dirname "$(readlink -f "$0")")
build=$(readlink -f "$1")
run=$2
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -p -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
w() { local log=$1; shift; timeout --kill-after=10s 300s "$build/wine" "$@" > "$log" 2>&1; }

for arch in x64 x86; do
  if [ $arch = x64 ]; then cc=x86_64-w64-mingw32-gcc; else cc=i686-w64-mingw32-gcc; fi
  mkdir -p "$run/pkg-$arch"
  $cc -O1 -Wall -municode -D_WIN32_WINNT=0x0A00 -o "$run/pkg-$arch/acttest.exe" "$here/acttest.c" -lole32 -luuid -ladvapi32 ||
    { note "FAIL $arch build"; exit 1; }
done
w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/wexappx.exe"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

for arch in x64 x86; do
  stage="$run/pkg-$arch"
  sed "s/@ARCH@/$arch/" "$here/AppxManifest.xml" > "$stage/AppxManifest.xml"
  printf 'logo' > "$stage/logo.png"
  printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
  (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/acttest-$arch.appx")
  w "$run/$arch-install.log" wexappx install --development "Z:$run/acttest-$arch.appx"; rc=$?
  full=$(tr -d '\r' < "$run/$arch-install.log" | sed -n 's/^Installed //p')
  family=$(tr -d '\r' < "$run/$arch-install.log" | sed -n 's/^Application: \(.*\)!.*$/\1/p' | head -1)
  if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$family" ]; then note "FAIL $arch install (exit $rc)"; overall=1; continue; fi
  mkdir -p "$WINEPREFIX/drive_c/act-$arch"
  w "$run/$arch-main.log" "$stage/acttest.exe" main "$family" "C:\\act-$arch"; rc=$?
  tr -d '\r' < "$run/$arch-main.log" | sed "s/^/$arch: /" | tee -a "$run/summary.txt"
  [ "$rc" = 0 ] && grep -q "^$arch: ALL PASS" "$run/summary.txt"; check $? "$arch activation"
  w "$run/$arch-uninstall.log" wexappx uninstall "$full"; check $? "$arch uninstall"
done
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
