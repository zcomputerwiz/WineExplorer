#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# desk-tests.sh SRC W OUT WHEN [CHANGED] - the tests of the desktop with real windows that scripts/lab/test-map.txt declares (@NAME)
# (wex-harness.sh, step "desk"; docs/TOOLING.md, "The batch harness"). Run as root.
#
# SRC      a copy of the tree with LF line ends: its map, its tests, its themes
# W        the Wine build under test
# OUT      a folder for this run (made new): per test NAME.log and NAME/, and changed.txt
# WHEN     files: the tests of every batch, and those that a rule of the map calls for because of a changed path
#          full:  all of them
# CHANGED  a file with the changed paths, Wine's as "wine:PATH"; without it nobody knows what changed, and "files" runs all but "full"
# COMP     the compositor, for the tests of the Wayland session. WEX_DESK_JOBS: how many run at a time (3)
#
# Each test has a network namespace of its own, and with it X servers that no other test can reach, a new prefix and a time limit of
# four times its seconds in the map, 15 minutes at least. It has passed when it ends with status 0 and its last line begins with PASS.
#   SKIP NAME   it says that a tool is not installed, and which: counted, and named in the last line
#   FAIL NAME   everything else; also a test whose script is not in the tree, whether it would run or not, and a rule that names
#               a test which is not declared
# The last line is "DESK PASS ..." or "DESK FAILED ..."; the exit status is 0 only for the first.
set -u
main() {
[ $# -ge 4 ] || { echo "usage: desk-tests.sh SRC W OUT files|full [CHANGED]"; exit 2; }
local SRC=$1 W=$2 OUT=$3 WHEN=$4 CHANGED=${5:-} MAP=$1/scripts/lab/test-map.txt JOBS=${WEX_DESK_JOBS:-3}
case $WHEN in files|full) ;; *) echo "desk-tests.sh: WHEN is files or full, not '$WHEN'"; exit 2 ;; esac
[ -f "$MAP" ] || { echo "desk-tests.sh: no $MAP"; exit 2; }
[ -z "$CHANGED" ] || [ -f "$CHANGED" ] || { echo "desk-tests.sh: no $CHANGED"; exit 2; }
[[ $JOBS =~ ^[1-9]$ ]] || { echo "desk-tests.sh: WEX_DESK_JOBS is 1 to 9"; exit 2; }
[ ! -e "$OUT" ] || { echo "desk-tests.sh: $OUT exists (it is made new)"; exit 2; }
mkdir -p "$OUT" || exit 2
export LC_ALL=C.UTF-8
local -A test=() called=()
local globs=() lists=() names=() glob list p i c n sec when script vars t0=$SECONDS
FAILED=() SKIPPED=() PASSED=0

while read -r glob list; do
    case $glob in
        ''|'#'*) ;;
        @*) test[${glob#@}]=$list; names+=("${glob#@}") ;;
        *) globs+=("$glob"); lists+=("$list") ;;
    esac
done < "$MAP"
[ ${#names[@]} -gt 0 ] || { echo "DESK FAILED: $MAP declares no test"; exit 1; }

# the map must be whole, whatever runs today
for n in "${names[@]}"; do
    read -r sec when script vars <<< "${test[$n]}"
    [[ $n =~ ^[a-z0-9-]+$ && $sec =~ ^[0-9]+$ && $when =~ ^(batch|files|full)$ && -n $script ]] || { bad "$n" "its line in the map is not NAME SECONDS WHEN SCRIPT"; test[$n]=; continue; }
    [ -f "$SRC/scripts/wexbuild-root/$script" ] || { bad "$n" "scripts/wexbuild-root/$script is not in the tree"; test[$n]=; }
done
while read -r n; do
    [ -n "${test[$n]+declared}" ] || bad "$n" "a rule of the map names it, and it is not declared"
done < <(for list in "${lists[@]}"; do tr , '\n' <<< "$list"; done | sed -n 's/^ *desk:\([^ ]*\) *$/\1/p' | sort -u)

# the tests that the changes call for: as in wex-test.sh the first rule that a path matches decides
if [ -n "$CHANGED" ]; then
    while IFS= read -r p; do
        [ -n "$p" ] || continue
        for i in "${!globs[@]}"; do
            # shellcheck disable=SC2053
            [[ $p == ${globs[i]} ]] || continue
            IFS=, read -ra cs <<< "${lists[i]}"
            for c in "${cs[@]}"; do case $c in desk:*) called[${c#desk:}]=1 ;; esac; done
            break
        done
    done < "$CHANGED"
fi
# the longest first: then the last ones to end are short
local run=()
while read -r sec n; do run+=("$n"); done < <(for n in "${names[@]}"; do
    [ -n "${test[$n]}" ] || continue
    read -r sec when script vars <<< "${test[$n]}"
    [ $WHEN = full ] || [ $when = batch ] || [ -n "${called[$n]:-}" ] || { [ $when = files ] && [ -z "$CHANGED" ]; } || continue
    echo "$sec $n"
done | sort -k1,1rn -k2)
echo "desk: ${#run[@]} of ${#names[@]} tests ($WHEN$([ -n "$CHANGED" ] || echo ', changes not known')), $JOBS at a time: ${run[*]}"

# the Luna style, for the tests that take it: built once from the open sources
if [ ${#run[@]} -gt 0 ]; then
    mkdir -p "$OUT/Luna"
    if python3 "$SRC/scripts/build_msstyles.py" "$SRC/src/resources/themes/luna-open" "$OUT/Luna/Luna.msstyles" > "$OUT/luna.log" 2>&1; then
        export LUNA=$OUT/Luna
    else
        bad luna "the style does not build ($OUT/luna.log): $(tail -1 "$OUT/luna.log" | cut -c1-200)"
    fi
fi

local -A pid=()   # process: test
trap 'kill $(jobs -p) 2>/dev/null; exit 130' INT TERM
for n in "${run[@]}"; do
    while [ ${#pid[@]} -ge "$JOBS" ]; do reap; done
    read -r sec when script vars <<< "${test[$n]}"
    one "$n" "$sec" "$script" "$vars" & pid[$!]=$n
done
while [ ${#pid[@]} -gt 0 ]; do reap; done

local skips=
[ ${#SKIPPED[@]} = 0 ] || skips=", ${#SKIPPED[@]} SKIPPED (${SKIPPED[*]})"
if [ ${#FAILED[@]} = 0 ]; then echo "DESK PASS: $PASSED passed$skips, $(( (SECONDS - t0 + 30) / 60 )) min"; exit 0; fi
echo "DESK FAILED: ${#FAILED[@]} (${FAILED[*]}), $PASSED passed$skips, $(( (SECONDS - t0 + 30) / 60 )) min"
exit 1
}

bad() { FAILED+=("$1"); echo "FAIL $1: $2"; }

# waits for one test and says what came of it
reap() {
    local p rc n log secs last
    wait -n -p p "${!pid[@]}"; rc=$?
    n=${pid[$p]}; unset "pid[$p]"; log=$OUT/$n.log
    secs=$(cat "$OUT/$n.seconds" 2>/dev/null); last=$(tail -n 1 "$log" 2>/dev/null)
    if [ $rc = 0 ] && [[ $last == PASS* ]] && ! grep -aq '^FAIL' "$log"; then
        PASSED=$((PASSED + 1)); echo "PASS $n ($secs s, $(grep -ac '^PASS' "$log") lines of PASS)"
    elif [ $rc = 2 ] && [[ $last =~ ^refusing\ to\ run:\ (not\ installed:.*|.*\ (is|are)\ missing)$ ]]; then
        SKIPPED+=("$n"); echo "SKIP $n: ${BASH_REMATCH[1]}"
    else
        case $rc in 124|137) last="not ended in its time; $last" ;; esac
        bad "$n" "status $rc after $secs s: $(cut -c1-200 <<< "$last")"
        grep -a '^FAIL' "$log" | head -6 | cut -c1-250 | sed 's/^/    /'
    fi
}

# one test, in a process of its own
one() {   # NAME SECONDS SCRIPT VARIABLES
    local n=$1 limit=$(($2 * 4)) script=$3 pfx=$OUT/$1.pfx t=$SECONDS rc
    [ $limit -ge 900 ] || limit=900
    eval "set -- $4"   # the map's own words: NAME="a b" stays one
    # a screen of its own: an X server that chose its number itself (-displayfd) has no lock file, so a compositor beside it takes
    # the same number and removes the socket when it ends
    mkdir -p -m 1777 /tmp/.X11-unix
    unshare -nm --propagation private bash -c 'ip link set lo up && mount -t tmpfs -o mode=1777 tmpfs /tmp/.X11-unix || exit 97; exec "$@"' alone \
        env -u DISPLAY -u WAYLAND_DISPLAY W="$W" OUT="$OUT/$n" WINEPREFIX="$pfx" "$@" \
        timeout -k 30 $limit bash "$SRC/scripts/wexbuild-root/$script" > "$OUT/$n.log" 2>&1 < /dev/null
    rc=$?
    echo $((SECONDS - t)) > "$OUT/$n.seconds"
    # a test removes its prefix itself, unless it was ended
    if [ -d "$pfx" ]; then WINEPREFIX=$pfx timeout 30 "$W/server/wineserver" -k 2>/dev/null; rm -rf "${pfx:?}"; fi
    exit $rc
}
main "$@"
