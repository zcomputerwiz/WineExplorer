#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# U1 guest: the XAML probe's full screen session on candidate m1238. usage: fs-guest.sh NAME x64|x86   (NAME: tbr<number>)
# needs claude/xamlshim-tb-win-ARCH.zip and claude/xprobe-ARCH.tar (probe.msix, vclibs.appx)
set -- $*
[[ $1 =~ ^tbr[0-9]+$ ]] || { echo "not a run name: $1"; exit 1; }
case "$2" in x64|x86) ;; *) echo "not an architecture: $2"; exit 1;; esac
# the run's nonce: itrun-big-1217.ps1 puts a fresh one here, and check-shim-1217.ps1 requires it in the summary
nonce=none
c=/home/debian/uwp-u1-20261111/claude
C=/home/debian/uwp-u1-20261111/build/candidates/m1238
build=$C/build; run=$C/parity-$1; arch=$2
if [ "$3" = wait ]; then
  for i in $(seq 48); do grep -qE 'done|failed' "$run/phase" 2>/dev/null && break; sleep 1; done
  echo "phase: $(cat "$run/phase")"; grep -q done "$run/phase" || exit 0
  cat "$run/summary"; echo "== log"; cat "$run/probe.txt"; echo "== shim"; grep -E 'title bar|caption|xception' "$run/shim.txt" | grep -v overlay | tail -12
  echo "== errors"; grep -vE 'egl|EGL' "$run/launch.log" | tail -8; exit 0
fi
if [ -z "$TP_DETACHED" ]; then
  [ -e "$run" ] && { echo "$1 exists"; exit 1; }
  mkdir -p "$run"; chmod 0755 "$run"
  TP_DETACHED=1 setsid nohup bash "$0" "$@" > "$run/log" 2>&1 < /dev/null &
  echo started; exit 0
fi
cd "$run"; echo setup > phase
export DISPLAY=:99 WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver" WINEDEBUG=-all
WINEDLLOVERRIDES=mscoree,mshtml= "$build/wine" wineboot -i > boot.log 2>&1; "$build/server/wineserver" -w
"$build/wine" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f > reg.log 2>&1
"$build/server/wineserver" -w
sed "s/'x64'/'$arch'/g" $c/e2e-component.py > e2e.py
python3 e2e.py $c/fw/wex-components.py $c/xamlshim-tb-win-$arch.zip "$WINEPREFIX" "$build/wine" > summary 2>&1
# the shim under test: the whole zip file the guest has, the Uno.UI.dll in it, and every one installed in the prefix
# (check-shim-1217.ps1 compares them with the zip and the build on the host; a run whose guest has another shim does
# not count), and this run's nonce
echo "run nonce $nonce" >> summary
echo "guest zip file $(sha256sum < $c/xamlshim-tb-win-$arch.zip | cut -d' ' -f1)" >> summary
echo "guest zip Uno.UI.dll $(python3 -c 'import hashlib, sys, zipfile; print(hashlib.sha256(zipfile.ZipFile(sys.argv[1]).read("XamlShim/Uno.UI.dll")).hexdigest())' $c/xamlshim-tb-win-$arch.zip 2>&1)" >> summary
find "$WINEPREFIX/drive_c" -iname Uno.UI.dll -exec sha256sum {} + | sed 's/^/guest installed Uno.UI.dll /' >> summary
tar -xf $c/xprobe-$arch.tar
"$build/wine" wexappx install --development "Z:$run/vclibs.appx" > vclibs.log 2>&1; echo "vclibs exit $?" >> summary
"$build/wine" wexappx install --development "Z:$run/probe.msix" > install.log 2>&1; echo "probe exit $?" >> summary
family=$(tr -d '\r' < install.log | sed -n 's/^Application: \(.*\)!App$/\1/p')
[ -n "$family" ] || { tail -5 vclibs.log install.log; cat summary; echo failed > phase; exit 1; }
user=$(echo prefix/drive_c/users/debian); state="$user/AppData/Local/Packages/$family/LocalState"
mkdir -p "$state"; echo 1 > "$state/fullscreen.txt"; mkdir shots
echo run > phase
export WINEDEBUG=err+all,fixme-all XAMLSHIM_TRACE=1
timeout 120 "$build/wine" $c/applaunch.exe "$family!App" > launch.log 2>&1 &
(for i in $(seq 200); do
  l=$(tail -1 "$state/xamlprobe.txt" 2>/dev/null | tr -d '\r' | sed -n 's/^titlebar full \(tooltip\|popup\|pointer\)$/\1/p')
  [ -n "$l" ] && [ ! -e shots/$l.png ] && { sleep 0.8; import -display :99 -window root shots/$l.png; [ $l = pointer ] && $c/warp; }
  sleep 0.3; done) > /dev/null 2>&1 & shooter=$!
for i in $(seq 90); do grep -q 'titlebar exit' "$state/xamlprobe.txt" 2>/dev/null && break; sleep 1; done
sleep 2; kill $shooter
tr -d '\r' < "$state/xamlprobe.txt" > probe.txt
cp "$user/AppData/Local/Temp/xamlshim.txt" shim.txt
WINEDEBUG=-all "$build/server/wineserver" -k
echo done > phase
