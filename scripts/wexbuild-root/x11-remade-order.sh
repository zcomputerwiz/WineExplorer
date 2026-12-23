#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-remade-order.sh: a window keeps its place in the z-order when Wine makes its X window again under the mouse
# (UpdateLayeredWindow): it is not below the shell's desktop then, in Wine's order and in X's (BINT-77). And the mouse
# still goes where it did: over a window with a hole (a region, a colour key, transparent pixels) to the window that also
# gets the click, and while a button is held to the window that captured it; the cursor is that window's, also when
# another program has it; and a window is dragged by its caption. Without the DWM settings (the default) and with all, 64-
# and 32-bit, in the X11 session, without a VM. About nine minutes.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11remadeorder-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11remadeorder-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.txt
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -o "$OUT/order-$a.exe" "$SELF_DIR/../x11-remade-order-probe.c" -luser32 -lgdi32 || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.2; done; return 1; }
till 100 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
same() { if [ "$2" = "$3" ]; then ok "$1 ($2)"; else bad "$1: $2, expected $3"; fi; }
get() { tr -d '\r' <"$log" | sed -n "s/^$1 //p"; }
# the cursor's picture
cursor() { python3 - <<'PY'
import ctypes, hashlib
class Image(ctypes.Structure):
    _fields_ = [("x", ctypes.c_short), ("y", ctypes.c_short), ("w", ctypes.c_ushort), ("h", ctypes.c_ushort),
                ("xhot", ctypes.c_ushort), ("yhot", ctypes.c_ushort), ("serial", ctypes.c_ulong),
                ("pixels", ctypes.POINTER(ctypes.c_ulong))]
x, f = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXfixes.so.3")
x.XOpenDisplay.restype = ctypes.c_void_p; f.XFixesGetCursorImage.restype = ctypes.POINTER(Image)
d = ctypes.c_void_p(x.XOpenDisplay(None)); f.XFixesQueryExtension(d, ctypes.byref(ctypes.c_int()), ctypes.byref(ctypes.c_int()))
i = f.XFixesGetCursorImage(d).contents
print(i.w, i.h, i.xhot, i.yhot, hashlib.md5(repr(i.pixels[:i.w * i.h]).encode()).hexdigest()[:8])
PY
}
# what the program was told since the last call, into $new
told() { sleep 0.7; new=$(tr -d '\r' <"$log" | tail -n +$((seen + 1)) | sort -u | tr '\n' ' '); seen=$(wc -l <"$log"); }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
for on in 0 1; do
    for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do
        lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d $on /f
    done
    timeout 30 ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    (timeout 400 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); sleep 15
    for a in x86_64 i686; do
        what="$a, settings $on"; log=$OUT/order-$a-$on.txt
        xdotool mousemove 600 350
        (timeout 120 ./wine "$OUT/order-$a.exe" order 40 >"$log" 2>/dev/null &)
        till 500 'grep -q "^windows " "$log"' || { bad "$what: the program did not end"; continue; }
        # else this run did not test what it is for
        same "$what: of 40 windows, those that kept their X window" "$(get same)" 0
        same "$what: of 40 windows, below the desktop at first" "$(get before)" 0
        same "$what: of 40 windows, below the desktop with a new X window" "$(get after)" 0
        set -- $(get windows)
        # the upper one comes first
        upper=$(xwininfo -root -tree | grep -oi "0x\($1\|$2\) " | head -1 | tr -d ' ')
        same "$what: the upper one of the last window and the desktop in X" "$upper" "0x$1"
        sleep 6
        log=$OUT/drag-$a-$on.txt; what="$a, settings $on"
        (timeout 60 ./wine "$OUT/order-$a.exe" drag >"$log" 2>/dev/null; echo gone >>"$log") &
        till 100 'grep -q "^ready" "$log"' || bad "$what, dragged: the program did not start"
        xdotool mousemove 500 212 sleep 0.3 mousedown 1 sleep 0.3
        for i in 1 2 3 4 5; do xdotool mousemove $((500 + 30 * i)) $((212 + 20 * i)) sleep 0.1; done
        xdotool mouseup 1; till 20 'grep -q "^moved" "$log"'
        same "$what: a window dragged by its caption" "$(get moved)" "450,300 above"
        till 120 'grep -q "^gone" "$log"'
        # two programs, each with its own cursor
        for hole in region alpha; do
            log=$OUT/cursor-$hole-$a-$on.txt; what="$a, settings $on, two programs, a hole by $hole"
            xdotool mousemove 1000 650; : >"$log"
            (timeout 60 ./wine "$OUT/order-$a.exe" $hole back >"$log" 2>/dev/null; echo gone >>"$log") &
            till 100 'grep -q "^ready" "$log"' || bad "$what: the program below did not start"
            (timeout 60 ./wine "$OUT/order-$a.exe" $hole front >"$log.front" 2>/dev/null &)
            till 100 'grep -q "^ready" "$log.front"' || bad "$what: the program above did not start"
            xdotool mousemove 330 220; sleep 0.7; back=$(cursor)
            xdotool mousemove 440 280; sleep 0.7; front=$(cursor)
            xdotool mousemove 550 350; sleep 0.7; over=$(cursor)
            xdotool mousemove 442 282; sleep 0.7; again=$(cursor)
            [ -n "$back" ] && [ "$back" != "$front" ] && ok "$what: two cursors" || bad "$what: one cursor: $back"
            same "$what: the cursor over the hole" "$over" "$back"
            same "$what: and beside it" "$again" "$front"
            till 150 'grep -q "^gone" "$log"'
        done
        for hole in region colorkey alpha; do
            log=$OUT/$hole-$a-$on.txt; : >"$log"; seen=0; what="$a, settings $on, a hole by $hole"
            xdotool mousemove 1000 650
            (timeout 60 ./wine "$OUT/order-$a.exe" $hole >"$log" 2>/dev/null; echo gone >>"$log") &
            till 100 'grep -q "^ready" "$log"' || { bad "$what: the program did not start"; continue; }
            told
            xdotool mousemove 440 280; told; same "$what: the mouse over the window" "$new" "move front "
            xdotool mousemove 550 350; told; same "$what: over the hole" "$new" "move back "
            xdotool mousemove 442 282; told
            xdotool mousedown 1; told
            case $new in *"down front "*) ok "$what: a click on the window" ;; *) bad "$what: a click on the window: $new" ;; esac
            xdotool mousemove 1000 650; told; same "$what: the button held outside" "$new" "move front "
            xdotool mouseup 1; told
            case $new in *"up front "*) ok "$what: and released there" ;; *) bad "$what: and released there: $new" ;; esac
            xdotool mousemove 552 352; told
            xdotool click 1; told
            case $new in *"down back "*) ok "$what: a click into the hole" ;; *) bad "$what: a click into the hole: $new" ;; esac
            till 120 'grep -q "^gone" "$log"'
        done
    done
done
[ $RC = 0 ] && echo "PASS x11 remade-order" || echo "FAIL x11 remade-order"
exit $RC
