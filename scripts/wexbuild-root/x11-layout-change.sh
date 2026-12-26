#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-layout-change.sh: the user has two keyboard layouts and changes between them with Alt+Shift, which the X server does; which
# keys, characters and messages programs get, and who may change the layout (B345). As measured on Windows 11
# (keyboard-layout-probe.c). The rows (ROWS: default all):
#   german   us,de there and back: the message, Y and Z, Ctrl+C, Ctrl+V, Alt+F, AltGr+Q, a dead key and E
#   russian  the same with us,ru: the keys of Ctrl+C, Ctrl+V and Alt+F are the same ones in a layout without Latin letters
#   cyrillic Russian as the only layout: the same keys as in the row above, Ctrl+C too (BINT-93)
#   one      a single layout: the list has the user's, another is refused, no message
#   set      the program in front activates German: the session has it, so the X server too
#   onfocus  a program does when its window gets the focus, which is before the X server gives it the keyboard
#   behind   one behind does: only its thread has it, until it comes to the front; the front one and an indicator hear of a change
#   other    a program of another Wine (another user) that is in front there, while this one's window has the keyboard; then it gets it
#   desktop  a program on a desktop that is not shown (as those of session 0)
#   nofocus  the window in front has no focus window: no message, the layout is right
#   keys     a program that asks for keyboard messages only
#   late     one that has not read its messages yet when the user changes the layout after the keyboard's map: the change stays
#   started  a program started after the change has the new layout, without a message
#   remap    the second layout is taken away while it is active
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end, as is $WINEPREFIX-other). BITS: "64 32".
# The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/layout-out}
export WINEPREFIX=${WINEPREFIX:-/root/layout-pfx}
OTHER=$WINEPREFIX-other
ROWS=${ROWS:-german russian cyrillic one set onfocus behind other desktop nofocus keys late started remap}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
for p in "$WINEPREFIX" "$OTHER"; do [ ! -e "$p" ] || { echo "refusing to run: $p exists (it is made new and removed)"; exit 2; }; done
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb setxkbmap xkbcomp xdotool
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt "${OUT:?}"/*.go "${OUT:?}/display"
gcc -o "$OUT/key-device" "$SELF_DIR/../x11-key-device.c" -lX11 -lXi -ldl || exit 2
for a in x86_64 i686; do $a-w64-mingw32-gcc -o "$OUT/layout-$a.exe" "$SELF_DIR/../layout-switch-probe.c" -mwindows || exit 2; done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV=
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
server_down() { [ -z "$SRV" ] || { kill $SRV; wait $SRV; } 2>/dev/null; SRV=; }
programs_down() { ./server/wineserver -k; WINEPREFIX=$OTHER ./server/wineserver -k; }
finish() { programs_down; server_down; rm -rf "${WINEPREFIX:?}" "${OTHER:?}"; }
trap finish EXIT
KBD="Xvfb keyboard"
server_up() { # LAYOUTS
    rm -f "${OUT:?}/display"
    Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & SRV=$!
    till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display")
    layouts "$1"
}
layouts() { # for both keyboards of Xvfb: the one of xdotool and the one that types here
    setxkbmap -layout "$1" -option -option grp:alt_shift_toggle
    setxkbmap -layout "$1" -option -option grp:alt_shift_toggle -print | xkbcomp -w0 -i "$("$OUT/key-device" "$KBD")" - "$DISPLAY" 2>/dev/null
}
press() { "$OUT/key-device" "$KBD" "$@"; }
# X keycodes: 29 Y, 52 Z, 37 Ctrl, 54 C, 55 V, 64 Alt, 41 F, 108 AltGr, 24 Q, 21 the key left of Backspace, 26 E, 50 Shift
change() { press 64 50; sleep 0.7; }
typing() { press 29; press 52; press 37 54; press 37 55; press 64 41; press 108 24; press 21; press 26; sleep 0.5; }
group() { "$OUT/key-device" --group; }
US="KEY 59 15; CHAR 0079; KEY 5a 2c; CHAR 007a; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0066; KEY 51 10; SYSCHAR 0071; KEY bb 0d; CHAR 003d; KEY 45 12; CHAR 0065; "
DE="KEY 5a 15; CHAR 007a; KEY 59 2c; CHAR 0079; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0066; KEY e4 38; KEY 51 10; CHAR 0040; KEY fc 78; CHAR 00e9; "
RU="KEY 59 15; CHAR 043d; KEY 5a 2c; CHAR 044f; KEY 43 2e; CHAR 0003; KEY 56 2f; CHAR 0016; KEY 46 21; SYSCHAR 0430; KEY 51 10; SYSCHAR 0439; KEY bb 0d; CHAR 003d; KEY 45 12; CHAR 0443; "
RC=0
is() { # WHAT GOT EXPECTED
    if [ "$2" = "$3" ]; then echo "PASS $a, $row: $1"; else RC=1; echo "FAIL $a, $row: $1"; echo "       got      $2"; echo "       expected $3"; fi
}
start() { # LOG WORD...: in front when it returns
    local log=$OUT/$a-$row-$1.txt at=300 w; shift
    for w in "$@"; do case $w in x=*) at=$((${w#x=} + 100)) ;; esac; done
    (timeout 120 ./wine "Z:$OUT/layout-$a.exe" 90 "Z:$log" "$@" >>"$OUT/wine.err" 2>&1 &)
    till 300 "grep -qs ^READY '$log'" || { RC=1; echo "FAIL $a, $row: the program did not start"; }
    front $at; press 50; sleep 0.7
}
front() { xdotool mousemove $1 300 click 1; sleep 0.7; }
go() { touch "$OUT/$a-$row-$1.txt.go"; till 50 "grep -qs ^SET '$OUT/$a-$row-$1.txt'"; sleep 0.5; }
# what the log has got since the last call for it. A new map of the keyboard asks the program for the layout it has: not of interest
declare -A SEEN
new() { # LOG: sets GOT
    local log=$OUT/$a-$row-$1.txt n
    n=$(wc -l <"$log")
    GOT=$(tr -d '\r' <"$log" | sed -n "$((${SEEN[$log]:-0} + 1)),${n}p" | grep -v "^REQUEST" | sed 's/$/;/' | tr '\n' ' ')
    SEEN[$log]=$n
}
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
server_up us
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
# one virtual desktop for all programs, as in a session; each explorer /desktop= would make its own
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer' /v Desktop /t REG_SZ /d layout /f
lab_step reg-size ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops' /v layout /t REG_SZ /d 1280x800 /f
timeout 30 ./server/wineserver -w
server_down
cp -a "$WINEPREFIX" "$OTHER"
for bits in ${BITS:-64 32}; do
    a=x86_64; [ $bits = 64 ] || a=i686
    for row in $ROWS; do
        case $row in one) server_up us ;; russian) server_up us,ru ;; cyrillic) server_up ru ;; *) server_up us,de ;; esac
        case $row in
        german|russian)
            if [ $row = german ]; then second=04070407 cs=00 text=$DE; else second=04190419 cs=cc text=$RU; fi
            start p; new p; is "the list" "$GOT" "READY 04090409 2: 04090409 $second; "
            typing; new p; is "the keys at first" "$GOT" "$US"
            change; new p; is "the change" "$GOT" "CHANGE $cs $second; "
            typing; new p; is "the keys after it" "$GOT" "$text"
            change; new p; is "the change back" "$GOT" "CHANGE 00 04090409; "
            typing; new p; is "the keys after that" "$GOT" "$US" ;;
        cyrillic) start p; new p; typing; new p; is "the keys" "$GOT" "$RU" ;;
        one)
            start p set=04070407; new p; is "the list" "$(echo "$GOT" | sed 's/CHANGE 00 04090409; //g')" "READY 04090409 1: 04090409; "
            typing; new p; is "the keys" "$(echo "$GOT" | sed 's/CHANGE 00 04090409; //g')" "$US"
            go p; new p; is "German is refused" "$GOT" "SET 00000000, now 04090409; " ;;
        set)
            start p set=04070407; new p; go p; new p; is "it takes German" "$GOT" "CHANGE 00 04070407; SET 04090409, now 04070407; "
            is "the layout of the X server" "$(group)" 1
            typing; new p; is "the keys" "$GOT" "$DE" ;;
        onfocus)
            start p onfocus=04070407; new p; is "it has German" "$GOT" "CHANGE 00 04070407; READY 04070407 2: 04090409 04070407; "
            is "the layout of the X server" "$(group)" 1 ;;
        behind)
            start p set=04070407; start q x=600 ask; new p; new q
            is "an indicator at first" "$GOT" "READY 04090409 2: 04090409 04070407; LAYOUT 04090409; "
            go p; new p; is "it takes German behind" "$GOT" "SET 04090409, now 04070407; "
            is "the layout of the X server" "$(group)" 0
            new q; is "the one in front" "$GOT" ""
            front 300; new p; is "it comes to the front" "$GOT" "CHANGE 00 04090409; "
            change; new p; is "a change in front" "$GOT" "CHANGE 00 04070407; "
            new q; is "an indicator behind" "$GOT" "LAYOUT 04070407; "
            front 700; new q; is "the other one comes to the front" "$GOT" "CHANGE 00 04070407; " ;;
        other)
            start p set=04070407; new p
            (export WINEPREFIX=$OTHER; start q x=600 set=04070407)
            log=$OUT/$a-$row-p.txt; go p; new p; is "it takes German without the keyboard" "${GOT#CHANGE 00 04070407; }" "SET 04090409, now 04070407; "
            is "the layout of the X server" "$(group)" 0
            go q; is "the one with the keyboard takes German" "$(group)" 1
            change; is "back to the first" "$(group)" 0
            xdotool windowfocus "$(xdotool search --name '^layout switch$' | tail -1)"; sleep 1
            is "the other gets the keyboard, with its layout" "$(group)" 1 ;;
        desktop)
            (timeout 120 ./wine "Z:$OUT/layout-$a.exe" 90 "Z:$OUT/$a-$row-q.txt" desktop set=04070407 >>"$OUT/wine.err" 2>&1 &)
            till 300 "grep -qs ^READY '$OUT/$a-$row-q.txt'"
            start p; new p; go q; is "it asked for German" "$(grep -c ^SET "$OUT/$a-$row-q.txt")" 1
            is "the layout of the X server" "$(group)" 0
            new p; is "the one in front" "$GOT" "" ;;
        nofocus)
            start p nofocus; change; new p
            is "a change" "$GOT" "READY 04090409 2: 04090409 04070407; OWN 04090409; OWN 04070407; " ;;
        keys)
            start p keys; new p; change; new p; is "the change" "$GOT" "CHANGE 00 04070407; "
            typing; new p; is "the keys" "$GOT" "$DE" ;;
        late)
            start p late; layouts us,de; press 50; sleep 1; change; is "the user takes German" "$(group)" 1
            go p; sleep 1; is "it reads its messages, and German stays" "$(group)" 1 ;;
        started)
            press 50; change; is "the layout of the X server" "$(group)" 1
            start p; new p; is "its layout" "$GOT" "READY 04070407 2: 04090409 04070407; "
            typing; new p; is "the keys" "$GOT" "$DE" ;;
        remap)
            start p; change; new p; layouts us; press 50; sleep 1; new p
            is "the layout goes" "$(echo "$GOT" | cut -d';' -f1)" "CHANGE 00 04090409"
            typing; new p; is "the keys" "$(echo "$GOT" | sed 's/CHANGE 00 04090409; //g')" "$US" ;;
        esac
        programs_down; server_down
    done
done
if [ $RC = 0 ]; then echo "PASS x11-layout-change"; else echo "FAIL x11-layout-change"; fi
exit $RC
