#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lib-lab-tools.sh: sourced by the headless Wayland test scripts of this directory. It builds their helper programs from
# this checkout, so that a run does not depend on what an earlier session left in /root of one machine: a stale helper
# there gives wrong results without a word (a wex-winctl.exe of November did not know `settings`). The caller sets
# SELF_DIR (this directory, absolute) and TOOLS (where the programs go), and COMP for the Wayland clients.

# need_tools NAME...: stops the script with 2 when a command it needs is not installed, naming all that are missing
need_tools() {
    local t missing=""
    for t in "$@"; do command -v "$t" >/dev/null 2>&1 || missing="$missing $t"; done
    [ -z "$missing" ] || { echo "refusing to run: not installed:$missing"; exit 2; }
}

# own_x11_dir ARGS...: WSL mounts /tmp/.X11-unix read only and without the sticky bit, and wexcomp then stops at once
# ("sticky bit not set on /tmp/.X11-unix", "cannot create xwayland server"). When that directory cannot be used, the script
# is started again with its arguments in a mount namespace of its own with an empty one; the machine's stays as it is.
own_x11_dir() {
    local d=/tmp/.X11-unix
    [ -e "$d" ] || return 0   # the compositor makes it
    [ -k "$d" ] && [ -w "$d" ] && return 0
    [ -z "$WEX_OWN_X11_DIR" ] || { echo "refusing to run: $d is still not usable in a mount namespace of its own"; exit 2; }
    [ "$(id -u)" = 0 ] || { echo "refusing to run: $d is read only or not sticky (WSL), and only root can put another in its place"; exit 2; }
    WEX_OWN_X11_DIR=1 exec unshare --mount --propagation private bash -c \
        'mount -t tmpfs -o mode=1777 tmpfs /tmp/.X11-unix && exec bash "$@"' own-x11 "$SELF_DIR/$(basename "$0")" "$@"
}

# tool_failed NAME LOG: a helper that does not build ends the run; an old copy must not be used in its place
tool_failed() { echo "refusing to run: $1 does not build ($2):"; tail -n 5 "$2"; exit 2; }

# wexcomp_src: the wexcomp source for the protocol files and test clients: WEXCOMP_SRC, else the checkout COMP was built
# from (meson's own record), else this repository's submodule
wexcomp_src() {
    local s
    s=$(sed -n 's/.*"source": *"\([^"]*\)".*/\1/p' "$(dirname "$COMP")/meson-info/meson-info.json" 2>/dev/null | head -1)
    for s in "$WEXCOMP_SRC" "$s" "$SELF_DIR/../../wexcomp"; do
        [ -n "$s" ] && [ -d "$s/protocols" ] && { (cd "$s" && pwd); return 0; }
    done
    return 1
}

# lab_evidence NAME WHY: what the processes of this prefix are doing, to $OUT/slow-NAME.txt: per process the command line, per
# thread its state, wait channel, system call and kernel stack, then gdb's backtraces (the Unix side) when gdb is installed.
# Prints one NOTE line that names the file. (BINT-57's kill test once stood 13 minutes in its setup and left nothing to read.)
lab_evidence() {
    local f=$OUT/slow-$1.txt p t pids=
    for p in $(ps -eo pid --no-headers); do
        [ "$p" != $$ ] && tr '\0' '\n' 2>/dev/null </proc/$p/environ | grep -xF "WINEPREFIX=$WINEPREFIX" >/dev/null && pids="$pids $p"
    done
    {
        echo "$(date '+%F %T') $2"; cat /proc/loadavg; head -3 /proc/meminfo
        for p in $pids; do
            [ -d /proc/$p ] || continue
            echo; echo "== $p $(tr '\0' ' ' </proc/$p/cmdline | cut -c1-200), running $(ps -o etime= -p $p | tr -d ' ')"
            for t in /proc/$p/task/*; do
                echo "  ${t##*/} $(cat $t/comm) state $(awk '/^State/{print $2}' $t/status) wchan $(cat $t/wchan) syscall $(cat $t/syscall)"
                sed 's/^/      /' $t/stack
            done
        done
        command -v gdb >/dev/null && for p in $pids; do
            case "$(cat /proc/$p/comm)" in bash|timeout|sleep|grep|ps|Xvfb|'') continue ;; esac
            echo; echo "== backtraces of $p"; timeout -k 5 30 gdb -batch -nx -p $p -ex 'thread apply all bt 25' </dev/null
        done
    } >"$f" 2>/dev/null
    echo "NOTE $2: evidence in $f"
}

# watch_lines LOG...: one NOTE line for each line that the compositor's frame watch wrote (wexcomp, src/frame-watch.c: a screen that
# refused or lost a frame, a window that was not shown). Silence means that it had nothing to say. For a script's end.
watch_lines() {
    local f
    for f in "$@"; do
        [ -e "$f" ] && sed -n 's/^.*\[ERROR\] \[[^]]*frame-watch\.c:[0-9]*\] /NOTE frame watch: /p' "$f"
    done
    return 0
}

# lab_step NAME COMMAND...: one step of a prefix's setup, its output in $OUT/step-NAME.log. After LAB_STEP_LOG_AFTER seconds
# (default 120; a step takes under 30) it writes lab_evidence once and goes on waiting; after LAB_STEP_LIMIT (default 300)
# it kills the command and ends the script with a FAIL line. The command's own status is not looked at, as wineboot's never was.
lab_step() {
    local name=$1 p s=$SECONDS told=; shift
    "$@" >"$OUT/step-$name.log" 2>&1 &
    p=$!
    while kill -0 $p 2>/dev/null; do
        if [ -z "$told" ] && [ $((SECONDS - s)) -ge "${LAB_STEP_LOG_AFTER:-120}" ]; then
            told=1; lab_evidence "$name" "setup step $name takes longer than ${LAB_STEP_LOG_AFTER:-120} s"
        fi
        [ $((SECONDS - s)) -lt "${LAB_STEP_LIMIT:-300}" ] || {
            kill -9 $p; wait $p 2>/dev/null; echo "FAIL setup step $name did not end in ${LAB_STEP_LIMIT:-300} s"; exit 1; }
        sleep 0.2
    done
    wait $p 2>/dev/null
    return 0
}

# build_pe NAME [GCC OPTIONS...]: scripts/NAME.c to $TOOLS/NAME.exe
build_pe() {
    local name=$1; shift
    mkdir -p "$TOOLS"; rm -f "$TOOLS/$name.exe"
    x86_64-w64-mingw32-gcc -municode -O2 -o "$TOOLS/$name.exe" "$SELF_DIR/../$name.c" "$@" -luser32 -ladvapi32 -lgdi32 \
        > "$TOOLS/$name.log" 2>&1 || tool_failed "$name.exe" "$TOOLS/$name.log"
}

# build_wl NAME PROTOCOL HEADER [LIBRARIES...]: scripts/NAME.c with wexcomp's protocols/PROTOCOL.xml (included as HEADER)
# to $TOOLS/NAME
build_wl() {
    local name=$1 xml=$2 header=$3 src log=$TOOLS/$1.log; shift 3
    mkdir -p "$TOOLS/$name.d"; rm -f "$TOOLS/$name"; : > "$log"
    src=$(wexcomp_src) || { echo "no wexcomp source found: set WEXCOMP_SRC" > "$log"; tool_failed "$name" "$log"; }
    { wayland-scanner client-header "$src/protocols/$xml.xml" "$TOOLS/$name.d/$header" &&
      wayland-scanner private-code "$src/protocols/$xml.xml" "$TOOLS/$name.d/protocol.c" &&
      gcc -O2 -I"$TOOLS/$name.d" -o "$TOOLS/$name" "$SELF_DIR/../$name.c" "$TOOLS/$name.d/protocol.c" -lwayland-client "$@"
    } >> "$log" 2>&1 || tool_failed "$name" "$log"
}

# build_wexcomp_client NAME: wexcomp's tests/wex/NAME to $TOOLS/NAME, built in a copy (the source may be read only,
# shared, or a Windows checkout with CR line ends)
build_wexcomp_client() {
    local name=$1 src dir=$TOOLS/$1.d log=$TOOLS/$1.log
    rm -rf "$dir" "$TOOLS/$name"; mkdir -p "$dir/tests"; : > "$log"
    src=$(wexcomp_src) || { echo "no wexcomp source found: set WEXCOMP_SRC" > "$log"; tool_failed "$name" "$log"; }
    [ -f "$src/tests/wex/$name.c" ] || { echo "$src has no tests/wex/$name.c" > "$log"; tool_failed "$name" "$log"; }
    cp -r "$src/protocols" "$dir/" && cp -r "$src/tests/wex" "$dir/tests/"
    find "$dir" -type f \( -name '*.[ch]' -o -name '*.xml' -o -name Makefile \) -exec sed -i 's/\r$//' {} +
    # programs and objects of the source tree may be older than its sources
    find "$dir/tests/wex" -name '*.o' -delete; rm -f "$dir/tests/wex/$name"
    { make -C "$dir/tests/wex" "$name" && cp "$dir/tests/wex/$name" "$TOOLS/$name"; } > "$log" 2>&1 || tool_failed "$name" "$log"
}
