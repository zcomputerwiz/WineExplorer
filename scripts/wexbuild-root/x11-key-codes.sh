#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-key-codes.sh: every key of the main block has the virtual key that Windows gives it in the layout of the country (BINT-138). The
# measure is key-codes-windows11.txt, the program key-codes-probe.c. The rows (ROWS: default all):
#   codes    each layout of the file (LAYOUTS: only these): MapVirtualKeyEx there and back, VkKeyScanEx finds every character on a
#            key that types it, and the keys as they are typed have the same codes and the characters of ToUnicodeEx
#   numpad   the number pad with NumLock on and off, the same on US and German keyboards
#   switch   us,de, changed while the program runs: the keys of the signs, and Ctrl with plus and minus
#   country  Brazil and Portugal, each with a US layout: the program is told the right language
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). BITS: "64 32"; in 32 bits the row codes takes a few
# layouts only. About three minutes. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/key-codes-out}
export WINEPREFIX=${WINEPREFIX:-/root/key-codes-pfx}
ROWS=${ROWS:-codes numpad switch country}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc Xvfb setxkbmap xkbcomp xdotool
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt
gcc -o "$OUT/key-device" "$SELF_DIR/../x11-key-device.c" -lX11 -lXi -ldl || exit 2
for a in x86_64 i686; do $a-w64-mingw32-gcc -o "$OUT/keys-$a.exe" "$SELF_DIR/../key-codes-probe.c" || exit 2; done
export LC_ALL=C.UTF-8 WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV=
trap './server/wineserver -k; [ -z "$SRV" ] || kill $SRV; rm -rf "${WINEPREFIX:?}"' EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.1; done; return 1; }
Xvfb -noreset -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & SRV=$!
till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
KBD="Xvfb keyboard"
layouts() { # LAYOUT [VARIANT]: for both keyboards of Xvfb, the one of xdotool and the one that types here
    setxkbmap -layout "$1" -variant "$2" -option -option grp:alt_shift_toggle &&
    setxkbmap -layout "$1" -variant "$2" -option -option grp:alt_shift_toggle -print |
        xkbcomp -w0 -i "$("$OUT/key-device" "$KBD")" - "$DISPLAY" 2>/dev/null
}
press() { "$OUT/key-device" "$KBD" "$@"; }
RC=0
ok() { echo "PASS $a, $row: $1"; }
bad() { RC=1; echo "FAIL $a, $row: $1"; }
start() { # LOG: the program, in front when it returns
    log=$OUT/$a-$row-$1.txt
    (timeout 100 ./wine "$OUT/keys-$a.exe" "Z:$log" >>"$OUT/wine.err" 2>&1 &)
    till 300 'grep -qs ^READY "$log"' || { bad "$1: the program did not start"; return 1; }
    xdotool windowfocus "$(xdotool search --name '^key codes$' | tail -1)"; sleep 0.3
}
stop() { sleep 0.4; ./server/wineserver -k; ./server/wineserver -w; tr -d '\r' <"$log" >"$log.lf"; mv "$log.lf" "$log"; }
MAIN="10 11 12 13 14 15 16 17 18 19 20 21 24 25 26 27 28 29 30 31 32 33 34 35 38 39 40 41 42 43 44 45 46 47 48 49 51 52 53 54 55 56 57 58 59 60 61 94"
WINEPREFIX=$WINEPREFIX ./wine wineboot -i >/dev/null 2>&1; ./server/wineserver -w

# what the program wrote, against the codes of Windows: one line for each thing that is wrong
check() { # LOG EXPECTED
    awk -v want="$2" 'BEGIN { n = split( want, w ); for (i = 1; i <= n; i++) { split( w[i], p, "=" ); code[p[1]] = p[2] } }
        /^scan 39/ { next }
        /^scan/ { if ($4 != code[$2]) print "scan " $2 " is " $4 ", on Windows " code[$2]
                  if ($6 != $2) print "code " $4 " goes back to scan " $6 ", not " $2
                  seen++ }
        # a dead key goes to the input method, which answers with the accent as scan code 78. After an answer of two letters (Arabic,
        # lam with alef) each key comes as VK_PROCESSKEY first and then with its own code, also without the codes of BINT-138
        /^key/ && $2 != "39" && $2 != "78" && $3 != "e5" { typed[$2] = 1; if ($3 != code[$2]) print "typed: scan " $2 " is " $3 ", on Windows " code[$2] }
        END { if (seen != 48) print seen " of 48 keys"; n = 0; for (i in typed) n++; if (n < 42) print n " of 48 keys typed" }' "$1"
}

row_codes() {
    local layout klid want l v few=" us gb de ch fr br dk hu "
    while read -r layout klid want; do
        case $layout in '#'*|'') continue ;; esac
        if [ -n "$LAYOUTS" ]; then case " $LAYOUTS " in *" $layout "*) ;; *) continue ;; esac
        elif [ $a = i686 ]; then case $few in *" $layout "*) ;; *) continue ;; esac; fi
        l=${layout%%:*}; v=; [ "$l" = "$layout" ] || v=${layout#*:}
        layouts $l "$v" || { bad "$layout: setxkbmap"; continue; }
        start ${layout/:/-} || continue
        xdotool key --delay 10 $(for k in $MAIN; do echo $k 65; done)  # a space after each key: it ends a dead key
        stop
        wrong=$(check "$log" "$want")
        if [ -z "$wrong" ]; then ok "$layout has the codes of $klid"; else bad "$layout, $klid:"; echo "$wrong" | head -6 | sed 's/^/       /'; fi
    done <"$SELF_DIR/../key-codes-windows11.txt"
}

row_numpad() {
    local l first=
    # with NumLock 7 8 9 - 4 5 6 + 1 2 3 0 and the point, without it the arrows
    local want="47 67;48 68;49 69;4a 6d;4b 64;4c 65;4d 66;4e 6b;4f 61;50 62;51 63;52 60;53 6e;47 24;48 26;49 21;4a 6d;4b 25;4c 0c;4d 27;4e 6b;4f 23;50 28;51 22;52 2d;53 2e;"
    for l in us de; do
        layouts $l; start $l || continue
        xdotool key 77; xdotool key --delay 15 79 80 81 82 83 84 85 86 87 88 89 90 91; xdotool key 77; xdotool key --delay 15 79 80 81 82 83 84 85 86 87 88 89 90 91
        stop
        got=$(awk '/^key/ && $2 != "45" { printf "%s %s;", $2, $3 }' "$log")
        [ "$got" = "$want" ] && ok "$l" || { bad "$l"; echo "       got      $got"; echo "       expected $want"; }
    done
}

row_switch() {
    # the two dead keys of the German layout are not in it. The keys left of Backspace, right of P, right of L, before 1, beside Return and beside the right Shift key; Ctrl and + -
    local us="0c bd;0d bb;1a db;1b dd;27 ba;28 de;29 c0;2b dc;35 bf;" de="0c db;1a ba;1b bb;27 c0;28 de;2b bf;35 bd;" keys="20 21 34 35 47 48 49 51 61" k
    layouts us,de; press 50; start us-de || return
    for k in $keys; do press $k; press 65; done; press 37 21; press 37 20; sleep 0.3
    press 64 50; sleep 1; for k in $keys; do press $k; press 65; done; press 37 35; press 37 61; sleep 0.3
    press 64 50; sleep 1; for k in $keys; do press $k; press 65; done; press 37 21; press 37 20
    stop
    got=$(awk '/^key/ && $2 != "39" && $2 != "38" && $2 != "78" { printf "%s %s;", $2, $3 }' "$log")
    want="${us}0d bb;0c bd;${de}1b bb;35 bd;${us}0d bb;0c bd;"
    [ "$got" = "$want" ] && ok "US, German and US again, Ctrl with plus and minus" || { bad "US, German and US again"; echo "       got      $got"; echo "       expected $want"; }
}

row_country() {
    local c
    for c in "br 0416" "pt 0816"; do
        layouts ${c% *},us; start ${c% *} || continue; stop
        got=$(sed -n 's/^layout ....//p' "$log" | head -1)
        [ "$got" = "${c#* }" ] && ok "$c" || bad "${c% *} is $got, not ${c#* }"
    done
}

for b in ${BITS:-64 32}; do
    [ "$b" = 64 ] && a=x86_64 || a=i686
    for row in $ROWS; do row_$row; done
done
[ $RC = 0 ] && echo PASS || echo FAIL
exit $RC
