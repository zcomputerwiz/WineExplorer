#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: Notepad startup timing at fine resolution. Launches Notepad (packaged, through applaunch.exe), grabs the root
# window back to back with xwd for 12 s (11-15 ms apart on 8 cores), then finds the first grab with the tab strip drawn
# ("frame") and the first with editor text ("text"). Prints one line:
#   TAG grabs N (M ms apart) frame F ms text T ms gap G ms (uptime start S frame F text T) load L
# Times are from the launch; uptimes match Wine's +timestamp, so a traced run (NPD=...) can be cut at frame/text.
#   usage: np-timing.sh TAG          env: LAB (lab root), CAND (candidate), NPD (WINEDEBUG, default -all),
#                                         DISPLAY (default :99), NP_CPUS (taskset CPU list for the launch, e.g. 0,1),
#                                         WINE_D3D_CONFIG and WINE_DCOMP_CPU_FAST pass through
# A launch whose frame or text is not found prints "miss" in place of the times. The raw grabs (about 4 GB) are
# always deleted; last.png keeps the final screen.
# Timed runs share CPUs with every WSL distro: take /mnt/wsl/wex-timing.lock exclusive on the WSL side around the
# ssh that runs this (flock -o -x), and rerun when the load average printed is over 2.
# The crops assume the Notepad window at the top-left of a 1024x768 or larger screen, light theme, a restored tab with
# text: tab strip 400x45+0+0, editor 600x120+20+130. An empty Xvfb root is black, hence the upper bounds.
g=${LAB:-/home/debian/uwp-u1-20261111}
c=$g/claude
S=$g/build/candidates/${CAND:-s1184}
b=$S/build
run=$S/wasdk-run
o=$c/shots/${1:-sf1}
rm -rf $o; mkdir -p $o
family=$(tr -d '\r' < $run/install-Microsoft.WindowsNotepad_11.2609.11.0_x64__8wekyb3d8bbwe.log | sed -n 's/^Application: \(.*\)!App$/\1/p')
export WINEPREFIX=$run/prefix WINESERVER=$b/server/wineserver DISPLAY=${DISPLAY:-:99} WINEDLLOVERRIDES='mscoree,mshtml='
$b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
load=$(cut -d' ' -f1 /proc/loadavg)
start=$(cut -d' ' -f1 /proc/uptime)
pin=""; [ -n "$NP_CPUS" ] && pin="taskset -c $NP_CPUS"
WINEDEBUG=${NPD:--all} $pin $b/wine $c/applaunch.exe "$family!App" > $o/np.log 2>&1 &
end=$(awk -v s=$start 'BEGIN { print s + 12 }')
while :; do
    u=$(cut -d' ' -f1 /proc/uptime)
    awk -v u=$u -v e=$end 'BEGIN { exit !(u > e) }' && break
    xwd -root -silent -display $DISPLAY > "$o/x-$u.xwd"
done
$b/server/wineserver -k 2>/dev/null; $b/server/wineserver -w 2>/dev/null
n=$(ls $o/x-*.xwd | wc -l)
frame=""; text=""
for f in $(cd $o; ls x-*.xwd | sort -t- -k2 -n); do
    f=$o/$f
    u=$(basename $f .xwd | cut -c3-)
    if [ -z "$frame" ]; then
        tab=$(convert xwd:$f -crop 400x45+0+0 -colorspace gray -threshold 50% -format '%[fx:int((1-mean)*w*h)]' info:)
        [ "$tab" -gt 50 ] && [ "$tab" -lt 9000 ] && frame=$u
    fi
    if [ -n "$frame" ]; then
        t=$(convert xwd:$f -crop 600x120+20+130 -colorspace gray -threshold 50% -format '%[fx:int((1-mean)*w*h)]' info:)
        if [ "$t" -gt 1000 ] && [ "$t" -lt 36000 ]; then text=$u; break; fi
    fi
done
if [ -z "$text" ]; then
    echo "${1:-sf1} grabs $n miss (uptime start $start frame $frame text $text) load $load"
else awk -v s=$start -v f=$frame -v t=$text -v n=$n -v tag=${1:-sf1} -v l=$load 'BEGIN { printf "%s grabs %d (%.0f ms apart) frame %.0f ms text %.0f ms gap %.0f ms (uptime start %s frame %s text %s) load %s\n", tag, n, 12000 / n, (f - s) * 1000, (t - s) * 1000, (t - f) * 1000, s, f, t, l }'
fi
last=$(cd $o; ls x-*.xwd | sort -t- -k2 -n | tail -1)
convert xwd:$o/$last -crop 700x300+0+0 $o/last.png
find $o -maxdepth 1 -name 'x-*.xwd' -type f -delete
