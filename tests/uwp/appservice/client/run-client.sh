#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The app-service client end's test (clienttest.c) on a WoW64 Wine build, for the x64 and the x86 test executable:
# a fresh prefix, the test package installed by wexappx, clienttest main as the desktop caller (no broker runs: the
# client end starts system32\appservicebroker.exe), Host activated by its application user model id.
#
#   run-client.sh WINE_BUILD_DIR TEST_DIR RUN_DIR
#
# TEST_DIR holds AppxManifest.xml and x64/clienttest.exe, x86/clienttest.exe (build-clienttest.sh). RUN_DIR must not
# exist. Prints PASS/FAIL lines; overall=0 when everything passed.
set -uo pipefail
build=$(readlink -f "$1")
tests=$(readlink -f "$2")
run=$3
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 600s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
sys32="$WINEPREFIX/drive_c/windows/system32"
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$sys32/wexappx.exe"
cp "$build/programs/appservicebroker/x86_64-windows/appservicebroker.exe" "$sys32/appservicebroker.exe"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

for arch in x64 x86; do
  stage="$run/pkg-$arch"
  mkdir -p "$stage"
  sed "s/@ARCH@/$arch/" "$tests/AppxManifest.xml" > "$stage/AppxManifest.xml"
  cp "$tests/$arch/clienttest.exe" "$stage/clienttest.exe"
  printf 'logo' > "$stage/logo.png"
  printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
  (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/clienttest-$arch.appx")
  w "$run/$arch-install.log" wexappx install --development "Z:$run/clienttest-$arch.appx"; rc=$?
  full=$(tr -d '\r' < "$run/$arch-install.log" | sed -n 's/^Installed //p')
  family=$(tr -d '\r' < "$run/$arch-install.log" | sed -n 's/^Application: \(.*\)!.*$/\1/p' | head -1)
  if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$family" ]; then note "FAIL $arch install (exit $rc)"; overall=1; continue; fi
  # every architecture starts with no broker running: the client end starts it
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  out="$WINEPREFIX/drive_c/clientout-$arch"
  mkdir -p "$out"
  w "$run/$arch-main.log" "$stage/clienttest.exe" main "$family" "C:\\clientout-$arch"; rc=$?
  tr -d '\r' < "$run/$arch-main.log" | sed "s/^/$arch: /" | tee -a "$run/summary.txt" | grep -E '^[a-z0-9]+: (FAIL|ALL PASS|FAILURES)'
  [ "$rc" = 0 ] && grep -q "^$arch: ALL PASS" "$run/summary.txt"; check $? "$arch client end"
  cp -r "$out" "$run/" 2>/dev/null
  # the broker stays up for the session, and Host may still be leaving: end both before the package's files go
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  w "$run/$arch-uninstall.log" wexappx uninstall "$full"; check $? "$arch uninstall"
done
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
