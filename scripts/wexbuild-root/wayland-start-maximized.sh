#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-start-maximized.sh: windows that start maximized, or minimized to be maximized, come up on their own monitor and are
# restored to their place in the Wayland session (BINT-115), without a VM: headless wexcomp with two outputs, explorer /shell,
# start-maximized-probe.c, which does the checks.
# COMP and W: the compositor and the wow64 build under test. PROBE_CC: i686-w64-mingw32-gcc for a 32-bit program. OUT: a
# folder that does not exist yet; the prefix goes there and is removed at the end. The last line is PASS or FAIL. About three minutes.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlstartmax-out}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools wlr-randr grim convert "$PROBE_CC"
R=$OUT/run; mkdir -p "$R/cfg"; chmod 700 "$R"
"$PROBE_CC" -O2 -municode -o "$OUT/probe.exe" "$SELF_DIR/../start-maximized-probe.c" -luser32 -lgdi32 || exit 2
export WINEPREFIX=$OUT/pfx XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=2
export WEX_SHELL_SOCKET=wex-shell-0 WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { watch_lines "$OUT/comp.log"; (cd "$W" && ./server/wineserver -k; timeout 30 ./server/wineserver -w); rm -rf "${OUT:?}/pfx"; kill $CPID 2>/dev/null; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 --scale 1
wlr-randr --output HEADLESS-2 --on --custom-mode 1024x768 --pos 1280,0 --scale 1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
(timeout 400 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 12
# the compositor is stopped for two seconds at each line "busy"
(for n in 1 2 3 4 5; do till 800 '[ "$(grep -c "^busy" "$OUT/probe.txt")" -ge '$n' ]' && kill -STOP $CPID && sleep 2; kill -CONT $CPID; done) 2>/dev/null &
# what is on the screen: the maximized window's red on the monitor it was moved to, and only there
red() { [ "$(convert "$OUT/look$1.png" -crop 1x1+$2+$3 -depth 8 txt:- | grep -io '#[0-9a-f]\{6\}' | head -1)" = '#C80000' ]; }
(for n in 1 0 small full late-full late-small held-small held-full limit larger; do till 800 'grep -q "^look '$n'" "$OUT/probe.txt"' && sleep 1.5 && grim "$OUT/look$n.png"; done) 2>/dev/null &
timeout 330 ./wine "$OUT/probe.exe" >"$OUT/probe.txt" 2>"$OUT/probe.err"; RC=$?
tr -d '\r' <"$OUT/probe.txt" >"$OUT/checks.txt"
grep '^PASS\|^FAIL' "$OUT/checks.txt"
red 1 1300 50 && red 1 2290 750 && ! red 1 640 400 && echo "PASS the moved window is seen on the second monitor" ||
    { RC=1; echo "FAIL the moved window is not seen on the second monitor"; }
red 0 20 50 && red 0 1260 750 && ! red 0 1800 400 && echo "PASS moved back it is seen on the first" || { RC=1; echo "FAIL moved back it is not seen on the first"; }
# own_size NAME, a point in the window and one that it does not cover
own_size() { red $1 $2 $3 && ! red $1 $4 $5 && echo "PASS own size, $1: it is seen like that" || { RC=1; echo "FAIL own size, $1: it is not seen like that"; }; }
own_size small 400 400 900 600; own_size full 1260 750 1800 400; own_size late-full 1260 750 1800 400; own_size late-small 400 400 900 600
own_size held-small 400 400 900 600; own_size held-full 1260 750 1800 400
own_size limit 650 450 900 600; own_size larger 1000 700 1200 700
[ "$(tail -1 "$OUT/checks.txt")" = end ] || { RC=1; echo "FAIL the program did not come to its end"; }
[ "$(grep -c '^PASS' "$OUT/checks.txt")" = 80 ] || { RC=1; echo "FAIL not all 80 checks passed"; }
[ $RC = 0 ] && echo "PASS wayland start-maximized" || echo "FAIL wayland start-maximized"
exit $RC
