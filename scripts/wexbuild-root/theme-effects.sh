#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# theme-effects.sh: the desktop effects come and go with the theme (OS-40), and the switch for dark programs (OS-42). Two programs, one of
# 64 and one of 32 bit, stay open while the theme changes Classic > Aero > Luna or Classic > Fluent's frame > high contrast. After each:
# the values of the shell's key, what the programs see (theme-effects-probe.c), and by a picture whether their windows have a shadow.
# Then the two boxes in Display Properties > Appearance > Effects, and what the start of the shell does for a theme that was chosen
# before themes had effects.
# PART guards: no effects in Safe Mode, and all of them at the next normal start; and in the X11 session none where they cannot be shown:
# another program composes, or the computer is too slow, at the start or later. The frames are plain ones then, never black. A computer
# that is only busy keeps them: all processors in use while the shell starts, and pictures that take long.
# PART: themes, guards or one of safe, taken, slow, busy (default: themes guards). BITS: 32 for a 32-bit shell. SESSION: x11 (default, Xvfb) or wayland (COMP: the compositor). W: the Wine build under test. LUNA: a folder "Luna" with Luna.msstyles
# (optional). OUT, WINEPREFIX (made new, removed at the end). About five minutes, and nine for the guards. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SESSION=${SESSION:-x11} PART=${PART:-themes guards} BITS=${BITS:-64}
OUT=${OUT:-/root/theme-effects-out}
export WINEPREFIX=${WINEPREFIX:-/root/theme-effects-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
case $SESSION in x11|wayland) ;; *) echo "refusing to run: SESSION=$SESSION is not x11 or wayland"; exit 2 ;; esac
[ $SESSION = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP is not set (the compositor)"; exit 2; }
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools convert python3 rsvg-convert x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.txt "${OUT:?}"/*.png "${OUT:?}/display"
for a in x86_64 i686; do $a-w64-mingw32-gcc -municode -Wl,--major-subsystem-version=6,--minor-subsystem-version=0 -o "$OUT/effects-$a.exe" \
    "$SELF_DIR/../theme-effects-probe.c" -lgdi32 -luser32 -ldwmapi || exit 2; done
export LC_ALL=C.UTF-8 WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
SRV= DEBUG=${DEBUG:--all,err+explorer}
explorer=explorer.exe; [ $BITS = 64 ] || explorer='C:\windows\syswow64\explorer.exe'
trap './server/wineserver -k; [ -z "$SRV" ] || kill $SRV; [ $SESSION = x11 ] || rm -rf "${XDG_RUNTIME_DIR:?}"; rm -rf "${WINEPREFIX:?}"' EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
if [ $SESSION = x11 ]; then
    need_tools Xvfb import xdotool xwininfo
    Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & SRV=$!
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display")
    shell() { (WINEDEBUG=$DEBUG timeout 900 ./wine "$@" $explorer /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &); }
    shot() { import -window root "$OUT/$1.png"; }
else
    need_tools grim wlr-randr
    export XDG_RUNTIME_DIR=$(mktemp -d /tmp/wex-theme-effects-XXXXXX) WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WEX_SHELL_SOCKET=wex-shell-0
    chmod 700 "$XDG_RUNTIME_DIR"; mkdir "$XDG_RUNTIME_DIR/cfg"
    printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>server</decoration></core></labwc_config>\n' >"$XDG_RUNTIME_DIR/cfg/rc.xml"
    "$COMP" -C "$XDG_RUNTIME_DIR/cfg" >"$OUT/comp.log" 2>&1 & SRV=$!
    till 40 '[ -S "$XDG_RUNTIME_DIR/wex-shell-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz
    shell() { (WEX_WAYLAND_NATIVE_WINDOWS=1 WINEDEBUG=$DEBUG timeout 900 ./wine "$@" $explorer /shell >>"$OUT/shell.log" 2>&1 &); }
    shot() { grim "$OUT/$1.png"; }
fi
RC=0
check() { if [ "$2" = "$3" ]; then echo "PASS $1"; else RC=1; echo "FAIL $1: '$2', expected '$3'"; fi; }
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
reg_add() { timeout 60 ./wine reg add "$1" /v "$2" /t $3 /d "$4" /f >/dev/null 2>&1; }
reg_add 'HKCU\Software\Wine\Drivers' Graphics REG_SZ $SESSION
reg_add 'HKCU\Software\Wine\Explorer\Desktops\Default' EnableShell REG_DWORD 1
./server/wineserver -w
key='HKCU\Software\WineExplorer\Shell'
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes
# not into the folder "aero" of Wine's own style: names differ in case only
mkdir -p "$dir/AeroOpen"
python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 || { echo "FAIL the Aero style does not build"; exit 1; }
sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
cp "$themes/Classic.theme" "$themes/HighContrastBlack.theme" "$dir/"
(cat "$themes/Classic.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/WexModern.theme"
mkdir -p "$dir/Fluent"; python3 "$SELF_DIR/../build_msstyles.py" "$themes/fluent-open" "$dir/Fluent/Fluent.msstyles" >"$OUT/build-fluent.log" 2>&1 || { echo "FAIL the Fluent style does not build"; exit 1; }
# with the frame that scripts/build_iconpack.py gives the installed one
(cat "$themes/fluent-open/Fluent.theme"; printf '\n[WineExplorer]\nFrameStyle=modern\n') >"$dir/Fluent.theme"
plain=Classic; [ -z "$LUNA" ] || { cp -r "$LUNA" "$themes/Luna.theme" "$dir/" && plain=Luna; }

theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 8; }
values() { timeout 60 ./wine reg query "$key" 2>/dev/null | tr -d '\r' | awk '$1 ~ /^(Composition|Dwm(Service|Alpha|FrameEffects|Materials)|TaskbarThumbnails|AltTabThumbnails|TaskbarPeek)$/ { n++; if ($3 == "0x1") one++ } END { print n + 0, one + 0 }'; }
value() { timeout 60 ./wine reg query "$1" /v "$2" 2>/dev/null | tr -d '\r' | awk -v n="$2" '$1 == n { print $3 }'; }
probe() { timeout 60 ./wine "$OUT/effects-x86_64.exe" "$@" 2>/dev/null | tr -d '\r'; }
last() { tail -1 "$OUT/$1.txt" | tr -d '\r'; }
field() { last $1 | sed "s/.*$2 \([0-9]*\).*/\1/"; }
grey() { convert "$OUT/$1.png" -crop 60x1+$2+$3 -colorspace Gray -resize 1x1! -format '%[fx:int(255*u)]' info:; }
# shadow PICTURE X WINDOW: the row 4 pixels under the window against one well away from it: windows of about 300 x 200 at 100,100 and 600,100
shadow() { local y=$(field $3 bottom); local near=$(grey $1 $2 $((y + 3))) far=$(grey $1 $2 $((y + 80))); [ $near -lt $((far - 2)) ] && echo 1 || echo 0; }
watch() { local a=$1 name=$2; shift 2; rm -f "$OUT/$name.txt"; (timeout 900 ./wine "$OUT/effects-$a.exe" watch "Z:$OUT/$name.txt" "$@" >/dev/null 2>&1 &); till 80 '[ -s "$OUT/'$name'.txt" ]' || echo "FAIL $name did not start"; }
windows() { watch x86_64 64 100 100; watch i686 32 600 100; watch x86_64 glass64 100 400 glass; watch i686 glass32 600 400 glass; sleep 2; }
# LABEL EXPECTED: 1 with effects, 0 without
look() {
    local label=$1 on=$2 n want; shot "$label"
    [ "$label" != plain ] || [ -z "$LUNA" ] || { n=$(convert "$OUT/plain.png" -crop 1x1+200+104 -format "%[fx:int(255*p.b)] %[fx:int(255*p.r)]" info:); [ "${n% *}" -gt $((${n#* } + 60)) ]; check "plain: a program from the time of Classic has Luna's blue caption ($n)" $? 0; }
    [ $on = 1 ] && want="8 8" || want="0 0"; check "$label: the values of the shell's key" "$(values)" "$want"
    for n in 64 32; do
        # inside of the sheet of glass: Mica of the light mode, or its flat colour without effects; never the black below
        want=$(convert "$OUT/$label.png" -crop 40x40+$([ $n = 64 ] && echo 230 || echo 730)+500 -colorspace Gray -resize 1x1! -format '%[fx:int(255*u)]' info:)
        if [ $on = 1 ]; then [ "$want" -gt 150 ]; else [ "$want" -gt 235 ]; fi; check "$label: Mica or its flat colour behind the sheet of glass, $n bit ($want)" $? 0
        check "$label: the frame of the window is the DWM's ($n bit)" "$(field $n frame)" $on
        check "$label: a sheet of glass is glass ($n bit)" "$(field glass$n alpha)" $on
        check "$label: a shadow below the window ($n bit)" "$(shadow "$label" $([ $n = 64 ] && echo 200 || echo 700) $n)" $on
        check "$label: WM_DWMCOMPOSITIONCHANGED ($n bit)" "$(($(field $n changed) - c$n))" ${3:-1}
        eval "c$n=$(field $n changed)"
    done
}
# the picture of a window in the switcher, after a change of the theme while the shell runs
preview() {
    [ $SESSION = x11 ] || return
    local box colours
    xdotool keydown alt; sleep 0.3; xdotool key Tab; sleep 1.5; import -window root "$OUT/preview-$1.png"
    # the switcher has no name; no other window of the shell is like it (x11-thumbnails.sh)
    box=$(xwininfo -root -tree | sed -n 's/.*(has no name): ("explorer.exe".*  \([0-9]*\)x\([0-9]*\)+\([0-9]*\)+\([0-9]*\)  +.*/\1 \2 \3 \4/p' | awk '$1 > 200 && $1 < 1000 && $2 > 150 && $2 < 500 { print $1 - 40 "x100+" $3 + 20 "+" $4 + 12; exit }')
    xdotool keyup alt; sleep 1
    colours=$(convert "$OUT/preview-$1.png" -crop "${box:-1x1+0+0}" +repage -unique-colors -format '%w' info:)
    [ -n "$box" ] && [ "$colours" -gt 8 ]; check "$1: Alt+Tab shows a live preview (${box:-no switcher}, $colours colours)" $? 0
}
restart() { ./server/wineserver -k; ./server/wineserver -w; "$@"; ./server/wineserver -w; shell; sleep 14; }
# Safe Mode as wineboot makes it from /run/wineexplorer/bootmode: the key belongs to this start, the next one deletes it
safe_restart() { ./server/wineserver -k; ./server/wineserver -w; "$@"; ./server/wineserver -w
    shell cmd /c "reg add $option /v OptionValue /t REG_DWORD /d 1 /f >nul &"; sleep 16; }
gone() { local v; for v in Composition DwmService DwmAlpha DwmFrameEffects DwmMaterials TaskbarThumbnails AltTabThumbnails TaskbarPeek; do timeout 60 ./wine reg delete "$key" /v $v /f >/dev/null 2>&1; done; }
# LABEL EXPECTED VALUES: the same without a change of the theme
plain_look() {
    local label=$1 on=$2 n g; shot "$label"; check "$label: the values of the shell's key" "$(values)" "$3"
    for n in 64 32; do
        g=$(convert "$OUT/$label.png" -crop 40x40+$([ $n = 64 ] && echo 230 || echo 730)+500 -colorspace Gray -resize 1x1! -format '%[fx:int(255*u)]' info:)
        [ "$g" -gt 150 ]; check "$label: the sheet of glass is not black, $n bit ($g)" $? 0
        # nothing shows a shadow on the black desktop of Safe Mode
        [ "$label" != safe-mode ] || { check "$label: the DWM's frame, glass ($n bit)" "$(field $n frame) $(field glass$n alpha)" "$on $on"; continue; }
        check "$label: the DWM's frame, glass, a shadow ($n bit)" "$(field $n frame) $(field glass$n alpha) $(shadow "$label" $([ $n = 64 ] && echo 200 || echo 700) $n)" "$on $on $on"
    done
}
said() { till ${2:-20} 'grep -q "'"$1"'" "$OUT/shell.log"'; check "the log says: $1" $? 0; [ -n "$3" ] || : >"$OUT/shell.log"; }
brokers() { timeout 60 ./wine tasklist 2>/dev/null | tr -d '\r' | grep -ci '^dwm\.exe'; }

guards() {
    local option='HKLM\System\CurrentControlSet\Control\SafeBoot\Option' other
    shell; sleep 12; theme AeroOpen
    case $PART in *guards*|*safe*)
    safe_restart true; windows
    plain_look safe-mode 0 "8 8"; check "safe-mode: no dwm.exe" "$(brokers)" 0
    safe_restart gone; check "safe-mode: a theme from before gets no values" "$(values)" "0 0"
    restart true; windows
    plain_look normal-again 1 "8 8"; check "normal-again: one dwm.exe" "$(brokers)" 1
    ;; *) windows ;; esac
    [ $SESSION = x11 ] || return
    case $PART in *guards*|*taken*)
    : >"$OUT/shell.log"
    # another compositor: it takes the selection, as one with --replace does
    python3 -c '
import ctypes, time
x = ctypes.CDLL("libX11.so.6"); x.XOpenDisplay.restype = ctypes.c_void_p; x.XInternAtom.restype = x.XCreateSimpleWindow.restype = ctypes.c_ulong
d = ctypes.c_void_p(x.XOpenDisplay(None)); root = ctypes.c_ulong(x.XDefaultRootWindow(d)); w = ctypes.c_ulong(x.XCreateSimpleWindow(d, root, 0, 0, 1, 1, 0, 0, 0))
x.XSetSelectionOwner(d, ctypes.c_ulong(x.XInternAtom(d, b"_NET_WM_CM_S0", 0)), w, 0); x.XSync(d, 0); time.sleep(600)' & other=$!
    said "another program composes the screen"; sleep 6; plain_look taken-over 0 "0 0"
    kill $other; sleep 1; theme AeroOpen; plain_look chosen-again 1 "8 8"
    esac
    case $PART in *guards*|*slow*)
    # hopeless from the start: the server runs 2 of each 14 ms
    python3 -c '
import os, signal, sys, time
while True: os.kill(int(sys.argv[1]), signal.SIGSTOP); time.sleep(.012); os.kill(int(sys.argv[1]), signal.SIGCONT); time.sleep(.002)' $SRV & other=$!
    restart reg_add "$key" CompositionSlowMs REG_DWORD 1; said "too slowly" 800; kill $other; kill -CONT $SRV; sleep 6; windows
    plain_look slow-start 0 "0 0"
    restart reg_add "$key" CompositionSlowMs REG_DWORD 40; windows
    plain_look fast-again 1 "8 8"; : >"$OUT/shell.log"
    # the server runs 1 of each 60 ms, so that a frame waits more than once, and a window paints its frame all the time; looked at from 30 s after the start
    (timeout 200 ./wine "$OUT/effects-x86_64.exe" count caption 1000000 >/dev/null 2>&1 &)
    python3 -c '
import os, signal, sys, time
while True: os.kill(int(sys.argv[1]), signal.SIGSTOP); time.sleep(.06); os.kill(int(sys.argv[1]), signal.SIGCONT); time.sleep(.001)' $SRV & other=$!
    said "too slowly" 400; kill $other; kill -CONT $SRV; timeout 60 ./wine taskkill /f /im effects-x86_64.exe >/dev/null 2>&1; sleep 6
    watch x86_64 64 100 100; watch x86_64 glass64 100 400 glass; sleep 2; plain_look slow-later 0 "0 0"
    esac
    case $PART in *guards*|*busy*)
    local quiet=$DEBUG took i; DEBUG="$DEBUG,trace+wexhost"
    : >"$OUT/shell.log"; restart busy; windows; plain_look busy-start 1 "8 8"
    took=$(sed -n "s/.*a large change takes \([0-9]*\) us.*/\1/p" "$OUT/shell.log" | head -1); echo "a large change took ${took:-0} us with all processors in use"
    : >"$OUT/shell.log"; restart true; took=$(sed -n "s/.*a large change takes \([0-9]*\) us.*/\1/p" "$OUT/shell.log" | head -1); echo "and ${took:-0} us without"
    # pictures that take longer than the limit, on a computer that is faster than the limit
    : >"$OUT/shell.log"; restart reg_add "$key" CompositionSlowMs REG_DWORD $((${took:-0} * 3 / 2000 + 1)); windows; sleep 8
    timeout 100 ./wine "$OUT/effects-x86_64.exe" heavy 40 >/dev/null 2>&1
    till 40 '! xwininfo -root -tree | grep -q "1100x600"'; sleep 3
    said "of [0-9]* frames were slow" 1 keep; said "not slow, only busy" 1; plain_look heavy 1 "8 8"
    # a little too slow: the start does not decide, two more measurements do
    : >"$OUT/shell.log"; restart reg_add "$key" CompositionSlowMs REG_DWORD $((${took:-0} / 2000 + (${took:-0} < 2000))); windows; plain_look doubtful 1 "8 8"
    (timeout 200 ./wine "$OUT/effects-x86_64.exe" count caption 1000000 >/dev/null 2>&1 &)
    said "too slowly" 400; timeout 60 ./wine taskkill /f /im effects-x86_64.exe >/dev/null 2>&1; sleep 6
    windows; plain_look doubtful-later 0 "0 0"; DEBUG=$quiet
    esac
}
# all processors in use for ten seconds while the shell starts
busy() { local i; for i in $(seq $(($(nproc) * 2))); do timeout 12 sh -c "while :; do :; done" & done; sleep 1; }
finish() { if [ $RC = 0 ]; then echo "PASS theme-effects $SESSION"; else echo "FAIL theme-effects $SESSION (pictures in $OUT)"; fi; exit $RC; }

reg_add 'HKCU\Control Panel\Desktop' Wallpaper REG_SZ ""; reg_add 'HKCU\Control Panel\Colors' Background REG_SZ "170 180 190"
case $PART in *guards*|*safe*|*taken*|*slow*|*busy*) guards; ./server/wineserver -k; ./server/wineserver -w; gone; reg_add "$key" CompositionSlowMs REG_DWORD 40 ;; esac
case $PART in *themes*) ;; *) finish ;; esac
c64=0 c32=0
shell; sleep 12; theme Classic; windows; c64=$(field 64 changed) c32=$(field 32 changed)
look classic 0 0
theme AeroOpen; look aero 1; preview aero
theme $plain; look plain 0
theme WexModern; look modern 1
theme Fluent; look fluent 1 0; preview fluent
theme HighContrastBlack; look contrast 0
theme AeroOpen; look aero-again 1

# the boxes
effects() { (timeout 300 ./wine rundll32 shell32.dll,Control_RunDLL desk.cpl desk,@Appearance >/dev/null 2>&1 &); probe press "Display Properties" 2304; sleep 1; }
close_effects() { probe press Effects 1; probe gone Effects; probe press "Display Properties" 1; probe gone "Display Properties"; sleep 6; }
effects; shot dialog
check "Aero: the box of the effects" "$(probe state Effects 2358)" "enabled 1 checked 1"
probe press Effects 2358; sleep 0.5; close_effects
check "switched off: the user's choice" "$(value "$key" DesktopEffects)" 0x0
look off 0
theme WexModern; look off-modern 0 0
effects; check "switched off: the box" "$(probe state Effects 2358)" "enabled 1 checked 0"
probe press Effects 2358; probe press Effects 2359; sleep 0.5; close_effects
look on-again 1
personalize='HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
check "dark programs: Windows' value" "$(value "$personalize" AppsUseLightTheme)" 0x0
for n in 64 32; do check "dark programs: a running program hears of it ($n bit)" "$(field $n light) $(($(field $n colors) > 0))" "0 1"; done
theme Classic; effects
check "Classic: the box of the effects is gray" "$(probe state Effects 2358)" "enabled 0 checked 1"
check "Classic: the box for dark programs is not" "$(probe state Effects 2359)" "enabled 1 checked 1"
probe press Effects 2359; sleep 0.5; close_effects
check "light again: Windows' value" "$(value "$personalize" AppsUseLightTheme)" 0x1

# the shell starts with a theme from before
theme AeroOpen
restart gone; windows; c64=0 c32=0
check "the shell starts with Aero and without values: they are there" "$(values)" "8 8"
shot upgraded; check "... and a new window has a shadow" "$(shadow upgraded 200 64)" 1
restart reg_add "$key" Composition REG_DWORD 0
check "a 0 that somebody set by hand stays" "$(value "$key" Composition)" 0x0
[ -n "$LUNA" ] || echo "SKIP Luna (LUNA is not set)"
finish
