#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# dlgtext-check.sh: a password typed in a page like Setup's and OOBE's is the UTF-8 that the logon screen sends (B325).
# Types with a real X keyboard into dlgtext-test.exe; 64 and 32 bit. Not covered: Setup and OOBE themselves, the logon.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL dlgtext-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/dlgtext-out}
export WINEPREFIX=${WINEPREFIX:-/root/dlgtext-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool setxkbmap x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT/display" "$OUT"/typed*
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -O2 -Wall -I"$SELF_DIR/../src/include" -o "$OUT/test${a#*:}.exe" "$SELF_DIR/dlgtext-test.c" -lcomctl32 -luser32 \
        >"$OUT/build.log" 2>&1 || tool_failed "dlgtext-test (${a#*:} bit)" "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
Xvfb -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { "$W/server/wineserver" -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
lab_step boot "$W/wine" wineboot -i; timeout 60 "$W/server/wineserver" -w
FAIL=0
for b in 64 32; do
    "$W/wine" "$OUT/test$b.exe" limits 2>/dev/null | tr -d '\r' >"$OUT/limits$b"
    sed "s/^\(PASS\|FAIL\)/\1 $b bit:/" "$OUT/limits$b"; { [ "$(grep -c ^PASS "$OUT/limits$b")" = 11 ] && ! grep -q ^FAIL "$OUT/limits$b"; } || FAIL=1
    # each word on a keyboard that has its letters: xdotool would else change the layout in the middle of the word
    for word in us:Secret-1 de:Grüße ru:пароль de:10€ pl:łódź es:mañana; do
        setxkbmap "${word%%:*}"; word=${word#*:}; rm -f "$OUT/typed"
        "$W/wine" "$OUT/test$b.exe" type "Z:$OUT/typed" >/dev/null 2>&1 & P=$!
        till 80 'WIN=$(xdotool search --onlyvisible --name "^dlgtext-test$" 2>/dev/null | head -1); [ -n "$WIN" ]' || { echo "FAIL $b bit: no window"; FAIL=1; break; }
        sleep 1; xdotool windowfocus "$WIN"; sleep 0.3; xdotool type --delay 60 "$word"; sleep 0.5; xdotool key Return
        till 40 '[ -s "$OUT/typed" ]'; GOT=$(cat "$OUT/typed" 2>/dev/null)
        [ "$GOT" = "$word" ] && echo "PASS $b bit: typed $word" || { echo "FAIL $b bit: typed $word, read $(printf %s "$GOT" | od -An -tx1 | tr -d '\n')"; FAIL=1; }
        till 40 '! kill -0 $P 2>/dev/null' || { import -window root "$OUT/open-$b.png" 2>/dev/null; "$W/server/wineserver" -k; }
    done
done
[ $FAIL = 0 ] && { echo "PASS dlgtext-check"; exit 0; }
echo "FAIL dlgtext-check"; exit 1
