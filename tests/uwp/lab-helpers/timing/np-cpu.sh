#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: an untraced np-timing.sh launch with the CPU time of every Notepad thread sampled from /proc alongside (~30 ms
# apart, 10 ms ticks; thread names as Wine sets them: wined3d_cs, DWM_Compositor_..., Notepad.exe for the UI thread).
# Prints the timing line, then per thread its CPU ms per 50 ms bucket from 300 ms before the tab strip to 100 ms after
# the text. A wined3d_cs thread near 50 per bucket is the renderer saturated.
#   usage: np-cpu.sh TAG    (same environment as np-timing.sh; output in shots/TAG-cpu)
dir=$(dirname "$0")
c=${LAB:-/home/debian/uwp-u1-20261111}/claude
o=$c/shots/${1:-cpu1}-cpu
rm -rf $o; mkdir -p $o
(
    end=$(awk -v s=$(cut -d' ' -f1 /proc/uptime) 'BEGIN { print s + 13 }')
    while :; do
        u=$(cut -d' ' -f1 /proc/uptime)
        awk -v u=$u -v e=$end 'BEGIN { exit !(u > e) }' && break
        for p in $(pgrep -f 'Notepad.exe|notepad.exe'); do
            for t in /proc/$p/task/*; do
                read -r st < $t/stat 2>/dev/null || continue
                cm=${st#*(}; cm=${cm%%)*}
                rest=${st##*) }
                set -- $rest
                echo "$u $p ${t##*/} ${cm// /_} $(( ${12} + ${13} ))"
            done
        done 2>/dev/null
        sleep 0.015
    done > $o/cpu.raw
) &
sampler=$!
bash $dir/np-timing.sh ${1:-cpu1} | head -1 > $o/result.txt
cat $o/result.txt
wait $sampler
f=$(sed -n 's/.*(uptime start [0-9.]* frame \([0-9.]*\) text.*/\1/p' $o/result.txt)
t=$(sed -n 's/.* text \([0-9.]*\)) load.*/\1/p' $o/result.txt)
[ -n "$f" ] && [ -n "$t" ] || { echo "no frame/text in this run"; exit 1; }
awk -v f=$f -v t=$t '
    { key = $2 "/" $3 " " $4; v = $5
      if (key in last) { d = v - last[key]
          if (d > 0 && $1 >= f - 0.3 && $1 <= t + 0.1) { x = ($1 - f) * 20; b = (x < 0 ? -int(-x) - 1 : int(x)) * 50; cpu[key, b] += d * 10; any[key] = 1 } }
      last[key] = v }
    END {
      lo = -300; hi = int((t - f) * 20 + 2) * 50
      printf "%-30s", "thread \\ ms from frame"; for (b = lo; b <= hi; b += 50) printf "%5d", b; print ""
      for (k in any) { printf "%-30s", substr(k, 1, 30); tot = 0; for (b = lo; b <= hi; b += 50) { x = cpu[k, b]; tot += x; printf "%5s", x ? x : "." } printf "  = %d\n", tot }
    }' $o/cpu.raw | sort -t= -k2 -rn | head -25
