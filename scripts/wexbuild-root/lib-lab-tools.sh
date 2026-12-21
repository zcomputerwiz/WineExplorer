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
