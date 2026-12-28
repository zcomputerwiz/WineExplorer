# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lib-session.sh: sourced after lib-lab-tools.sh by tests that run in the X11 and in the Wayland session (WAYLAND=1, COMP: labwc of
# wexcomp, WEXCOMP_SRC). For Wayland it takes the place of the two programs such a test uses, xdotool and import, with functions
# that know the few forms used in these tests: mousemove X Y, click 1, mousedown 1, mouseup 1, key NAME...; -window root [OPTIONS] FILE.
# The caller sets OUT, TOOLS, SELF_DIR and stands in the build; fails and dpi are its own.

# session_tools: what the session needs besides the test's own programs
session_tools() {
    if [ "$WAYLAND" = 1 ]; then
        [ -x "$COMP" ] || { echo "refusing to run: COMP (the compositor) is not set"; exit 2; }
        need_tools gcc wayland-scanner wlr-randr grim convert
        build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
        build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h
    else need_tools Xvfb import xdotool; fi
}

# session_start WIDTH HEIGHT: the X server or the compositor; session_stop ends it
session_start() {
    local i
    if [ "$WAYLAND" != 1 ]; then
        Xvfb -noreset -displayfd 3 -screen 0 ${1}x${2}x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
        SESSION_PID=$!
        for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
        [ -s "$OUT/display" ] || { echo "FAIL no X server"; exit 1; }
        export DISPLAY=:$(cat "$OUT/display"); return
    fi
    SESSION_DIR=$(mktemp -d /tmp/wex-se-XXXXXX); chmod 700 "$SESSION_DIR"; mkdir "$SESSION_DIR/cfg"
    export XDG_RUNTIME_DIR=$SESSION_DIR WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$SESSION_DIR/cfg/rc.xml"
    "$COMP" -C "$SESSION_DIR/cfg" >"$OUT/comp.log" 2>&1 &
    SESSION_PID=$!
    for i in $(seq 60); do [ -S "$SESSION_DIR/wex-shell-0" ] && [ -S "$SESSION_DIR/wayland-0" ] && break; sleep 0.2; done
    [ -S "$SESSION_DIR/wex-shell-0" ] || { echo "FAIL the compositor did not start"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1   # as the session sets it
    # one keyboard and one pointer for the whole test: the session has them only as long as their programs run
    WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" s2000000 >/dev/null 2>&1 &
    session_size $1 $2
    xdotool() {
        while [ $# -gt 0 ]; do case $1 in
            mousemove) echo "move $2 $3" >&7; shift 3;;
            click) echo "down sleep 60 up" >&7; sleep 0.1; shift 2;;
            mousedown) echo down >&7; shift 2;;
            mouseup) echo up >&7; shift 2;;
            key) shift; local k code; for k in "$@"; do
                    case $k in Escape) code=1;; Return) code=28;; Up) code=103;; Down) code=108;; Left) code=105;; Right) code=106;;
                        *) echo "FAIL lib-session.sh does not know the key $k"; exit 2;; esac
                    WAYLAND_DISPLAY=wayland-0 "$TOOLS/vkey-client" d$code s30 u$code s50 >/dev/null 2>&1; done; return;;
            *) echo "FAIL lib-session.sh does not know xdotool $1"; exit 2;; esac; done
    }
    import() { shift 2; grim "$SESSION_DIR/screen.png" && convert "$SESSION_DIR/screen.png" "$@"; }
}

# session_size WIDTH HEIGHT: another size of the screen on Wayland; in X11 the shell's own desktop has the size
session_size() {
    [ "$WAYLAND" = 1 ] || return 0
    wlr-randr --output HEADLESS-1 --custom-mode $1x$2 --pos 0,0 >/dev/null 2>&1
    [ -z "$SESSION_POINTER" ] || { exec 7>&-; wait $SESSION_POINTER; }
    rm -f "$SESSION_DIR/pointer"; mkfifo "$SESSION_DIR/pointer"
    "$TOOLS/wex-vpointer" $1 $2 stdin <"$SESSION_DIR/pointer" >>"$OUT/pointer.log" 2>&1 &
    SESSION_POINTER=$!; exec 7>"$SESSION_DIR/pointer"
}

# session_shell WIDTH HEIGHT: the shell, in the background
session_shell() {
    local desktop=/desktop=Default,${1}x$2; [ "$WAYLAND" = 1 ] && desktop=
    session_size $1 $2
    (timeout 900 ./wine explorer.exe $desktop /shell >>"$OUT/shell.log" 2>&1 7>&- &)
}

session_driver() { [ "$WAYLAND" = 1 ] && echo wayland || echo x11; }
session_stop() { exec 7>&-; kill $SESSION_PID 2>/dev/null; [ -z "$SESSION_DIR" ] || rm -rf "${SESSION_DIR:?}"; }
