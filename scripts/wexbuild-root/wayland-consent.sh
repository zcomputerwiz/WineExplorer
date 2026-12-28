#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-consent.sh: the desktop WinSta0\Winlogon has the screen and the input alone in the Wayland session (BINT-103), with
# Wine's driver and a stand-in for the broker (consent-hold-probe.c), without a VM: the compositor under test runs inside another
# one, which gives it real keys and buttons and takes the pictures. In the system group: the rest of the screen is dimmed, keys
# and clicks are the prompt's, a picture of the screen is refused; it ends with the prompt, also when that is killed. Without the
# group the prompt is shown as well, not dimmed, and the log says so.
# W: the wow64 build. COMP: a build of wexcomp that reads /run/wex-consent-test/sysrun.conf (wexcomp's tests/wex/run-consent.sh
# says how). OUTER: the compositor around it, default COMP. PROBE_CC: i686-w64-mingw32-gcc for 32-bit programs. OUT: a folder
# that does not exist yet; nothing in it is removed. As root. The last line is PASS or FAIL. About a minute.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlconsent-out}; OUTER=${OUTER:-$COMP}; CONF=/run/wex-consent-test; GROUP=games
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
[ "$(id -u)" = 0 ] || { echo "refusing to run: needs root"; exit 2; }
[ ! -e "$OUT" ] || { echo "refusing to run: $OUT exists (it is made new)"; exit 2; }
[ ! -e "$CONF" ] || { echo "refusing to run: $CONF exists (another run?)"; exit 2; }
grep -qa "$CONF/sysrun.conf" "$COMP" || { echo "refusing to run: $COMP is not a build for this test (see above)"; exit 2; }
PROBE_CC=${PROBE_CC:-x86_64-w64-mingw32-gcc}
need_tools grim wlr-randr setpriv python3 foot "$PROBE_CC"
R=$OUT/run; TOOLS=$OUT/tools; mkdir -p "$R/cfg" "$TOOLS"; mkdir -m 700 "$R/outer" "$R/inner"
build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon
build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h
"$PROBE_CC" -O2 -municode -o "$OUT/probe.exe" "$SELF_DIR/../consent-hold-probe.c" -lgdi32 -luser32 || exit 2
export WINEPREFIX=$OUT/pfx WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_RENDERER_ALLOW_SOFTWARE=1 WEX_SHELL_SOCKET=wex-shell-0
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
echo '<?xml version="1.0"?><labwc_config><core><decoration>none</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
mkdir -m 755 "$CONF" || { echo "refusing to run: another run has $CONF"; exit 2; }   # one at a time: it kills prompts by name
echo "group=$GROUP" >"$CONF/sysrun.conf"; chmod 644 "$CONF/sysrun.conf"
PIDS=()
finish() { watch_lines "$OUT/inner.log"; (cd "$W" && XDG_RUNTIME_DIR=$R/inner ./server/wineserver -k; timeout 30 ./server/wineserver -w); rm -rf "${OUT:?}/pfx"; kill "${PIDS[@]}" 2>/dev/null; rm -f "$CONF/sysrun.conf"; rmdir "$CONF"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
XDG_RUNTIME_DIR=$R/outer WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 "$OUTER" -C "$R/cfg" >"$OUT/outer.log" 2>&1 & PIDS+=($!)
till 80 '[ -S "$R/outer/wayland-0" ]' || { echo "FAIL no outer compositor"; exit 1; }
out() { XDG_RUNTIME_DIR=$R/outer WAYLAND_DISPLAY=wayland-0 "$@"; }
XDG_RUNTIME_DIR=$R/outer WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --scale 1; sleep 0.5
XDG_RUNTIME_DIR=$R/inner WLR_BACKENDS=wayland WAYLAND_DISPLAY=$R/outer/wayland-0 "$COMP" -d -C "$R/cfg" >"$OUT/inner.log" 2>&1 & PIDS+=($!)
till 80 '[ -S "$R/inner/wex-shell-0" ]' || { echo "FAIL no compositor"; tail -5 "$OUT/inner.log"; exit 1; }
export XDG_RUNTIME_DIR=$R/inner WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 12
RC=0
say() { [ "$1" = 0 ] && echo "PASS $2" || { RC=1; echo "FAIL $2"; }; }
has() { tr -d '\r' <"$OUT/$1.txt" 2>/dev/null | grep -qx "$2"; }
count() { tr -d '\r' <"$OUT/$1.txt" 2>/dev/null | grep -cx "$2"; }
type() { out "$TOOLS/vkey-client" s50 d$1 s50 u$1 s300; }                      # 45 is X, 16 is Q
click() { out "$TOOLS/wex-vpointer" 1280 800 move $1 $2 sleep 100 down sleep 50 up sleep 300 >/dev/null; }
# look NAME WHAT: a picture of what the user sees: the program's blue and the prompt's red, full or half
look() {
    sleep 1; out grim "$OUT/$1.png"
    python3 - "$OUT/$1.png" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); blue, red = im.getpixel((400, 400)), im.getpixel((1000, 500))   # not where the pointer is
def name(c, full):
    for word, f in (("full", 1), ("half", 2)):
        if all(abs(a - b // f) <= 3 for a, b in zip(c, full)): return word
    return "none"
print("blue", name(blue, (64, 96, 128)), "red", name(red, (192, 32, 32)))
PY
}
seen() { local got; got=$(look "$1"); [ "$got" = "$2" ]; say $? "$3: $got"; }

(timeout 200 ./wine "$OUT/probe.exe" program >"$OUT/program.txt" 2>"$OUT/program.err" &)
till 80 'has program "program: active"'; seen before "blue full red none" "before"
click 300 300; type 45; has program "program: click" && has program "program: key x"; say $? "before: the program gets click and key"

for how in quit killed; do
    setpriv --regid $GROUP --clear-groups timeout 100 ./wine "$OUT/probe.exe" broker >"$OUT/$how.txt" 2>"$OUT/$how.err" &
    till 80 'has $how "prompt: active"'; say $? "$how: the prompt is there and active"
    grep -q "has the screen and the input alone" "$OUT/$how.err"; say $? "$how: the log says that it is protected"
    seen $how "blue half red full" "$how: all but the prompt is dimmed"
    b=$(count program "program: click"); k=$(count program "program: key x")
    click 300 300; type 45
    [ "$(count program "program: click") $(count program "program: key x")" = "$b $k" ]; say $? "$how: the program behind it gets neither click nor key"
    has $how "prompt: key x"; say $? "$how: the key is the prompt's"
    click 900 420; has $how "prompt: click"; say $? "$how: a click on the prompt is its own"
    timeout 10 grim "$OUT/refused.png" 2>/dev/null; [ $? != 0 ]; say $? "$how: a program gets no picture of the screen"
    if [ $how = quit ]; then type 16; else pkill -9 -f 'probe.exe" prompt|probe.exe prompt'; fi
    till 40 'has $how "broker: end"'; say $? "$how: the broker goes on"
    seen $how-after "blue full red none" "$how: the screen is as before"
    type 45; [ "$(count program "program: key x")" = $((k + 1)) ]; say $? "$how: the key is the program's again"
    ! has program "program: not active"; say $? "$how: the program was the active window all the time"
    timeout 10 grim "$OUT/$how-picture.png" 2>/dev/null; say $? "$how: a picture of the screen again"
done

# the program that the broker starts after the answer
setpriv --regid $GROUP --clear-groups timeout 100 ./wine "$OUT/probe.exe" broker start >"$OUT/yes.txt" 2>"$OUT/yes.err" &
till 80 'has yes "prompt: active"'; sleep 1; k=$(count program "program: key x"); type 16
till 40 'has yes "started: active"'; say $? "yes: the started program is in front"
sleep 1; type 45; has yes "started: key x" && [ "$(count program "program: key x")" = $k ]; say $? "yes: and has the keyboard"
type 16; till 40 'has yes "broker: end"'; sleep 1; type 45
[ "$(count program "program: key x")" = $((k + 1)) ]; say $? "yes: when it ends, the program from before has it"

# over a full-screen Linux program; and how long the screen stays dimmed after the answer
(WAYLAND_DISPLAY=wayland-0 foot --fullscreen -o colors.background=338855 sh -c "stty raw -echo; exec cat >'$OUT/foot-keys.txt'" >"$OUT/foot.log" 2>&1 &)
feet() { stat -c %s "$OUT/foot-keys.txt" 2>/dev/null || echo 0; }
at() { out grim -g "$1 1x1" -t ppm - 2>/dev/null | tail -c 3 | od -An -tu1 | xargs; }   # the colour there, red green blue
till 40 '[ "$(at 400,400)" = "51 136 85" ]'; type 45; [ "$(at 400,400) $(feet)" = "51 136 85 1" ]; say $? "full screen: the Linux program covers the screen and has the keyboard"
setpriv --regid $GROUP --clear-groups timeout 100 ./wine "$OUT/probe.exe" broker >"$OUT/full.txt" 2>"$OUT/full.err" &
till 80 'has full "prompt: active"'; say $? "full screen: the prompt is there and active"
sleep 1; out grim "$OUT/full.png"; got="$(at 400,400), $(at 1000,500)"
[ "$got" = "26 68 43, 192 32 32" ] || [ "$got" = "25 68 42, 192 32 32" ]; say $? "full screen: the prompt is over it, and it is dimmed ($got)"
type 45; has full "prompt: key x" && [ "$(feet)" = 1 ]; say $? "full screen: the key is the prompt's"
from=$(date +%s%3N); (out "$TOOLS/vkey-client" s10 d16 s20 u16 s300 &); till 200 '[ "$(at 400,400)" = "51 136 85" ]'; ms=$(($(date +%s%3N) - from))
[ $ms -le 1000 ]; say $? "full screen: as before $ms ms after the answer"
till 40 'has full "broker: end"'; sleep 0.5; type 45; [ "$(feet)" = 2 ]; say $? "full screen: the key is the Linux program's again"
pkill -f "$OUT/foot-keys.txt"; sleep 1
click 300 300   # the Windows program in front again

timeout 100 ./wine "$OUT/probe.exe" broker >"$OUT/plain.txt" 2>"$OUT/plain.err" &
till 80 'has plain "prompt: active"'; say $? "without the group: the prompt is there and active"
grep -q "WITHOUT protection" "$OUT/plain.err"; say $? "without the group: the log says that it is not protected"
seen plain "blue full red full" "without the group: nothing is dimmed"
type 45; has plain "prompt: key x"; say $? "without the group: the prompt gets the key"
type 16; till 40 'has plain "broker: end"'; say $? "without the group: it ends"
k=$(count program "program: key x"); type 45; echo "NOTE without the group: $(($(count program "program: key x") - k)) of 1 keys to the program before a click"
k=$(count program "program: key x"); click 300 300; type 45; [ "$(count program "program: key x")" = $((k + 1)) ]; say $? "without the group: after a click the program gets the key"
for p in "${PIDS[@]}"; do kill -0 $p 2>/dev/null || { RC=1; echo "FAIL a compositor is gone"; }; done
[ $RC = 0 ] && echo "PASS wayland consent" || echo "FAIL wayland consent"
exit $RC
