#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-group-drop-cases.sh (KNOWN_BUGS BINT-3): the hosted group of a native client survives a drop the compositor
# decides, at every step of a case. wexcomp's test hook WEX_TEST_DROP_GROUP=N drops the group at the Nth layout
# transaction, as a transaction's timeout or a size mismatch would; the frame must get its native client back each time
# (before the fix the frame stayed hidden and foot stood alone with its own decorations, B234, or stayed at the other
# scale's place, the 779,456 family). One run of wayland-placement-cases.sh (CASE, default max: maximize and restore
# across scale changes, two outputs, foot only) per drop point, in each WINE_EXPERIMENTAL mode.
#   DROPS   the drop points (default "1 2 3 4 5 6 7 8 9 10"; a clean max run has about 10 transactions)
#   MODES   "off waylanddpi" (default): WINE_EXPERIMENTAL unset, then waylanddpi
# COMP, W, WINEPREFIX, OUT, PROBE, CTL and SETTLE are passed on to wayland-placement-cases.sh. Needs a wexcomp with the
# hook (BINT-3); a run without a "test hook" line in comp.log fails, so an older compositor cannot pass silently.
DROPS=${DROPS:-1 2 3 4 5 6 7 8 9 10}
MODES=${MODES:-off waylanddpi}
OUT=${OUT:-/root/gd-out}
CASE=${CASE:-max}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
RC=0
for mode in $MODES; do
    for n in $DROPS; do
        o=$OUT/$mode-$n; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_DROP_GROUP=$n ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" CASE=$CASE OUTPUTS=2 NAMES=foot \
            bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        hook=$(grep -c 'test hook: dropping the hosted group' "$o/comp.log" 2>/dev/null)
        recovered=$(grep -cE 'adopted again|kept with the native' "$o/comp.log" 2>/dev/null)
        if [ "${hook:-0}" = 0 ]; then
            echo "FAIL drop at transaction $n ($mode): the hook did not fire (no such transaction, or a wexcomp without it)"
            RC=1
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS drop at transaction $n ($mode): the case passes ($recovered recovery lines)"
        else
            echo "FAIL drop at transaction $n ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'
            RC=1
        fi
    done
done
[ "$RC" = 0 ] && echo "PASS the hosted group survives a compositor drop at every step" \
              || echo "FAIL a compositor drop broke the case (logs and screenshots in $OUT)"
exit $RC
