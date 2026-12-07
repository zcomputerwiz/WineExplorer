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
#   MINDROP=1 (KNOWN_BUGS BINT-6) wexcomp's WEX_TEST_DROP_MINIMIZED drops the group each time the frame is minimized
#           (CASE=min: minimize and restore, normal and maximized). The adoption that follows withholds the native's
#           geometry, so it must end within its 2 s bound (adopted again, or the native stands alone), not wait for
#           Wine's next request; the group must be adopted again after the restore (Wine sends nothing new for a restore
#           to the same box); and the case must pass.
#   FRAMELATE=1 (D6 follow-up 1, never drop) wexcomp's WEX_TEST_FRAME_LATE=N times the Nth layout transaction out a few
#           milliseconds after its configure, before the frame answers. With the driver's configure_foreign_frame the group
#           is kept at the box and the extent Wine announced (no "adopted again" line, no drop) and the frame is waited
#           for; the case must pass. FRAMESTUCK=1 uses WEX_TEST_FRAME_STUCK=N instead: the wait also ignores the frame, so
#           its 2 s bound must fire and clip, still without an adoption. Points from DROPS.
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
if [ -n "$MINDROP" ]; then
    for mode in $MODES; do
        o=$OUT/mindrop-$mode; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_DROP_MINIMIZED=1 "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" \
            CASE=min OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        # every hook line followed by the adoption's end within 2.5 s (the bound and a little), and by the group adopted
        # again after the restore (CASE=min restores 4 s after the minimize; within 7 s of the drop, before the next
        # step, the maximize, would bring it back on its own)
        ends=$(grep -E 'test hook: dropping the hosted group as the frame is minimized|adopted again|stands alone' \
            "$o/comp.log" | awk '{ split($1, t, ":"); s = t[1] * 3600 + t[2] * 60 + t[3] }
                function close_hook() { if (open == 1) late++; if (open && !back) lost++; open = 0 }
                /test hook/ { close_hook(); open = 1; back = 0; start = s; hooks++; next }
                open == 1 { if (s - start <= 2.5) ended++; else late++; open = 2;
                    if (/adopted again/ && s - start <= 7) back = 1; next }
                open == 2 && /adopted again/ && s - start <= 7 { back = 1 }
                END { close_hook(); printf "%d %d %d %d", hooks, ended, late, lost }')
        read -r hooks ended late lost <<<"$ends"
        if grep -q 'Assertion' "$o/comp.log"; then echo "FAIL drop while minimized ($mode): wexcomp asserted"; RC=1
        elif [ "${hooks:-0}" = 0 ]; then echo "FAIL drop while minimized ($mode): the hook did not fire"; RC=1
        elif [ "${late:-0}" != 0 ]; then echo "FAIL drop while minimized ($mode): $late of $hooks adoptions not ended within 2 s"; RC=1
        elif [ "${lost:-0}" != 0 ]; then echo "FAIL drop while minimized ($mode): the group did not come back after the restore ($lost of $hooks)"; RC=1
        elif ! grep -q '^PASS placement case' "$o/result.txt"; then
            echo "FAIL drop while minimized ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'; RC=1
        else echo "PASS drop while minimized ($mode): $ended of $hooks adoptions ended within 2 s, the group back after each restore, the case passes"; fi
    done
    [ "$RC" = 0 ] && echo "PASS a drop while minimized ends in the bound" || echo "FAIL (logs in $OUT)"
    exit $RC
fi
if [ -n "$FRAMELATE$FRAMESTUCK" ]; then
    hookvar=WEX_TEST_FRAME_LATE; what="frame late"
    [ -n "$FRAMESTUCK" ] && { hookvar=WEX_TEST_FRAME_STUCK; what="frame stuck"; }
    for mode in $MODES; do
        for n in $DROPS; do
            o=$OUT/${hookvar#WEX_TEST_}-$mode-$n; mkdir -p "$o"
            experimental=; [ "$mode" = off ] || experimental=$mode
            env $hookvar=$n "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" CASE=$CASE \
                OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
            hook=$(grep -c 'test hook: layout transaction .* times out before its frame answers' "$o/comp.log" 2>/dev/null)
            kept=$(grep -c 'layout kept before the frame answered' "$o/comp.log" 2>/dev/null)
            adopted=$(grep -cE 'adopted again|dropping the group' "$o/comp.log" 2>/dev/null)
            # FRAMESTUCK: how the hooked transaction's wait ended. "bound" its 2 s bound fired; "superseded" a newer layout
            # ended it first (legitimate); "none" the frame had answered by the timeout, so there was nothing to wait
            # for; anything else ("other") is a wait that ended though the hook made it ignore the frame.
            stuck_end=$(grep -E 'test hook: layout transaction|layout kept before the frame answered|layout transaction timed out|the wait for the frame.s announced extent' \
                "$o/comp.log" 2>/dev/null | awk '
                    function out(v) { print v; done = 1; exit }
                    /test hook: layout transaction/ { hooked = 1; next }
                    hooked == 1 && /layout transaction timed out/ { hooked = 3; next }
                    hooked == 3 && /layout kept before the frame answered/ { hooked = 2; next }
                    hooked == 1 || hooked == 3 { out("none") }
                    hooked == 2 && /extent .* ends: its 2 s bound/ { out("bound") }
                    hooked == 2 && /extent .* ends: a new (layout|transaction)/ { out("superseded") }
                    hooked == 2 && /extent .* ends:/ { out("other") }
                    END { if (done) exit; if (hooked == 1 || hooked == 3) print "none"; else if (hooked == 2) print "open" }')
            bound=0; [ "$stuck_end" = bound ] || [ "$stuck_end" = superseded ] || [ "$stuck_end" = none ] && bound=1
            if grep -q 'Assertion' "$o/comp.log"; then echo "FAIL $what at transaction $n ($mode): wexcomp asserted"; RC=1
            elif [ "${hook:-0}" = 0 ]; then
                echo "FAIL $what at transaction $n ($mode): the hook did not fire (no such transaction, or an older wexcomp)"; RC=1
            elif [ "${kept:-0}" = 0 ]; then
                echo "FAIL $what at transaction $n ($mode): the group was not kept at the announced extent (a driver without configure_foreign_frame?)"; RC=1
            elif [ "${adopted:-0}" != 0 ]; then
                echo "FAIL $what at transaction $n ($mode): $adopted adoption or drop lines (never drop)"; RC=1
            elif [ -n "$FRAMESTUCK" ] && [ "$bound" = 0 ]; then
                echo "FAIL $what at transaction $n ($mode): the hooked wait ended '${stuck_end:-unknown}', not by its 2 s bound"; RC=1
            elif grep -q '^PASS placement case' "$o/result.txt"; then
                echo "PASS $what at transaction $n ($mode): kept $kept time(s), no adoption${FRAMESTUCK:+, the hooked wait ended: $stuck_end}, the case passes"
            else
                echo "FAIL $what at transaction $n ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'; RC=1
            fi
        done
    done
    [ "$RC" = 0 ] && echo "PASS a layout that times out before its frame answers keeps the group" || echo "FAIL (logs in $OUT)"
    exit $RC
fi
# The unforced SNAP run is also the regression for KNOWN_BUGS BINT-5: under waylanddpi a native that answers its first
# placement with a size of its own was never hosted; wexcomp now adopts that first group (comp.log names it).
declare -A BASE
if [ -n "$SNAP" ]; then
    for mode in $MODES; do
        o=$OUT/$mode-base; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" CASE=$CASE OUTPUTS=2 NAMES=foot \
            bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        BASE[$mode]=$(grep -c '^configure' "$o/foot.log")
        first=$(grep -c "not at its frame's first client box" "$o/comp.log" 2>/dev/null)
        if grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS unforced run ($mode, snap $SNAP): ${BASE[$mode]} configures, first group adopted ${first:-0} time(s)"
        else
            echo "FAIL unforced run ($mode, snap $SNAP): ${BASE[$mode]} configures (KNOWN_BUGS BINT-5 if never hosted)"
            grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'
            RC=1
        fi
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
        if [ -n "$SNAP" ] && grep -q '^configure storm' "$o/foot.log"; then
            echo "FAIL drop at transaction $n ($mode): a configure storm ($configures configures; unforced ${BASE[$mode]})"
            RC=1
        elif [ "${hook:-0}" = 0 ]; then
            echo "FAIL drop at transaction $n ($mode): the hook did not fire (no such transaction, or a wexcomp without it)"
            RC=1
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS drop at transaction $n ($mode): the case passes ($recovered recovery lines${SNAP:+, $configures configures, unforced ${BASE[$mode]}})"
        else
            echo "FAIL drop at transaction $n ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'
            RC=1
        fi
    done
done
[ "$RC" = 0 ] && echo "PASS the hosted group survives a compositor drop at every step" \
              || echo "FAIL a compositor drop broke the case (logs and screenshots in $OUT)"
exit $RC
