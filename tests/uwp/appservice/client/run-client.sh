#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The app-service client end's test (clienttest.c) on a WoW64 Wine build, for the x64 and the x86 test executable:
# a fresh prefix, the test package installed by wexappx, clienttest main as the desktop caller (no broker runs: the
# client end starts system32\appservicebroker.exe), Host activated by its application user model id.
#
#   run-client.sh WINE_BUILD_DIR TEST_DIR RUN_DIR [STARTER]
#
# TEST_DIR holds AppxManifest.xml and x64/clienttest.exe, x86/clienttest.exe (build-clienttest.sh). RUN_DIR must not
# exist. STARTER, when given, is a wex-appservice-start built for this Wine (make WINE_LOADER=WINE_BUILD_DIR/wine):
# the starter round runs it on a private session bus (dbus-run-session); the starter refuses root, so that round runs
# as an ordinary user (STARTER_ONLY=1 runs it alone). Prints PASS/FAIL lines; overall=0 when everything passed.
# A screen of its own, never the one of the shell that starts this: all WSL distributions see each other's X servers, and a
# window of this test in the middle of another test's screen makes that one fail.
if [ -z "${WEX_OWN_DISPLAY:-}" ]; then
  exec env -u WAYLAND_DISPLAY WEX_OWN_DISPLAY=1 xvfb-run -a -s '-screen 0 1280x800x24' bash "$0" "$@"
fi
set -uo pipefail
build=$(readlink -f "$1")
tests=$(readlink -f "$2")
run=$3
starter=${4:+$(readlink -f "$4")}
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
if [ -n "$starter" ]; then
  test -x "$starter" && command -v dbus-run-session > /dev/null || { note "FAIL the starter or dbus-run-session"; exit 1; }
  mkdir -p "$run/services"
  printf '[D-BUS Service]\nName=org.wineexplorer.AppServiceStart1\nExec=%s\n' "$starter" \
      > "$run/services/org.wineexplorer.AppServiceStart1.service"
  busconf="$run/session-bus.conf"
  cat > "$busconf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:tmpdir=/tmp</listen>
  <servicedir>$run/services</servicedir>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF
fi

# the session starter: a Low-integrity caller (the client end may not start the broker with its token, as with an
# AppContainer's) and no broker running, first with no session bus (AppUnavailable), then on a private session bus
# that activates the starter (AppNotInstalled from the broker it started)
starter_round() {
  local arch=$1 exe=$2 mode rc
  for mode in absent started; do
    if [ "$mode" = absent ]; then
      (unset DBUS_SESSION_BUS_ADDRESS; w "$run/$arch-starter-$mode.log" "$exe" starter - - "$mode"); rc=$?
    else
      # markers in the bus's (the activation) environment only, not in the caller's: none may reach the broker
      # (a LANG or LC_* with a '/' is a path to locale data for glibc: it does not reach the broker either)
      DBUS_SESSION_BUS_ADDRESS= LD_PRELOAD=/wex-c1-marker.so WINEDLLOVERRIDES=wexc1marker=n \
          LANG=/tmp/wex-c1-locale LC_MESSAGES=/tmp/wex-c1-locale LC_TIME=C.UTF-8 \
          timeout --kill-after=10s 300s dbus-run-session --config-file="$busconf" -- \
          env -u LD_PRELOAD -u LANG -u LC_MESSAGES WINEDLLOVERRIDES="mscoree,mshtml=" \
          "$build/wine" "$exe" starter - - "$mode" > "$run/$arch-starter-$mode.log" 2>&1; rc=$?
    fi
    tr -d '\r' < "$run/$arch-starter-$mode.log" | sed "s/^/$arch starter $mode: /" | tee -a "$run/summary.txt" |
        grep -E ': (FAIL|ALL PASS|FAILURES)'
    [ "$rc" = 0 ] && grep -q "^$arch starter $mode: ALL PASS" "$run/summary.txt"; check $? "$arch starter ($mode)"
    if [ "$mode" = started ]; then
      # C1: the broker the starter ran (it stays BROKER_IDLE_MS) has the whitelisted environment only
      local pids pid envf envok=1
      pids=$(pgrep -u "$(id -u)" -f 'appservicebroker\.exe')
      [ -n "$pids" ] || envok=0
      for pid in $pids; do
        envf="$run/$arch-broker-$pid.environ"
        tr '\0' '\n' < "/proc/$pid/environ" > "$envf" 2>/dev/null || { envok=0; continue; }
        grep -qE '^(LD_[A-Z_]*|WINEDLL[A-Z_]*|WINELOADER|WINESERVER|WINEDEBUG)=' "$envf" && envok=0
        grep -q 'wex-c1-marker\|wexc1marker\|wex-c1-locale' "$envf" && envok=0
        grep -qE '^(LANG|LC_[A-Z_]*)=.*/' "$envf" && envok=0
        grep -qx 'LC_TIME=C.UTF-8' "$envf" || envok=0
        grep -qx 'PATH=/usr/local/bin:/usr/bin:/bin' "$envf" || envok=0
        grep -qx "WINEPREFIX=$WINEPREFIX" "$envf" || envok=0
        note "$arch broker $pid environment: $(cut -d= -f1 "$envf" | sort | tr '\n' ' ')"
      done
      [ "$envok" = 1 ]; check $? "$arch starter: the broker's environment is whitelisted, no locale path (C1)"
    fi
    "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  done
}

# STARTER_ONLY=1: the starter round alone (no package: its caller is the test executable itself)
if [ -n "${STARTER_ONLY:-}" ] && [ -n "$starter" ]; then
  for arch in x64 x86; do starter_round "$arch" "$tests/$arch/clienttest.exe"; done
  "$WINESERVER" -k 2>/dev/null
  note "overall=$overall"
  exit $overall
fi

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
  [ -n "$starter" ] && starter_round "$arch" "$stage/clienttest.exe"
  # a false broker (the test itself under the broker's name; Wine would take its own program of that name) sends a
  # connection that nobody asked for
  dir=system32; [ "$arch" = x86 ] && dir=syswow64
  fake="$WINEPREFIX/drive_c/windows/$dir/appservicebroker.exe"
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  cp "$fake" "$run/broker-$arch.saved" 2>/dev/null; rm -f "$WINEPREFIX/drive_c/false-broker.txt"
  cp "$tests/$arch/clienttest.exe" "$fake"
  (unset DBUS_SESSION_BUS_ADDRESS; export WINEDLLOVERRIDES="$WINEDLLOVERRIDES;appservicebroker.exe=n"; w "$run/$arch-unasked.log" "$tests/$arch/clienttest.exe" unasked 'C:'); rc=$?
  tr -d '\r' < "$run/$arch-unasked.log" | sed "s/^/$arch unasked: /" | tee -a "$run/summary.txt" | grep -E ': (FAIL|ALL PASS|FAILURES)'
  check $rc "$arch a connection nobody asked for"
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  if [ -f "$run/broker-$arch.saved" ]; then cp "$run/broker-$arch.saved" "$fake"; else rm -f "$fake"; fi
  w "$run/$arch-uninstall.log" wexappx uninstall "$full"; check $? "$arch uninstall"
done
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
