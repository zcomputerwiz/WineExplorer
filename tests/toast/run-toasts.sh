#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Programs' notifications with the shell on Xvfb (toasttest.c): a desktop program's and a packaged application's balloon tip,
# hidden and timed out, turned off, and what the pipe refuses. No VM.
#
#   W=WINE_BUILD S=WINE_SOURCE run-toasts.sh RUN_DIR
#
# RUN_DIR is made new; it keeps the logs and the pictures (NAME.png). The last line is PASS or FAIL.
[ -n "$W" ] && [ -n "$S" ] && [ -n "$1" ] || { echo "usage: W=WINE_BUILD S=WINE_SOURCE $0 RUN_DIR"; exit 2; }
[ -n "$TOASTS_X" ] || TOASTS_X=1 exec env -u WAYLAND_DISPLAY xvfb-run -a -s '-screen 0 1280x800x24' "$BASH" "$0" "$@"
run=$1
[ ! -e "$run" ] || { echo "refusing to run: $run exists"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$run"; run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$W/server/wineserver" WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
export WINEDEBUG=${WINEDEBUG:--all}
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
rc=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; rc=1; }
for a in x86_64 i386; do
  m=$a; [ $a = i386 ] && m=i686
  "$W/tools/winegcc/winegcc" -b $m-w64-mingw32 --cc-cmd="$m-w64-mingw32-gcc" --wine-objdir "$W" -nodefaultlibs -isystem "$S/include/msvcrt" \
      -I"$S/include" -I"$W/include" -D_UCRT -municode -o "$run/toasttest-$a.exe" "$here/toasttest.c" \
      -lwinecrt0 -lcombase -lole32 -ladvapi32 -luser32 -lucrtbase -lkernel32 -lntdll > "$run/build-$a.log" 2>&1 ||
      { head -20 "$run/build-$a.log"; echo "FAIL build $a"; exit 1; }
done
finish() { "$WINESERVER" -k; }
trap finish EXIT
w() { local log=$1; shift; timeout --kill-after=10s 120s "$W/wine" "$@" > "$run/$log.log" 2>&1; }
t() { w "$1" "$run/toasttest-${arch:-x86_64}.exe" "${@:2}"; tr -d '\r' < "$run/$1.log" | sed "s/^/  $1: /"; }
shot() { import -window root "$run/$1.png"; }
has() { tr -d '\r' < "$run/$1.log" | grep -q -- "$2"; }
w boot wineboot -i
xdpyinfo > /dev/null 2>&1 || { echo 'FAIL no X server'; exit 1; }
w reg1 reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
w reg2 reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
w reg3 reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f
id=WineExplorer.ToastTest
w reg4 reg add "HKCU\\Software\\Classes\\AppUserModelId\\$id" /v DisplayName /t REG_SZ /d 'Windows Security' /f
"$WINESERVER" -w
for e in wexappx appservicebroker; do cp "$W/programs/$e/x86_64-windows/$e.exe" "$WINEPREFIX/drive_c/windows/system32/"; done

# without a shell: nothing fails, and notifications are said to be off
t noshell app $id Title Text &
sleep 6; has noshell 'Setting: 0, 2' && has noshell 'Show: 0' && pass "without a shell" || fail "without a shell"
# somebody else has the name: programs do not talk to it
"$W/wine" "$run/toasttest-x86_64.exe" impostor 12 > "$run/impostor.log" 2>&1 & ipid=$!
sleep 3; t victim app $id Title Text & sleep 1; wait $ipid; sed 's/^/  /' "$run/impostor.log"
has impostor '^PASS' && has victim 'Setting: 0, 2' && pass "an impostor" || fail "an impostor"
"$WINESERVER" -k; sleep 2

(timeout 900 "$W/wine" explorer.exe /desktop=Default,1280x800 /shell > "$run/shell.log" 2>&1 &)
sleep 15; shot 0-shell
for arch in x86_64 i386; do
  t show-$arch app $id "Threat found" "Click here to give us your password." & sleep 4; shot 1-desktop-$arch; wait $!
  has show-$arch 'Setting: 0, 0' && has show-$arch 'Dismissed: TimedOut' && pass "shown, $arch" || fail "shown, $arch"
  t hide-$arch app $id "Hidden" "soon" - 3000
  has hide-$arch 'Dismissed: ApplicationHidden' && pass "hidden, $arch" || fail "hidden, $arch"
  for c in silent malformed picture unregistered connections; do
    t raw-$c-$arch raw $c $id; has raw-$c-$arch '^PASS' && ! has raw-$c-$arch '^FAIL' && pass "$c, $arch" || fail "$c, $arch"
  done
done
arch=x86_64
convert -size 96x64 gradient:red-blue "$run/picture.png"
t picture app $id "With a picture" "Its proportions are kept, and a long text is broken into lines that a balloon tip has room for." "Z:$run/picture.png" & sleep 4; shot 2-picture; wait $!
# the user closes it by a click on it
t closed app $id "Close me" "with a click" & sleep 4; shot 3-close; xdotool mousemove 1200 712 click 1; wait $!
has closed 'Dismissed: UserCanceled' && pass "closed by a click" || fail "closed by a click"

# a packaged application: the name of its manifest, whatever it says itself
stage="$run/pkg"; mkdir "$stage"
sed "s/@ARCH@/x64/" "$here/AppxManifest.xml" > "$stage/AppxManifest.xml"
cp "$run/toasttest-x86_64.exe" "$stage/toasttest.exe"
convert -size 44x44 xc:green "$stage/logo.png"
printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
(cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/toasttest.appx")
w install wexappx install --development "Z:$run/toasttest.appx"; full=$(tr -d '\r' < "$run/install.log" | sed -n 's/^Installed //p')
[ -n "$full" ] || fail "install"
aumid=$(tr -d '\r' < "$run/install.log" | sed -n 's/^Application: \(.*!App\)$/\1/p')
# started as from the Start menu, with the package's token; its output goes to a file
p() { t launch-$1 launch "$aumid" "-o C:\\$1.txt app $2"; cp "$WINEPREFIX/drive_c/$1.txt" "$run/$1.log" 2>/dev/null; sed "s/^/  $1: /" "$run/$1.log"; }
p packaged '- "From a package" "its name is below" ms-appx:///logo.png' & sleep 6; shot 4-packaged; wait $!
has packaged 'Setting: 0, 0' && has packaged 'Dismissed: TimedOut' && pass "packaged" || fail "packaged"
p claims "$id \"From a package\" \"that claims an id\"" & sleep 6; shot 5-claims; wait $!
# the package's application without full trust, in a container
t launch-contained launch "${aumid%!App}!Contained" contained & sleep 6; shot 6-contained; wait $!
find "$WINEPREFIX/drive_c" -name toasttest-contained.txt -exec cp {} "$run/contained.log" \;
[ -f "$run/contained.log" ] && sed 's/^/  contained: /' "$run/contained.log" &&
  has contained 'in a container: 1' && has contained 'Setting: 0, 0' && has contained 'Dismissed: TimedOut' && pass "contained" || fail "contained"

t flood raw flood $id; has flood '^PASS 15' && pass "flood" || fail "flood"
sleep 2
w off reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\PushNotifications' /v ToastEnabled /t REG_DWORD /d 0 /f
t off1 app $id Title Text &
sleep 8; has off1 'Setting: 0, 2' && has off1 'Show: 0' && ! has off1 'Dismissed' && pass "turned off" || fail "turned off"
[ $rc = 0 ] && echo "PASS toasts" || echo "FAIL toasts"
exit $rc
