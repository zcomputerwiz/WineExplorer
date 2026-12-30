#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# print-screen.sh: with the shell running, Print Screen puts the screen on the clipboard, Alt+Print Screen the active window, a
# program that has the key as its hot key gets it alone, and the screen is gray behind Log Off (BINT-180). A quick Alt+X is one also
# while a keyboard hook is slow (hook-key-order.c, BGFX-26). The same checks in both
# sessions: SESSION=x11 (default) or wayland. W: the Wine build under test, COMP: the compositor (wayland). OUT, WINEPREFIX (made
# new, removed at the end). The last line is PASS or FAIL. Under a minute.
SESSION=${SESSION:-x11}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP names the compositor under test"; exit 2; }
OUT=${OUT:-/root/printscreen-out}
export WINEPREFIX=${WINEPREFIX:-/root/printscreen-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.ppm "${OUT:?}"/*.txt "$OUT/display"
if [ $SESSION = x11 ]; then need_tools Xvfb xdotool import; else need_tools gcc wayland-scanner grim wlr-randr; build_wl vkey-client virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1-client-protocol.h -lxkbcommon; fi
need_tools python3 x86_64-w64-mingw32-gcc
x86_64-w64-mingw32-gcc -municode -o "$OUT/order.exe" "$SELF_DIR/../hook-key-order.c" -lgdi32 -luser32 || exit 2
x86_64-w64-mingw32-gcc -municode -o "$OUT/read.exe" "$SELF_DIR/../screen-read-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset DISPLAY WAYLAND_DISPLAY
R=$(mktemp -d /tmp/wex-print-XXXXXX); chmod 700 "$R"
finish() { (cd "$W" && ./server/wineserver -k); kill $SPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
if [ $SESSION = x11 ]; then
    Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display"); DESKTOP=/desktop=Default,1280x800
    screen() { import -window root -depth 8 "ppm:$1"; }
    key() { case $1 in alt+x) xdotool keydown alt keydown x keyup x keyup alt ;; *) xdotool key "$1" ;; esac; }
else
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    export WLR_RENDERER_ALLOW_SOFTWARE=1
    mkdir -p "$R/cfg"
    echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/server.log" 2>&1 & SPID=$!
    till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/server.log"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1; DESKTOP=
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
    screen() { grim -t ppm -o HEADLESS-1 "$1"; }
    # evdev codes: Print Screen 99, Alt 56, X 45, Esc 1
    key() { case $1 in alt+Print) set -- d56 ma d99 u99 u56 m0 ;; alt+x) set -- d56 ma d45 u45 u56 m0 ;; Print) set -- d99 u99 ;; Escape) set -- d1 u1 ;; esac; "$TOOLS/vkey-client" s100 "$@" s100; }
fi
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d $SESSION /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
cat >"$OUT/pictures.py" <<'EOF'
import struct, sys

def ppm(name):
    f = open(name, 'rb')
    assert f.readline() == b'P6\n'
    line = f.readline()
    while line.startswith(b'#'): line = f.readline()
    w, h = map(int, line.split())
    f.readline()
    return w, h, f.read()

what, *args = sys.argv[1:]
if what == 'paper':    # a wallpaper with colours everywhere
    rows = b''.join(b''.join(bytes((x // 5 & 255, 255 - y // 4, x + y & 255)) for x in range(1280)) for y in range(800))
    open(args[0], 'wb').write(b'BM' + struct.pack('<IHHI', 54 + len(rows), 0, 0, 54) +
                              struct.pack('<IiiHHIIiiII', 40, 1280, 800, 1, 24, 0, len(rows), 0, 0, 0, 0) + rows)
elif what == 'same':   # CLIP SCREEN [L T R B]: the first is that part of the second; the clock may differ
    (w, h, a), (sw, sh, s) = ppm(args[0]), ppm(args[1])
    l, t, r, b = map(int, args[2:]) if len(args) > 2 else (0, 0, sw, sh)
    l, t, r, b = max(l, 0), max(t, 0), min(r, sw), min(b, sh)
    if (w, h) != (r - l, b - t): sys.exit('it has %dx%d, not %dx%d' % (w, h, r - l, b - t))
    bad = sum(a[(y * w + x) * 3:][:3] != s[((y + t) * sw + x + l) * 3:][:3] for y in range(0, h, 3) for x in range(0, w, 3))
    share = 100 * bad / (len(range(0, h, 3)) * len(range(0, w, 3)))
    if share > 0.5: sys.exit('%.1f %% of it differ' % share)
    print('%dx%d, %.2f %% differ' % (w, h, share))
elif what == 'gray':   # SCREEN: gray around the dialog in the middle, and not one gray only
    w, h, s = ppm(args[0])
    seen, coloured, all_ = set(), 0, 0
    for y in range(0, h, 4):
        for x in range(0, w, 4):
            if abs(x - w // 2) < 175 and abs(y - h // 2) < 120: continue
            p = s[(y * w + x) * 3:][:3]
            all_ += 1; seen.add(p[0]); coloured += max(p) - min(p) > 2
    if coloured * 200 > all_ or len(seen) < 100: sys.exit('%d of %d points have a colour, %d different grays' % (coloured, all_, len(seen)))
    print('%d different grays' % len(seen))
EOF
python3 "$OUT/pictures.py" paper "$WINEPREFIX/drive_c/paper.bmp"
lab_step reg-paper ./wine reg add 'HKCU\Control Panel\Desktop' /v Wallpaper /t REG_SZ /d 'C:\paper.bmp' /f
timeout 30 ./server/wineserver -w
(timeout 300 ./wine explorer.exe $DESKTOP /shell >"$OUT/shell.log" 2>&1 &); sleep 8
(timeout 250 ./wine notepad >/dev/null 2>&1 &); sleep 4
bad=0
check() { local what=$1 said; shift; if said=$("$@" 2>&1); then echo "PASS $SESSION: $what ($said)"; else echo "FAIL $SESSION: $what (${said##*$'\n'})"; bad=1; fi; }
clip() { sleep 1; timeout 30 ./wine "$OUT/read.exe" clip "Z:${OUT//\//\\}\\$1.ppm" 2>/dev/null | tr -d '\r' >"$OUT/$1.txt"; }
clip before
key Print; clip all; screen "$OUT/screen.ppm"
check "Print Screen copies the screen" python3 "$OUT/pictures.py" same "$OUT/all.ppm" "$OUT/screen.ppm"
key alt+Print; clip window; screen "$OUT/screen2.ppm"
check "Alt+Print Screen copies the active window" python3 "$OUT/pictures.py" same "$OUT/window.ppm" "$OUT/screen2.ppm" $(sed -n 's/^bounds //p' "$OUT/window.txt")
(timeout 60 ./wine "$OUT/read.exe" hotkey "Z:${OUT//\//\\}\\hotkey.txt" >/dev/null 2>&1 &)
till 20 'grep -q registered "$OUT/hotkey.txt" 2>/dev/null'; key Print; clip taken
check "a program can have the key" grep -q "^registered 1" "$OUT/hotkey.txt"
check "and gets it" grep -q "^pressed" "$OUT/hotkey.txt"
check "alone" grep "^no picture" "$OUT/taken.txt"
(timeout 60 ./wine rundll32 msgina.dll,power_mgmt_show_logoff_dialog >/dev/null 2>&1 &); sleep 5
screen "$OUT/logoff.ppm"
check "the screen is gray behind Log Off" python3 "$OUT/pictures.py" gray "$OUT/logoff.ppm"
key Escape; sleep 2; screen "$OUT/after.ppm"
check "and as before when it is cancelled" python3 "$OUT/pictures.py" same "$OUT/after.ppm" "$OUT/screen2.ppm"
(timeout 60 ./wine "$OUT/order.exe" "Z:${OUT//\//\\}\\order.txt" 8 >/dev/null 2>&1 &)
till 20 'grep -q ready "$OUT/order.txt" 2>/dev/null'; sleep 2; key alt+x; sleep 3
# WM_SYSKEYDOWN 104, WM_SYSKEYUP 105, WM_KEYUP 101; Alt 12, X 58
got=$(tr -d '\r' <"$OUT/order.txt" | sed -n 's/^window //p' | tr '\n' ,)
check "a quick Alt+X with a slow hook: $got" [ "$got" = "104 12,104 58,105 58,101 12," ]
[ $bad = 0 ] && { echo "PASS print-screen $SESSION"; exit 0; }
echo "FAIL print-screen $SESSION (pictures in $OUT)"; exit 1
