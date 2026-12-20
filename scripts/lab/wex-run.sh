#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-run.sh MODE - build this worktree in wexbuild and run the system tier suites (docs/TOOLING.md, "wex-run").
#
# Run as root in the wexbuild WSL distribution, from any worktree on D: (its path is taken from this script's place):
#   wsl.exe -d wexbuild -u root -- bash /mnt/d/DeepThought/Projects/<worktree>/scripts/lab/wex-run.sh MODE
#
# MODE, the cheapest that covers the change:
#   labsuite  lab suite only, no builds      (lab scripts, verifier, worker or suite script changed)
#             (the lab suite runs the lab's sections and a smoke set of ordinary ones with the lab build, not the
#             normal suite again; WEX_LAB_FULL=1 runs every section there)
#   normalsuite  normal suite (both its runs) and broker test on the existing build, no sync or build
#   normal1suite, normal2suite  one of the normal suite's two runs (normal1suite with the broker test), no build
#   t1suite   T1 on the existing build, no sync or build
#             (the suite-only modes refuse a build that was not made from this worktree's wine commit and src: a
#             rerun after a fix to a test script; WEX_ANY_BUILD=1 overrides)
#   lab       sync, builds, lab suite        (only code behind the lab build flags changed)
#   normal    sync, build, normal suite (two runs, each under the cap: WEX_NORMAL_PART), broker test
#   full      sync, builds, T1, normal suite, broker test, lab suite (product code changed)
#   labt1     sync, builds, T1, lab suite: the half of "full" that "normal" leaves; with "normal" on a second
#             machine at the same time it is a full run in about half the time (scripts/lab/wex-run-split.sh)
#   build     sync and build only (code the suites do not cover; run that code's own tests after it)
#   clean     remove a suite fixture left behind by a killed run, nothing else
#
# The suites run from a copy of the worktree's scripts, tools, src and installer in /root/wex-snap/<worktree>, so the
# worktree may be edited during a run (bash reads a script as it goes; an edit under a running suite corrupts it).
# Sources go into the build trees by the sync at the start: /root/WE-prefetch (wine clone, src overlay, WoW64 build
# in build/wow64) and, for the lab, /root/owned-r8 (scripts/lab/r8-lab-build.sh).
# Output: one line per stage with its result and minutes; logs in /var/tmp/wex-run/*.log (not /tmp: a tmpfs there is emptied when WSL stops the idle distribution).
#
# Only for wexbuild or a throwaway machine: the suites create and remove /etc/wineexplorer,
# /usr/local/libexec/wineexplorer, /var/lib/wexsys-c2 and the users wexadm, wexstd, wexcar, wexdom, wexdoma, wexgreeter.
set -u
# The whole script is one function, called at the end: bash reads it completely before running, so editing this
# file during a run cannot change the run.
main() {
MODE=${1:?labsuite|normalsuite|normal1suite|normal2suite|t1suite|lab|normal|full|labt1|build|clean}
# Runners only, before anything is created: a run in the owner's shared Debian distribution (the VM test distro,
# with other agents' guests in it) changed its accounts and /var/tmp (2026-11-28). A runner is a WSL distribution
# named wexbuild* or wexgpo*, or one with the marker /etc/wineexplorer-runner (the provisioning scripts create it);
# WEX_RUNNER_OK=1 accepts a throwaway machine.
case "${WSL_DISTRO_NAME:-}" in
wexbuild*|wexgpo*) ;;
*)  if [ ! -e /etc/wineexplorer-runner ] && [ "${WEX_RUNNER_OK:-}" != 1 ]; then
        echo "wex-run.sh: refused: '${WSL_DISTRO_NAME:-not WSL}' is not a runner (wexbuild*, wexgpo*, or a machine" \
             "with /etc/wineexplorer-runner); WEX_RUNNER_OK=1 for a throwaway machine (docs/TOOLING.md, \"wex-run\")" >&2
        exit 2
    fi ;;
esac
D=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
TREE=$(basename "$D")
SNAP=/root/wex-snap/$TREE
P=/root/WE-prefetch
CL=$P/wine
MAIN=$P/build/wow64
LAB=/root/owned-r8/build/wow64
LOGS=/var/tmp/wex-run
mkdir -p "$LOGS"
# One run per distribution (clean included: it removes a live run's fixture). A pid file, not flock: a lock fd would
# be inherited by the servers and daemons the suites start and could outlive the run. A killed run's pid is not alive.
ACTIVE=
if [ -f "$LOGS/run.pid" ] && kill -0 "$(cat "$LOGS/run.pid" 2>/dev/null)" 2>/dev/null; then echo BUSY; exit 3; fi
echo $$ > "$LOGS/run.pid"
trap 'rm -f "$LOGS/run.pid"; [ -z "$ACTIVE" ] || rm -f "$ACTIVE"' EXIT
# a run with WEX_SUITE_ONLY leaves groups of the normal suite out: its summary says so, so that it is never read as a
# full pass (the full suite runs before every merge)
PARTIAL=
[ -z "${WEX_SUITE_ONLY:-}" ] || PARTIAL=" PARTIAL (WEX_SUITE_ONLY=$WEX_SUITE_ONLY, not a merge check)"

clean_fixture()
{
    pkill -f '/var/lib/wexsys-c2/bin/' 2>/dev/null
    pkill -f 'e1s6-lab.py' 2>/dev/null
    pkill -f 'fake-join-engine.py' 2>/dev/null
    sleep 1
    for u in wexadm wexstd wexcar wexdom wexdoma wexgreeter; do pkill -u "$u" 2>/dev/null; done
    sleep 2
    rm -f /etc/dbus-1/system.d/org.wineexplorer.E1S6Lab.conf
    rm -rf /var/lib/wexsys-c2 /etc/wineexplorer /usr/local/libexec/wineexplorer
    for u in wexadm wexstd wexcar wexdom wexdoma; do id "$u" >/dev/null 2>&1 && userdel "$u"; rm -rf "/home/$u"; done
    id wexgreeter >/dev/null 2>&1 && userdel -r wexgreeter 2>/dev/null
    # session 0's account of the suite (its primary group is wexsysc2: it goes first)
    if id wexs0c2 >/dev/null 2>&1; then pkill -9 -u wexs0c2 2>/dev/null; sleep 1; userdel wexs0c2 2>/dev/null; fi
    getent group wexsysc2 >/dev/null && groupdel wexsysc2
    rm -rf /run/user/1007 /run/user/1008 /run/user/1009
    # setup runs enable the account watcher units; the suites refuse a machine where they are active
    systemctl disable --now wex-accounts.path wex-accounts.timer >/dev/null 2>&1
    systemctl reset-failed wex-accounts.service >/dev/null 2>&1
    return 0
}

case $MODE in
    labsuite|normalsuite|normal1suite|normal2suite|t1suite|lab|normal|full|labt1|build) ;;
    clean) clean_fixture; echo "fixture removed"; exit 0 ;;
    *) echo "unknown mode $MODE"; exit 2 ;;
esac
[ -d "$D/scripts" ] && [ -e "$D/wine" ] || { echo "not a worktree: $D"; exit 2; }
if pgrep -f 'test_sysrun_server|test_e1s6|test_broker_e1s18' >/dev/null || pgrep -f "make -C $P|make -C /root/owned-r8" >/dev/null; then
    echo BUSY; exit 3
fi
# All WSL distributions share one kernel. A suite case that changes a kernel setting (fs.leases-enable in
# test_sysrun_server.sh) breaks a suite running in another distribution at the same time (wex-run-split.sh), so it
# is skipped while another run is going: a run says so in /mnt/wsl (shared by the distributions) until it ends. Only
# a run that passed the checks above writes it (and removes it at its end), so a refused one never removes a live
# run's marker.
if [ -d /mnt/wsl ]; then
    ACTIVE=/mnt/wsl/wex-run.${WSL_DISTRO_NAME:-unknown}
    date +%s > "$ACTIVE" 2>/dev/null || ACTIVE=
fi
# The logs of the run before go first: a run that ends before a suite starts (a failed sync or build) must not leave
# that run's results to be read as this one's (batch 1243's first run, 2026-12-17: the harness copied batch 1242's
# logs under the new name). They are kept in prev/ until the next run.
rm -rf "$LOGS/prev"; mkdir -p "$LOGS/prev"
for f in "$LOGS"/*.log "$LOGS"/*.out; do [ ! -f "$f" ] || mv "$f" "$LOGS/prev/"; done

# A git worktree's .git file names a Windows path (D:/...): translate it for WSL.
if [ -f "$D/wine/.git" ]; then
    GD=$(sed -n 's/^gitdir: //p' "$D/wine/.git" | tr -d '\r' | sed 's#^\([A-Za-z]\):#/mnt/\L\1#')
    # a submodule's gitfile holds a path relative to the submodule's folder: make it absolute
    case $GD in /*) ;; *) GD=$(cd "$D/wine/$GD" && pwd) ;; esac
    WGIT=(git --git-dir="$GD" --work-tree="$D/wine")
    [ -f "$GD/commondir" ] && GD=$(cd "$GD/$(tr -d '\r' < "$GD/commondir")" && pwd)
else
    GD=$D/wine
    WGIT=(git -C "$D/wine")
fi
# the same for the superproject when it is a worktree
if [ -f "$D/.git" ]; then
    SGD=$(sed -n 's/^gitdir: //p' "$D/.git" | tr -d '\r' | sed 's#^\([A-Za-z]\):#/mnt/\L\1#')
    case $SGD in /*) ;; *) SGD=$(cd "$D/$SGD" && pwd) ;; esac
    SGIT=(git -C "$D" --git-dir="$SGD" --work-tree="$D")
else
    SGIT=(git -C "$D")
fi

# Wine: the clone checks out the worktree's commit, then takes its changed and new files; src is copied over.
sync_tree()
{
    local head files f m
    head=$("${WGIT[@]}" rev-parse HEAD) || return 1
    echo "wine $head"
    git -C "$CL" fetch -q "$GD" "$head" && git -C "$CL" checkout -q -f "$head" || return 1
    # the stock folders that the src overlay replaces are links into src (checkout -f restores the real folders)
    for m in dlls/desk.cpl dlls/wlanui programs/wmplayer programs/secedit; do
        if [ -d "$CL/$m" ] && [ ! -L "$CL/$m" ]; then
            rm -rf "$P/build/e1s-batch-realdir-backup/$(echo "$m" | tr / -)"
            mkdir -p "$P/build/e1s-batch-realdir-backup"
            mv "$CL/$m" "$P/build/e1s-batch-realdir-backup/$(echo "$m" | tr / -)"
            ln -s "../../src/$m" "$CL/$m"
        fi
    done
    files=$(cd "$D/wine" && { "${WGIT[@]}" diff --name-only; "${WGIT[@]}" ls-files --others --exclude-standard; } | sort -u)
    for f in $files; do
        [ -f "$D/wine/$f" ] || continue
        # copy without keeping the worktree's time stamp: an object built from another tree's newer copy of the
        # file would otherwise look up to date to make (bit us when two worktrees took turns on the runner)
        cmp -s "$D/wine/$f" "$CL/$f" && continue
        mkdir -p "$CL/$(dirname "$f")" && cp "$D/wine/$f" "$CL/$f" || return 1
    done
    echo "changed wine files: $(echo "$files" | grep -c .)"
    ( cd "$D/src" && find . -type f ! -path '*__pycache__*' ! -name '*.pyc' -print0 ) |
        while IFS= read -r -d '' f; do
            cmp -s "$D/src/$f" "$P/src/$f" || { mkdir -p "$(dirname "$P/src/$f")"; cp "$D/src/$f" "$P/src/$f"; }
        done
    # regenerate: assemble the wex modules into the wine tree, autoconf, configure, make_requests, every time. A skip
    # when configure.ac was unchanged (2026-11-23) broke b1123c: Wine commits its generated configure, a checkout of
    # another tree's commit restores the stock one without the wex modules, and make then reran config.status from it
    # (themeui not found)
    ( cd "$P" && python3 scripts/assemble.py --wine-root wine ) && ( cd "$CL" && autoconf -f ) &&
        ( cd "$MAIN" && ./config.status --recheck && ./config.status ) && ( cd "$CL" && perl tools/make_requests )
}

# snapshot of what the suites read; wine stays a link (the suite's guard only greps build files there)
rm -rf "$SNAP"; mkdir -p "$SNAP"
# tests/ too: suite cases build fixtures from it (tests/uwp/signature)
for d in scripts tools src installer tests; do cp -a "$D/$d" "$SNAP/$d"; done
# docs/probe-results too: suite sections compare probe rows with the Windows results kept there (s0_stored_sd,
# s0_owner_rights)
mkdir -p "$SNAP/docs"; cp -a "$D/docs/probe-results" "$SNAP/docs/probe-results"
# The worktree is on a Windows drive, where every file looks executable: the copy gets the modes git records (644 or
# 755), so a script that is not executable in git is not executable here either, as in a checkout on Linux and in the
# package (B221, 2026-12-18: setup-machine-root.sh skipped scripts/personalize-prefix.sh, 644 in git, on every
# machine but this one). Files git does not know keep the copy's mode.
if "${SGIT[@]}" ls-files -s -z -- scripts tools src installer tests > "$SNAP/.modes" 2>/dev/null && [ -s "$SNAP/.modes" ]; then
    ( cd "$SNAP" &&
      tr '\0' '\n' < .modes | sed -n 's/^100644 [0-9a-f]* 0\t//p' | tr '\n' '\0' | xargs -0 -r chmod 644 -- &&
      tr '\0' '\n' < .modes | sed -n 's/^100755 [0-9a-f]* 0\t//p' | tr '\n' '\0' | xargs -0 -r chmod 755 -- ) 2>/dev/null ||
        echo "NOTE: some of git's file modes could not be set in the snapshot"
else
    echo "NOTE: no file modes from git for the snapshot (every file stays executable)"
fi
rm -f "$SNAP/.modes"
# which commit the copy is of, for later steps that read it (wex-harness.sh uses it only when it is the batch's)
"${SGIT[@]}" rev-parse HEAD > "$SNAP/.rev" 2>/dev/null || rm -f "$SNAP/.rev"
[ -z "$("${SGIT[@]}" status --porcelain --untracked-files=no -- scripts tools src installer tests 2>/dev/null)" ] ||
    echo dirty >> "$SNAP/.rev"
ln -s "$D/wine" "$SNAP/wine"
# wexcomp too, as a link: c4_wex_protocol compares its protocol XML and sources with wexhost's and the driver's, and
# skipped in every batch without it
[ ! -d "$D/wexcomp/protocols" ] || ln -s "$D/wexcomp" "$SNAP/wexcomp"
echo "snapshot of $TREE in $SNAP"

T0=$SECONDS; LAST=$SECONDS; RC=0
stage() { echo "$1 $2 ($(( (SECONDS - LAST + 30) / 60 )) min)"; LAST=$SECONDS; [ "$2" = ok ] || RC=1; }
suite()  # build dir, script, log [run of the normal suite: 1 or 2]
{
    local rc t0=$SECONDS cap="${WEX_SUITE_TIMEOUT:-5400}" part="${4:-}"
    clean_fixture
    install -d -m 1777 /var/tmp/wex-r8-x
    # WSLg mounts /tmp/.X11-unix read-only, so Xvfb cannot listen there: a private mount namespace with an owned
    # socket directory bound over it. The cap is 90 minutes (WEX_SUITE_TIMEOUT, seconds) for each run: the full normal
    # suite reached 52 to 55 minutes in batch 1165 and 83 in 1167, so it now runs as two runs (WEX_NORMAL_PART), each
    # with the cap of its own.
    ( cd "$SNAP" && WINE_BUILD_DIR=$1 WEX_NORMAL_PART=$part timeout "$cap" unshare --mount --propagation private sh -c \
        "mount --bind /var/tmp/wex-r8-x /tmp/.X11-unix && exec bash $2" ) > "$3" 2>&1
    rc=$?
    # the margin to the cap, every run, so a suite growing towards it shows before the cap cuts a section off
    local took=$((SECONDS - t0))
    echo "SUITE TIME: $2${part:+ (run $part of 2)} took $((took / 60)) min of the $((cap / 60))-minute cap ($(( (cap - took) * 100 / cap ))% left)$([ $rc = 124 ] && echo ', CUT BY THE CAP')" | tee -a "$3"
    # A failed section can leave a subshell of the suite behind (the same command line, GPO 2026-11-25); the next
    # run then says BUSY. One run per distribution, and a distribution sees only its own processes, so any left is ours.
    if pkill -f "^bash $2" 2>/dev/null; then
        sleep 2
        pkill -9 -f "^bash $2" 2>/dev/null
        echo "(left-over suite processes of $2 ended)" >> "$3"
    fi
    clean_fixture
    return $rc
}
passed() { grep -o '[0-9]* checks passed' "$1" | tail -1; }

# what a build was made from: the wine commit, the superproject's src tree, and whether either had local changes
built_from()
{
    local w s d=
    w=$("${WGIT[@]}" rev-parse HEAD 2>/dev/null) || return 1
    s=$("${SGIT[@]}" rev-parse HEAD:src 2>/dev/null) || return 1
    [ -z "$("${WGIT[@]}" status --porcelain --untracked-files=no 2>/dev/null)" ] || d=" wine-dirty"
    [ -z "$("${SGIT[@]}" status --porcelain --untracked-files=no -- src 2>/dev/null)" ] || d="$d src-dirty"
    echo "wine $w src $s$d"
}
case $MODE in
    labsuite|normalsuite|normal1suite|normal2suite|t1suite)
        want=$(built_from) have=$(cat "$MAIN/.wex-built" 2>/dev/null)
        if [ "$want" != "$have" ] || [[ "$want" == *dirty* ]]; then
            if [ "${WEX_ANY_BUILD:-0}" = 1 ]; then echo "NOTE: WEX_ANY_BUILD=1: the build is from: ${have:-unknown}"
            else echo "the build is not from this worktree: built ${have:-unknown}, here $want (run a building mode)"; exit 2; fi
        fi
        echo "build of $have" ;;
    *)
        rm -f "$MAIN/.wex-built"
        sync_tree > $LOGS/sync.log 2>&1 && stage sync ok || { stage sync FAILED; tail -5 $LOGS/sync.log; exit 1; }
        bash "$SNAP/scripts/lab/wex-make.sh" -C "$MAIN" -j16 > $LOGS/make.log 2>&1 && stage build ok ||
            { stage build FAILED; grep -m5 'error:' $LOGS/make.log; exit 1; }
        built_from > "$MAIN/.wex-built" ;;
esac
if [ "$MODE" = build ]; then
    echo "ALL PASS build $TREE ($(( (SECONDS - T0 + 30) / 60 )) min)"
    exit 0
fi
if [ "$MODE" = full ] || [ "$MODE" = labt1 ] || [ "$MODE" = t1suite ]; then
    # a run cut off before its suite's cleanup (batch 1194: the host restarted) leaves /etc/wineexplorer/sysrun.conf,
    # and T1's development-mode session 0 then refuses to start ("this is the machine's session 0")
    clean_fixture
    ( cd "$SNAP" && BUILD=$MAIN bash scripts/lab/system-tier-t1.sh ) > $LOGS/t1.log 2>&1
    grep -q '^FAILS=0' $LOGS/t1.log && stage t1 ok || stage t1 FAILED
fi
# the normal suite as two runs, each with its own cap and SUITE TIME line (logs normal.log and normal2.log); the run
# fails if either does
case $MODE in normal|full|normalsuite) NORMAL_RUNS="1 2" ;; normal1suite) NORMAL_RUNS=1 ;; normal2suite) NORMAL_RUNS=2 ;;
    *) NORMAL_RUNS= ;; esac
for part in $NORMAL_RUNS; do
    name=normal$([ "$part" = 1 ] || echo "$part"); log=$LOGS/$name.log
    rm -f "$log"
    suite "$MAIN" scripts/test_sysrun_server.sh "$log" "$part" && stage "$name: $(passed "$log")$PARTIAL" ok ||
        { stage "$name" FAILED; grep -m3 '^FAIL' "$log"; grep '^SECTION [^ ]* *FAIL' "$log"; }
done
if [[ " $NORMAL_RUNS " == *" 1 "* ]]; then
    ( cd "$SNAP" && bash scripts/test_broker_e1s18.sh ) > $LOGS/broker.log 2>&1 && stage broker ok ||
        { stage broker FAILED; tail -3 $LOGS/broker.log; }
fi
if [ "$MODE" = lab ] || [ "$MODE" = full ] || [ "$MODE" = labt1 ]; then
    ( cd "$SNAP" && R8_LAB_LOG=$LOGS/lab-build.log bash scripts/lab/r8-lab-build.sh ) > $LOGS/lab-build.out 2>&1 &&
        stage lab-build ok || { stage lab-build FAILED; tail -3 $LOGS/lab-build.out; exit 1; }
fi
if [ "$MODE" = labsuite ] || [ "$MODE" = lab ] || [ "$MODE" = full ] || [ "$MODE" = labt1 ]; then
    suite "$LAB" scripts/test_e1s6_transport.sh $LOGS/lab.log && stage "lab: $(passed $LOGS/lab.log)" ok ||
        { stage lab FAILED; grep -m3 '^FAIL' $LOGS/lab.log; grep '^SECTION [^ ]* *FAIL' $LOGS/lab.log; }
fi
echo "ALL $([ $RC = 0 ] && echo PASS || echo FAILED) $MODE $TREE ($(( (SECONDS - T0 + 30) / 60 )) min)$PARTIAL"
exit $RC
}
main "$@"
exit $?
