#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-layout-change.sh: the layouts that programs are told of in the Wayland session, the message when the user changes to
# another one, and the keys and characters with it, as measured on Windows 11 (keyboard-layout-probe.c; BINT-91). Rows (ROWS):
#   german   a keyboard with us,de: the list, the change there and back, Y and Z, Ctrl+C, Ctrl+V, Alt+F, AltGr+Q, E
#   russian  the same with us,ru
#   only     a keyboard with de alone: the program has German in both halves of the handle
#   variant  us and us(dvorak): the second has a number of its own, the language is the user's
#   set      a program activates one of the keyboard's layouts, and one that the keyboard does not have
#   dead     German dead keys and E, X, Space, the dead key again, Backspace (BINT-136)
#   tables   dead-key-probe.c with German, French, Swiss German, US and Brazilian: virtual keys, the keys of signs, dead keys, Caps Lock,
#            against Windows 11's answers
#   brazil   the slash key of a Brazilian keyboard and the keys whose entries come after it: number pad's divide, a dead key
#   letters  layouts that Windows does not have (Dvorak of other countries than the US, Neo, Bepo, a Colemak): each key that types a letter
#            has that letter's virtual key, so that Ctrl+C is where C is, and no virtual key is there twice
#   codes    only when it is named (four minutes): the virtual keys of 64 national layouts, there and back, against Windows 11's
#            (key-codes-windows11.txt, key-codes-probe.c; BINT-138)
# W: the Wine build under test, COMP: the compositor. OUT, WINEPREFIX (made new, removed at the end). BITS: "64 32".
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ -x "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
OUT=${OUT:-/root/wllayout-out}
export WINEPREFIX=${WINEPREFIX:-/root/wllayout-pfx}
ROWS=${ROWS:-german russian only variant set dead tables brazil letters}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc wayland-scanner x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt "${OUT:?}"/*.go
for a in x86_64 i686; do $a-w64-mingw32-gcc -mwindows -o "$OUT/layout-$a.exe" "$SELF_DIR/../layout-switch-probe.c" && $a-w64-mingw32-gcc -o "$OUT/dead-$a.exe" "$SELF_DIR/../dead-key-probe.c" || exit 2; done
build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV= RC=0
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
server_up() {
    export XDG_RUNTIME_DIR=$(mktemp -d /tmp/wex-layout-XXXXXX) WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    chmod 700 "$XDG_RUNTIME_DIR"; mkdir "$XDG_RUNTIME_DIR/cfg"
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' >"$XDG_RUNTIME_DIR/cfg/rc.xml"
    "$COMP" -C "$XDG_RUNTIME_DIR/cfg" >"$OUT/comp.log" 2>&1 & SRV=$!
    till 100 '[ -S "$XDG_RUNTIME_DIR/wex-shell-0" ] && [ -S "$XDG_RUNTIME_DIR/wayland-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wayland-0
}
server_down() { [ -z "$SRV" ] || { kill $SRV; wait $SRV; rm -rf "${XDG_RUNTIME_DIR:?}"; } 2>/dev/null; SRV=; }
finish() { ./server/wineserver -k; server_down; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
server_up
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
# evdev codes: 21 Y, 44 Z, 29 Ctrl, 46 C, 47 V, 56 Alt, 33 F, 100 AltGr, 16 Q, 18 E, 13 the key left of Backspace. Without the
# modifiers' events, which would name the first layout again; Wine has the modifiers from their keys.
k() { local d= u= c; for c; do d="$d d$c s20"; u="u$c s20 $u"; done; echo "$d s60 $u s60"; }
TYPING="$(k 21) $(k 44) $(k 29 46) $(k 29 47) $(k 56 33) $(k 100 16) $(k 18) s500"
US="KEY 59 15; CHAR 0079; KEY 5a 2c; CHAR 007a; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0066; KEY 51 10; SYSCHAR 0071; KEY 45 12; CHAR 0065; "
DE="KEY 5a 15; CHAR 007a; KEY 59 2c; CHAR 0079; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0066; KEY 51 10; CHAR 0040; KEY 45 12; CHAR 0065; "
RU="KEY 59 15; CHAR 043d; KEY 5a 2c; CHAR 044f; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0430; KEY 51 10; SYSCHAR 0439; KEY 45 12; CHAR 0443; "
is() { # WHAT GOT EXPECTED
    if [ "$2" = "$3" ]; then echo "PASS $a, $row: $1"; else RC=1; echo "FAIL $a, $row: $1"; echo "       got      $2"; echo "       expected $3"; fi
}
keyboard() { # LAYOUTS EVENTS...: a keyboard that is there before the program, and types when LOG.type appears
    local l=$1; shift
    (XKB_DEFAULT_LAYOUT=$l XKB_DEFAULT_VARIANT=$VARIANT timeout 60 "$TOOLS/vkey-client" "$@" >>"$OUT/vkey.log" 2>&1 &)
}
codes_of() { # LAYOUT[:VARIANT]: key-codes-probe.c with this keyboard, into LOG
    local V=; [ "$1" = "${1%%:*}" ] || V=${1#*:}
    LOG=$OUT/$a-codes-${1/:/-}.txt
    [ -s "$OUT/keys-$a.exe" ] || $a-w64-mingw32-gcc -mwindows -o "$OUT/keys-$a.exe" "$SELF_DIR/../key-codes-probe.c" || exit 2
    VARIANT=$V keyboard ${1%%:*} s30000; sleep 0.4
    (timeout 40 ./wine "Z:$OUT/keys-$a.exe" "Z:$LOG" >>"$OUT/wine.err" 2>&1 </dev/null &)
    till 100 'grep -qs "^READY" "$LOG"'; ./server/wineserver -k; ./server/wineserver -w; server_down; server_up
}
start() { # LOG WORD...
    LOG=$OUT/$a-$row-$1.txt; shift; SEEN=0
    (timeout 60 ./wine "Z:$OUT/layout-$a.exe" 40 "Z:$LOG" "$@" >>"$OUT/wine.err" 2>&1 &)
    till 150 'grep -qs ^READY "$LOG"' || { RC=1; echo "FAIL $a, $row: the program did not start"; }
}
got() { tr -d '\r' <"$LOG" | grep -v "^REQUEST\|^END" | sed 's/$/;/' | tr '\n' ' '; }
# the keyboard's events start four seconds after it came: the program is there then
for bits in ${BITS:-64 32}; do
    a=x86_64; [ $bits = 64 ] || a=i686
    for row in $ROWS; do
        [ -n "$SRV" ] || server_up
        VARIANT=
        case $row in
        german|russian)
            if [ $row = german ]; then l=de second=04070407 cs=00 text=$DE e=3; else l=ru second=04190419 cs=cc text=$RU e=2; fi
            keyboard us,$l s7000 $TYPING g1 s500 $TYPING g0 s500 $TYPING s1500; sleep 1; start p
            till 100 '[ $(grep -c "^CHAR 0065" "$LOG") = $e ]'; sleep 1
            is "list, keys, change, keys, change, keys" "$(got)" "READY 04090409 2: 04090409 $second; ${US}CHANGE $cs $second; ${text}CHANGE 00 04090409; $US" ;;
        only)
            keyboard de s7000 $TYPING s1500; sleep 1; start p; till 100 'grep -q "^CHAR 0065" "$LOG"'; sleep 1
            is "the list and the keys" "$(got | sed 's/CHANGE 00 04070407; //g; s/READY 04090409/READY 04070407/')" "READY 04070407 1: 04070407; $DE"
            is "the layout at the end" "$(tr -d '\r' <"$LOG" | grep "^READY\|^CHANGE" | tail -1 | grep -o 04070407 | head -1)" 04070407 ;;
        variant)
            VARIANT=,dvorak; keyboard us,us s7000 $(k 16) g1 s500 $(k 16) s2500; sleep 1; start p
            till 100 'grep -q "^CHAR 0027" "$LOG"'; sleep 0.5
            is "the list, Q, the change, the apostrophe" "$(got)" "READY 04090409 2: 04090409 f0010409; KEY 51 10; CHAR 0071; CHANGE 00 f0010409; KEY de 10; CHAR 0027; " ;;
        set)
            keyboard us,de s12000; sleep 1; start p set=04070407; sleep 1; touch "$LOG.go"; till 50 'grep -q ^SET "$LOG"'
            is "a layout of the keyboard" "$(got)" "READY 04090409 2: 04090409 04070407; CHANGE 00 04070407; SET 04090409, now 04070407; "
            ./server/wineserver -k; start q set=040c040c; touch "$LOG.go"; till 50 'grep -q ^SET "$LOG"'
            is "one that it does not have" "$(got)" "READY 04090409 2: 04090409 04070407; SET 00000000, now 04090409; " ;;
        dead)
            d="KEY dd 0d; DEAD 00b4; "
            keyboard de s7000 $(k 13) $(k 18) $(k 13) $(k 42 18) $(k 41) $(k 45) $(k 13) $(k 57) $(k 13) $(k 13) $(k 18) $(k 13) $(k 14) s1500; sleep 1; start p
            till 100 'grep -q "^CHAR 0008" "$LOG"'; sleep 0.5
            is "accents and letters" "$(got | sed 's/^READY[^;]*; //; s/CHANGE 00 04070407; //g; s/KEY 10 2a; //g')" "${d}KEY 45 12; CHAR 00e9; ${d}KEY 45 12; CHAR 00c9; KEY dc 29; DEAD 005e; KEY 58 2d; CHAR 005e; CHAR 0078; ${d}KEY 20 39; CHAR 00b4; ${d}KEY dd 0d; CHAR 00b4; CHAR 00b4; KEY 45 12; CHAR 0065; ${d}KEY 08 0e; CHAR 00b4; CHAR 0008; " ;;
        tables)
            for l in de fr ch us br; do
                keyboard $l s15000; sleep 1; timeout 60 ./wine "Z:$OUT/dead-$a.exe" "Z:$OUT/$a-dead-$l.txt" - >>"$OUT/wine.err" 2>&1
                tr -d '\r' <"$SELF_DIR/../dead-keys-windows11.txt" | sed -n "s/^$l: //p" >"$OUT/$a-want-$l.txt"
                n=$(wc -l <"$OUT/$a-want-$l.txt"); same=$(tr -d '\r' <"$OUT/$a-dead-$l.txt" | grep -Fxc -f "$OUT/$a-want-$l.txt")
                is "$l, answers as on Windows 11" "$same" "$n"; [ "$same" = "$n" ] || tr -d '\r' <"$OUT/$a-dead-$l.txt" | grep -Fxv -f - "$OUT/$a-want-$l.txt" | head -5
                ./server/wineserver -k; server_down; server_up
            done ;;
        letters)
            for l in us:dvorak gb:dvorak de:dvorak fr:dvorak de:neo fr:bepo us:colemak_dh gb:colemak; do
                codes_of $l
                is "$l, letters with their own virtual keys, others, twice" "$(tr -d '\r' <"$LOG" | awk '/^scan/ && $2 != "39" { if (seen[$4]++) twice++
                    for (i = 5; $i != "|"; i++) {}
                    c = $(i + 1); if (length(c) == 4 && c >= "0061" && c <= "007a") { if ((substr(c, 3, 1) - 2) substr(c, 4, 1) == $4) own++; else other++ } }
                    END { print own + 0, other + 0, twice + 0 }')" "26 $([ $l = us:colemak_dh ] && echo 1 || echo 0) 0"   # it has Z on two keys
            done ;;
        codes)
            while read -r l klid want; do
                case $l in '#'*|'') continue ;; esac
                codes_of $l
                is "$l has the codes of $klid" "$(tr -d '\r' <"$LOG" | awk '/^scan/ && $2 != "39" { printf "%s=%s%s ", $2, $4, $6 == $2 ? "" : "(back:" $6 ")" }')" "$want "
            done < <(tr -d '\r' <"$SELF_DIR/../key-codes-windows11.txt") ;;
        brazil)
            # 89 the slash key, 98 the number pad's divide, 26 the acute accent, 121 the number pad's point
            keyboard br s7000 $(k 89) $(k 98) $(k 26) $(k 18) $(k 121) s1500; sleep 1; start p; till 100 '[ $(grep -c "^CHAR" "$LOG") = 4 ]'; sleep 0.5
            is "slash, divide, accent and letter, point" "$(got | sed 's/^READY[^;]*; //; s/CHANGE [^;]*; //g')" "KEY c1 73; CHAR 002f; KEY 6f 35; CHAR 002f; KEY db 1a; DEAD 00b4; KEY 45 12; CHAR 00e9; KEY c2 7e; CHAR 002e; " ;;
        esac
        ./server/wineserver -k; server_down
    done
done
[ $RC = 0 ] && echo "PASS wayland layout-change" || { echo "FAIL wayland layout-change (logs in $OUT)"; exit 1; }
