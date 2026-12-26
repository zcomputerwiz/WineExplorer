#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# What the shell starts for other programs of its user (starttest.c, wexshell's startpipe.c): the app-service broker for
# everybody, the token broker for programs outside containers, applications for elevated programs. x64 and x86, on Xvfb, in a new prefix. No VM.
#
#   W=WINE_BUILD S=WINE_SOURCE run-shell-start.sh RUN_DIR
#
# RUN_DIR is made new. The last line is PASS or FAIL.
[ -n "$W" ] && [ -n "$S" ] && [ -n "$1" ] || { echo "usage: W=WINE_BUILD S=WINE_SOURCE $0 RUN_DIR"; exit 2; }
# a screen of its own, never the one of the shell that starts this
[ -n "$START_X" ] || START_X=1 exec env -u WAYLAND_DISPLAY xvfb-run -a -s '-screen 0 1280x800x24' "$BASH" "$0" "$@"
run=$1
[ ! -e "$run" ] || { echo "refusing to run: $run exists"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$run"; run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$W/server/wineserver" WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
export WINEDEBUG=${WINEDEBUG:--all}
# no session bus: the session starter of the machine this runs on must not help
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR DBUS_SESSION_BUS_ADDRESS
rc=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; rc=1; }
finish() { "$WINESERVER" -k 2>/dev/null; }
trap finish EXIT
w() { local log=$1; shift; timeout --kill-after=10s 300s "$W/wine" "$@" > "$run/$log.log" 2>&1; }

mkdir -p "$run/inc/wine"
cp "$S"/include/wine/{wex_pipe,wex_shell_start,appservice_broker,wex_toast}.h "$run/inc/wine/"
for a in x64 x86; do
  [ $a = x64 ] && cc=x86_64-w64-mingw32-gcc || cc=i686-w64-mingw32-gcc
  mkdir -p "$run/pkg-$a"
  $cc -O1 -Wall -Wno-unused-function -municode -D_WIN32_WINNT=0x0A00 -I "$run/inc" -o "$run/pkg-$a/starttest.exe" "$here/starttest.c" \
      -lruntimeobject -lole32 -luuid -ladvapi32 -lgdi32 > "$run/build-$a.log" 2>&1 || { head -20 "$run/build-$a.log"; echo "FAIL build $a"; exit 1; }
  sed "s/@ARCH@/$a/g" "$here/AppxManifest.xml" > "$run/pkg-$a/AppxManifest.xml"
  printf logo > "$run/pkg-$a/logo.png"
  printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$run/pkg-$a/[Content_Types].xml"
  (cd "$run/pkg-$a" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/starttest-$a.appx")
done

w boot wineboot -i
w reg1 reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
w reg2 reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
w reg3 reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f
"$WINESERVER" -w
for e in wexappx appservicebroker tokenbroker; do cp "$W/programs/$e/x86_64-windows/$e.exe" "$WINEPREFIX/drive_c/windows/system32/"; done
declare -A family
for a in x64 x86; do
  w install-$a wexappx install --development "Z:$run/starttest-$a.appx"
  family[$a]=$(tr -d '\r' < "$run/install-$a.log" | sed -n 's/^Application: \(.*\)!App$/\1/p')
  [ -n "${family[$a]}" ] || { fail "install $a"; cat "$run/install-$a.log"; exit 1; }
done
# a part of the test, for both widths
t()
{
  local a
  for a in x64 x86; do
    w $1-$a "$run/pkg-$a/starttest.exe" $1 "${family[$a]}"
    tr -d '\r' < "$run/$1-$a.log" | sed "s/^/  $a $1: /"
    tr -d '\r' < "$run/$1-$a.log" | grep -q '^ALL PASS$' && pass "$1, $a" || fail "$1, $a"
  done
}

t noshell
t impostor
# a shell that is elevated as a whole, as in Safe Mode
for a in x64 x86; do
  "$WINESERVER" -k; sleep 2
  w elevshell-$a "$run/pkg-$a/starttest.exe" elevshell "${family[$a]}"
  tr -d '\r' < "$run/elevshell-$a.log" | sed "s/^/  $a elevshell: /"
  tr -d '\r' < "$run/elevshell-$a.log" | grep -q '^ALL PASS$' && pass "elevshell, $a" || fail "elevshell, $a"
done
"$WINESERVER" -k; sleep 2

# the brokers of this prefix, never another run's
brokers() { local p; for p in $(pgrep -f appservicebroker.exe); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -qx "WINEPREFIX=$WINEPREFIX" && echo $p; done; }
# a broker as the session starter makes it, before there is a shell: the shell ends it
no_screen() { (env -i HOME="$HOME" USER="$USER" LOGNAME="$LOGNAME" PATH=/usr/bin:/bin WINEPREFIX="$WINEPREFIX" WINESERVER="$WINESERVER" WINEDEBUG=$WINEDEBUG \
  WINEDLLOVERRIDES="$WINEDLLOVERRIDES" WEX_NO_SCREEN=1 timeout 900 "$W/wine" 'C:\windows\system32\appservicebroker.exe' > "$run/$1.log" 2>&1 &); }
one() { w $1 "$run/pkg-x64/starttest.exe" $1 "${family[x64]}"; tr -d '\r' < "$run/$1.log" | sed "s/^/  $1: /"; has_all $1; }
has_all() { tr -d '\r' < "$run/$1.log" | grep -q '^ALL PASS$' && pass "$1" || fail "$1"; }
no_screen broker-before; sleep 3; one before

# the shell with an ordinary token, as on an installed machine
here_c="$WINEPREFIX/drive_c/starttest"
w switch "$run/pkg-x64/starttest.exe" switch "${family[x64]}" & switch=$!
for i in $(seq 100); do [ -e "$here_c/switch-is-on" ] && break; sleep 0.2; done
(WINEDEBUG=${SHELL_DEBUG:-$WINEDEBUG} timeout 900 "$W/wine" explorer.exe /desktop=Default,1280x800 /shell > "$run/shell.log" 2>&1 &)
sleep 15; touch "$here_c/shell-is-up"; wait $switch
tr -d '\r' < "$run/switch.log" | sed "s/^/  switch: /"; has_all switch
one noscreen
# one that starts while the shell is there, with and without a broker of the shell's
no_screen broker-late1; sleep 4; one late
for p in $(brokers); do kill $p; done; sleep 3
no_screen broker-late2; sleep 4; mv "$run/late.log" "$run/late1.log"; one late
t shell
# the application's helper: its window on the screen, and what the broker was given
for a in x64 x86; do
  w helper-$a "$run/pkg-$a/starttest.exe" helper "${family[$a]}" & sleep 1
  for i in $(seq 60); do grep -q '^end' "$WINEPREFIX/drive_c/starttest/helper.txt" 2>/dev/null && break; sleep 0.5; done; sleep 1
  xwininfo -root -tree 2>/dev/null | grep -q 'Start test helper' && pass "the helper's window, $a" || fail "the helper's window, $a"
  import -window root "$run/helper-$a.png" 2>/dev/null
  broker=$(brokers | head -1)
  if [ -n "$broker" ] && tr '\0' '\n' < /proc/$broker/environ | grep -qx "DISPLAY=$DISPLAY" && ! tr '\0' '\n' < /proc/$broker/environ | grep -q '^WEX_NO_SCREEN='; then
    pass "the broker has the shell's screen, $a"; else fail "the broker has the shell's screen, $a"; fi
  wait $!
  tr -d '\r' < "$run/helper-$a.log" | sed "s/^/  $a helper: /"
  tr -d '\r' < "$run/helper-$a.log" | grep -q '^ALL PASS$' && pass "helper, $a" || fail "helper, $a"
  rm -f "$WINEPREFIX/drive_c/starttest/helper.txt"
done
[ $rc = 0 ] && echo "PASS shell start" || echo "FAIL shell start"
exit $rc
