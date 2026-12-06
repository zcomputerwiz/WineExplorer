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
#   SNAP=N  the native is scripts/wayland-resnap-client.c rounding every size down to a multiple of N (a terminal that
#           never fills a maximized box exactly). The client reports a configure storm (20 configures within a second):
#           a native asked again on every commit looped without end before the review fix. Counting extra configures per
#           drop does not work: the drop also brings labwc's own maximize configure and the following layouts, which
#           are legitimate; the counts are printed against an unforced run for reference.
#   NOACK=1 the native (the resnap client) stops answering once maximized and the group is dropped at the first
#           transaction (the maximize): wexcomp must log within its 2 s bound that the native stands alone, and live.
DROPS=${DROPS:-1 2 3 4 5 6 7 8 9 10}
MODES=${MODES:-off waylanddpi}
OUT=${OUT:-/root/gd-out}
CASE=${CASE:-max}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
RC=0
native_env=()
[ -n "$SNAP" ] && native_env=(NATIVE=resnap RESNAP_SNAP=$SNAP)
if [ -n "$NOACK" ]; then
    for mode in $MODES; do
        o=$OUT/noack-$mode; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_DROP_GROUP=1 NATIVE=resnap RESNAP_NOACK=max ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" \
            CASE=$CASE OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        if grep -q 'Assertion' "$o/comp.log"; then echo "FAIL never-acknowledging native ($mode): wexcomp asserted"; RC=1
        elif grep -q 'native did not answer its frame.s client box in 2 s' "$o/comp.log"; then
            echo "PASS never-acknowledging native ($mode): it stands alone after the bound"
        elif ! grep -q 'test hook: dropping' "$o/comp.log"; then echo "FAIL never-acknowledging native ($mode): the hook did not fire"; RC=1
        else echo "FAIL never-acknowledging native ($mode): no bounded end of the adoption"; RC=1; fi
    done
    [ "$RC" = 0 ] && echo "PASS a native that never answers ends in the bound" || echo "FAIL (logs in $OUT)"
    exit $RC
fi
# KNOWN_BUGS BINT-5 (open, batch 1177): under waylanddpi a native that answers its first placement with its own size is
# never hosted, so SNAP runs with waylanddpi are expected failures: labelled XFAIL (not counted), XPASS when they pass.
bint5() { [ -n "$SNAP" ] && [ "$1" != off ]; }
declare -A BASE
if [ -n "$SNAP" ]; then
    for mode in $MODES; do
        o=$OUT/$mode-base; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" CASE=$CASE OUTPUTS=2 NAMES=foot \
            bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        BASE[$mode]=$(grep -c '^configure' "$o/foot.log")
        result=$(grep -q '^PASS placement case' "$o/result.txt" && echo passes || echo FAILS)
        bint5 $mode && [ "$result" = FAILS ] && result="FAILS, XFAIL: expected, KNOWN_BUGS BINT-5"
        bint5 $mode && [ "$result" = passes ] && result="passes, XPASS: BINT-5 may be fixed"
        echo "unforced run ($mode, snap $SNAP): $result, ${BASE[$mode]} configures"
    done
fi
for mode in $MODES; do
    for n in $DROPS; do
        o=$OUT/$mode-$n; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_DROP_GROUP=$n "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" CASE=$CASE \
            OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        hook=$(grep -c 'test hook: dropping the hosted group' "$o/comp.log" 2>/dev/null)
        recovered=$(grep -cE 'adopted again|kept with the native|kept, native' "$o/comp.log" 2>/dev/null)
        configures=$(grep -c '^configure' "$o/foot.log" 2>/dev/null)
        if bint5 $mode && ! grep -q '^PASS placement case' "$o/result.txt"; then
            echo "XFAIL drop at transaction $n ($mode): expected, KNOWN_BUGS BINT-5 (the rounding native is never hosted under $mode; not a BINT-3 regression)"
        elif [ -n "$SNAP" ] && grep -q '^configure storm' "$o/foot.log"; then
            echo "FAIL drop at transaction $n ($mode): a configure storm ($configures configures; unforced ${BASE[$mode]})"
            RC=1
        elif [ "${hook:-0}" = 0 ]; then
            echo "FAIL drop at transaction $n ($mode): the hook did not fire (no such transaction, or a wexcomp without it)"
            RC=1
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS drop at transaction $n ($mode): the case passes ($recovered recovery lines${SNAP:+, $configures configures, unforced ${BASE[$mode]}})$(bint5 $mode && echo ' (XPASS: BINT-5 may be fixed)')"
        else
            echo "FAIL drop at transaction $n ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'
            RC=1
        fi
    done
done
[ "$RC" = 0 ] && echo "PASS the hosted group survives a compositor drop at every step" \
              || echo "FAIL a compositor drop broke the case (logs and screenshots in $OUT)"
exit $RC
