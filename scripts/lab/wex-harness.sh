#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-harness.sh REV TAG [BASE] - every check a batch gets before it ships, with one verdict at the end
# (docs/TOOLING.md, "The batch harness").
#
# Run as root in wexbuild, from the batch's worktree (its wine folder checked out at the pinned commit):
#   wsl.exe -d wexbuild -u root -- bash /mnt/d/DeepThought/Projects/<worktree>/scripts/lab/wex-harness.sh REV TAG [BASE]
# REV is the batch head (a full commit id, the worktree's HEAD), TAG names the run (b1244), BASE is the head the batch
# was built on (the last one shipped): with it the harness knows what the batch changed.
#
# Steps, in this order (WEX_HARNESS_STEPS names the ones to run; default all):
#   mode0    wex-batch.sh with desktop composition off, the product default: the full suite and the whole VM chain on
#            both firmwares (WEX_HARNESS_M0_STAGES and WEX_HARNESS_M0_FWS narrow the chain)
#   mode1    desktop composition on. "reduced": the sections and VM stages that draw (WEX_HARNESS_M1_SECTIONS,
#            WEX_HARNESS_M1_STAGES, on UEFI), the suite on the build mode0 made (the image is packaged again: the
#            switch is set at packaging). "full": everything again, as mode0. WEX_HARNESS_MODE1=reduced|full|auto|off;
#            auto (the default) is reduced only when every path the batch changes is on the NONGFX lists below, full
#            otherwise and when there is no BASE. Run it full every few batches as well.
#   static   the static tests (python unittest files that need no build)
#   modules  Wine tests on the batch build, both architectures, against scripts/lab/module-test-baseline.txt: the
#            core set and the tests of the modules the batch changes (WEX_HARNESS_MODTESTS=all for every row; all is
#            also what a batch without BASE, or one that changes a module nearly every test loads (WIDE_WINE) gets).
#            A test whose failure count differs from the baseline runs once more alone; the difference is forgiven
#            as flaky only when the rerun matches, the batch run had a summary, the batch does not change the
#            module, and the test was not flaky in the last two batches (/var/tmp/wex-batch/flaky-history.txt).
#            A changed module with tests but no baseline row fails the batch until it has one.
#            A test that ran fewer than three quarters of the tests it ran in the last batch fails too: a part that
#            skips itself has no failures (/var/tmp/wex-batch/module-counts.txt; WEX_HARNESS_FEWER_OK="MODULE:TEST ..."
#            when fewer are meant).
#   appsvc   the app-service fixtures (broker, client, packaged, wexappx, XAML) and the U1.1 fixture from /root/u11-fx; package updates
#            that are staged or cut off at each step (tests/uwp/staged), with a 64-bit application, and with a 32-bit one too when
#            WEX_HARNESS_MODE1=full or WEX_HARNESS_DESK=all is set by hand
#   bint     the Wayland frame rounding sweep (BINT-7); the shell and programs killed in the X11 session (BINT-57; the
#            Wayland session's case runs in the wexcomp step, which builds the compositor)
#   x11fx    the X11 composer's pixels against the pinned reference /root/x11fx-golden, made by hand from a shipped
#            batch's picture (WEX_X11FX_BLESS=1 replaces it with this run's picture after a deliberate change)
#   wexcomp  wexcomp's own tests at the commit REV pins, then the placement cases (full screen, maximize, full screen from the start) on its compositor
#   desk     the tests of the desktop that scripts/lab/test-map.txt declares (scripts/lab/desk-tests.sh, three at a time): those of
#            every batch, and those that a changed path calls for. All of them when WEX_HARNESS_MODE1=full or WEX_HARNESS_DESK=all is
#            set by hand (not when auto comes to "full", as it does for most batches): do that every few batches. The tests of the
#            Wayland session use the compositor of the step wexcomp (WEX_HARNESS_COMP names another one)
#
# The last line is "HARNESS PASS TAG ..." or "HARNESS FAILED TAG: ..." with every failed check; the exit status is 0
# only for a pass. A run of some steps says PARTIAL. Logs: /var/tmp/wex-batch/TAG*; what a failed or flaky check left
# is copied to /var/tmp/wex-batch/keep-TAG (vm-prune.sh leaves keep-* alone).
set -u
# One function, called at the end: bash reads it completely first, so an edit of this file cannot change a run.
main() {
REV=${1:?usage: wex-harness.sh REV TAG [BASE]}
TAG=${2:?usage: wex-harness.sh REV TAG [BASE]}
BASE=${3:-}
[[ "$REV" =~ ^[0-9a-f]{40}$ ]] || { echo "REV must be a full commit id"; exit 2; }
[[ "$TAG" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "invalid TAG"; exit 2; }
D=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
SNAP=/root/wex-snap/$(basename "$D")
SHARED=/mnt/d/DeepThought/Projects/WineExplorer/.git
L=/var/tmp/wex-batch
H=$L/$TAG-harness
K=$L/keep-$TAG
B=/root/WE-prefetch/build/wow64
ALL_STEPS="mode0 mode1 static modules appsvc bint x11fx wexcomp desk"
STEPS=${WEX_HARNESS_STEPS:-$ALL_STEPS}
for s in $STEPS; do [[ " $ALL_STEPS " == *" $s "* ]] || { echo "unknown step '$s' (steps: $ALL_STEPS)"; exit 2; }; done
if pgrep -f 'run-chain.sh|wex-batch.sh|wex-run.sh|quick-run.sh' > /dev/null; then echo "busy"; exit 3; fi
export CCACHE_DIR=/var/cache/wex-ccache WEX_BATCH_LANES=${WEX_BATCH_LANES:-2}
free=$(df -BG --output=avail /var/tmp | tail -1 | tr -dc 0-9)
[ "$free" -ge 150 ] || { echo "only ${free}G free in /var/tmp: prune first (scripts/lab/vm-prune.sh)"; exit 2; }
mkdir -p "$H"
T0=$SECONDS
FAILED=() NOTES=()
fail() { FAILED+=("$*"); echo "FAIL $*"; }
note() { NOTES+=("$*"); echo "NOTE $*"; }
want() { [[ " $STEPS " == *" $1 "* ]]; }
keep() { mkdir -p "$K"; cp -a "$@" "$K/" 2>/dev/null; }
# A test in a network namespace of its own: all WSL distributions share one, and with it the abstract sockets of their X
# servers, so a program started in another one could open its window on the test's screen (batch 1271,
# x11-two-monitors.sh), and a test whose display number another one uses as well gets no window at all (batch 1272, the
# first module tests: xvfb-run -a looks only at the files of its own distribution). With nothing but the loopback device.
alone() { unshare -n bash -c 'ip link set lo up || exit 97; exec "$@"' alone "$@"; }
# for a test that needs the network: an X display number that no distribution uses
free_display() { local n=$((400 + BASHPID % 500)); while grep -q "X11-unix/X$n\$" /proc/net/unix || [ -e /tmp/.X$n-lock ]; do n=$((n + 1)); done; echo $n; }
keepas() { mkdir -p "$K"; cp -a "$1" "$K/$2" 2>/dev/null; }   # one file under a name of its own

: > "$H/step"
rm -f "$H/stall.txt"
( while :; do echo "$(date +%T) $(cut -d" " -f1-3 /proc/loadavg)"; sleep 60; done ) > "$H/load.log" 2>&1 &
SAMPLER=$!
( export K; export -f keep; exec bash "$D/scripts/lab/harness-watchdog.sh" "$$" "$SAMPLER" "$TAG" "$H" ) &
WATCHDOG=$!
stop_monitors() {
    kill "$WATCHDOG" "$SAMPLER" 2>/dev/null
    wait "$WATCHDOG" 2>/dev/null
    wait "$SAMPLER" 2>/dev/null
}
trap 'stop_monitors' EXIT

# git in a worktree whose .git file names a Windows path (D:/...), as wex-run.sh does
G=(git -c safe.directory='*')
gitdir_of() {
    local g
    if [ -f "$1/.git" ]; then
        g=$(sed -n 's/^gitdir: //p' "$1/.git" | tr -d '\r' | sed 's#^\([A-Za-z]\):#/mnt/\L\1#')
        case $g in /*) ;; *) g=$(cd "$1/$g" 2>/dev/null && pwd) ;; esac
        echo "$g"
    else
        echo "$1/.git"
    fi
}
SGIT=("${G[@]}" --git-dir="$(gitdir_of "$D")" --work-tree="$D")
WGIT=("${G[@]}" --git-dir="$(gitdir_of "$D/wine")" --work-tree="$D/wine")
[ "$("${SGIT[@]}" rev-parse HEAD 2>/dev/null)" = "$REV" ] || { echo "the worktree is not at $REV"; exit 2; }

# what the batch changes, when BASE says where it started
WE_CHANGED= WINE_CHANGED= KNOWN=0
if [ -n "$BASE" ]; then
    bpin=$("${SGIT[@]}" rev-parse "$BASE:wine" 2>/dev/null) pin=$("${SGIT[@]}" rev-parse "$REV:wine" 2>/dev/null)
    if WE_CHANGED=$("${SGIT[@]}" diff --name-only "$BASE" "$REV" 2>/dev/null) && [ -n "$bpin" ] && [ -n "$pin" ] &&
       WINE_CHANGED=$("${WGIT[@]}" diff --name-only "$bpin" "$pin" 2>/dev/null); then
        KNOWN=1
    else
        note "the changes since BASE $BASE could not be read: every check runs in full"
    fi
fi
# Composition on runs reduced only when every changed path is on these lists of paths that cannot change what is drawn
# (review F2, 2026-12-19: a list of graphics paths always misses one; anything not listed here gives the full run).
# The WineExplorer list leaves out the pins: a new Wine commit is judged by its own paths, a new wexcomp pin is full.
NONGFX_WINE='^(server/(registry|token|security|process|thread|object|handle|file|fd|named_pipe|mailslot|completion|change|mapping|session0[a-z0-9_]*|sysrun[a-z0-9_]*)\.[ch]$|programs/(services|reg|regedit|msiexec|sc|net|whoami|runas)/|dlls/(advapi32|sechost|userenv|rsaenh|dssenh|crypt32|cryptxml|wintrust|msi|netapi32|samlib|secur32|lsasrv|authz|wtsapi32|profapi|appservice[a-z0-9_]*|windows\.applicationmodel[a-z0-9_.]*)/|[^/]*\.md$|ANNOUNCE|AUTHORS)'
# (installer/systemd only by unit: the plymouth drop-ins, the failure screen, OOBE, setup and the session units decide
# what comes up on screen and are not listed)
NONGFX_WE='^(docs/|[^/]*\.md$|scripts/test_[^/]*$|scripts/lab/|scripts/(wex-register-profiles|personalize-prefix)\.sh$|tests/uwp/appservice/|tools/wex-accountsd/|installer/systemd/(wex-accounts[a-z0-9_.@-]*|wex-accountsd\.[a-z]+|wex-gpupdate[a-z0-9_.@-]*|wex-domain-[a-z0-9_.@-]*|wex-journal-bridge\.[a-z]+|wex-bootlog\.service|wex-register-profiles\.service|wex-timesync1\.service|wex-ksm\.conf|wexksmtuned\.service|wexprefetchd\.[a-z]+|zram-generator\.conf|[0-9]{2}-wineexplorer-(memory|recovery)\.conf|[0-9]{2}-[a-z]+\.rules)$|installer/polkit/|src/programs/(wexpolicy|wexelevate|wexsys[a-z0-9_]*|wexrootsvc|wexaccounts[a-z0-9_]*)/|src/dlls/(secpol|wexgpstore|wexpreg)/)'
# A Wine change that nearly every test loads: then every row of the baseline runs, not only core and changed modules
WIDE_WINE='^(server/|loader/|nls/|include/|libs/|tools/|configure(\.ac)?$|Make\.rules\.in$|Makefile\.in$|programs/(wineboot|services)/|dlls/(ntdll|win32u|kernelbase|kernel32|combase|ole32|oleaut32|rpcrt4|advapi32|sechost|ucrtbase|msvcrt|user32)/)'
all_match() # regex, list: true when every non-empty line of the list matches
{
    local line
    while IFS= read -r line; do [ -z "$line" ] || [[ "$line" =~ $1 ]] || return 1; done <<<"$2"
    return 0
}

MODE1=${WEX_HARNESS_MODE1:-auto}
if [ "$MODE1" = auto ]; then
    if [ $KNOWN = 0 ]; then MODE1=full
    elif all_match "$NONGFX_WINE" "$WINE_CHANGED" && all_match "$NONGFX_WE" "$(grep -v -x -e wine <<<"$WE_CHANGED")"; then MODE1=reduced
    else MODE1=full; fi
fi
case $MODE1 in reduced|full|off) ;; *) echo "WEX_HARNESS_MODE1: reduced, full, auto or off"; exit 2 ;; esac
M1_SECTIONS=${WEX_HARNESS_M1_SECTIONS:-c4_dwm,c4_dwm_popup,c4_dwm_menu,c4_dwm_restart,c4_wex_protocol,c5,sd}
M1_STAGES=${WEX_HARNESS_M1_STAGES:-wayland classic rundialog popups shellrestart uwpxaml waylandrestart}

echo "REV $REV TAG $TAG BASE ${BASE:-none} (${free}G free); steps: $STEPS; mode1: $MODE1"

# ---- the batch in one mode: wex-batch.sh, then its suite logs under the run's name --------------------------------
batch() # letter, composition, what, [stage...]; the caller's environment chooses the parts
{
    local s=$1 m=$2 what=$3 rc g; shift 3
    echo "== $TAG$s: composition $m, $what $(date +%T)"
    WEX_DWM_COMPOSITION=$m bash "$D/scripts/lab/wex-batch.sh" "$REV" "$TAG$s" "$@" > "$L/$TAG$s.out" 2>&1; rc=$?
    tail -32 "$L/$TAG$s.out" | cut -c1-250
    for g in t1 normal normal2 broker lab; do
        rm -f "$L/$TAG$s-$g.log"
        [ ! -f "/var/tmp/wex-run/$g.log" ] || cp "/var/tmp/wex-run/$g.log" "$L/$TAG$s-$g.log"
    done
    grep -h -E 'section [a-z0-9_]+: FAIL|^FAIL' "$L/$TAG$s"-{normal,normal2,lab,t1}.log 2>/dev/null | head -10 | cut -c1-200
    grep -h -E 'SUITE TIME|^WARN|LEFTOVERS:' "$L/$TAG$s"-{normal,normal2,lab,t1}.log 2>/dev/null | cut -c1-200
    if [ $rc = 0 ] && grep -q '^ALL PASS batch' "$L/$TAG$s.out"; then echo "ok $TAG$s"
    else fail "$TAG$s (composition $m, $what): wex-batch.sh status $rc; $L/$TAG$s.out"; fi
    local left
    left=$(for p in $(pgrep -f 'system32\\|wineserver'); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -c '^WINEPREFIX=/root/st-t1/s0$'; done | grep -c 1)
    [ "$left" = 0 ] || fail "$TAG$s: $left T1 processes left (B160)"
}
if want mode0; then
    echo mode0 > "$H/step"
    WEX_BATCH_FWS=${WEX_HARNESS_M0_FWS:-bios uefi} batch a 0 "full suite and chain" ${WEX_HARNESS_M0_STAGES:-}
fi
if want mode1; then
    echo mode1 > "$H/step"
    case $MODE1 in
        full)    batch b 1 "full suite and chain" ;;
        reduced) WEX_BATCH_FWS=uefi WEX_BATCH_SUITE=normal1suite WEX_SUITE_ONLY=$M1_SECTIONS \
                     batch b 1 "the drawing sections and stages (reduced)" $M1_STAGES
                 note "mode1 ran reduced (sections $M1_SECTIONS; stages $M1_STAGES on UEFI)" ;;
        off)     note "mode1 (composition on) did not run" ;;
    esac
fi
# The later steps test the suite's build. One that failed has no stamp (wex-run.sh), and an earlier run's has another: its
# results would say nothing about REV (b1280h: five hours on a build three days old).
if [[ "$(cat "$B/.wex-built" 2>/dev/null)" != "wine $("${SGIT[@]}" rev-parse "$REV:wine") src $("${SGIT[@]}" rev-parse "$REV:src")" ]]; then
    for s in modules appsvc bint x11fx wexcomp desk; do
        want $s && { fail "the build is not from $REV ($B: $(cat "$B/.wex-built" 2>/dev/null || echo "no finished build")): only the static tests follow"; break; }
    done
    if want static; then STEPS=static; else STEPS=; fi
fi
# The later steps read the copy the suites ran from (git's file modes), but only when wex-run.sh made it from REV (it
# writes .rev there): a run without mode0 could otherwise find an older HEAD's copy of a worktree of the same name
# (review S2). Else a copy of REV from git, with git's modes.
if [ -d "$SNAP/scripts" ] && [ "$(cat "$SNAP/.rev" 2>/dev/null)" = "$REV" ]; then
    R=$SNAP
else
    R=/var/tmp/wex-harness-src-$TAG
    rm -rf "$R"; mkdir -p "$R"
    "${SGIT[@]}" archive "$REV" scripts tools src installer tests docs/probe-results | tar x -C "$R" ||
        { echo "no copy of $REV for the later steps"; exit 2; }
    mkdir -p "$R/wine"   # (the tests' own programs include some of Wine's headers)
    "${G[@]}" --git-dir="$SHARED/modules/wine" archive "$("${SGIT[@]}" rev-parse "$REV:wine")" include | tar x -C "$R/wine" || note "no Wine headers for the later steps"
    note "the later steps read a git archive of $REV (no snapshot of it from wex-run.sh)"
fi

# ---- static tests --------------------------------------------------------------------------------------------------
if want static; then
    echo static > "$H/step"
    echo "== static tests $(date +%T)"
    # a changed protocol needs a new number: two branches that each raised it merge without a conflict, and an old server would
    # then run with new clients, or a user's server with another session 0, unnoticed (batches 1262 to 1264, 2026-12-22)
    if [ $KNOWN = 1 ]; then
        wold=$("${SGIT[@]}" rev-parse "$BASE:wine") wnew=$("${SGIT[@]}" rev-parse "$REV:wine")
        # (a number may stay when the change only adds at the end: protocol-check.py says when, and which way it passed)
        P=$H/protocol; rm -rf "$P"; mkdir -p "$P"
        "${SGIT[@]}" show "$REV:scripts/lab/protocol-check.py" > "$P/check.py" || fail "no scripts/lab/protocol-check.py at $REV"
        for f in server/protocol.def include/wine/server_protocol.h include/wine/wex_session0.h; do
            "${G[@]}" --git-dir="$SHARED/modules/wine" show "$wold:$f" > "$P/old-${f##*/}" || fail "no $f in the Wine of $BASE"
            "${G[@]}" --git-dir="$SHARED/modules/wine" show "$wnew:$f" > "$P/new-${f##*/}" || fail "no $f in the Wine of $REV"
        done
        ( cd "$P" && python3 check.py server old-protocol.def new-protocol.def old-server_protocol.h new-server_protocol.h > server.out ) ||
            fail "server/protocol.def changed and SERVER_PROTOCOL_VERSION did not rise (scripts/lab/protocol-check.py)"
        cat "$P/server.out"; while IFS= read -r n; do note "protocol.def: ${n#NOTE }"; done < <(grep '^NOTE ' "$P/server.out")   # (for the summary)
        ( cd "$P" && python3 check.py link old-wex_session0.h new-wex_session0.h ) ||
            fail "include/wine/wex_session0.h changed and WEX_SESSION0_VERSION did not rise (scripts/lab/protocol-check.py)"
        # the compositor's protocol is one file in three places (scripts/check-wex-protocol-xml.sh wants them checked out)
        wcomp=$("${SGIT[@]}" rev-parse "$REV:wexcomp")
        "${G[@]}" --git-dir="$SHARED/modules/wexcomp" show "$wcomp:protocols/wex-window-v1.xml" | tr -d '\r' > "$P/xml-wexcomp"
        "${SGIT[@]}" show "$REV:src/dlls/wexhost/wex-window-v1.xml" | tr -d '\r' > "$P/xml-wexhost"
        "${G[@]}" --git-dir="$SHARED/modules/wine" show "$wnew:dlls/winewayland.drv/wex-window-v1.xml" | tr -d '\r' > "$P/xml-winewayland"
        [ -s "$P/xml-wexcomp" ] || fail "no protocols/wex-window-v1.xml in the wexcomp of $REV"
        for f in wexhost winewayland; do cmp -s "$P/xml-wexcomp" "$P/xml-$f" || fail "wex-window-v1.xml of $f differs from wexcomp's"; done
    fi
    # the vendors' licence texts as reviewed: a component whose text has gone or changed cannot be installed any more, and no
    # other check installs uwp-frameworks or vcrun2022 (BXAML-88). Reads only; no answer from the network is no failure.
    ( "${G[@]}" --git-dir="$SHARED" archive "$REV" scripts | tar x -C "$H" && timeout 300 python3 "$H/scripts/wex-components.py" --check-terms ) > "$H/terms.log" 2>&1
    case $? in 0) echo "licence texts as reviewed" ;; 1) tail -12 "$H/terms.log"; fail "a component's licence text has gone or changed (wex-components.py --check-terms)" ;;
        *) echo "WARNING: the licence texts could not be checked:"; tail -3 "$H/terms.log" ;; esac
    # As root: what the batch has always run. As wextest: tests that pass without rights (tried 2026-12-18). Not here:
    # test_component_machine_links, test_component_recovery, test_sysrun_conf, test_component_review and
    # test_component_runtime_artifacts need root and have not been checked for what they change on the machine;
    # test_accountsd and test_accountsd_units are not unittest files (scripts/lab/test-map.txt runs them);
    # test_oobe_review_layout fails on master (its probe string is gone from oobe.c); the test_g4_*, test_graphics_*,
    # test_gate_e_* and test_webview2_* files belong to the graphics lab.
    STATIC_ROOT="test_safemode test_font_tables test_runtime_repairs test_component_newer test_component_uwp_frameworks test_oobe_bridge test_oobe_review test_harness_watchdog test_harness_wait_capture test_desk_tests"
    STATIC_USER="test_assembly_registration test_component_machine_wine test_component_powershell test_component_terms test_component_uwp_xaml test_oobe_capture_audit test_regional test_timesync1 test_wexcommon test_wexrootsvc test_kbcheck test_protocol_check test_conflict_markers test_pipefail_check test_package_versions test_secureboot"
    # shell tests, as root (bash FILE): setup's permission pass and rollback, with accounts and folders of its own in /tmp; the files that a
    # power cut must not leave half written
    STATIC_SH="test_b3_machine_root test_machine_root_change test_put_whole"
    # from a copy with git's file modes (the D: worktree shows every file executable), where wextest can read it. The
    # whole tree at REV (about 50 MB, no submodules): the tests read installer/, assets/, src/ and tools/ next to
    # scripts/ (batch 1245 copied scripts/ alone and four of them failed).
    ST=/var/tmp/wex-harness-static-$TAG
    rm -rf "$ST"; mkdir -p "$ST"
    "${SGIT[@]}" archive "$REV" | tar x -C "$ST" || fail "static: no copy of $REV"
    chmod -R a+rX "$ST"
    static() # user or "", test
    {
        local out rc
        if [ -n "$1" ]; then
            out=$(cd "$ST/scripts" && timeout 600 runuser -u "$1" -- env HOME=/tmp/wex-harness-home python3 -B -m unittest -q "$2" 2>&1); rc=$?
        else
            out=$(cd "$ST/scripts" && timeout 600 python3 -B -m unittest -q "$2" 2>&1); rc=$?
        fi
        echo "$2: $(grep -E '^Ran|^OK|^FAILED' <<<"$out" | tr '\n' ' ')"
        [ $rc = 0 ] || { grep -E '^(FAIL|ERROR):' <<<"$out" | head -8; echo "$out" > "$H/static-$2.log"; keep "$H/static-$2.log"; fail "static $2 (status $rc)"; }
    }
    for t in $STATIC_ROOT; do static "" "$t"; done
    for t in $STATIC_USER; do static wextest "$t"; done
    for t in $STATIC_SH; do
        rc=0; out=$(cd "$ST/scripts" && timeout 600 bash "$t.sh" 2>&1) || rc=$?
        echo "$t: $(grep -c '=PASS$\|^PASS: ' <<<"$out") passed, status $rc"
        [ $rc = 0 ] || { grep '^FAIL' <<<"$out" | head -4; echo "$out" > "$H/static-$t.log"; keep "$H/static-$t.log"; fail "static $t (status $rc)"; }
    done
    rm -rf "$ST"
fi

# ---- Wine tests of the batch build against the baseline -------------------------------------------------------------
BL=$D/scripts/lab/module-test-baseline.txt
bl_rows() { grep -v '^[[:space:]]*#' "$BL" | awk 'NF >= 3'; }
MODLIMIT=${WEX_HARNESS_MODTEST_LIMIT:-900}
record_hang() # prefix: the threads of its processes with what they wait for, and backtraces of the test, explorer and the server.
              # A rare hang (B355) leaves nothing else to look at: the time limit ends the test.
{
    local q t
    date; cat /proc/loadavg
    for q in $(grep -l -z -x -a -F "WINEPREFIX=$1" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3); do
        echo "######## $q $(tr '\0' ' ' < "/proc/$q/cmdline" | cut -c1-160)"
        for t in /proc/"$q"/task/*; do echo "  ${t##*/} $(cat "$t/comm") $(sed 's/.*) //; s/ .*//' "$t/stat") $(cat "$t/wchan")"; done
    done
    command -v gdb >/dev/null || { echo "no gdb: no backtraces"; return; }
    for q in $(grep -l -z -x -a -F "WINEPREFIX=$1" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3); do
        # (by the command line: the kernel cuts a name after 15 letters)
        case "$(cat "/proc/$q/comm")" in timeout|xvfb-run|Xvfb|sh|bash|runuser|env) continue ;; esac
        case "$(tr '\0' ' ' < "/proc/$q/cmdline")" in *_test.exe*|*explorer.exe*|*wineserver*) ;; *) continue ;; esac
        echo "######## backtraces of $q $(cat "/proc/$q/comm")"
        awk '$6 ~ /\.(dll|exe|drv|so|sys|cpl)/ && !s[$6]++ { sub(/-.*/, "", $1); print "  module " $1 " " $6 }' "/proc/$q/maps"
        timeout 20 gdb -p "$q" -batch -ex 'set pagination off' -ex 'thread apply all bt 24' 2>/dev/null | grep -v -E '^\[New|^warning'
    done
}
modtest() # module:test, arch, [suffix]: runs it, prints the failure count (-1: no summary line; -2: no failures, but an
          # exit code, 124 when it hung after the summary), its exit code and the number of tests that ran into its .res
{
    local dt=$1 a=$2 sfx=${3:-} d=${1%%:*} t=${1#*:} e dir iv ru flags n c rc w seal disp
    e=$B/dlls/$d/tests/$a-windows/${d}_test.exe
    dir=/var/tmp/wt$TAG-$d-$t-$a$sfx
    rm -rf "$dir"; mkdir -p "$dir"
    [ -f "$e" ] || { echo "noexe" > "$H/mod/$d-$t-$a$sfx.res"; return; }
    flags=$(bl_rows | awk -v k="$dt" '$1 == k { for (i = 4; i <= NF; i++) printf "%s ", $i }')
    iv=WINETEST_INTERACTIVE=0; [[ " $flags" != *" inter "* ]] || iv=WINETEST_INTERACTIVE=1
    # rpcrt4:server flakes (B2): warnings of the rpc channels and thread/process ids go to win.log, which is kept only when
    # the failure count differs from the baseline (no repeat loops; -all everywhere else)
    wd=-all; [ "$dt" != rpcrt4:server ] || wd=err+all,warn+rpc,warn+ncacn_np,+pid,+tid,+timestamp
    # with a copy of the test that is the user's own: some change the permissions of their own file (advapi32:security)
    ru=; if [[ " $flags" == *" user "* ]]; then
        cp "$e" "$dir/"; e=$dir/${d}_test.exe; chown -R wextest: "$dir"; ru="runuser -u wextest -- env HOME=$dir"
    fi
    # a minute before the limit, what it hangs in is written down
    ( trap 'kill $s 2>/dev/null' TERM; sleep $((MODLIMIT - 60)) & s=$!; wait $s && record_hang "$dir/pfx" > "$dir/hang.log" 2>&1 ) >/dev/null 2>&1 &
    w=$!
    seal=alone disp=-a
    case "$dt" in   # these ask servers on the network
    msxml3:httpreq|windows.web.http:http|crypt32:cert|crypt32:chain|ws2_32:protocol|qmgr:job) seal= disp="-n $(free_display)" ;; esac
    # no sound server: the desktop's (WSLg) is a socket file, which a network namespace does not hide. It lets one program
    # record, which then waits for sound that never comes (winmm:mci hung so in batch 1276), and refuses the next one
    ( cd "$dir" && $seal $ru env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR PULSE_SERVER=unix:/nonexistent $iv WINEPREFIX=$dir/pfx WINEDEBUG=$wd \
        timeout $MODLIMIT xvfb-run $disp -s '-screen 0 1280x800x24' "$B/wine" "$e" "$t" > win.log 2> debug.log ); rc=$?
    kill $w 2>/dev/null; wait $w 2>/dev/null
    # apart while it runs, or a line of the debug channels can land inside the summary (rpcrt4:server in batch 1265: passed,
    # and read as "ended without a summary")
    { echo "---- standard error"; cat "$dir/debug.log"; [ ! -s "$dir/hang.log" ] || { echo "---- it hung"; cat "$dir/hang.log"; }; } >> "$dir/win.log"
    # a test that starts itself as a child has a result line for each; the test's own is the one with the most tests, whichever ends last
    n= c=; read -r c n < <(sed -n 's/.*[^0-9]\([0-9][0-9]*\) tests executed.*, \([0-9]*\) failures\{0,1\}).*/\1 \2/p' "$dir/win.log" | sort -n | tail -1)
    [ "$n" != 0 ] || [ "$rc" = 0 ] || n=-2
    echo "${n:--1} $rc ${c:-0}" > "$H/mod/$d-$t-$a$sfx.res"
    find "$dir" -mindepth 1 -maxdepth 1 ! -name win.log -exec rm -rf {} +
}
# How many tests ran, per batch: "TAG MODULE:TEST ARCH COUNT" per line. A count that is refused is not written, or the
# next batch would take it for the usual one.
COUNTS=$L/module-counts.txt
fewer_tests() # module:test, arch, count: true, and says it, when that is under three quarters of the last other batch's
{
    awk -v k="$1 $2" -v t="$TAG" -v n="$3" '$1 != t && $2 " " $3 == k { p = $4; b = $1 }
        END { if (p < 20 || n * 4 >= p * 3) exit 1; print n " tests ran, " p " in " b }' "$COUNTS"
}
if want modules; then
    echo modules > "$H/step"
    echo "== Wine tests on the batch build, both architectures, Xvfb $(date +%T)"
    rm -rf "$H/mod"; mkdir -p "$H/mod"
    # flaky differences of earlier batches: "TAG MODULE:TEST ARCH COUNT BASELINE" per line (vm-prune.sh leaves the file)
    HIST=$L/flaky-history.txt; touch "$HIST" "$COUNTS"
    # and "TAG -" for every run, so "the last two batches" counts batches, not only the ones with a flaky test
    PRIOR_FLAKY=$(awk -v t="$TAG" '$1 != t && !s[$1]++ { print $1 }' "$HIST" | tail -2 | tr '\n' ' ')
    grep -q "^$TAG -\$" "$HIST" || echo "$TAG -" >> "$HIST"
    sel=${WEX_HARNESS_MODTESTS:-auto}
    if [ "$sel" = auto ]; then
        if [ $KNOWN = 0 ] || grep -qE "$WIDE_WINE" <<<"$WINE_CHANGED"; then sel=all; fi
    fi
    # the modules the batch changes, by name (Wine's dlls/X/ and the WineExplorer modules' src/dlls/X/)
    CHANGED_MODS=$( { sed -n 's#^dlls/\([^/]*\)/.*#\1#p' <<<"$WINE_CHANGED"; sed -n 's#^src/dlls/\([^/]*\)/.*#\1#p' <<<"$WE_CHANGED"; } | sort -u)
    changed_mod() { grep -qxF -- "$1" <<<"$CHANGED_MODS"; }
    # review F3: a changed module that has Wine tests but no row would be tested by nothing; it fails until it has one
    # (its row records the count it has now)
    for m in $CHANGED_MODS; do
        [ -d "$D/wine/dlls/$m/tests" ] || [ -d "$D/src/dlls/$m/tests" ] || continue
        bl_rows | awk -v m="$m" 'index($1, m ":") == 1 { f = 1 } END { exit !f }' ||
            fail "dlls/$m changed and has tests, but scripts/lab/module-test-baseline.txt has no row for it: add its tests with their counts"
    done
    PAR=() SER=()
    while read -r dt x64 x86 flags; do
        if [ "$sel" != all ] && [[ " $flags " != *" core "* ]] && ! changed_mod "${dt%%:*}"; then continue; fi
        if [[ " $flags " == *" serial "* ]]; then SER+=("$dt"); else PAR+=("$dt"); fi
    done < <(bl_rows)
    echo "$(( ${#PAR[@]} + ${#SER[@]} )) tests of $(bl_rows | wc -l) ($([ "$sel" = all ] && echo "all rows" || echo "core and changed modules")); ${WEX_HARNESS_JOBS:-4} at once, ${#SER[@]} alone"
    # Count the test jobs down with wait -n: a bare wait would also wait for the load sampler, which never ends
    # (batch 1244 stood still for 14 hours here).
    running=0
    for dt in "${PAR[@]}"; do for a in x86_64 i386; do
        modtest "$dt" $a & running=$((running + 1))
        if [ $running -ge "${WEX_HARNESS_JOBS:-4}" ]; then wait -n; running=$((running - 1)); fi
    done; done
    while [ $running -gt 0 ]; do wait -n; running=$((running - 1)); done
    for dt in "${SER[@]}"; do for a in x86_64 i386; do modtest "$dt" $a; done; done
    known=
    for dt in "${PAR[@]}" "${SER[@]}"; do
        d=${dt%%:*} t=${dt#*:}
        read -r _ w64 w32 _ < <(bl_rows | awk -v k="$dt" '$1 == k')
        for a in x86_64 i386; do
            w=$w64; [ $a = x86_64 ] || w=$w32
            c=0 run=; read -r n rc c < "$H/mod/$d-$t-$a.res" 2>/dev/null || n=missing
            if [ "$n" = noexe ]; then fail "$dt $a: no test program in the build"; continue; fi
            if [ "$n" != "$w" ]; then
                modtest "$dt" $a .rerun
                read -r n2 rc2 c < "$H/mod/$d-$t-$a.rerun.res"; run=.rerun
                keepas "/var/tmp/wt$TAG-$d-$t-$a/win.log" "$d-$t-$a.first.log"
                keepas "/var/tmp/wt$TAG-$d-$t-$a.rerun/win.log" "$d-$t-$a.rerun.log"
                if [ "$dt" = rpcrt4:server ]; then   # the trace log is big: compressed, and its size said once
                    echo "$dt $a: kept trace log $(stat -c %s "$K/$d-$t-$a.first.log" 2>/dev/null) bytes (first run), $(stat -c %s "$K/$d-$t-$a.rerun.log" 2>/dev/null) bytes (rerun); both are gzipped (.gz) once this step ends"
                fi
                # review F1: a lone rerun forgives a difference only when none of these hold
                why=
                if [ "$n2" != "$w" ]; then why="$n2 failures alone too"
                elif [ "$n" = -1 ]; then why="the batch run ended without a summary (a crash or a timeout)"
                elif [ "$n" = -2 ]; then why="the batch run had no failures but ended with exit code $rc"
                elif changed_mod "$d"; then why="the batch changes $d"
                elif awk -v k="$dt $a" -v p="$PRIOR_FLAKY" 'BEGIN { split(p, t, " ") } { for (i in t) if ($1 == t[i] && $2 " " $3 == k) f = 1 } END { exit !f }' "$HIST" 2>/dev/null; then
                    why="it was flaky in one of the last two batches as well"
                fi
                if [ -z "$why" ]; then
                    echo "$TAG $dt $a $n $w" >> "$HIST"
                    note "$dt $a: $n failures in the batch run, the baseline's $w alone (flaky; recorded in $HIST; logs in $K)"
                    grep -a -E 'Test failed|succeeded inside todo' "$K/$d-$t-$a.first.log" | head -3 | cut -c1-200
                else
                    fail "$dt $a: $n failures (alone: $n2), baseline $w; not forgiven: $why; $K/$d-$t-$a.first.log"
                    grep -a -E 'Test failed|succeeded inside todo' "$K/$d-$t-$a.first.log" | head -5 | cut -c1-200
                fi
                [ "$dt" != rpcrt4:server ] || gzip -9f "$K/$d-$t-$a.first.log" "$K/$d-$t-$a.rerun.log" 2>/dev/null
            elif [ "$w" != 0 ]; then known="$known $dt/$a=$w"
            fi
            if [[ " ${WEX_HARNESS_FEWER_OK:-} " != *" $dt "* ]] && less=$(fewer_tests "$dt" $a "${c:-0}"); then
                keepas "/var/tmp/wt$TAG-$d-$t-$a$run/win.log" "$d-$t-$a.fewer.log"
                fail "$dt $a: $less; a part of the test skips itself? $K/$d-$t-$a.fewer.log"
                grep -a 'Tests skipped' "$K/$d-$t-$a.fewer.log" | sort | uniq -c | sort -rn | head -5 | cut -c1-200
            else echo "$TAG $dt $a ${c:-0}" >> "$COUNTS"
            fi
        done
    done
    echo "at the baseline with known failures:${known:- none}"
fi

# ---- app-service fixtures -------------------------------------------------------------------------------------------
if want appsvc; then
    echo appsvc > "$H/step"
    echo "== app-service fixtures (brokertest, clienttest, packaged, wexappx, XAML), both architectures $(date +%T)"
    X=/root/$TAG-appsvc; rm -rf "$X"; mkdir -p "$X"
    rcs=$X/rcs; : > "$rcs"
    ok() { echo "$1 rc=$2"; [ "$2" = 0 ] || echo "$1 (status $2)" >> "$rcs"; }
    ( unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
      bash "$R/tests/uwp/appservice/broker/build-brokertest.sh" "$D/wine" "$X/bout" > "$X/broker-build.log" 2>&1; ok "brokertest build" $?
      # the broker's warnings are kept with every run (BXAML-65: a failed check without them could not be explained);
      # they go to the test's log and so into summary.txt
      WINEDEBUG=warn+appsvcbroker alone xvfb-run -a bash "$R/tests/uwp/appservice/broker/run-broker.sh" $B "$X/bout" "$X/broker-run" > "$X/broker.log" 2>&1; ok brokertest $?
      grep -a -E 'FAIL|overall=' "$X/broker-run/summary.txt" 2>/dev/null | head -12 | cut -c1-200
      bash "$R/tests/uwp/appservice/client/build-clienttest.sh" "$D/wine" $B "$X/cout" > "$X/client-build.log" 2>&1; ok "clienttest build" $?
      alone xvfb-run -a bash "$R/tests/uwp/appservice/client/run-client.sh" $B "$X/cout" "$X/client-run" > "$X/client.log" 2>&1; ok clienttest $?
      grep -a -E 'FAIL|overall=' "$X/client-run/summary.txt" 2>/dev/null | head -12 | cut -c1-200
      for m in single default; do
        alone xvfb-run -a bash "$R/tests/uwp/appservice/run-wine.sh" $B /root/appsvc-fixture "$X/fx-$m" $m > "$X/fx-$m.log" 2>&1; rc=$?
        echo "fixture $m last=[$(tail -1 "$X/fx-$m.log")] PASS=$(grep -c '^PASS' "$X/fx-$m.log") FAIL=$(grep -c 'FAIL ' "$X/fx-$m.log")"
        grep -a 'FAIL ' "$X/fx-$m.log" | head -6 | cut -c1-200
        ok "fixture $m" $rc
      done
      FX=$X/fx1; mkdir -p "$FX"; cp -a /root/appsvc1-fx/x64 /root/appsvc1-fx/x86 "$FX/"
      for f in register-wine.py run-wine-packaged.sh test-wexappx.sh AppxManifest.xml context-negatives.c expected.txt observations.txt; do cp "$R/tests/uwp/u1_0/$f" "$FX/"; done
      x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$FX/x64/context-negatives.exe" "$FX/context-negatives.c" -lntdll; ok "context-negatives x64 build" $?
      i686-w64-mingw32-gcc -O2 -Wall -municode -o "$FX/x86/context-negatives.exe" "$FX/context-negatives.c" -lntdll; ok "context-negatives x86 build" $?
      alone flock -o -s /mnt/wsl/wex-timing.lock env -u WAYLAND_DISPLAY xvfb-run -a bash "$FX/run-wine-packaged.sh" $B "$FX" "$X/pk-res" > "$X/pk.log" 2>&1; ok packaged $?
      grep -a -E 'PASS expected|PASS context|FAIL|overall=' "$X/pk.log" | head -12 | cut -c1-200
      cp $B/programs/wexappx/x86_64-windows/wexappx.exe "$FX/wexappx.exe"
      alone flock -o -s /mnt/wsl/wex-timing.lock env -u WAYLAND_DISPLAY xvfb-run -a bash "$FX/test-wexappx.sh" $B "$FX" "$X/wx-res" > "$X/wx.log" 2>&1; ok wexappx $?
      grep -a 'FAIL' "$X/wx.log" | head -6 | cut -c1-200
      # updates of a package that are staged, or cut off at each of their steps (B427). A wexappx of its own that stops there is
      # built into this step's folder, never into the build tree, so that it cannot get onto an image
      if [ -f "$R/tests/uwp/staged/build-stop.sh" ]; then
          bash "$R/tests/uwp/staged/build-stop.sh" $B "$X/stop/wexappx-stop.exe" > "$X/staged-build.log" 2>&1; rc=$?; ok "staged packages build" $rc
          [ $rc = 0 ] || tail -3 "$X/staged-build.log" | cut -c1-200
          archs=x64; if [ "${WEX_HARNESS_DESK:-}" = all ] || [ "${WEX_HARNESS_MODE1:-}" = full ]; then archs="x64 x86"; fi
          for m in $archs; do
              [ $rc = 0 ] || break
              STAGED_ARCH=$m alone flock -o -s /mnt/wsl/wex-timing.lock env -u WAYLAND_DISPLAY bash "$R/tests/uwp/staged/test-staged.sh" $B \
                  $B/programs/wexappx/x86_64-windows/wexappx.exe "$X/stop/wexappx-stop.exe" "$X/staged-$m" > "$X/staged-$m.log" 2>&1; ok "staged packages $m" $?
              grep -a -E '^FAIL|passed,' "$X/staged-$m.log" | head -12 | cut -c1-240
          done
      fi
      ( cd "$R" && alone env -u WAYLAND_DISPLAY xvfb-run -a bash tests/uwp/appservice/xaml/run-wine.sh $B /root/xbgfx /mnt/d/WSL/wex-iso/component-cache/uwp-xaml "$X/xaml-run" > "$X/xaml.log" 2>&1 ); ok xaml $?
      grep -a -E '^(PASS|FAIL)|overall=' "$X/xaml.log" | head -12 | cut -c1-200
      # the U1.1 fixture (lifecycle, package API, application data, storage, resources). view.exe is built on the
      # Windows host: /root/u11-fx is the unpacked tar of tests/uwp/u1_1/make-fixture.ps1. Status 2: the checks did
      # not run (no fixture, a stale or damaged one, a tree without the runner), which fails the batch as well.
      if [ -f "$R/tests/uwp/u1_1/run-fixture.sh" ]; then
          flock -o -s /mnt/wsl/wex-timing.lock bash "$R/tests/uwp/u1_1/run-fixture.sh" $B /root/u11-fx "$X/u11-res" > "$X/u11.log" 2>&1; rc=$?
      else
          echo "u1_1 fixture NOT RUN: no tests/uwp/u1_1/run-fixture.sh in this tree" > "$X/u11.log"; rc=2
      fi
      grep -a -E 'NOT RUN|FAIL|no result|^u1_1 fixture' "$X/u11.log" | head -14 | cut -c1-200
      if [ $rc = 2 ]; then ok "u1_1 fixture did not run" $rc; else ok "u1_1 fixture" $rc; fi )
    cp "$X/broker-run/summary.txt" "$L/$TAG-broker-summary.txt" 2>/dev/null; cp "$X/client-run/summary.txt" "$L/$TAG-client-summary.txt" 2>/dev/null
    while read -r line; do fail "appsvc $line; logs in $X"; done < "$rcs"
fi

# ---- BINT-7 -----------------------------------------------------------------------------------------------------------
if want bint; then
    echo bint > "$H/step"
    echo "== BINT-7 sweep $(date +%T)"
    bash "$R/scripts/wexbuild-root/wayland-frame-rounding.sh" "$D/wine" > "$H/bint.log" 2>&1; rc=$?
    tail -1 "$H/bint.log"; [ $rc = 0 ] || { keep "$H/bint.log"; fail "BINT-7 sweep (status $rc)"; }
    REGRESS=1 bash "$R/scripts/wexbuild-root/wayland-frame-rounding.sh" "$D/wine" > "$H/bint-regress.log" 2>&1
    tail -1 "$H/bint-regress.log"
    tail -1 "$H/bint-regress.log" | grep -q '^PASS' || { keep "$H/bint-regress.log"; fail "BINT-7: the old mapping is not caught"; }
    echo "== BINT-57 shell-kill, X11 $(date +%T)"
    SKPFX=/root/$TAG-x11sk-pfx; [ ! -d "$SKPFX" ] || WINEPREFIX=$SKPFX "$B/server/wineserver" -k 2>/dev/null; rm -rf "${SKPFX:?}"
    W=$B OUT="$H/x11sk" WINEPREFIX=$SKPFX alone timeout 900 bash "$R/scripts/wexbuild-root/x11-shell-kill.sh" > "$H/x11-shell-kill.log" 2>&1; rc=$?
    grep -a '^NOTE ' "$H/x11-shell-kill.log"
    tail -2 "$H/x11-shell-kill.log"
    # the last line says so, or it did not run
    [ $rc = 0 ] && tail -1 "$H/x11-shell-kill.log" | grep -qx 'PASS x11 shell-kill' ||
        { keep "$H/x11-shell-kill.log" "$H/x11sk"; fail "BINT-57 shell-kill, X11 (status $rc)"; }
    echo "== BINT-37 full-screen taskbar after a mode change, X11 $(date +%T)"
    TBPFX=/root/$TAG-x11tb-pfx; [ ! -d "$TBPFX" ] || WINEPREFIX=$TBPFX "$B/server/wineserver" -k 2>/dev/null; rm -rf "${TBPFX:?}"
    W=$B OUT="$H/x11tb" WINEPREFIX=$TBPFX ROW=mode ROUNDS=5 alone timeout 900 bash "$R/scripts/wexbuild-root/x11-fullscreen-taskbar.sh" > "$H/x11-taskbar-mode.log" 2>&1; rc=$?
    grep -a '^NOTE ' "$H/x11-taskbar-mode.log"
    tail -1 "$H/x11-taskbar-mode.log"
    # all five rounds: a VOID round leaves fewer
    [ $rc = 0 ] && tail -1 "$H/x11-taskbar-mode.log" | grep -qxF 'PASS x11 full-screen taskbar mode (5 of 5)' ||
        { keep "$H/x11-taskbar-mode.log" "$H/x11tb"; fail "BINT-37 full-screen taskbar mode, X11 (status $rc)"; }
    # programs outlive the shell, also when its desktop window is gone (BINT-63); Alt+Tab has every program's icon
    x11case()   # name, script, last line, [env...]
    {
        local n=$1 s=$2 last=$3 pfx=/root/$TAG-x11$1-pfx rc; shift 3
        echo "== $s ($n) $(date +%T)"
        [ ! -d "$pfx" ] || WINEPREFIX=$pfx "$B/server/wineserver" -k 2>/dev/null; rm -rf "${pfx:?}"
        alone env W="$B" OUT="$H/x11$n" WINEPREFIX="$pfx" "$@" timeout 2400 bash "$R/scripts/wexbuild-root/$s" > "$H/x11-$n.log" 2>&1; rc=$?
        tail -1 "$H/x11-$n.log"
        [ $rc = 0 ] && tail -1 "$H/x11-$n.log" | grep -qxF "$last" || { keep "$H/x11-$n.log" "$H/x11$n"; fail "$s $n (status $rc)"; }
    }
    x11case gone x11-shell-gone.sh "PASS x11 shell-gone"
    x11case gonesame x11-shell-gone.sh "PASS x11 shell-gone" WAYS=0 SAME_ID=1 COMPOSITION=1
    x11case icons x11-alttab-icons.sh "PASS x11 alttab-icons"
    # with elevation enforced, as installed: without it no test saw that every maximized window ended under the taskbar (BINT-74)
    x11case workarea x11-work-area.sh "PASS x11 work area"
    x11case workareaelev x11-work-area.sh "PASS x11 work area" ELEVATION=1
    # batch 1265: Aero's menu bar, live thumbnails, a borderless full-screen window seen whole (BINT-70, 71, 69, 73)
    x11case menuglass x11-menu-glass.sh "PASS x11 menu-glass"
    x11case thumbs x11-thumbnails.sh "PASS x11 thumbnails"
    x11case shape x11-fullscreen-shape.sh "PASS x11 fullscreen shape"
    # the Fluent visual style, and changes of theme with programs open (BINT-94, 95)
    x11case fluent x11-fluent-style.sh "PASS x11 fluent-style"
    x11case secptr x11-secure-pointer.sh "PASS x11 secure-pointer"      # the pointer over the administrator's prompt (BINT-160)
    # batch 1266: two monitors (Xorg with the dummy driver, BINT-65), Folder Options, the desktop's icons with single click
    x11case two x11-two-monitors.sh "PASS x11 two monitors"
    x11case folderopt ../folder-options-check.sh "PASS folder-options-check"
    # what is typed as a password in Setup and OOBE is what the logon screen sends (B325)
    x11case dlgtext ../dlgtext-check.sh "PASS dlgtext-check"
    # which keyboard layout is active while a password is typed, and back to the first for the next user (B344)
    x11case logonlay ../logon-layout-check.sh "PASS logon-layout-check"
    x11case accounts ../user-accounts-check.sh "PASS user-accounts-check"
    x11case setupslow ../setup-slow-check.sh "PASS slow Setup"
    x11case trayicon ../tray-icon-check.sh "PASS tray-icon-check"
    x11case evtwrite ../evtlog-write-check.sh "PASS evtlog-write-check"
    x11case accpicture ../account-picture-check.sh "PASS account-picture-check"
    x11case updrestart ../updates-restart-check.sh "PASS updates-restart-check"
    x11case deskclick x11-desktop-click.sh "PASS x11 desktop click"
    x11case desklabels x11-desktop-labels.sh "PASS x11 desktop labels"
    x11case deskdrag x11-desktop-drag.sh "PASS x11 desktop drag"
    # the icons' places when a folder of the desktop answers after the shell has started
    x11case late x11-desktop-late.sh "PASS x11 desktop-late"
    # the window in front keeps the keyboard when Wine makes its X window again (BINT-76)
    x11case remade x11-remade-focus.sh "PASS x11 remade-focus"
    # and does not go below the desktop then; the mouse goes through the holes of windows (BINT-77)
    x11case order x11-remade-order.sh "PASS x11 remade-order"
    # programs that let the cursor go when the desktop's manager, and with it the window that confines the cursor, has gone (B278)
    x11case clipgone x11-clip-gone.sh "PASS x11 clip-gone"
    # a program that moves the mouse gets no earlier position back; games, and a native menu that moves it (B322)
    x11case echo x11-mouse-echo.sh "PASS x11 mouse-echo"
    # AltGr in a program that ran before the keyboard's layout came (B340)
    x11case altgr altgr-layout.sh "PASS altgr-layout x11"
    # windows while a game has a display mode for itself (BINT-84)
    x11case tempmode temporary-mode.sh "PASS temporary-mode x11 2"
    # two layouts and Alt+Shift: which keys, characters and messages programs get, and who may change the layout (B345)
    x11case layout x11-layout-change.sh "PASS x11-layout-change"
    x11case smoothing x11-font-smoothing.sh "PASS x11 font smoothing"
    # the frames, borders and shadows of windows with the DWM settings on; for a 32-bit program, as the Fluent style above, in the step desk
    x11case frame x11-dwm-frame.sh "PASS x11 dwm-frame"
    # a slow setup step's evidence is kept from a run that passed as well
    for f in "$H"/x11*/slow-*.txt; do
        [ -e "$f" ] && mkdir -p "$K" && cp "$f" "$K/$(basename "${f%/*}")-${f##*/}"
    done
fi

# ---- x11fx ------------------------------------------------------------------------------------------------------------
if want x11fx; then
    echo x11fx > "$H/step"
    # The reference is pinned and made by hand from a shipped batch's picture (the first: batch 1243's, 2026-12-19).
    # A run never makes it by itself: without it the step fails. WEX_X11FX_BLESS=1 replaces it with this run's picture
    # after a deliberate change to what the composer draws.
    GOLD=/root/x11fx-golden
    echo "== x11fx: the X11 composer's pixels on the batch build against $GOLD (MAXDIFF 0) $(date +%T)"
    if [ ! -d "$GOLD" ]; then
        fail "x11fx: no pinned reference $GOLD (make it by hand from a shipped batch's /var/tmp/x11fx-ref-*)"
    else
        # an old probe from an earlier run must never be compared, or blessed (review S3)
        rm -f /root/dwm-effects-probe.exe
        if ! x86_64-w64-mingw32-gcc -municode -mwindows -o /root/dwm-effects-probe.exe "$R/scripts/dwm-effects-probe.c" -luser32 -lgdi32 -ldwmapi; then
            fail "x11fx: the probe did not build (no comparison)"
        else
            # the script stops only what its own prefix runs, and with the prefix gone its server could not be found any more
            [ ! -d /root/x11fx-pfx ] || WINEPREFIX=/root/x11fx-pfx "$B/server/wineserver" -k 2>/dev/null
            rm -rf /root/x11fx-pfx "/var/tmp/x11fx-ref-$TAG"
            W=$B OUT=/var/tmp/x11fx-out-$TAG COMPARE=$GOLD MAXDIFF=0 SAVE=/var/tmp/x11fx-ref-$TAG \
                alone bash "$R/scripts/wexbuild-root/x11-effects-compare.sh" > "$H/x11fx.log" 2>&1; rc=$?
            tail -6 "$H/x11fx.log"
            # the script saves the picture only after it took it, so a saved ref.png means the run reached the end:
            # a status other than 0 is then a pixel difference, never a crash part-way
            if [ "${WEX_X11FX_BLESS:-0}" = 1 ]; then
                if [ -s "/var/tmp/x11fx-ref-$TAG/ref.png" ]; then
                    rm -rf "$GOLD"; cp -a "/var/tmp/x11fx-ref-$TAG" "$GOLD" &&
                        note "x11fx: WEX_X11FX_BLESS=1: $GOLD is now this run's picture (the comparison's status was $rc)"
                else
                    keep "$H/x11fx.log"; fail "x11fx: WEX_X11FX_BLESS=1 but the run saved no picture (status $rc): nothing blessed"
                fi
            elif [ $rc != 0 ]; then
                keep "$H/x11fx.log" "/var/tmp/x11fx-out-$TAG"; fail "x11fx (status $rc)"
            fi
        fi
    fi
fi

# ---- wexcomp ----------------------------------------------------------------------------------------------------------
if want wexcomp; then
    echo wexcomp > "$H/step"
    wpin=$("${SGIT[@]}" rev-parse "$REV:wexcomp" 2>/dev/null)
    echo "== wexcomp tests/wex at the batch's pin ${wpin:0:8} $(date +%T)"
    XC=/root/wexcomp-$TAG; XO=/var/tmp/wexcomp-out-$TAG; rm -rf "$XC" "$XO"; mkdir -p "$XC" "$XO"
    if [ -n "$wpin" ] && "${G[@]}" --git-dir="$SHARED/modules/wexcomp" archive "$wpin" | tar x -C "$XC" &&
       ( cd "$XC" && meson setup build -Dscenefx=disabled > "$XO/setup.log" 2>&1 && meson setup build-fx -Dscenefx=enabled > "$XO/setup-fx.log" 2>&1 ); then
        ( cd "$XC" && bash tests/wex/run.sh "$XO/run" > "$XO/run.log" 2>&1 ); rc=$?
        grep -a -E 'checks:|^   - ' "$XO/run.log" | tail -12; [ $rc = 0 ] || { keep "$XO"; fail "wexcomp run.sh (status $rc)"; }
        ( cd "$XC" && bash tests/wex/run-effects.sh "$XO/effects" > "$XO/effects.log" 2>&1 ); rc=$?
        grep -a -E 'checks:|^   - ' "$XO/effects.log" | tail -12; [ $rc = 0 ] || { keep "$XO"; fail "wexcomp run-effects.sh (status $rc)"; }
        ( cd "$XC" && LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe WEX_CHECK_COMP_BUILD=$XC/build-fx bash tests/wex/run-blur.sh "$XO/blur" > "$XO/blur.log" 2>&1 ); rc=$?
        grep -a -E 'checks:|^   - |TESTS PASSED' "$XO/blur.log" | tail -12; [ $rc = 0 ] || { keep "$XO"; fail "wexcomp run-blur.sh (status $rc)"; }
        # BINT-27: scale votes of a window at an output edge on two outputs (wexcomp has the script since claude/bint27-corners)
        if [ -f "$XC/tests/wex/run-scale-edge.sh" ]; then
            ( cd "$XC" && bash tests/wex/run-scale-edge.sh "$XO/scale-edge" > "$XO/scale-edge.log" 2>&1 ); rc=$?
            tail -3 "$XO/scale-edge.log"; [ $rc = 0 ] || { keep "$XO"; fail "wexcomp run-scale-edge.sh (status $rc)"; }
        fi
        # B423: an X11 window whose first picture comes before the compositor knows whose it is (20 s). It starts an X server of
        # its own, which wants a /tmp/.X11-unix with the sticky bit; WSL's is another one
        if [ -f "$XC/tests/wex/run-late-pair.sh" ]; then
            ( cd "$XC" && unshare -m --propagation private bash -c 'mount -t tmpfs -o mode=1777 none /tmp/.X11-unix && exec bash tests/wex/run-late-pair.sh "$1"' late-pair "$XO/late-pair" > "$XO/late-pair.log" 2>&1 ); rc=$?
            tail -4 "$XO/late-pair.log"; [ $rc = 0 ] || { keep "$XO"; fail "wexcomp run-late-pair.sh (status $rc)"; }
        fi
        # The placement cases (BINT-23..26: full screen and maximize across routes, a native that is full screen from the start)
        # against the batch's own shell and Wine build and this compositor. One settle each (FSETTLE), a few minutes in all.
        # fullscreen-early runs on two outputs again since batch 1252 (BINT-27 fixed: one scale voter per surface).
        # the cases' lab prerequisites (wexbuild is provisioned by hand): every one missing is named on one line, and no case
        # runs, rather than each case failing on its own (batch 1252: no foot, pc-pfx or test programs gave nine failures)
        pc_missing() {
            local m= t
            for t in foot wlr-randr grim gcc make pkg-config wayland-scanner x86_64-w64-mingw32-gcc python3; do
                command -v $t >/dev/null || m="$m $t"
            done
            # the resnap client links wayland-client (libwayland-dev)
            pkg-config --exists wayland-client 2>/dev/null || m="$m wayland-client(pkg-config)"
            python3 -c 'import PIL' 2>/dev/null || m="$m PIL(python3-pil)"
            [ -d /root/pc-pfx/drive_c ] || m="$m /root/pc-pfx"
            for t in stable/xdg-shell/xdg-shell unstable/xdg-decoration/xdg-decoration-unstable-v1; do
                [ -r /usr/share/wayland-protocols/$t.xml ] || m="$m $t.xml"
            done
            echo "${m# }"
        }
        PCMISS=$(pc_missing)
        if [ -n "$PCMISS" ]; then
            fail "placement cases: missing prerequisites: $PCMISS"
        elif ( cd "$XC" && ninja -C build > "$XO/ninja.log" 2>&1 ); then
            # a prefix of the batch's own (a manual run of the cases and a batch never swap each other's DLLs), made from the lab's
            # and given this build's shell and host DLLs; each copy is checked against its source
            # touch: cp -a keeps pc-pfx's old times, and vm-prune takes a prefix unchanged for hours for one left behind
            PCPFX=${L:?}/$TAG-pcpfx; rm -rf "$PCPFX"; cp -a /root/pc-pfx "$PCPFX" && touch "$PCPFX"
            for a in x86_64:system32 i386:syswow64; do for d in wexshell wexhost; do
                src="$B/dlls/$d/${a%%:*}-windows/$d.dll"; dst="$PCPFX/drive_c/windows/${a##*:}/$d.dll"
                if ! cp "$src" "$dst" 2>/dev/null || [ "$(sha256sum < "$src")" != "$(sha256sum < "$dst")" ]; then
                    fail "placement cases: batch $d.dll (${a%%:*}) missing"
                fi
            done; done
            # a batch that changes wine.inf makes the first start update the prefix (20 s), which is longer than a case waits
            # for the shell: the first case of batch 1262 failed for that and passed the second time
            ( cd "$B" && WINEPREFIX="$PCPFX" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" \
                timeout 300 env -u WAYLAND_DISPLAY -u DISPLAY ./wine wineboot -u ) > "$XO/pc-update.log" 2>&1 ||
                { keep "$XO/pc-update.log"; fail "placement cases: the prefix was not updated (status $?)"; }
            WINEPREFIX="$PCPFX" timeout 60 "$B/server/wineserver" -w 2>/dev/null
            PC="$D/scripts/wexbuild-root/wayland-placement-cases.sh"
            # NAMES is the window kinds a case runs: foot is the native client, whichever program NATIVE says stands for it
            pcase() {   # name, env...
                local name=$1; shift
                env COMP="$XC/build/labwc" W="$B" WINEPREFIX="$PCPFX" NAMES="foot" OUT="$XO/pc-$name" WINEDEBUG=-all "$@" timeout 900 bash "$PC" > "$XO/pc-$name.log" 2>&1; rc=$?
                grep -a -E '^(NOTE |shell-kill: )' "$XO/pc-$name.log"
                tail -1 "$XO/pc-$name.log"
                grep -a -q '^FAIL' "$XO/pc-$name.log" && rc=1
                # positive evidence: a case that did not run (a renamed CASE, an unknown NATIVE, an early exit 0) is a failure
                grep -a -q '^PASS placement case' "$XO/pc-$name.log" || rc=1
                [ $rc = 0 ] || { keep "$XO/pc-$name.log" "$XO/pc-$name"; fail "placement case $name (status $rc)"; }
            }
            for n in foot resnap; do
                pcase fullscreen-$n NATIVE=$n CASE=fullscreen FSETTLE=3
                pcase max-$n NATIVE=$n CASE=max
            done
            pcase fullscreen-early NATIVE=resnap RESNAP_SNAP=7 CASE=fullscreen-early
            pcase shell-kill CASE=shell-kill
            # BINT-37: the full-screen window follows a mode change (one output), or moves to the other monitor and back (two)
            pcase fs-monitor-mode CASE=fs-monitor OUTPUTS=1
            pcase fs-monitor-move CASE=fs-monitor OUTPUTS=2
            # the desktop on the first monitor and a full-screen window on its own, wherever the pointer is
            pcase fs-output CASE=fs-output
            # a button held without a capture (BINT-77)
            pcase held CASE=held
            # a window whose monitor goes is on the one that is left (BINT-65)
            for st in normal max full; do pcase unplug-$st CASE=unplug-windows OUTPUTS=2 STATE=$st WEX_LAB_OUTPUT_HOTPLUG=1; done
            # maximized on the second monitor, at 150% on the right and at 100% on the left (BINT-83)
            pcase max-monitor-right CASE=max-monitor OUTPUTS=2
            pcase max-monitor-left CASE=max-monitor OUTPUTS=2 OUT2POS=-1280,0 OUT2SCALE=1
            pcase max-monitor-dpi CASE=max-monitor OUTPUTS=2 LOGPIXELS=144
            # the thumbnails and the first Alt+Tab in the Wayland session; the script makes a prefix of its own and wants a new OUT
            THPFX=${L:?}/$TAG-thpfx; rm -rf "$THPFX" "$XO/thumbs"
            COMP="$XC/build/labwc" W="$B" WINEPREFIX="$THPFX" OUT="$XO/thumbs" timeout 1200 \
                bash "$D/scripts/wexbuild-root/wayland-thumbnails.sh" > "$XO/thumbs.log" 2>&1; rc=$?
            tail -1 "$XO/thumbs.log"
            [ $rc = 0 ] && tail -1 "$XO/thumbs.log" | grep -qx "PASS wayland thumbnails" ||
                { keep "$XO/thumbs.log" "$XO/thumbs"; fail "wayland-thumbnails.sh (status $rc)"; }
            # AltGr in a program that ran before the keyboard's layout came, and two layouts (B340); a prefix of its own as well
            AGPFX=${L:?}/$TAG-agpfx; rm -rf "${AGPFX:?}"
            SESSION=wayland COMP="$XC/build/labwc" W="$B" WINEPREFIX="$AGPFX" OUT="$XO/altgr" timeout 1200 \
                bash "$D/scripts/wexbuild-root/altgr-layout.sh" > "$XO/altgr.log" 2>&1; rc=$?
            tail -1 "$XO/altgr.log"
            [ $rc = 0 ] && tail -1 "$XO/altgr.log" | grep -qx "PASS altgr-layout wayland" ||
                { keep "$XO/altgr.log" "$XO/altgr"; fail "altgr-layout.sh, Wayland (status $rc)"; }
            # windows while a game has a display mode for itself (BINT-84, BINT-86); a prefix of its own as well
            TMPFX=${L:?}/$TAG-tmpfx; rm -rf "${TMPFX:?}"
            SESSION=wayland COMP="$XC/build/labwc" W="$B" WINEPREFIX="$TMPFX" OUT="$XO/tempmode" timeout 1200 \
                bash "$D/scripts/wexbuild-root/temporary-mode.sh" > "$XO/tempmode.log" 2>&1; rc=$?
            tail -1 "$XO/tempmode.log"
            [ $rc = 0 ] && tail -1 "$XO/tempmode.log" | grep -qx "PASS temporary-mode wayland 1" ||
                { keep "$XO/tempmode.log" "$XO/tempmode"; fail "temporary-mode.sh, Wayland (status $rc)"; }
            # a window resized with the mouse, by each side and corner (BINT-100); a prefix of its own as well
            MRPFX=${L:?}/$TAG-mrpfx; rm -rf "${MRPFX:?}"
            COMP="$XC/build/labwc" W="$B" WINEPREFIX="$MRPFX" OUT="$XO/mouseresize" timeout 1200 \
                bash "$D/scripts/wexbuild-root/wayland-mouse-resize.sh" > "$XO/mouseresize.log" 2>&1; rc=$?
            tail -1 "$XO/mouseresize.log"
            [ $rc = 0 ] && tail -1 "$XO/mouseresize.log" | grep -qx "PASS wayland mouse-resize" ||
                { keep "$XO/mouseresize.log" "$XO/mouseresize"; fail "wayland-mouse-resize.sh (status $rc)"; }
            # Aero's menu bar and scroll bars without holes (BINT-157); a prefix of its own as well
            MGPFX=${L:?}/$TAG-mgpfx; rm -rf "${MGPFX:?}"
            COMP="$XC/build/labwc" W="$B" WINEPREFIX="$MGPFX" OUT="$XO/menuglass" timeout 600 \
                bash "$D/scripts/wexbuild-root/wayland-menu-glass.sh" > "$XO/menuglass.log" 2>&1; rc=$?
            tail -1 "$XO/menuglass.log"
            [ $rc = 0 ] && tail -1 "$XO/menuglass.log" | grep -qx "PASS wayland menu-glass" ||
                { keep "$XO/menuglass.log" "$XO/menuglass"; fail "wayland-menu-glass.sh (status $rc)"; }
            # the shell's window manager ends at once with the session (BGFX-57); a prefix of its own as well
            WSPFX=${L:?}/$TAG-wspfx; rm -rf "${WSPFX:?}"
            COMP="$XC/build/labwc" W="$B" WINEPREFIX="$WSPFX" OUT="$XO/wmstop" timeout 600 \
                bash "$D/scripts/wexbuild-root/wayland-wm-stop.sh" > "$XO/wmstop.log" 2>&1; rc=$?
            tail -1 "$XO/wmstop.log"
            [ $rc = 0 ] && tail -1 "$XO/wmstop.log" | grep -qx "PASS" ||
                { keep "$XO/wmstop.log" "$XO/wmstop"; fail "wayland-wm-stop.sh (status $rc)"; }
            # the cases' wineserver may still hold the prefix (1.8 GB a copy); vm-prune removes any copy left behind
            # -w: the server writes the registry into the prefix as it ends, which would race the rm
            WINEPREFIX="$PCPFX" "$B/server/wineserver" -k 2>/dev/null
            WINEPREFIX="$PCPFX" timeout 30 "$B/server/wineserver" -w 2>/dev/null
            rm -rf "${PCPFX:?}"
        else
            tail -3 "$XO/ninja.log"; fail "wexcomp: the compositor did not build for the placement cases"
        fi
    else
        tail -2 "$XO"/setup*.log 2>/dev/null; fail "wexcomp: no source at the pin ${wpin:-?} or meson setup failed"
    fi
fi

# ---- desk --------------------------------------------------------------------------------------------------------------
DESK_SKIPPED=
if want desk; then
    echo desk > "$H/step"
    echo "== desk tests $(date +%T)"
    when=files; if [ "${WEX_HARNESS_DESK:-}" = all ] || [ "${WEX_HARNESS_MODE1:-}" = full ]; then when=full; fi
    rm -rf "$H/desk" "$H/desk-changed.txt"
    [ $KNOWN = 0 ] || { echo "$WE_CHANGED"; sed 's/^./wine:&/' <<<"$WINE_CHANGED"; } > "$H/desk-changed.txt"
    COMP=${WEX_HARNESS_COMP:-/root/wexcomp-$TAG/build/labwc} \
        bash "$R/scripts/lab/desk-tests.sh" "$R" "$B" "$H/desk" $when $([ $KNOWN = 0 ] || echo "$H/desk-changed.txt") > "$H/desk.log" 2>&1; rc=$?
    cut -c1-250 "$H/desk.log"
    while read -r line; do fail "desk ${line#FAIL }"; done < <(grep -a '^FAIL ' "$H/desk.log" | cut -c1-200)
    # a tool that is not installed here: no failure of the batch, but said in the verdict
    DESK_SKIPPED=$(sed -n '$s/.*, \([0-9]* SKIPPED ([^)]*)\).*/; desk: \1/p' "$H/desk.log")
    while read -r line; do note "desk ${line#SKIP } (SKIPPED)"; done < <(grep -a '^SKIP ' "$H/desk.log")
    if [ $rc != 0 ] || ! tail -1 "$H/desk.log" | grep -q '^DESK PASS'; then
        keep "$H/desk.log" "$H/desk"
        grep -aq '^FAIL ' "$H/desk.log" || fail "desk: $(tail -1 "$H/desk.log" | cut -c1-200) (status $rc)"
    fi
fi

# ---- the verdict ------------------------------------------------------------------------------------------------------
stop_monitors
trap - EXIT
[ ! -s "$H/stall.txt" ] || note "the watchdog reported a stall; report kept in $K/stall.txt"
echo "load: max $(awk '{print $2}' "$H/load.log" | sort -n | tail -1), mean $(awk '{s+=$2; n++} END {printf "%.1f", s/(n?n:1)}' "$H/load.log") over $(wc -l < "$H/load.log") samples"
for n in "${NOTES[@]}"; do echo "NOTE $n"; done
PARTIAL=; [ "$STEPS" = "$ALL_STEPS" ] || PARTIAL=" PARTIAL (steps: $STEPS)"
mins=$(( (SECONDS - T0 + 30) / 60 ))
if [ ${#FAILED[@]} = 0 ]; then
    echo "HARNESS PASS $TAG $REV ($mins min; mode1 $MODE1$DESK_SKIPPED)$PARTIAL"
    exit 0
fi
for f in "${FAILED[@]}"; do echo "FAILED: $f"; done
echo "HARNESS FAILED $TAG: ${#FAILED[@]} checks ($mins min; mode1 $MODE1$DESK_SKIPPED)$PARTIAL"
exit 1
}
main "$@"
exit $?
