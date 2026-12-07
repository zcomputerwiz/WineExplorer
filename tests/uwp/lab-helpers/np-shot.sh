#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: one Notepad launch on s1171c (prefix of notepad-fast.sh, build 26100), a step sequence, a root screenshot after each
# step. np-drive's NP_SEQ steps (SEQ), the text typed first (TEXT), WINEDEBUG (NP_DEBUG); output in claude/shots/$TAG
# (NN.png per step, zz-end.png, np.log, drv.out). Screenshots with import: xwd folds overlapping windows (B136).
g=/home/debian/uwp-u1-20261111
c=$g/claude
S=$g/build/candidates/${CAND:-s1171c}
b=$S/build
run=$S/wasdk-run
o=$c/shots/${TAG:-s1}
rm -rf $o; mkdir -p $o
exec > $o/run.out 2>&1
family=$(tr -d '\r' < $run/install-Microsoft.WindowsNotepad_11.2609.11.0_x64__8wekyb3d8bbwe.log | sed -n 's/^Application: \(.*\)!App$/\1/p')
export WINEPREFIX=$run/prefix WINESERVER=$b/server/wineserver DISPLAY=:99 WINEDLLOVERRIDES='mscoree,mshtml='
$b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
WINEDEBUG=${NP_DEBUG:-err+all,warn+seh} $b/wine $c/applaunch.exe "$family!App" > $o/np.log 2>&1 &
NP_SEQ="${SEQ:-m 400,300;c 30,57;k esc;k esc;k f10;k esc;r 400,200;k esc}" WINEDEBUG=-all timeout 150 $b/wine $c/np-drive.exe 60 "${TEXT:-hello world}" > $o/drv.out 2>&1 &
dp=$!
seen=0; k=0
for i in $(seq 1 300); do
  n=$(grep -a -c -E '^after ' $o/drv.out 2>/dev/null)
  while [ "${n:-0}" -gt $seen ]; do
    seen=$((seen+1)); k=$((k+1))
    import -display :99 -window root $o/$(printf %02d $k).png
  done
  kill -0 $dp 2>/dev/null || break
  sleep 0.5
done
import -display :99 -window root $o/zz-end.png
$b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
grep -a -c 'RaiseFailFastException (' $o/np.log
echo SHOTDONE
