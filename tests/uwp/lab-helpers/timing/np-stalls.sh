#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: WineD3D command-stream stalls (wined3d_cs_mt_finish: a thread waiting until the CS has executed everything queued)
# in a run traced with NPD=err+all,warn+seh,+d3d_perf,+timestamp,+tid. Lists each stall of 2 ms or more in [FROM, TO]
# with its thread and the line that thread logged before it (an Unmap through the CS is a Map(READ) readback), then the
# totals per thread. FROM/TO are uptimes, e.g. the frame and text of np-timing.sh's line.
#   usage: np-stalls.sh TAG FROM TO
f=${LAB:-/home/debian/uwp-u1-20261111}/claude/shots/$1/np.log
awk -F: -v from=$2 -v to=$3 '
    /cs_mt_finish Waiting/ { w[$2] = $1; ctx[$2] = prev[$2]; next }
    /cs_mt_finish Queue is now empty/ { if ($2 in w && w[$2] >= from && w[$2] <= to) { d = ($1 - w[$2]) * 1000; tot[$2] += d; n[$2]++
            if (d >= 2) printf "%s %s stall %5.1f ms  after: %s\n", w[$2], $2, d, substr(ctx[$2], 1, 110) } delete w[$2]; next }
    { l = $0; sub(/^[^:]*:[^:]*:/, "", l); prev[$2] = l }
    END { for (t in tot) printf "== thread %s: %d stalls, %.0f ms\n", t, n[t], tot[t] }' $f
