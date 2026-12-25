#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# altgr-layout.sh: a program runs already when another keyboard's layout comes, a German one after the American; then AltGr+Q and
# AltGr+E are @ and the euro sign in the text field of a dialog (B340). An X server tells the layout of a keyboard only with its
# first key press, so after an automatic logon every program that started with the session is such a program.
#   first:  no key was pressed before
#   second: a key of the American keyboard was pressed before
#   new:    a program that starts afterwards
#   toggle: the other keyboard has two layouts, American and Russian, and Alt+Shift changes between them; the Q key in both
#   late:   a program that has used the screen but had no window yet; the layout comes, then its first window. Fails, and is only
#           counted as KNOWN (BINT-89)
# SESSION: x11 (default; Xvfb, whose two keyboards are the two) or wayland (COMP: the compositor; two virtual keyboards).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SESSION=${SESSION:-x11}
OUT=${OUT:-/root/altgr-out}
export WINEPREFIX=${WINEPREFIX:-/root/altgr-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
case $SESSION in x11|wayland) ;; *) echo "refusing to run: SESSION=$SESSION is not x11 or wayland"; exit 2 ;; esac
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt "${OUT:?}"/*.go "${OUT:?}/display"
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -o "$OUT/altgr-$a.exe" "$SELF_DIR/../altgr-probe.c" -mwindows || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV=
finish() { ./server/wineserver -k; server_down; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
if [ $SESSION = x11 ]; then
    need_tools Xvfb setxkbmap xkbcomp xdotool
    gcc -o "$OUT/key-device" "$SELF_DIR/../x11-key-device.c" -lX11 -lXi -ldl || exit 2
    US="Virtual core XTEST keyboard" DE="Xvfb keyboard"
    # a new server for each round: it has no keyboard's layout yet
    server_up() {
        rm -f "${OUT:?}/display"
        Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & SRV=$!
        till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
        export DISPLAY=:$(cat "$OUT/display")
        setxkbmap us
    }
    server_down() { [ -z "$SRV" ] || { kill $SRV; wait $SRV; } 2>/dev/null; SRV=; }
    focus() { xdotool mousemove 300 250 click 1; sleep 0.5; }
    german() { setxkbmap de -print | xkbcomp -w0 -i "$("$OUT/key-device" "$DE")" - "$DISPLAY" 2>/dev/null; }
    us_shift() { "$OUT/key-device" "$US" 50; }
    other_shift() { "$OUT/key-device" "$DE" 50; }
    altgr() { "$OUT/key-device" "$DE" 108 $1; }          # X keycodes: 24 Q, 26 E, 64 Alt, 50 Shift
    toggle() {
        setxkbmap -layout us,ru -option grp:alt_shift_toggle -print | xkbcomp -w0 -i "$("$OUT/key-device" "$DE")" - "$DISPLAY" 2>/dev/null
        local i; for i in 1 2; do "$OUT/key-device" "$DE" 64 50; "$OUT/key-device" "$DE" 24; done
    }
    Q=24 E=26
else
    need_tools wayland-scanner
    build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
    server_up() {
        export XDG_RUNTIME_DIR=$(mktemp -d /tmp/wex-altgr-XXXXXX) WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
        chmod 700 "$XDG_RUNTIME_DIR"; mkdir "$XDG_RUNTIME_DIR/cfg"
        printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' >"$XDG_RUNTIME_DIR/cfg/rc.xml"
        "$COMP" -C "$XDG_RUNTIME_DIR/cfg" >"$OUT/comp.log" 2>&1 & SRV=$!
        till 100 '[ -S "$XDG_RUNTIME_DIR/wex-shell-0" ] && [ -S "$XDG_RUNTIME_DIR/wayland-0" ]' || { echo "FAIL no compositor"; exit 1; }
        export WAYLAND_DISPLAY=wayland-0
    }
    server_down() { [ -z "$SRV" ] || { kill $SRV; wait $SRV; rm -rf "${XDG_RUNTIME_DIR:?}"; } 2>/dev/null; SRV=; }
    focus() { :; }
    german() { :; }
    us_shift() { XKB_DEFAULT_LAYOUT=us "$TOOLS/vkey-client" s100 d42 s80 u42 s100; }
    other_shift() { XKB_DEFAULT_LAYOUT=de "$TOOLS/vkey-client" s100 d42 s80 u42 s100; }
    # evdev codes: 16 Q, 18 E
    altgr() { XKB_DEFAULT_LAYOUT=de "$TOOLS/vkey-client" s100 d100 mg s80 d$1 s80 u$1 s80 u100 m0 s100; }
    # with Alt and Shift as the user presses them; a compositor leaves the change of the layout to the virtual keyboard
    toggle() { XKB_DEFAULT_LAYOUT=us,ru "$TOOLS/vkey-client" s100 d56 ma d42 mas s80 u42 u56 g1 s80 d16 s80 u16 s80 d56 ma d42 mas s80 u42 u56 g0 s80 d16 s80 u16 s100; }
    Q=16 E=18
fi
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
server_up
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
timeout 30 ./server/wineserver -w
server_down
# till's conditions see its own $1, so a log goes by name
start() { # LOG ARCH [late]
    log=$1
    if [ $SESSION = x11 ]; then (timeout 90 ./wine explorer.exe /desktop=altgr,1280x800 "Z:$OUT/altgr-$2.exe" 16 "Z:$1" $3 >>"$OUT/wine.err" 2>&1 &)
    else (timeout 90 ./wine "Z:$OUT/altgr-$2.exe" 16 "Z:$1" $3 >>"$OUT/wine.err" 2>&1 &); fi
    if [ "$3" ]; then
        till 300 'grep -qs ^LOADED "$log"'; sleep 1
        german; other_shift; sleep 1; touch "$log.go"
    fi
    till 300 'grep -qs ^READY "$log"'; sleep 1; focus
}
check() { # LOG WHAT EXPECTED [KNOWN: a failure is one]
    local r
    log=$1; till 150 'grep -qs ^RESULT "$log"'
    r=$(tr -d '\r' <"$1" | sed -n 's/^RESULT *//p')
    if [ "$r" = "$3" ]; then ok "$2: the text is $r"; elif [ "$4" ]; then echo "KNOWN $2: the text is \"$r\" ($4)"; else bad "$2: the text is \"$r\", expected \"$3\""; fi
}
for a in x86_64 i686; do
    for row in first second toggle; do
        server_up
        start "$OUT/$a-$row.txt" $a
        [ $row != second ] || us_shift
        if [ $row = toggle ]; then toggle; check "$OUT/$a-$row.txt" "$a, $row" "0439 0071"
        else german; altgr $Q; altgr $E; check "$OUT/$a-$row.txt" "$a, $row" "0040 20ac"; fi
        ./server/wineserver -k
        if [ $row = first ]; then
            timeout 30 ./server/wineserver -w
            start "$OUT/$a-new.txt" $a; altgr $Q; altgr $E; check "$OUT/$a-new.txt" "$a, new" "0040 20ac"
            ./server/wineserver -k
        fi
        server_down
    done
    server_up
    start "$OUT/$a-late.txt" $a late; altgr $Q; altgr $E; check "$OUT/$a-late.txt" "$a, late" "0040 20ac" BINT-89
    ./server/wineserver -k; server_down
done
if [ $RC = 0 ]; then echo "PASS altgr-layout $SESSION"; else echo "FAIL altgr-layout $SESSION"; fi
exit $RC
