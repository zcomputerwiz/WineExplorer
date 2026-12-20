# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# after a probe run (itrun-big-1217.ps1): stop the run's Wine and remove its prefix (about 1.9 GB); the logs stay
run=/home/debian/uwp-u1-20261111/build/candidates/m1238/parity-$1
case "$1" in tbr[0-9]*) ;; *) echo "not a run name: $1"; exit 1;; esac
[ -d "$run/prefix" ] || exit 0
WINEPREFIX="$run/prefix" /home/debian/uwp-u1-20261111/build/candidates/m1238/build/server/wineserver -k 2>/dev/null
sleep 2
rm -rf -- "$run/prefix"
true
