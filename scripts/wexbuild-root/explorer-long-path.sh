#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# explorer-long-path.sh: explorer.exe takes paths of any length on its command line. One that is too long for the shell opens the
# window that explorer.exe opens without a path; one that just fits opens its folder. X11 session, no VM.
# W: the Wine build under test. OUT, WINEPREFIX. The last line is PASS or FAIL. Two minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/longpath-out}; export WINEPREFIX=${WINEPREFIX:-/root/longpath-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd); TOOLS=${TOOLS:-$OUT/tools}
. "$SELF_DIR/lib-lab-tools.sh"; . "$SELF_DIR/lib-session.sh"
own_x11_dir "$@"
mkdir -p "$OUT" "$TOOLS"; unset WAYLAND_DISPLAY DISPLAY WAYLAND; session_tools; need_tools import
x86_64-w64-mingw32-gcc -O2 -municode -o "$TOOLS/focus.exe" "$SELF_DIR/../folder-focus-probe.c" >"$OUT/build.log" 2>&1 || tool_failed focus "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" XDG_DATA_HOME=$OUT/data
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
probe() { timeout 30 ./wine "Z:$TOOLS/focus.exe" "$@" 2>/dev/null | tr -d '\r'; }
session_start 1280 800; cd "$W" || exit 2
trap './server/wineserver -k; session_stop' EXIT
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d $(session_driver) /f
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
session_shell 1280 800; sleep 12
long() { printf "%$1s" | tr ' ' "${2:-x}"; }
# title ARGUMENTS: the title of the folder window that they open; it is closed again
title() {
    local i t=
    (timeout 60 ./wine explorer.exe "$@" >>"$OUT/explorer.log" 2>&1 7>&- &)
    for i in $(seq 20); do t=$(probe title); [ "$t" ] && break; sleep 0.5; done
    echo "${t:-no window}"
    for i in 1 2 3 4 5 6; do [ "$(probe title)" ] || break; probe press 204; sleep 1; done
}
plain=$(title); [ "$plain" != "no window" ] || { echo "FAIL explorer.exe without a path opens no window"; exit 1; }
# C:\ + 250 characters + \ + 5: 259, the longest path that fits
name=$(long 250 n); mkdir -p "$WINEPREFIX/drive_c/$name/short"
t=$(title "C:\\$name\\short"); [ "$t" = short ] && ok "a path of 259 characters: its folder" || bad "a path of 259 characters: $t"
for n in 260 300 600 3000 30000; do
    for form in "" "/e," "/root," "/select,"; do
        t=$(title "${form}C:\\$(long $((n - 3)))"); [ "$t" = "$plain" ] && ok "$n characters ${form:+after $form }: $t" || bad "$n characters ${form:+after $form }: $t, not $plain"
    done
    t=$(title "C:\\with blanks $(long $((n - 15)))"); [ "$t" = "$plain" ] && ok "$n characters in quotes: $t" || bad "$n characters in quotes: $t, not $plain"
done
t=$(title "/e,C:\\$name\\short"); [ "$t" = short ] && ok "a folder that fits, after all these" || bad "a folder that fits, after all these: $t"
[ $RC = 0 ] && echo "PASS explorer-long-path" || echo "FAIL explorer-long-path"
exit $RC
