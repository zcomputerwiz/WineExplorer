#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: fast Notepad launch loop for B230 option 2 on LAB-ONLY s1171c. Install once (wasdk-run.sh), then per launch: restart the
# wineserver, set the reported build, launch Notepad, drive it at once (np-drive waits for the window itself: types "hi", clicks
# File), stop as soon as the click's outcome is in the log (or after 25 s). No screenshots, no reinstall.
#   usage: fast-np.sh SETUP(1|0) "BUILDS" N      e.g. fast-np.sh 1 26100 12
#   26100 is the real build (works with B230's fix, Wine claude/b230-coremessaging-1175); "22631" sets the former interim
#   per-app override (AppDefaults Notepad.exe Version=win11_23h2, registry 19045) for comparison runs only.
g=/home/debian/uwp-u1-20261111
c=$g/claude
S=$g/build/candidates/${CAND:-s1171c}
b=$S/build
run=$S/wasdk-run
L=$c/decide-logs
exec > $c/fast-np.out 2>&1
t0=$(date +%s)
if [ "$1" = 1 ]; then
  CAND=s1171c DISPLAY=:99 bash $c/wasdk-run.sh '' 'err+all' > /dev/null 2>&1
  echo "setup $(( $(date +%s) - t0 )) s: $(grep -a -E 'wexappx|family|launcher exit' $run/summary | tr '\n' ' ' | cut -c1-200)"
fi
family=$(tr -d '\r' < $run/install-Microsoft.WindowsNotepad_11.2609.11.0_x64__8wekyb3d8bbwe.log | sed -n 's/^Application: \(.*\)!App$/\1/p')
[ -n "$family" ] || { echo "no Notepad install in $run"; exit 1; }
export WINEPREFIX=$run/prefix WINESERVER=$b/server/wineserver DISPLAY=:99
# as the old chain: no wine-mono/gecko install prompt (a prefix update would wait on it forever)
export WINEDLLOVERRIDES='mscoree,mshtml='
# the font replacements and theme of the old run chain (ovr13i): Notepad's XAML fonts must resolve, or it fail-fasts after
# DirectWrite's system font collection
t=Tahoma; fc-list | grep -q -i selawik && t=Selawik
[ -n "$NP_NOFONTS" ] || for n in 'Segoe UI' 'Segoe UI Variable' 'Segoe UI Variable Text' 'Segoe UI Variable Display' 'Segoe UI Variable Small'; do
  WINEDEBUG=-all $b/wine reg add 'HKLM\Software\Wine\Fonts\Replacements' /v "$n" /t REG_SZ /d "$t" /f > /dev/null 2>&1
done
[ -n "$NP_NOFONTS" ] || grep -a -o -E '"[A-Za-z ]+=[A-Za-z ]+"' $c/ovr13i-s71c.sh | tr -d '"' | while IFS= read -r pair; do
  WINEDEBUG=-all $b/wine reg add 'HKCU\Software\Wine\Fonts\Replacements' /v "${pair%%=*}" /t REG_SZ /d "${pair#*=}" /f > /dev/null 2>&1 < /dev/null
done
for v in AppsUseLightTheme SystemUsesLightTheme; do
  WINEDEBUG=-all $b/wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize' /v $v /t REG_DWORD /d 1 /f > /dev/null 2>&1
done
echo "fonts mapped to $t, $(WINEDEBUG=-all $b/wine reg query 'HKCU\Software\Wine\Fonts\Replacements' 2>/dev/null | grep -a -c REG_SZ) user replacements"
setver() { # build
  WINEDEBUG=-all $b/wine reg add 'HKCU\Software\Wine\AppDefaults\Notepad.exe' /v Version /t REG_SZ /d win11_23h2 /f > /dev/null 2>&1
  if [ "$1" = 22631 ]; then
    # as the working s1168 prefix: registry 19045, the per-app override reports 22631
    for v in CurrentBuild CurrentBuildNumber; do
      WINEDEBUG=-all $b/wine reg add 'HKLM\Software\Microsoft\Windows NT\CurrentVersion' /v $v /t REG_SZ /d 19045 /f > /dev/null 2>&1
    done
  else
    WINEDEBUG=-all $b/wine reg delete 'HKCU\Software\Wine\AppDefaults\Notepad.exe' /v Version /f > /dev/null 2>&1
    for v in CurrentBuild CurrentBuildNumber; do
      WINEDEBUG=-all $b/wine reg add 'HKLM\Software\Microsoft\Windows NT\CurrentVersion' /v $v /t REG_SZ /d $1 /f > /dev/null 2>&1
    done
  fi
  $b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
}
for build in $2; do
  setver $build
  for k in $(seq 1 $3); do
    n=fn$build-$k; l=$c/$n.log; d=$c/$n.drv; ts=$(date +%s)
    WINEDEBUG='err+all,warn+seh,trace+ui,fixme+ninput,trace+msg' $b/wine $c/applaunch.exe "$family!App" > $l 2>&1 &
    NP_CLICK=30,57 WINEDEBUG=-all timeout 90 $b/wine $c/np-drive.exe 45 hi > $d 2>&1
    for i in $(seq 1 25); do grep -a -q -E 'fixme:ninput|target_create target|RaiseFailFastException \(' $l && break; sleep 1; done
    sleep 2
    echo "$n: $(( $(date +%s) - ts )) s, typed $(grep -a -c 'after typing' $d), clicked $(grep -a -c 'after the click' $d), flyout $(grep -a -c 'target_create target' $l) ninput $(grep -a -c 'fixme:ninput' $l) ff $(grep -a -c 'RaiseFailFastException (' $l) pf $(grep -a -c 'Unhandled page fault' $l) input-timer-ticks $(grep -a -c 'got type 6 msg 113' $l) title: $(grep -a 'after the click' $d | grep -a -o 'title.*' | cut -c1-40)"
    $b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
    gzip -c $l > $L/$n.log.gz; cp $d $L/; rm -f $l $d
  done
done
echo "total $(( $(date +%s) - t0 )) s"
echo FASTDONE
