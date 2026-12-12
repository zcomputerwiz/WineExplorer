#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# bint15-watch.sh: the capture side of the BINT-15 instrumentation (docs/KNOWN_BUGS.md). The dcomp test
# (dlls/dcomp/tests/dcomp.c, test_plain_toplevel) writes bint15-hold-<case>.txt into its working directory when a plain
# NOREDIRECTIONBITMAP popup reads not green and WEX_BINT15_CAPTURE is set, then keeps the window up for hold_ms. This
# script runs beside the test and, for each marker that appears, writes into the same directory
#   bint15-<case>-tree.txt   xwininfo -root -tree (the 1x1 holder and the offscreen client window show up here)
#   bint15-<case>.png        import -window of the window found by the title in the marker
#   bint15-<case>-root.png   import -window root
#
#   bint15-watch.sh DIR [SECONDS]    watch DIR (the test's working directory; the batch's dcomp stage) for SECONDS
#                                    (default 1800), or until DIR/bint15-watch.stop exists. DISPLAY must be the test's.
# Needs xwininfo and import (x11-utils, imagemagick); without them it says so once and does nothing.
set -u
dir=${1:?usage: bint15-watch.sh DIR [SECONDS]}
limit=${2:-1800}
for tool in xwininfo import; do
    command -v "$tool" >/dev/null 2>&1 || { echo "bint15-watch: $tool missing, nothing captured" >&2; exit 0; }
done
end=$((SECONDS + limit))
while [ $SECONDS -lt $end ] && [ ! -e "$dir/bint15-watch.stop" ]; do
    for marker in "$dir"/bint15-hold-*.txt; do
        [ -e "$marker" ] || continue
        name=${marker##*/bint15-hold-}
        name=${name%.txt}
        [ -e "$dir/bint15-$name-tree.txt" ] && continue
        title=$(sed -n 's/^title //p' "$marker" | head -1)
        xwininfo -root -tree > "$dir/bint15-$name-tree.txt" 2>&1
        import -window root "$dir/bint15-$name-root.png" 2>/dev/null
        id=$(xwininfo -name "$title" 2>/dev/null | sed -n 's/^xwininfo: Window id: \(0x[0-9a-f]*\).*/\1/p' | head -1)
        if [ -n "$id" ]; then
            import -window "$id" "$dir/bint15-$name.png" 2>/dev/null
            echo "window $id" >> "$dir/bint15-$name-tree.txt"
        else
            echo "no X window titled '$title'" >> "$dir/bint15-$name-tree.txt"
        fi
        echo "bint15-watch: captured $name"
    done
    sleep 0.3
done
