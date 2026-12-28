#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-exefile.sh: program files and their class in the registry (HKCR\.exe = exefile, B391), without a VM.
# 1. Programs start, once, directly from who asked (no other process between), in the right directory and with their exact arguments:
#    ShellExecuteEx (plain, "open", "runas", by class, as a double click does), the context menu, start.exe, cmd, a shortcut, the Run
#    dialog, a double click and the menu on the desktop; from 64 and 32 bit programs, to 64 and 32 bit programs. A wrong open command
#    would show here: these lines pass with and without the class, except the ones that ask for the class or for the menu's verbs.
# 2. A program has the type "Application" and its own picture, and so has a shortcut to it that names no icon.
# 3. An older prefix gets the class with its update, a class that somebody else set stays, and one in HKCU does not keep programs
#    from starting.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11exefile-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11exefile-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xdotool import convert x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -rf "$OUT/display" "$OUT"/*.png "$OUT"/*.exe
convert -size 32x32 xc:'#e01080' "$OUT/target.ico"
echo '1 ICON "target.ico"' >"$OUT/target.rc"
for arch in x86_64 i686; do
    { $arch-w64-mingw32-windres -I "$OUT" -o "$OUT/target-$arch.o" "$OUT/target.rc" &&
      $arch-w64-mingw32-gcc -municode -o "$OUT/probe-$arch.exe" "$SELF_DIR/../exefile-probe.c" -lshell32 -lshlwapi -lole32 -luuid -lntdll &&
      $arch-w64-mingw32-gcc -municode -o "$OUT/icon-$arch.exe" "$SELF_DIR/../exefile-probe.c" "$OUT/target-$arch.o" \
          -lshell32 -lshlwapi -lole32 -luuid -lntdll; } >"$OUT/build.log" 2>&1 || tool_failed exefile-probe "$OUT/build.log"
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0; SHOTS=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; import -window root "$OUT/fail-$((++SHOTS)).png"; }
same() { [ "$2" = "$3" ] && ok "$1: $2" || bad "$1: '$2' instead of '$3'"; }

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
C=$WINEPREFIX/drive_c; D=$C/users/$(id -un)/Desktop
mkdir -p "$C/my dir" "$C/tools" "$D"
cp "$OUT/icon-x86_64.exe" "$C/my dir/target 64.exe"; cp "$OUT/icon-i686.exe" "$C/my dir/target 32.exe"
cp "$OUT/probe-x86_64.exe" "$C/my dir/target plain.exe"
cp "$OUT/probe-x86_64.exe" "$C/tools/probe64.exe"; cp "$OUT/probe-i686.exe" "$C/tools/probe32.exe"
cp "$OUT/icon-x86_64.exe" "$D/target a.exe"
# run from C:\tools, so that this is the current directory where nobody names one
probe() { local bits=$1; shift; (cd "$C/tools" && timeout 60 "$W/wine" "C:\\tools\\probe$bits.exe" "$@" 2>>"$OUT/probe.log") | tr -d '\r'; }
# started NAME PROGRAM PARENT DIRECTORY COMMANDLINE: exactly one program ran since the last look, from there and so
started() {
    till 40 '[ -s "$2.log" ]'; sleep 0.4
    same "$1" "$(tr -d '\r' 2>/dev/null <"$2.log")" "parent=$3|cwd=$4|cmd=$5"; rm -f "$2.log"
}

ARGS='one "two words" 3" "q\"uote" %PATH% %1 %* 100% "end\\"'
for from in 64 32; do for to in 64 32; do
    t="C:\\my dir\\target $to.exe"; u="$C/my dir/target $to.exe"
    for how in plain open runas idlist .exe exefile .exe:runas; do
        probe $from launch "$how" "$t" "$ARGS" 'C:\windows' >>"$OUT/launch.log"
        started "$from to $to bit, $how" "$u" probe$from.exe 'C:\windows' "\"$t\" $ARGS"
    done
    probe $from launch plain "$t" >>"$OUT/launch.log"
    started "$from to $to bit, without arguments" "$u" probe$from.exe 'C:\tools' "\"$t\""
    # "%1" %* without arguments leaves the blank, as on Windows
    probe $from launch menu:open "$t" >>"$OUT/launch.log"
    started "$from to $to bit, \"open\" in the context menu, no directory given" "$u" probe$from.exe 'C:\tools' "\"$t\" "
    probe $from launch menu:open "$t" "" 'C:\windows' >>"$OUT/launch.log"
    started "$from to $to bit, \"open\" in the context menu, with a directory" "$u" probe$from.exe 'C:\windows' "\"$t\" "
    # Not the directory given but the caller's own: shell32 hands that to the elevation broker as well, which starts the program there
    # (wexelevate, req->cwd). Windows starts it in system32. The broker itself is not in this test.
    probe $from launch menu:runas "$t" "" 'C:\windows' >>"$OUT/launch.log"
    started "$from to $to bit, \"runas\" in the context menu, with a directory" "$u" probe$from.exe 'C:\tools' "\"$t\" "
done; done

t='C:\my dir\target 64.exe'; u="$C/my dir/target 64.exe"
in_tools() { (cd "$C/tools" && timeout 60 "$W/wine" "$@" >>"$OUT/launch.log" 2>&1); }
printf '@start "a title" /wait "%s" one "two words"\r\n' "$t" >"$C/tools/start.bat"
in_tools cmd /c start.bat
started "start.exe" "$u" start.exe 'C:\tools' "\"$t\" one \"two words\""
in_tools 'C:\windows\syswow64\start.exe' /wait "$t" one
started "the 32 bit start.exe" "$u" start.exe 'C:\tools' "\"$t\" one"
printf '@"%s" one "two words"\r\n' "$t" >"$C/tools/run.bat"
in_tools cmd /c run.bat
started "cmd, a batch file" "$u" cmd.exe 'C:\tools' "\"$t\" one \"two words\""
probe 64 link 'C:\tools\to.lnk' "$t" 'one "two words"'
probe 64 launch plain 'C:\tools\to.lnk' >>"$OUT/launch.log"
started "a shortcut" "$u" probe64.exe 'C:\tools' "\"$t\" one \"two words\""
probe 64 launch plain 'C:\my dir\target 64' one >>"$OUT/launch.log"
started "a name without .exe" "$u" probe64.exe 'C:\tools' "\"$t\" one"

echo "-- types and pictures"
same "a program" "$(probe 64 info "$t")" "target 64.exe: Application, own picture; by name: Application, own picture"
same "from 32 bit" "$(probe 32 info "$t")" "target 64.exe: Application, own picture; by name: Application, own picture"
same "a program without a picture" "$(probe 64 info 'C:\my dir\target plain.exe')" "target plain.exe: Application, general picture; by name: Application, general picture"
same "a file that is not a program" "$(probe 64 info 'C:\tools\run.bat')" "run.bat: MS-DOS Batch File, own picture; by name: MS-DOS Batch File, own picture"
same "the context menu" "$(probe 64 menu "$t" | tr ' ' '\n' | grep -E '^(open|runas)' | tr '\n' ' ')" "open* runas "
for bits in 64 32; do probe $bits assoc >"$OUT/assoc$bits.txt"; done
cat "$OUT/assoc64.txt"
same "the class" "$(head -1 "$OUT/assoc64.txt")" "class: exefile"
cmp -s "$OUT/assoc64.txt" "$OUT/assoc32.txt" && ok "a 32 bit program is told the same" || bad "a 32 bit program is told something else: $(cat "$OUT/assoc32.txt")"
same "assoc" "$(./wine cmd /c assoc .exe 2>/dev/null | tr -d '\r')" ".exe=exefile"
same "ftype" "$(./wine cmd /c ftype exefile 2>/dev/null | tr -d '\r')" 'exefile="%1" %*'
echo "NOTE the pictures of system32: $(probe 64 time 'C:\windows\system32')"

echo "-- the desktop"
probe 64 link "C:\\users\\$(id -un)\\Desktop\\target b.lnk" 'C:\users\'"$(id -un)"'\Desktop\target a.exe' 'from the shortcut'
timeout 60 ./server/wineserver -w
# the shell's own current directory is C:\tools, so that a program that starts there shows it
(cd "$C/tools" && timeout 900 "$W/wine" explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 240 '[ "$(import -window root -crop 60x24+0+775 +repage -format %k info:-)" -gt 3 ]' || bad "no taskbar"
sleep 5; xdotool mousemove 900 600; sleep 0.5; import -window root "$OUT/desktop.png"
# five special folders, then the files by name, 81 pixels apart in the first column
# coloured PICTURE PART: how many pixels have the colour of the program's picture
coloured() { convert "$OUT/$1.png" -crop "$2" +repage -depth 8 txt:- | grep -ci '#e01080'; }
n=$(coloured desktop 81x81+0+405)
[ "$n" = 1024 ] && ok "the program has its own picture on the desktop" || bad "$n pixels of the program on the desktop have its colour"
n=$(coloured desktop 81x81+0+486)
[ "$n" -gt 500 ] && ok "so has the shortcut to it, with the arrow ($n pixels)" || bad "$n pixels of the shortcut on the desktop have the program's colour"
DW='C:\users\'"$(id -un)"'\Desktop'; t="$DW\\target a.exe"; u="$D/target a.exe"
xdotool mousemove 40 425 click --repeat 2 --delay 100 1
started "a double click" "$u" explorer.exe "$DW" "\"$t\""
xdotool mousemove 40 506 click --repeat 2 --delay 100 1
started "a double click on the shortcut" "$u" explorer.exe 'C:\tools' "\"$t\" from the shortcut"
xdotool mousemove 900 600 click 1; sleep 0.3; xdotool mousemove 40 425 click 3; sleep 1; import -window root "$OUT/menu.png"
xdotool key Down Return
started "Open in its menu" "$u" explorer.exe "$DW" "\"$t\""
xdotool mousemove 900 600 click 1; sleep 0.3; xdotool key super+r; sleep 2
xdotool type --delay 20 '"C:\my dir\target 64.exe" one "two words"'; import -window root "$OUT/run.png"; xdotool key Return
started "the Run dialog" "$C/my dir/target 64.exe" explorer.exe 'C:\my dir' '"C:\my dir\target 64.exe" one "two words"'

echo "-- a folder window"
mkdir "$C/folder"; cp "$OUT/icon-x86_64.exe" "$C/folder/target c.exe"; t='C:\folder\target c.exe'; u="$C/folder/target c.exe"
(cd "$C/tools" && "$W/wine" explorer.exe 'C:\folder' >>"$OUT/shell.log" 2>&1 &)
till 60 'xdotool search --onlyvisible --name "^folder$" >/dev/null 2>&1' || bad "no folder window"
sleep 3; import -window root "$OUT/folder.png"
# the window is in the corner of the screen, over the desktop's icons, and the only file is right of the task pane
n=$(coloured folder 640x480+0+0)
[ "$n" -gt 900 ] && ok "the program has its own picture in the window ($n pixels)" || bad "only $n pixels of the window have the program's colour"
xdotool mousemove 242 150 click --repeat 2 --delay 100 1
started "a double click in the window" "$u" explorer.exe 'C:\folder' "\"$t\""
xdotool mousemove 242 150 click 3; sleep 1; import -window root "$OUT/folder-menu.png"; xdotool key Down Return
started "Open in the window's menu" "$u" explorer.exe 'C:\folder' "\"$t\" "
xdotool mousemove 242 150 click 3; sleep 1; xdotool key Down Down Return
started "Run as in the window's menu: the shell's own directory" "$u" explorer.exe 'C:\tools' "\"$t\" "
xdotool mousemove 242 150 click 1; sleep 0.3; xdotool key alt+f; sleep 1; import -window root "$OUT/file-menu.png"; xdotool key Return
started "Open in the window's File menu" "$u" explorer.exe 'C:\folder' "\"$t\" "
xdotool mousemove 242 150 click 3; sleep 1; xdotool key Up Return
till 40 'xdotool search --onlyvisible --name "Properties$" >/dev/null 2>&1' && ok "its Properties open" || bad "no Properties"
sleep 1; import -window root "$OUT/properties.png"; xdotool key Escape; sleep 0.5
[ ! -e "$u.log" ] && ok "and start nothing" || bad "Properties started the program"
./server/wineserver -k; timeout 30 ./server/wineserver -w

echo "-- older prefixes and other classes"
class() { ./wine reg query 'HKLM\Software\Classes\.exe' /ve 2>/dev/null | tr -d '\r' | awk '/REG_SZ/ { print $NF }'; }
lab_step delete ./wine reg delete 'HKLM\Software\Classes\.exe' /f
lab_step update1 ./wine wineboot -u; timeout 60 ./server/wineserver -w
same "the update of an older prefix adds the class" "$(class)" exefile
lab_step other ./wine reg add 'HKLM\Software\Classes\.exe' /ve /t REG_SZ /d someonesclass /f
lab_step update2 ./wine wineboot -u; timeout 60 ./server/wineserver -w
same "a class that somebody else has set stays" "$(class)" someonesclass
lab_step back ./wine reg add 'HKLM\Software\Classes\.exe' /ve /t REG_SZ /d exefile /f
lab_step user ./wine reg add 'HKCU\Software\Classes\.exe' /ve /t REG_SZ /d txtfile /f
t='C:\my dir\target 64.exe'
for how in plain idlist; do
    probe 64 launch $how "$t" one >>"$OUT/launch.log"
    started "with another class in HKCU, $how" "$C/my dir/target 64.exe" probe64.exe 'C:\tools' "\"$t\" one"
done

[ $RC = 0 ] && { echo "PASS x11 exefile"; exit 0; }
echo "FAIL x11 exefile"; exit 1
