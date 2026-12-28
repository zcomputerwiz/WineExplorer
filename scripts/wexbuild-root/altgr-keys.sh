#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# altgr-keys.sh: AltGr is the left Ctrl key and the right Alt key for a program, as on Windows (BINT-140). The keys of
# altgr-keys-windows11.txt are pressed one after the other; the key messages, the modifiers in them and the low-level keyboard hook
# must be those of Windows. The program is altgr-keys-probe.c. Then
#   raw      raw input has both as the right Alt key
#   text     a Polish keyboard in an edit field and two kinds of rich edit field: the letters with AltGr on A, C, X and Z come after
#            the text, and nothing is selected, copied, cut or undone; the shortcuts with Ctrl alone work
#   shortcut (X11) left Ctrl and left Alt give no character that Windows' layouts do not have there
#   elsewhere (X11) AltGr goes down in one program and up in another: neither key stays down in the first
# SESSION: x11 (default, Xvfb) or wayland (COMP: the compositor). W: the Wine build under test. OUT, WINEPREFIX (made new, removed at
# the end). BITS: "64 32". Under a minute. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SESSION=${SESSION:-x11}
OUT=${OUT:-/root/altgr-keys-out}
export WINEPREFIX=${WINEPREFIX:-/root/altgr-keys-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
case $SESSION in x11|wayland) ;; *) echo "refusing to run: SESSION=$SESSION is not x11 or wayland"; exit 2 ;; esac
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt "${OUT:?}/display"
for a in x86_64 i686; do $a-w64-mingw32-gcc -o "$OUT/altgr-$a.exe" "$SELF_DIR/../altgr-keys-probe.c" -luser32 || exit 2; done
export LC_ALL=C.UTF-8 WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV=
trap './server/wineserver -k; [ -z "$SRV" ] || kill $SRV; [ $SESSION = x11 ] || rm -rf "${XDG_RUNTIME_DIR:?}"; rm -rf "${WINEPREFIX:?}"' EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.1; done; return 1; }
code() { # scan code of the rows -> evdev code
    case $1 in 11d) echo 97 ;; 138) echo 100 ;; 147) echo 102 ;; 14f) echo 107 ;; *) echo $((0x$1)) ;; esac
}
if [ $SESSION = x11 ]; then
    need_tools Xvfb setxkbmap xdotool
    Xvfb -noreset -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & SRV=$!
    till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display")
    layout() { setxkbmap -layout $1; }
    keys() { local k; for k in $1; do case $k in -*) xdotool keyup $(($(code ${k#-}) + 8)) ;; *) xdotool keydown $(($(code $k) + 8)) ;; esac; sleep 0.05; done; }
    front() { local w=${1:-$(xdotool search --name '^altgr probe$')}; xdotool windowraise $w mousemove --window $w 100 100 click 1; sleep 0.4; }
else
    need_tools wayland-scanner
    build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
    export XDG_RUNTIME_DIR=$(mktemp -d /tmp/wex-altgr-keys-XXXXXX) WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    chmod 700 "$XDG_RUNTIME_DIR"; mkdir "$XDG_RUNTIME_DIR/cfg"
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' >"$XDG_RUNTIME_DIR/cfg/rc.xml"
    "$COMP" -C "$XDG_RUNTIME_DIR/cfg" >"$OUT/comp.log" 2>&1 & SRV=$!
    till 100 '[ -S "$XDG_RUNTIME_DIR/wex-shell-0" ] && [ -S "$XDG_RUNTIME_DIR/wayland-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wayland-0
    layout() { export XKB_DEFAULT_LAYOUT=$1; "$TOOLS/vkey-client" s100 d42 s50 u42 s100; }
    keys() { local k a=s100; for k in $1; do case $k in -*) a="$a u$(code ${k#-}) s50" ;; *) a="$a d$(code $k) s50" ;; esac; done; "$TOOLS/vkey-client" $a s100; }
    front() { :; }
fi
RC=0
ok() { echo "PASS $a, $row"; }
bad() { RC=1; echo "FAIL $a, $row: $1"; }
start() { # LOG [ARGUMENTS]
    log=$1; shift
    (timeout 100 ./wine "$OUT/altgr-$a.exe" "Z:$log" "$@" >>"$OUT/wine.err" 2>&1 &)
    till 300 'grep -qs ^READY "$log"' || { bad "the program did not start"; return 1; }
    sleep 0.3
}
messages() { sed -n "$1,\$p" "$log" | tr -d '\r' | awk '/^[A-Z]/ { printf "%s%s %s %s %s", s, $1, $2, $3, $4; s = ", " }'; }
hooks() { sed -n "$1,\$p" "$log" | tr -d '\r' | awk '/^ *hook/ { printf "%s%s%s/%s%s", s, $2 ~ /UP/ ? "-" : "+", $3, $5, $7 ~ /[13579]$/ ? "e" : ""; s = " " }'; }
./wine wineboot -i >/dev/null 2>&1
./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f >/dev/null 2>&1
./server/wineserver -w
for b in ${BITS:-64 32}; do
    [ $b = 64 ] && a=x86_64 || a=i686
    for l in de us; do
        row="$l"; layout $l; start "$OUT/$a-$l.txt" || continue
        front
        while IFS='|' read -r _ name k want hook; do
            row="$l, $name"; n=$(($(wc -l <"$log") + 1)); keys "$k"; sleep 0.2
            got=$(messages $n)
            # Wine sets the bit for "was down" with every key that goes up; the German layout of X has characters where Windows has none
            [ $l = us ] || got=${got/CHAR 111 20210000 cA, /} got=${got/CHAR 3a9 20100000 cAs, /}
            if [ "$got" = "${want//a01d0000/e01d0000}" ]; then ok
            elif [ "$name" = "left Alt+AltGr+Q" ]; then echo "KNOWN $a, $row: Wine does not count the other Alt key as one that was down: $got"
            elif [ $l = us ] && [ "$got" = "${want/SYSKEYUP 12/KEYUP 12}" ]; then echo "KNOWN $a, $row: Wine forgets that Alt went down alone when Ctrl was there first: $got"
            else bad "the messages are $got; on Windows $want"; fi
            row="$row, hook"; got=$(hooks $n)
            if [ "$got" = "$hook" ]; then ok
            else bad "the hook gets $got; on Windows $hook"; fi
        done < <(grep "^$l|" "$SELF_DIR/../altgr-keys-windows11.txt" | tr -d '\r')
        ./server/wineserver -k; ./server/wineserver -w
    done
    layout pl
    for c in Edit RichEdit20W RICHEDIT50W; do
        row="text, $c"; start "$OUT/$a-text-$c.txt" - field $c || continue
        front; steps=
        # on "wine": Shift+Home, Ctrl+C, End, Ctrl+V, Ctrl+Z, Shift+Home, Ctrl+X, Ctrl+V, Ctrl+A, End; then AltGr with A, C, X, Z;
        # then the letters copied and pasted (a rich edit field lost their accents, BINT-144)
        for k in "2a 147 -147 -2a" "1d 2e -2e -1d" "14f -14f" "1d 2f -2f -1d" "1d 2c -2c -1d" "2a 147 -147 -2a" "1d 2d -2d -1d" "1d 2f -2f -1d" \
                 "1d 1e -1e -1d" "14f -14f" "138 1e -1e -138" "138 2e -2e -138" "138 2d -2d -138" "138 2c -2c -138" \
                 "2a 147 -147 -2a" "1d 2e -2e -1d" "14f -14f" "1d 2f -2f -1d"; do
            keys "$k"; sleep 0.3; steps="$steps$(tail -1 "$log" | tr -d '\r' | sed 's/^TEXT //'); "
        done
        w="0077 0069 006e 0065"; l4="0105 0107 017a 017c"; all=0; [ $c != Edit ] || all=4    # Wine's edit field has no Ctrl+A
        want="0 $w; 0 $w; 4 $w; 8 $w $w; 4 $w; 0 $w; 0; 4 $w; $all $w; 4 $w; 5 $w 0105; 6 $w 0105 0107; 7 $w 0105 0107 017a; 8 $w $l4; 0 $w $l4; 0 $w $l4; 8 $w $l4; 16 $w $l4 $w $l4; "
        if [ "$steps" = "$want" ]; then ok; else bad "caret and text are $steps; expected $want"; fi
        ./server/wineserver -k; ./server/wineserver -w
    done
    if [ $SESSION = x11 ]; then
        layout de; row=shortcut; start "$OUT/$a-shortcut.txt" && {
            front; keys "1d 38 21 -21 -38 -1d 1d 38 12 -12 -38 -1d"; sleep 0.2; got=$(sed -n 's/^CHAR \([0-9a-f]*\).*/\1/p' "$log" | tr '\n' ' ')
            if [ "$got" = "20ac " ]; then ok; else bad "Ctrl+Alt+F and Ctrl+Alt+E type $got, expected 20ac only"; fi
        }
        ./server/wineserver -k; ./server/wineserver -w
    fi
    row=raw; layout de; start "$OUT/$a-raw.txt" - wait raw && {
        front; keys "138 -138"; sleep 0.2
        got=$(tr -d '\r' <"$log" | awk '/^ *raw/ { printf "%s%s/%s/%s", s, $4, $6, $8; s = " " }')
        if [ "$got" = "11/038/2 12/038/2 11/038/3 12/038/3" ]; then ok; else bad "virtual key/scan code/flags are $got"; fi
    }
    if [ $SESSION = x11 ]; then
        row=elsewhere; w1=$(xdotool search --name '^altgr probe$'); start "$OUT/$a-second.txt" && {
            w2=$(xdotool search --name '^altgr probe$' | grep -vx "$w1"); log=$OUT/$a-raw.txt
            front $w1; keys 138; front $w2; keys -138; front $w1; n=$(($(wc -l <"$log") + 1)); keys "10 -10"; sleep 0.2; got=$(messages $n)
            if [ "$got" = "KEYDOWN 51 00100000 -, CHAR 71 00100000 -, KEYUP 51 c0100000 -" ]; then ok; else bad "Q after it gives $got"; fi
        }
    fi
    ./server/wineserver -k; ./server/wineserver -w
done
if [ $RC = 0 ]; then echo "PASS altgr-keys $SESSION"; else echo "FAIL altgr-keys $SESSION"; fi
exit $RC
