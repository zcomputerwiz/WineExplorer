#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-compat-layers.sh: the choices on a program's Compatibility page do what they say (OS-136), without a VM. Each is clicked on the
# page itself, for a 64 and a 32 bit program: "Disable visual themes": that program is not themed, a copy of it is.
# "Run as an administrator": it does not start without elevation (error 740, with which the shell asks for one); gray where nothing
# is elevated; a service that impersonates a user keeps its own HKEY_CURRENT_USER. "640x480": the screen has this size from the
# program's first line until it ends, also when it is killed.
# PARTS (default "themes screen admin"); PARTS=aero, alone: under Aero with the desktop effects a program without themes has no glass.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About three minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11compatlayers-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11compatlayers-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xwininfo import x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.png
for b in 64:x86_64 32:i686; do
    cc="${b#*:}-w64-mingw32-gcc -municode -Wall"
    { $cc -o "$OUT/probe${b%:*}.exe" "$SELF_DIR/../compat-layer-probe.c" -lshell32 -luxtheme -ldwmapi &&
      $cc -o "$OUT/service${b%:*}.exe" "$SELF_DIR/../compat-layer-service-probe.c" -ladvapi32 &&
      printf '1 24 "required.manifest"\n' >"$OUT/required.rc" && cat >"$OUT/required.manifest" <<'EOM' &&
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"><trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security>
<requestedPrivileges><requestedExecutionLevel level="requireAdministrator" uiAccess="false"/></requestedPrivileges></security></trustInfo></assembly>
EOM
      ${b#*:}-w64-mingw32-windres -I "$OUT" "$OUT/required.rc" "$OUT/required.o" &&
      $cc -o "$OUT/required${b%:*}.exe" "$SELF_DIR/../compat-layer-probe.c" "$OUT/required.o" -lshell32 -luxtheme -ldwmapi; } >"$OUT/build.log" 2>&1 || tool_failed compat-layer-probe "$OUT/build.log"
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
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
D="$WINEPREFIX/drive_c/a, b folder"; mkdir -p "$D"
for b in 64 32; do for n in themes admin screen plain; do cp "$OUT/probe$b.exe" "$D/$n $b.exe"; done; cp "$OUT/required$b.exe" "$D/required $b.exe"; done
echo exit >"$D/file.cmd"
PARTS=" ${PARTS:-themes screen admin} "
if [[ $PARTS = *" aero "* ]]; then
    for v in Composition DwmService DwmAlpha DwmMaterials DwmFrameEffects; do lab_step reg-$v ./wine reg add 'HKCU\Software\WineExplorer\Shell' /v $v /t REG_DWORD /d 1 /f; done
    dir=$WINEPREFIX/drive_c/windows/Resources/Themes; [ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes
    themes=$SELF_DIR/../../src/resources/themes; mkdir -p "$dir/AeroOpen"   # (not "aero", Wine's own style)
    python3 "$SELF_DIR/../build_msstyles.py" "$themes/aero-open" "$dir/AeroOpen/Aero.msstyles" >"$OUT/build-aero.log" 2>&1 || { echo "FAIL the Aero style does not build"; exit 1; }
    sed 's/Themes.Aero.Aero.msstyles/Themes\\AeroOpen\\Aero.msstyles/' "$themes/AeroOpen.theme" >"$dir/AeroOpen.theme"
fi
timeout 60 ./server/wineserver -w
(timeout 600 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; echo "FAIL x11 compat layers"; exit 1; }
P="C:\\a, b folder\\"
page() { run "$OUT/probe$1.exe" page "${@:2}"; }          # page BITS FILE [CHOICE...]: the states before the click
state() { sed -n "s/.*\b$1=\([a-z,]*\).*/\1/p"; }

if [[ $PARTS = *" aero "* ]]; then
    sleep 10; (timeout 60 ./wine explorer.exe '/theme:C:\windows\Resources\Themes\AeroOpen.theme' >/dev/null 2>&1 &); sleep 10
    for b in 64 32; do
        page $b "${P}themes $b.exe" themes >/dev/null
        for n in plain:"plain 2,1 extended 2,1" themes:"plain 0,0 extended 0,0"; do
            (sleep 5; import -window root "$OUT/aero-${n%%:*}-$b.png") & shot=$!
            is "$b: frames under Aero, ${n%%:*}" "$(run "${P}${n%%:*} $b.exe" frame)" "${n#*:}"; wait $shot
        done
    done
fi
[[ $PARTS = *" themes "* ]] && for b in 64 32; do
    is "$b: themes before" "$(run "${P}themes $b.exe" themes)" "active=1 app=1 button=1"
    is "$b: the choice" "$(page $b "${P}themes $b.exe" themes | state themes)" off
    is "$b: themes disabled" "$(run "${P}themes $b.exe" themes)" "active=0 app=0 button=0"
    is "$b: another program" "$(run "${P}plain $b.exe" themes)" "active=1 app=1 button=1"
    is "$b: the choice is kept" "$(page $b "${P}themes $b.exe" themes | state themes)" on
    is "$b: themes again" "$(run "${P}themes $b.exe" themes)" "active=1 app=1 button=1"
done
LAYERS='HKCU\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'; long=$(printf 'SOMELAYER%03d ' $(seq 40))
[[ $PARTS = *" themes "* ]] && for b in 64 32; do
    run reg add "$LAYERS" /v "${P}themes $b.exe" /t REG_SZ /d "${long}DISABLETHEMES" /f >/dev/null
    is "$b: after ${#long} characters of other layers" "$(run "${P}themes $b.exe" themes)" "active=0 app=0 button=0"
    run reg delete "$LAYERS" /v "${P}themes $b.exe" /f >/dev/null
done
is "a program of the Windows folder has no such page" "$(page 64 'C:\windows\explorer.exe')" "no page"
is "a command file has no themes of its own" "$(page 64 "${P}file.cmd" | state themes)" off,gray
screen() { run "$OUT/probe64.exe" screen; }
[[ $PARTS = *" screen "* ]] && for b in 64 32; do
    is "$b: the screen before" "$(run "${P}screen $b.exe" screen 1)" "1280x800 1280x800"
    is "$b: the choice" "$(page $b "${P}screen $b.exe" 640 | state 640)" off
    : >"$OUT/screen.txt"; (timeout 60 ./wine "${P}screen $b.exe" screen 8 >"$OUT/screen.txt" 2>>"$OUT/wine.err" &)   # (no pipe: it holds the first size back)
    till 40 '[ -s "$OUT/screen.txt" ]'; sleep 2; import -window root "$OUT/640-$b.png"
    is "$b: for other programs meanwhile" "$(screen)" "640x480 640x480"
    till 40 'grep -q " " "$OUT/screen.txt"'; is "$b: the screen of the program" "$(tr -d '\r' <"$OUT/screen.txt")" "640x480 640x480"
    sleep 2; is "$b: after its end" "$(screen)" "1280x800 1280x800"; import -window root "$OUT/after-$b.png"
    : >"$OUT/screen.txt"; (timeout 60 ./wine "${P}screen $b.exe" screen 60 >"$OUT/screen.txt" 2>>"$OUT/wine.err" &)
    till 40 '[ -s "$OUT/screen.txt" ]'; sleep 1; is "$b: before it is killed" "$(screen)" "640x480 640x480"; run taskkill /f /im "screen $b.exe" >/dev/null; sleep 2
    is "$b: after it was killed" "$(screen)" "1280x800 1280x800"
    is "$b: the choice is kept" "$(page $b "${P}screen $b.exe" 640 | state 640)" on
    is "$b: the screen again" "$(run "${P}screen $b.exe" screen 1)" "1280x800 1280x800"
done
is "admin without elevation" "$(page 64 "${P}plain 64.exe" admin | state admin)" off,gray

# last, since the prefix does not go back: elevation is enforced from here on (a service's token for a user is made before that)
[[ $PARTS = *" admin "* ]] && for b in 64 32; do
    : >"$OUT/service$b.txt"; (timeout 120 ./wine "$OUT/service$b.exe" "${P}plain $b.exe" "${P}themes $b.exe" >"$OUT/service$b.txt" 2>>"$OUT/wine.err" &)
    till 40 '[ -s "$OUT/service$b.txt" ]'
done
run reg add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ /d 'C:\windows\system32\wexelevate.exe' /f >/dev/null
[[ $PARTS = *" admin "* ]] && for b in 64 32; do
    till 40 'grep -q , "$OUT/service$b.txt"'; sleep 2
    is "$b: a service for another user: its mark, the service's own mark, HKEY_CURRENT_USER" "$(tr -d '\r' <"$OUT/service$b.txt")" "ready error 740, started, own"
    run reg delete "$LAYERS" /v "${P}themes $b.exe" /f >/dev/null
    is "$b: started before" "$(run "$OUT/probe$b.exe" start "${P}admin $b.exe" exit)" "exit code 7"
    is "$b: the choice" "$(page $b "${P}admin $b.exe" admin | state admin)" off
    is "$b: as an administrator" "$(run "$OUT/probe$b.exe" start "${P}admin $b.exe" exit)" "error 740"
    want=$(run "$OUT/probe$b.exe" shell "${P}required $b.exe")   # (error 50: there is no elevation broker here)
    [ "$want" != "exit code 7" ] || bad "$b: a manifest that requires an administrator: $want"
    is "$b: the shell, as with such a manifest" "$(run "$OUT/probe$b.exe" shell "${P}admin $b.exe")" "$want"
    is "$b: another program" "$(run "$OUT/probe$b.exe" shell "${P}plain $b.exe")" "exit code 7"
    is "$b: the choice is kept" "$(page $b "${P}admin $b.exe" admin | state admin)" on
    is "$b: started again" "$(run "$OUT/probe$b.exe" shell "${P}admin $b.exe")" "exit code 7"
done
is "a command file cannot" "$(page 64 "${P}file.cmd" | state admin)" off,gray

[ $RC = 0 ] && echo "PASS x11 compat layers" || echo "FAIL x11 compat layers"
exit $RC
