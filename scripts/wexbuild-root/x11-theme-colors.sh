#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-theme-colors.sh: after a change of the theme, are the system's colours those of the theme, and does an open Control Panel show
# them? X11 session, without a VM. ROUNDS (default 1) times through
# THEMES (default "Luna HighContrastBlack Luna HighContrastWhite Classic HighContrastBlack Classic").
# Colours that the theme file names have to be the system's; those of a visual style, and the ones a file leaves out, the same as in the
# first round. The words "on" and "off" in THEMES stand for a program that switches high contrast; then the shell applies the theme, in
# the end HighContrastBlack or the one before (not together with HighContrastWhite: "on" takes the high contrast that was used last). During a change, too, no program may get the new colours and then the old ones again; for that the theme files get many sounds in front of the colours, so
# that the colours come into the registry late. In high contrast the links of the open Control Panel (its page of
# categories) have the theme's colour.
# At the end each theme of LOGON (default "Luna Classic AeroOpen") is chosen after high contrast, and the colours have to be the same after the
# next logon. W: the Wine build. BITS=32: 32-bit programs look at the colours and switch high contrast. OUT, WINEPREFIX (made new, removed at the end). A picture of each failure stays in OUT. The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11themecolors-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11themecolors-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
cc=x86_64-w64-mingw32-gcc; [ "$BITS" != 32 ] || cc=i686-w64-mingw32-gcc
need_tools Xvfb import convert xdotool python3 $cc
THEMES=${THEMES:-Luna HighContrastBlack Luna HighContrastWhite Classic HighContrastBlack Classic}
LOGON=${LOGON-Luna Classic AeroOpen}
ROUNDS=${ROUNDS:-1}
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png "${OUT:?}"/*.txt "${OUT:?}"/*.log
$cc -O2 -o "$OUT/colors.exe" "$SELF_DIR/sys-colors-probe.c" -luser32 || exit 2
$cc -O2 -municode -o "$OUT/hc.exe" "$SELF_DIR/../high-contrast-probe.c" -lgdi32 -luser32 -ladvapi32 -luxtheme -ldwmapi || exit 2
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -noreset -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
fails=0 count=0
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step shell ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
dir=$(ls -d "$WINEPREFIX"/drive_c/windows/[Rr]esources/[Tt]hemes | head -1)
themes=$SELF_DIR/../../src/resources/themes
# as a program gets them; one that starts now, so nothing is left from before
colors() { timeout 30 ./wine "$OUT/colors.exe" 2>/dev/null | tr -d '\r' | sort; }
for s in Luna Aero; do
    d=$s; [ $s = Luna ] || d=AeroOpen   # (not "aero", Wine's own style)
    mkdir -p "$dir/$d"
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/${s,,}-open" "$dir/$d/$s.msstyles" >"$OUT/build-$s.log" 2>&1 || { echo "FAIL the $s style does not build"; exit 1; }
done
for t in $(printf '%s\n' $THEMES HighContrastBlack $LOGON | sed 's/^on$/HighContrastBlack/;s/^off$/Luna/' | sort -u); do
    cp "$themes/$t.theme" "$dir/" || exit 2
    # name=r g b of the section with the colours
    tr -d '\r' <"$themes/$t.theme" | sed -n '/^\[Control Panel.Colors\]/,/^\[Control Panel.[^C]/p' | grep '^[A-Za-z]*=[0-9]' | tr A-Z a-z |
        grep -v '^buttonalternateface=' | sort >"$OUT/want-$t.txt"
    [ "$(wc -l <"$OUT/want-$t.txt")" -ge 20 ] || { echo "FAIL $t.theme names too few colours"; exit 1; }
    { for i in $(seq "${SOUNDS:-300}"); do printf '[AppEvents\\Schemes\\Apps\\.Default\\Test%s\\.Current]\r\nDefaultValue=\r\n' "$i"; done; cat "$themes/$t.theme"; } >"$dir/$t.theme"
done
timeout 30 ./server/wineserver -w || ./server/wineserver -k
(timeout 1500 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
sleep 12
(timeout 1500 ./wine control.exe >/dev/null 2>&1 &)
sleep 8
link() { sed -n 's/^hottrackingcolor=//p' "$OUT/want-$1.txt"; }
seen()      # COLOUR: pixels of it in the picture of the screen without the taskbar
{
    convert "$OUT/now.png" -crop 1280x740+0+0 +repage -fill black +opaque "rgb($(tr ' ' , <<<"$1"))" -fill white -opaque "rgb($(tr ' ' , <<<"$1"))" -format '%[fx:int(mean*w*h+0.5)]' info:
}
for r in $(seq "$ROUNDS"); do
    n=0
    for t in $THEMES; do
        n=$((n + 1)); name=$r-$n-$t; count=$((count + 1))
        rm -f "${OUT:?}/watch.txt"; (timeout 40 ./wine "$OUT/colors.exe" 9 >"$OUT/watch.txt" 2>/dev/null &); till 20 '[ -s "$OUT/watch.txt" ]'
        case $t in
            on|off) timeout 60 ./wine "$OUT/hc.exe" "Z:${OUT//\//\\}\\hc.txt" $t >/dev/null 2>&1; sleep ${SETTLE:-4}; [ $t = on ] && t=HighContrastBlack || t=Luna;;
            *) timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$t.theme" >/dev/null 2>&1; sleep 2;;
        esac
        colors >"$OUT/have.txt"
        [ $r != 1 ] || cp "$OUT/have.txt" "$OUT/first-$n.txt"
        wrong=$(comm -23 "$OUT/want-$t.txt" "$OUT/have.txt"; diff "$OUT/first-$n.txt" "$OUT/have.txt")
        if [ -z "$wrong" ] && [ "$(wc -l <"$OUT/have.txt")" -ge 20 ]; then echo "PASS $name: the system has the theme's colours"
        else echo "FAIL $name: wrong colours: $(head -4 <<<"$wrong" | tr '\n' ';')"; fails=$((fails + 1)); cp "$OUT/have.txt" "$OUT/$name-have.txt"; fi
        # each state once, in the order they came: a state that comes a second time was left and taken again
        till 30 '! pgrep -f "[c]olors.exe 9" >/dev/null'
        states=$(tr -d '\r' <"$OUT/watch.txt" | uniq); again=$(sort <<<"$states" | uniq -d)
        if cmp -s "$OUT/have.txt" "$OUT/last.txt"; then echo "NOTE $name: the theme was there already"
        elif [ "$(wc -l <<<"$states")" -lt 2 ]; then echo "FAIL $name: the change was not seen"; fails=$((fails + 1))
        elif [ -z "$again" ]; then echo "PASS $name: $(wc -l <<<"$states") states, none twice"
        else echo "FAIL $name: colours come back during the change: $(tr '\n' ';' <<<"$states")"; fails=$((fails + 1)); fi
        cp "$OUT/have.txt" "$OUT/last.txt"
        case $t in HighContrast*) ;; *) continue;; esac
        import -window root "$OUT/now.png"; p=$(seen "$(link "$t")")
        if [ "${p:-0}" -ge 300 ]; then echo "PASS $name: links in the theme's colour ($p pixels)"
        else echo "FAIL $name: no links in the theme's colour $(link "$t") ($p pixels)"; fails=$((fails + 1)); cp "$OUT/now.png" "$OUT/$name.png"; fi
    done
done
# the colours of the next logon are those of the session, also after a theme that names more colours than others
for t in $LOGON; do
    for n in HighContrastBlack $t; do timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$n.theme" >/dev/null 2>&1; sleep 3; done
    colors >"$OUT/have.txt"; ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1
    (timeout 1500 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &); sleep 12
    colors >"$OUT/logon.txt"; wrong=$(comm -23 "$OUT/want-$t.txt" "$OUT/logon.txt"; diff "$OUT/have.txt" "$OUT/logon.txt" | grep "^[<>]")
    if [ -z "$wrong" ] && [ "$(wc -l <"$OUT/logon.txt")" -ge 20 ]; then echo "PASS $t after high contrast: the same colours after the next logon"
    else echo "FAIL $t after high contrast: other colours after the next logon: $(tr '\n' ';' <<<"$wrong")"; fails=$((fails + 1)); fi
done
[ $count = $((ROUNDS * $(wc -w <<<"$THEMES"))) ] || { echo "FAIL $count changes"; fails=$((fails + 1)); }
if [ $fails = 0 ]; then echo "PASS x11 theme-colors"; else echo "FAIL x11 theme-colors: $fails (in $OUT)"; exit 1; fi
