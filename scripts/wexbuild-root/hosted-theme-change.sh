#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# hosted-theme-change.sh: a Linux program in a Wine frame while the theme changes (BINT-96): Classic, Fluent with modern frames, high
# contrast, Luna, Classic. The frame grows or shrinks around the program, which keeps its size; maximized, the program gets the
# size that maximizing it again gives. After each change the program's picture fills the client area of its frame. No VM.
# SESSION: x11 (default; Xvfb, x11-own-frame-client.c with the window manager's frame) or wayland (headless COMP, foot).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About two minutes.
SESSION=${SESSION:-x11}
THEMES=${THEMES:-Fluent HighContrastBlack Luna Classic}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -n "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
OUT=${OUT:-/root/hostedtheme-out}
export WINEPREFIX=${WINEPREFIX:-/root/hostedtheme-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc x86_64-w64-mingw32-gcc python3 rsvg-convert
[ $SESSION = x11 ] && need_tools Xvfb import || need_tools foot grim wlr-randr
. "$SELF_DIR/lib-stop-mine.sh"
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}/state"
build_pe wex-winctl
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
R=$(mktemp -d /tmp/wex-ht-XXXXXX); chmod 700 "$R"; SPID=
finish() { ./server/wineserver -k; kill_mine_matching app-id=wex-; [ "$SPID" ] && kill $SPID; rm -rf "${R:?}" "${WINEPREFIX:?}"; }
trap finish EXIT
if [ $SESSION = x11 ]; then
    gcc -o "$TOOLS/client" "$SELF_DIR/../x11-own-frame-client.c" -lX11 || exit 2
    Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
    SPID=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display") TITLE=x11own
else
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    mkdir -p "$R/cfg"
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core><placement><policy>center</policy></placement></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
    SPID=$!
    till 40 '[ -S "$R/wex-shell-0" ] && [ -S "$R/wayland-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1 TITLE="Wex theme client"
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
fi
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
dir=$WINEPREFIX/drive_c/windows/Resources/Themes
[ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
themes=$SELF_DIR/../../src/resources/themes
for t in luna:Luna fluent:Fluent; do
    mkdir -p "$dir/${t#*:}"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/${t%:*}-open" "$dir/${t#*:}/${t#*:}.msstyles" >"$OUT/build-${t%:*}.log" 2>&1 ||
        { echo "FAIL the ${t#*:} style does not build"; exit 1; }
done
cp "$themes/Classic.theme" "$themes/Luna.theme" "$themes/HighContrastBlack.theme" "$dir/"
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
if [ $SESSION = x11 ]; then (timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
else (timeout 600 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); fi
sleep 15
ctl() { timeout 30 ./wine "Z:$TOOLS/wex-winctl.exe" "$TITLE" "$@" 2>/dev/null | tr -d '\r'; }
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 7; }
theme Classic
if [ $SESSION = x11 ]; then "$TOOLS/client" "$OUT/state" frame >"$OUT/client.txt" 2>/dev/null &
else (WAYLAND_DISPLAY=wayland-0 foot --title="$TITLE" --app-id=wex-theme -w420x300 -o colors.background=338855 -o cursor.blink=no \
        /usr/bin/sleep 600 >"$OUT/foot.log" 2>&1 &); fi
till 30 'ctl state | grep -q normal' || { echo "FAIL the program has no frame"; exit 1; }
sleep 2
RC=0 n=0
# look WHAT: BOX = the program's picture on the screen, STATE = the frame; the one has to fill the client area of the other
look() {
    n=$((n + 1)); local f=$OUT/$n-${1// /-}.png c
    if [ $SESSION = x11 ]; then import -window root "$f"; else grim "$f"; fi
    BOX=$(python3 - "$f" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); w, h = im.size
mask = Image.new("1", (w, h)); mask.putdata([p == (0x33, 0x88, 0x55) for p in im.getdata()])
b = mask.getbbox(); print(*b) if b else print("none")
PY
)
    STATE=$(ctl state); c=$(sed 's/.* client \([-0-9]* [-0-9]* [-0-9]* [-0-9]*\) .*/\1/' <<<"$STATE")
    # "none" in "none" is no program in no frame: it has ended
    [ "$BOX" != none ] && [ "$BOX" = "$c" ] && echo "PASS $n $1: the program fills its frame ($STATE)" || { RC=1; echo "FAIL $n $1: the program at $BOX, $STATE"; }
}
size() { set -- $BOX; echo "$(($3 - $1))x$(($4 - $2))"; }
same() { [[ $2 != *none* ]] && [ "$2" = "$3" ] && echo "PASS $n $1: $2" || { RC=1; echo "FAIL $n $1: $2, expected $3"; }; }
look "at first"; first=$(size)
for t in $THEMES; do theme $t; look "$t"; same "$t, the program's size" "$(size)" "$first"; done
ctl max >/dev/null; sleep 3; look "maximized"
for t in $THEMES; do
    theme $t; look "maximized $t"; box=$BOX; state=$STATE
    ctl restore >/dev/null; sleep 2; ctl max >/dev/null; sleep 3; look "maximized again $t"
    same "maximized $t, as when maximized again" "$box, $state" "$BOX, $STATE"
done
ctl restore >/dev/null; sleep 3; look "restored"; same "restored, the program's size" "$(size)" "$first"
[ $RC = 0 ] && echo "PASS hosted-theme-change $SESSION" || { echo "FAIL hosted-theme-change $SESSION (pictures in $OUT)"; exit 1; }
