#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-mouse-options.sh: what Mouse Properties > Pointer Options sets does what it says (OS-136), without a VM. "Hide pointer while
# typing": a letter in an edit control takes the pointer away, the next move brings it back, also in a program that ran before the
# setting changed; user32's edit control and that of common controls 6, 64 and 32 bit. "Show location of pointer when I
# press the CTRL key": rings around the pointer when CTRL was pressed alone, not in a shortcut or with a click. (The page itself:
# scripts/applets-check.sh.)
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About two minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11mouseoptions-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11mouseoptions-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
printf '1 24 "controls6.manifest"\n' >"$OUT/controls6.rc"
cat >"$OUT/controls6.manifest" <<'EOM'
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"><dependency><dependentAssembly><assemblyIdentity type="win32"
name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
</dependentAssembly></dependency></assembly>
EOM
for b in 64:x86_64 32:i686; do
    cc="${b#*:}-w64-mingw32-gcc -municode -Wall"
    { $cc -o "$OUT/probe${b%:*}.exe" "$SELF_DIR/../mouse-options-probe.c" -lcomctl32 &&
      ${b#*:}-w64-mingw32-windres -I "$OUT" "$OUT/controls6.rc" "$OUT/controls6.o" &&
      $cc -o "$OUT/probe${b%:*}v6.exe" "$SELF_DIR/../mouse-options-probe.c" "$OUT/controls6.o" -lcomctl32; } >"$OUT/build.log" 2>&1 || tool_failed mouse-options-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
run() { timeout 60 ./wine "$@" 2>>"$OUT/wine.err" | tr -d '\r'; }
is() { [ "$2" = "$3" ] && ok "$1: $2" || bad "$1: $2, not $3"; }   # is NAME GOT WANTED
# the X server's cursor: "hidden" when none of its pixels shows
pointer() { python3 - <<'PY'
import ctypes
class Image(ctypes.Structure):
    _fields_ = [("x", ctypes.c_short), ("y", ctypes.c_short), ("w", ctypes.c_ushort), ("h", ctypes.c_ushort),
                ("xhot", ctypes.c_ushort), ("yhot", ctypes.c_ushort), ("serial", ctypes.c_ulong),
                ("pixels", ctypes.POINTER(ctypes.c_ulong))]
x, f = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXfixes.so.3")
x.XOpenDisplay.restype = ctypes.c_void_p; f.XFixesGetCursorImage.restype = ctypes.POINTER(Image)
d = ctypes.c_void_p(x.XOpenDisplay(None)); f.XFixesQueryExtension(d, ctypes.byref(ctypes.c_int()), ctypes.byref(ctypes.c_int()))
i = f.XFixesGetCursorImage(d).contents
print("shown" if any(p & 0xffffffff for p in i.pixels[:i.w * i.h]) else "hidden")
PY
}
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 60 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; echo "FAIL x11 mouse options"; exit 1; }
sleep 2
# "Hide pointer while typing" is on for a user who never touched it
for b in 64 32; do is "a new user's settings, $b bit" "$(run "$OUT/probe$b.exe" get)" "vanish=1 sonar=0"; done
key() { xdotool key "$1"; sleep 0.7; pointer; }
move() { xdotool mousemove "$1" "$2"; sleep 0.7; pointer; }
# rings XDOTOOL-COMMANDS...: what is seen in the second after these keys: the middle of the rings, "gone" when they went again; "none"
rings() {
    local i line seen=none; xdotool "$@"
    for i in $(seq 40); do
        line=$(xwininfo -name WexPointerRings 2>/dev/null)
        if [ -n "$line" ]; then
            seen=$(awk '/Absolute upper-left X/{x=$NF}/Absolute upper-left Y/{y=$NF}/Width/{w=$2}/Height/{h=$2}END{print x+w/2","y+h/2}' <<<"$line")
            [ "$seen" != 0,0 ] || seen=none   # (it went while xwininfo asked)
            [ $i -gt 8 ] || import -window root "$OUT/rings-$i.png"
        elif [ $seen != none ]; then echo "$seen gone"; return; fi
        sleep 0.03
    done
    echo "$seen"
}
run "$OUT/probe64.exe" set vanish 0; run "$OUT/probe64.exe" set sonar 0; is "both switched off" "$(run "$OUT/probe32.exe" get)" "vanish=0 sonar=0"; xdotool mousemove 640 400; sleep 0.5
is "rings without the setting" "$(rings key ctrl)" none
run "$OUT/probe64.exe" set sonar 1
is "rings" "$(rings key ctrl)" "640,400 gone"
is "rings, the other CTRL" "$(rings mousemove 300 500 sleep 0.3 key Control_R)" "300,500 gone"
is "a shortcut" "$(rings key ctrl+c)" none
is "CTRL with Shift" "$(rings key shift+ctrl)" none
is "Shift with CTRL" "$(rings keydown shift keydown ctrl keyup ctrl keyup shift)" none
is "CTRL and a click" "$(rings keydown ctrl sleep 0.1 click 1 sleep 0.1 keyup ctrl)" none
is "rings again" "$(rings key ctrl)" "300,500 gone"
run "$OUT/probe64.exe" set sonar 0
is "rings, switched off" "$(rings key ctrl)" none

for p in 64 64v6 32 32v6; do
    want=user32; [ $p = ${p%v6} ] || want="common controls 6"
    run "$OUT/probe64.exe" set vanish 0
    : >"$OUT/edit.txt"; (timeout 100 ./wine "$OUT/probe$p.exe" edit >"$OUT/edit.txt" 2>>"$OUT/wine.err" &)
    till 40 '[ -s "$OUT/edit.txt" ]'; is "$p: the edit control" "$(tr -d '\r' <"$OUT/edit.txt")" "$want"; sleep 1
    is "$p: over the text" "$(move 200 200)" shown
    is "$p: typing without the setting" "$(key a)" shown
    run "$OUT/probe64.exe" set vanish 1
    is "$p: typing" "$(key b)" hidden
    is "$p: moving" "$(move 205 200)" shown
    is "$p: an arrow key" "$(key Left)" shown
    is "$p: typing again" "$(key c)" hidden
    is "$p: moving to the button" "$(move 200 350)" shown
    is "$p: typing, over the button" "$(key d)" hidden
    is "$p: moving away" "$(move 700 500)" shown
    is "$p: typing, over the desktop" "$(key e)" shown
    run taskkill /f /im "probe$p.exe" >/dev/null; till 20 '! xwininfo -name mouse-options-probe >/dev/null 2>&1'
done

[ $RC = 0 ] && echo "PASS x11 mouse options" || echo "FAIL x11 mouse options"
exit $RC
