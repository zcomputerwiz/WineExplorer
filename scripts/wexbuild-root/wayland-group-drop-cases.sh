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
#   ADOPTCAP=1 (BINT-6 note) the hard cap of 10 s on a pending adoption, with the 2 s bound re-armed at each expiry by
#           wexcomp's WEX_TEST_ADOPT_REARM=1 (the native never answers, as NOACK): the adoption must end at the cap.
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
#   STALE=1 (D6 follow-up 2, BINT-4) wexcomp's WEX_TEST_STALE_LAYOUT=1 replays the group's last layout (box, extent,
#           scale) once per output scale change, as a Wine that had not processed the change would send it: it must be
#           refused, Wine's own next layout must discard it, and the maximized case must pass. STALE=2 also holds Wine's
#           next request 6 s: the refused layout must be run by its 4 s bound, with no second reply; the held request
#           (it can be a restore's) breaks the scripted case's timed checks by itself, so the case is only reported.
#   FRAMESCALE=N (D6 follow-up 2 review R1) wexcomp's WEX_TEST_FRAME_SCALE=N makes every hosted frame's scale N/120,
#           so it persistently differs from Wine's (a window parked across two outputs): at most one layout may be run
#           by the refusal's bound, the layouts after it must run (no refusal), and the maximized case must pass.
#           FRAMESCALE_LATE=N uses WEX_TEST_FRAME_SCALE_LATE: the scale changes to N/120 after the first completed
#           layout, with no layout from Wine (a window dragged across outputs; review S3): a bound (the scale change's,
#           or S2's if Wine's next layout was refused) must end it within about 5 s, with no drop and the case passing.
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
if [ -n "$ADOPTCAP" ]; then
    # BINT-6 note: every pending adoption ends within 10 s of its beginning however often its 2 s bound is re-armed. As NOACK
    # (the native stops answering, the group is dropped at the maximize), with wexcomp's WEX_TEST_ADOPT_REARM=1 re-arming
    # the bound at every expiry for 13 s, as a Wine that resent its box every 2 s would: only the cap ends the adoption,
    # and it logs its age (10 000 to 10 600 ms), with no re-arm after it.
    for mode in $MODES; do
        o=$OUT/adoptcap-$mode; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_DROP_GROUP=1 WEX_TEST_ADOPT_REARM=1 NATIVE=resnap RESNAP_NOACK=max ${experimental:+WINE_EXPERIMENTAL=$experimental} \
            OUT="$o" CASE=$CASE OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        age=$(sed -n 's/.*adoption pending for \([0-9]*\) ms, the hard cap.*/\1/p' "$o/comp.log" | head -1)
        late=$(grep -c 'test hook: the adoption.s bound is re-armed at 1[0-9][0-9][0-9][0-9] ms' "$o/comp.log")
        if grep -q 'Assertion' "$o/comp.log"; then echo "FAIL adoption cap ($mode): wexcomp asserted"; RC=1
        elif ! grep -q 'test hook: dropping' "$o/comp.log"; then echo "FAIL adoption cap ($mode): the drop hook did not fire"; RC=1
        elif [ -z "$age" ]; then echo "FAIL adoption cap ($mode): no end by the cap (re-armed past it: $late times)"; RC=1
        elif [ "$age" -ge 10000 ] && [ "$age" -le 10600 ] && [ "$late" = 0 ]; then
            echo "PASS adoption cap ($mode): ended at $age ms"
        else echo "FAIL adoption cap ($mode): ended at $age ms, $late re-arms at 10 s or later"; RC=1; fi
    done
    [ "$RC" = 0 ] && echo "PASS a pending adoption ends at the hard cap" || echo "FAIL (logs in $OUT)"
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
if [ -n "$FRAMESCALE_LATE" ]; then
    total_change=0
    for mode in $MODES; do
      for at in ${LATE_AT:-1 2 3 4}; do
        o=$OUT/framescale-late$FRAMESCALE_LATE-$mode-at$at; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_FRAME_SCALE_LATE=$FRAMESCALE_LATE WEX_TEST_FRAME_SCALE_LATE_AT=$at "${native_env[@]}" \
            ${experimental:+WINE_EXPERIMENTAL=$experimental} \
            OUT="$o" CASE=${CASE:-max} OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        c=$o/comp.log
        # seconds from the switch to the first bound that ends the change (the change's own, or S2's)
        # (or a layout that ran first: "a layout followed the frame's scale change")
        took=$(grep -E "test hook: the frame's scale is|no layout followed the frame's scale change|no layout followed the refused|a layout followed the frame's scale change" \
            "$c" 2>/dev/null | awk '{ split($1, t, ":"); s = t[1] * 3600 + t[2] * 60 + t[3] }
                /test hook/ { if (start == "") start = s; next }
                start != "" { printf "%.1f", s - start; exit }')
        change=$(grep -c "no layout followed the frame's scale change" "$c" 2>/dev/null)
        followed=$(grep -c "a layout followed the frame's scale change" "$c" 2>/dev/null)
        bound=$(grep -c 'no layout followed the refused' "$c" 2>/dev/null)
        adopted=$(grep -cE 'adopted again|dropping the group' "$c" 2>/dev/null)
        if grep -q 'Assertion' "$c"; then echo "FAIL frame scale late $FRAMESCALE_LATE ($mode): wexcomp asserted"; RC=1
        elif ! grep -q "test hook: the frame's scale is" "$c"; then echo "FAIL frame scale late ($mode): the hook did not switch"; RC=1
        elif [ -z "$took" ]; then echo "FAIL frame scale late $FRAMESCALE_LATE ($mode): no bound ended the scale change"; RC=1
        elif awk -v t="$took" 'BEGIN { exit !(t > 5.5) }'; then
            echo "FAIL frame scale late $FRAMESCALE_LATE ($mode): the first bound came $took s after the switch"; RC=1
        elif [ "${adopted:-0}" != 0 ]; then echo "FAIL frame scale late $FRAMESCALE_LATE ($mode): $adopted adoption or drop lines"; RC=1
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS frame scale late $FRAMESCALE_LATE ($mode, after layout $at): ended $took s after the switch (change bound $change, S2 $bound, a layout first $followed), the case passes"
        else
            echo "FAIL frame scale late $FRAMESCALE_LATE ($mode, after layout $at):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'; RC=1
        fi
        total_change=$((total_change + ${change:-0}))
      done
    done
    # at least one switch point must have had no layout within 4 s, so the change's own bound is exercised
    if [ "$RC" = 0 ] && [ "$total_change" = 0 ]; then
        echo "FAIL frame scale late: the change's own bound never fired (a layout followed every switch; try other LATE_AT)"; RC=1
    fi
    [ "$RC" = 0 ] && echo "PASS a frame scale change no layout follows ends in its bound ($total_change bound runs)" || echo "FAIL (logs in $OUT)"
    exit $RC
fi
if [ -n "$FRAMESCALE" ]; then
    for mode in $MODES; do
        o=$OUT/framescale$FRAMESCALE-$mode; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_FRAME_SCALE=$FRAMESCALE "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" \
            CASE=${CASE:-max} OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        c=$o/comp.log
        refused=$(grep -c 'refused: the frame was told' "$c" 2>/dev/null)
        bound=$(grep -c 'no layout followed the refused' "$c" 2>/dev/null)
        adopted=$(grep -cE 'adopted again|dropping the group' "$c" 2>/dev/null)
        # refusals after the first bound run (or after the first refusal if none ran): the scales are recorded together
        # again then, so no later layout may be refused
        late=$(grep -E 'refused: the frame was told|no layout followed the refused' "$c" 2>/dev/null \
            | awk '/no layout followed/ { ran = 1; next } ran { n++ } END { print n + 0 }')
        if grep -q 'Assertion' "$c"; then echo "FAIL frame scale $FRAMESCALE ($mode): wexcomp asserted"; RC=1
        elif [ "${bound:-0}" -gt 1 ]; then echo "FAIL frame scale $FRAMESCALE ($mode): the bound ran $bound layouts (at most 1)"; RC=1
        elif [ "${late:-0}" != 0 ]; then echo "FAIL frame scale $FRAMESCALE ($mode): $late layouts refused after the bound ran"; RC=1
        elif [ "${adopted:-0}" != 0 ]; then echo "FAIL frame scale $FRAMESCALE ($mode): $adopted adoption or drop lines"; RC=1
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS frame scale $FRAMESCALE ($mode): $refused refused, the bound ran $bound, none refused after it, the case passes"
        else
            echo "FAIL frame scale $FRAMESCALE ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'; RC=1
        fi
    done
    [ "$RC" = 0 ] && echo "PASS a frame whose scale persistently differs from Wine's costs at most one bound run" || echo "FAIL (logs in $OUT)"
    exit $RC
fi
if [ -n "$STALE" ]; then
    for mode in $MODES; do
        o=$OUT/stale$STALE-$mode; mkdir -p "$o"
        experimental=; [ "$mode" = off ] || experimental=$mode
        env WEX_TEST_STALE_LAYOUT=$STALE "${native_env[@]}" ${experimental:+WINE_EXPERIMENTAL=$experimental} OUT="$o" \
            CASE=${CASE:-max} OUTPUTS=2 NAMES=foot bash "$SELF_DIR/wayland-placement-cases.sh" > "$o/result.txt" 2>&1
        c=$o/comp.log
        replays=$(grep -c 'test hook: replaying the last layout' "$c" 2>/dev/null)
        # every replay must be refused (the hook replays only while the frame's scale differs from the group's); the
        # replays have test serials from 0x7f000000 (2130706432)
        refused_replays=$(grep -cE 'wex: layout 21307[0-9]{5} for scale .* refused' "$c" 2>/dev/null)
        refused_any=$(grep -c 'for scale .* refused: the frame was told' "$c" 2>/dev/null)
        discarded=$(grep -c 'discarded: a new transaction' "$c" 2>/dev/null)
        bound=$(grep -c 'no layout followed the refused layout' "$c" 2>/dev/null)
        noreply=$(grep -c 'run by its bound ends (no second reply)' "$c" 2>/dev/null)
        adopted=$(grep -cE 'adopted again|dropping the group' "$c" 2>/dev/null)
        if grep -q 'Assertion' "$c"; then echo "FAIL stale layout $STALE ($mode): wexcomp asserted"; RC=1
        elif [ "${replays:-0}" = 0 ]; then echo "FAIL stale layout $STALE ($mode): the hook did not replay (no scale change, or an older wexcomp)"; RC=1
        elif [ "${refused_replays:-0}" != "${replays:-0}" ]; then
            echo "FAIL stale layout $STALE ($mode): $replays replays, $refused_replays of them refused"; RC=1
        elif [ "$STALE" = 1 ] && [ "${bound:-0}" != 0 ]; then
            echo "FAIL stale layout 1 ($mode): the bound ran a refused layout $bound time(s); Wine's layout should discard it"; RC=1
        elif [ "$STALE" = 1 ] && [ "${discarded:-0}" = 0 ]; then
            echo "FAIL stale layout 1 ($mode): no refused layout was discarded by a new transaction"; RC=1
        elif [ "$STALE" = 2 ] && { [ "${bound:-0}" = 0 ] || [ "${noreply:-0}" != "${bound:-0}" ]; }; then
            echo "FAIL stale layout 2 ($mode): the bound ran $bound, ended without a reply $noreply"; RC=1
        elif [ "${adopted:-0}" != 0 ]; then echo "FAIL stale layout $STALE ($mode): $adopted adoption or drop lines"; RC=1
        elif [ "$STALE" = 2 ]; then
            # holding Wine's request for 6 s (it can be a restore's) breaks the scripted case's timed checks by itself;
            # STALE=2 checks S2's mechanics, and reports the case only
            if grep -q '^PASS placement case' "$o/result.txt"; then cr="passes"; else cr="fails (expected with a held request)"; fi
            echo "PASS stale layout 2 ($mode): $replays replayed and refused, the bound ran $bound with no second reply; the case $cr"
        elif grep -q '^PASS placement case' "$o/result.txt"; then
            echo "PASS stale layout $STALE ($mode): $replays replayed and refused, $refused_any refusals in all (Wine's own included), $discarded discarded, bound ran $bound, the case passes"
        else
            echo "FAIL stale layout $STALE ($mode):"; grep '^FAIL' "$o/result.txt" | head -4 | sed 's/^/    /'; RC=1
        fi
    done
    [ "$RC" = 0 ] && echo "PASS a layout for a scale the frame has left is refused and bounded" || echo "FAIL (logs in $OUT)"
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
            elif [ "${kept:-0}" = 0 ] && grep 'wex: ' "$o/comp.log" \
                    | grep -A1 'test hook: layout transaction .* times out before its frame answers' \
                    | grep -q 'layout transaction timed out.*frame seen 0'; then
                # the hooked transaction timed out before its frame answered but nothing was kept (one that completed
                # within the hook's 5 ms, or whose frame had answered and only the native was late, has no frame to wait
                # for and passes below)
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
