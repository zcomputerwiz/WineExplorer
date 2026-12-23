#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-shell-menus.sh: checks package P1 of docs/DEAD_CONTROLS.md without a VM:
# - desktop Arrange Icons By Name and By Size, and that the order persists after shell restart
# - desktop context menu Paste of a copied file and a cut file (clipboard emptied after cut)
# - taskbar Cascade, Tile Horizontally, and Undo with two windows
# - a special icon hidden in the registry and a file made by another program: the desktop follows without F5
# - grayed entries in Classic Start menu (no broken programs launched)
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11shellmenus-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11shellmenus-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool xwininfo import x86_64-w64-mingw32-gcc
mkdir -p "$OUT" "$TOOLS"; rm -rf "$OUT/display" "$OUT"/*.png "$OUT/src" "$OUT/ready"
x86_64-w64-mingw32-gcc -municode -o "$TOOLS/clip-files.exe" "$SELF_DIR/../clip-files.c" -luser32 -lshell32 >"$OUT/build.log" 2>&1 || tool_failed clip-files "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { [ -n "$CPID" ] && kill "$CPID" 2>/dev/null; ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
SHOTS=0
CPID=
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
region() { import -window root -crop "$1" +repage -depth 8 rgb:- | sha256sum | awk '{print $1}'; }
away() { xdotool mousemove 900 500; sleep 0.3; }
winpath() { printf 'Z:%s' "${1//\//\\}"; }
start_shell() {
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; exit 1; }
    sleep 4
}
stop_shell() {
    ./server/wineserver -k
    timeout 30 ./server/wineserver -w
    sleep 1
}

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
lab_step reg-classic ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v Start_Style /t REG_DWORD /d 0 /f
D=$(ls -d "$WINEPREFIX"/drive_c/users/"$(id -un)"/Desktop) || exit 2
# sizes inverted relative to names so Name and Size produce distinct orders
python3 -c "import sys; d=sys.argv[1]; open(d+'/aaa.txt','wb').write(b'a'*4000); open(d+'/bbb.txt','wb').write(b'b'*10); open(d+'/ccc.txt','wb').write(b'c'*500)" "$D"
mkdir -p "$OUT/src"
echo "copied" >"$OUT/src/src-copy.txt"
echo "cut" >"$OUT/src/src-cut.txt"
timeout 30 ./server/wineserver -w

start_shell
import -window root "$OUT/start.png"

# Cells after the 5 special folders (81px pitch, matching x11-desktop-click.sh)
C1="81x81+0+405" C2="81x81+0+486" C3="81x81+0+567"

# 1. Arrange Icons By Name
away; xdotool click 3; sleep 0.5; xdotool key i; sleep 0.5; xdotool key n; sleep 1.5
import -window root "$OUT/arrange-name.png"
n1=$(region "$C1"); n2=$(region "$C2"); n3=$(region "$C3")
if [ "$n1" != "$n2" ] && [ "$n2" != "$n3" ] && [ "$n1" != "$n3" ]; then
    ok "arrange by name populates three distinct cells"
else
    bad "arrange by name did not produce three distinct icon cells"
fi

# 2. Arrange Icons By Size (expected: bbb=10, ccc=500, aaa=4000)
away; xdotool click 3; sleep 0.5; xdotool key i; sleep 0.5; xdotool key s; sleep 1.5
import -window root "$OUT/arrange-size.png"
s1=$(region "$C1"); s2=$(region "$C2"); s3=$(region "$C3")
[ "$s1" = "$n2" ] && [ "$s2" = "$n3" ] && [ "$s3" = "$n1" ] \
    && ok "arrange by size reorders aaa/bbb/ccc to bbb/ccc/aaa" \
    || bad "arrange by size order mismatch"

# 3. Restart shell and verify the Size order persisted
stop_shell
start_shell
import -window root "$OUT/after-restart.png"
r1=$(region "$C1"); r2=$(region "$C2"); r3=$(region "$C3")
[ "$r1" = "$s1" ] && [ "$r2" = "$s2" ] && [ "$r3" = "$s3" ] \
    && ok "arranged icon order persists after shell restart" \
    || bad "arranged icon order did not persist after shell restart"

# 4. Paste with empty clipboard (grayed)
./wine "$(winpath "$TOOLS/clip-files.exe")" clear >/dev/null 2>&1
before=$(ls "$D")
away; xdotool click 3; sleep 0.5; import -window root "$OUT/menu-empty-clip.png"; xdotool key p; sleep 0.5; xdotool key Escape; sleep 0.5
[ "$(ls "$D")" = "$before" ] && ok "Paste with an empty clipboard makes nothing (gray: see menu-empty-clip.png)" \
    || bad "Paste with an empty clipboard changed the desktop"

# 5. Paste a copied file
rm -f "$OUT/ready"
./wine "$(winpath "$TOOLS/clip-files.exe")" copy "$(winpath "$OUT/src/src-copy.txt")" "$(winpath "$OUT/ready")" >/dev/null 2>&1 &
CPID=$!
till 40 '[ -e "$OUT/ready" ]' || bad "clip-files copy helper did not become ready"
away; xdotool click 3; sleep 0.5; xdotool key p
till 30 '[ -e "$D/src-copy.txt" ]' && [ -e "$OUT/src/src-copy.txt" ] \
    && ok "paste copied file onto desktop" \
    || bad "paste copied file failed"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null; CPID=

# 6. Paste a cut file (moves and empties clipboard)
rm -f "$OUT/ready"
./wine "$(winpath "$TOOLS/clip-files.exe")" cut "$(winpath "$OUT/src/src-cut.txt")" "$(winpath "$OUT/ready")" >/dev/null 2>&1 &
CPID=$!
till 40 '[ -e "$OUT/ready" ]' || bad "clip-files cut helper did not become ready"
away; xdotool click 3; sleep 0.5; xdotool key p
till 30 '[ -e "$D/src-cut.txt" ] && [ ! -e "$OUT/src/src-cut.txt" ]' \
    && ok "paste cut file moved it to desktop" \
    || bad "paste cut file did not move it"
./wine "$(winpath "$TOOLS/clip-files.exe")" has >/dev/null 2>&1 \
    && bad "clipboard was not emptied after cut paste" \
    || ok "clipboard emptied after cut paste"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null; CPID=

# 6b. Changes from outside: the Recycle Bin (fourth cell) hidden as Display Properties does it, then a new file
away; bin=$(region "81x81+0+243")
for k in NewStartPanel ClassicStartMenu; do
    ./wine reg add "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\$k" \
        /v "{645FF040-5081-101B-9F08-00AA002F954E}" /t REG_DWORD /d 1 /f >/dev/null 2>&1
done
sleep 2; import -window root "$OUT/bin-hidden.png"
[ "$(region "81x81+0+243")" != "$bin" ] && ok "the hidden Recycle Bin left the desktop by itself" \
    || bad "the hidden Recycle Bin is still shown"
free=$(region "81x81+0+243"); echo new >"$D/new-file.txt"
sleep 2; import -window root "$OUT/new-file.png"
[ "$(region "81x81+0+243")" != "$free" ] && ok "a file made by another program shows by itself in the free cell" \
    || bad "a file made by another program is not shown"

# 7. Taskbar Cascade, Tile Horizontally, and Undo with two windows
./wine notepad.exe >/dev/null 2>&1 &
./wine notepad.exe >/dev/null 2>&1 &
till 60 '[ "$(xdotool search --onlyvisible --class notepad 2>/dev/null | wc -l)" -ge 2 ]' \
    || bad "could not open two notepad windows"
sleep 1
mapfile -t WINS < <(xdotool search --onlyvisible --class notepad | head -2)
geom() { xdotool getwindowgeometry --shell "$1" | grep -E '^(X|Y|WIDTH|HEIGHT)=' | tr '\n' ' '; }
# right-click empty taskbar area to Cascade
xdotool mousemove 900 785; sleep 0.3; xdotool click 3; sleep 0.5; xdotool key s; sleep 1.5
import -window root "$OUT/cascade.png"
c_g1=$(geom "${WINS[0]}"); c_g2=$(geom "${WINS[1]}")
[ "$c_g1" != "$c_g2" ] && ok "cascade arranged windows distinctly ($c_g1 | $c_g2)" || bad "cascade left windows identical"
# Tile Horizontally
xdotool mousemove 900 785; sleep 0.3; xdotool click 3; sleep 0.5; xdotool key h; sleep 1.5
import -window root "$OUT/tile-h.png"
t_g1=$(geom "${WINS[0]}"); t_g2=$(geom "${WINS[1]}")
if [ "$t_g1" != "$c_g1" ] || [ "$t_g2" != "$c_g2" ]; then
    ok "tile horizontally moved windows ($t_g1 | $t_g2)"
else
    bad "tile horizontally did not change window geometry"
fi
# Undo Tile
xdotool mousemove 900 785; sleep 0.3; xdotool click 3; sleep 0.5; xdotool key u; sleep 1.5
import -window root "$OUT/after-undo.png"
u_g1=$(geom "${WINS[0]}"); u_g2=$(geom "${WINS[1]}")
[ "$u_g1" = "$c_g1" ] && [ "$u_g2" = "$c_g2" ] \
    && ok "undo tile restored pre-tile window geometry" \
    || bad "undo tile mismatch (got $u_g1 | $u_g2, want $c_g1 | $c_g2)"
for w in "${WINS[@]}"; do xdotool windowkill "$w" 2>/dev/null; done; sleep 1

# 8. Classic Start menu grayed entries
# the windows on the screen by name; the shell makes more of its own that are never shown
shown() { local w; for w in $(xdotool search --onlyvisible --name '..*' 2>/dev/null); do xdotool getwindowname "$w" 2>/dev/null; done | sort; }
before_wins=$(shown)
xdotool mousemove 25 785; sleep 0.3; xdotool click 1; sleep 0.7
import -window root "$OUT/classic-start.png"
# Catalog, Program Access, Help; not u, which is Turn Off Computer's as well as Windows Update's
xdotool key c; sleep 0.5; xdotool key o; sleep 0.5; xdotool key h; sleep 0.5
xdotool key Escape; sleep 0.5
after_wins=$(shown)
[ "$after_wins" = "$before_wins" ] \
    && ok "classic start grayed entries launched nothing (inspect $OUT/classic-start.png)" \
    || bad "classic start grayed entries opened a window: $(diff <(echo "$before_wins") <(echo "$after_wins") | grep '^[<>]' | tr '\n' ' ')"

[ $RC = 0 ] && { echo "PASS x11 shell menus"; exit 0; }
echo "FAIL x11 shell menus"; exit 1
