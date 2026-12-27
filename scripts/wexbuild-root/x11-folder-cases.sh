#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-folder-cases.sh: the pictures of folder windows (B392, rounds 2 and 3); what each case checks and
# on which code it fails stands in docs/UI_BLOCKING.md, section 6.
# Env: W (build dir), OUT (default /root/small/cases-out), CASE (default "all"),
#      TMPBASE (default /root/small/tmp), BITS (default "64").
set -u

[ -n "${W:-}" ] || { echo "refusing to run: W is not set"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_DIR=$(cd "$SELF_DIR/../.." && pwd)
OUT=${OUT:-/root/small/cases-out}
CASE=${CASE:-all}
BITS=${BITS:-64}
TMPBASE=${TMPBASE:-/root/small/tmp}
export TMPDIR="$TMPBASE"

mkdir -p "$OUT" "$TMPBASE"
. "$SELF_DIR/lib-lab-tools.sh"
WEX_OWN_X11_DIR=${WEX_OWN_X11_DIR:-} own_x11_dir "$@"
export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY

TOOLS="$OUT/tools"
mkdir -p "$TOOLS"
gcc -shared -fPIC -O2 -o "$TOOLS/ui-freeze-preload.so" "$REPO_DIR/scripts/ui-freeze-preload.c" -ldl || exit 2
if [ "$BITS" = "32" ]; then CC=i686-w64-mingw32-gcc; WR=i686-w64-mingw32-windres; else CC=x86_64-w64-mingw32-gcc; WR=x86_64-w64-mingw32-windres; fi
"$CC" -O2 -municode -o "$TOOLS/cases.exe" "$REPO_DIR/scripts/folder-late-cases.c" \
    -luser32 -lgdi32 -lcomctl32 -lshell32 -lole32 -lshlwapi -luuid || exit 2
"$CC" -O2 -municode -o "$TOOLS/probe.exe" "$REPO_DIR/scripts/folder-late-probe.c" \
    -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lshlwapi -luuid || exit 2

python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/red.ico" 220 30 30 || exit 2
python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/green.ico" 30 180 60 || exit 2
python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/blue.ico" 30 60 220 || exit 2
for c in red green blue; do
    printf '1 ICON "%s/%s.ico"\n' "$TOOLS" "$c" > "$TOOLS/$c.rc"
    "$WR" "$TOOLS/$c.rc" -o "$TOOLS/$c.o" || exit 2
    "$CC" -O2 -mwindows -o "$TOOLS/$c.exe" "$REPO_DIR/scripts/folder-late-app.c" "$TOOLS/$c.o" || exit 2
done

RC=0
want() { [ "$CASE" = "all" ] || [[ " $CASE " == *" $1 "* ]]; }
check() {
    local name="$1"; shift
    echo "=== CASE $name ==="
    if "$@"; then echo "PASS $name"; else echo "FAIL $name"; RC=1; fi
}

pfx=$(mktemp -d "$TMPBASE/pfx-cases-XXXXXX")
trap 'rm -f "$pfx"/gate*; WINEPREFIX="$pfx" "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "$pfx"' EXIT

mkdir -p "$pfx/troot/hang/dead-folder" "$pfx/uroot/hang/sub" "$pfx/vroot/hang/sub" "$pfx/wroot/hang/sub" "$pfx/xroot/hang/sub"
mkdir -p "$pfx/drive_c/Case1" "$pfx/drive_c/HealthyDir/sub" "$pfx/drive_c/DeadDir/hang/dead-folder"
mkdir -p "$pfx/drive_c/FourDead" "$pfx/drive_c/CloseRace" "$pfx/drive_c/Custom" "$pfx/drive_c/AfterIdle"
mkdir -p "$pfx/drive_c/RelDir/src" "$pfx/drive_c/RelDir/hangrel"
mkdir -p "$pfx/drive_c/OneIdle" "$pfx/drive_c/OneServer" "$pfx/drive_c/Flash" "$pfx/drive_c/LinkLink"
mkdir -p "$pfx/drive_c/Thumb" "$pfx/drive_c/Programs" "$pfx"/unc/deadsrv/share{1,2,3,4}

cp "$TOOLS/green.ico" "$pfx/drive_c/Custom/green.ico"
cp "$TOOLS/red.ico" "$pfx/drive_c/Custom/red.ico"
cp "$TOOLS/green.exe" "$pfx/drive_c/Case1/healthy_exe.exe"
cp "$TOOLS/red.exe" "$pfx/troot/hang/dead-app.exe"
cp "$TOOLS/green.ico" "$pfx/troot/hang/dead-folder/folder.ico"
printf '[.ShellClassInfo]\r\nIconFile=T:\\hang\\dead-folder\\folder.ico\r\nIconIndex=0\r\n' > "$pfx/troot/hang/dead-folder/desktop.ini"
cp "$TOOLS/green.exe" "$pfx/drive_c/HealthyDir/sub/good_exe.exe"
cp "$TOOLS/green.ico" "$pfx/drive_c/DeadDir/hang/dead-folder/folder.ico"
printf '[.ShellClassInfo]\r\nIconFile=C:\\DeadDir\\hang\\dead-folder\\folder.ico\r\nIconIndex=0\r\n' > "$pfx/drive_c/DeadDir/hang/dead-folder/desktop.ini"
for d in u v w x; do
    cp "$TOOLS/red.exe" "$pfx/${d}root/hang/sub/app.exe"
done
for i in 0 1 2 3 4 5 6 7 8 9; do
    cp "$TOOLS/green.exe" "$pfx/drive_c/CloseRace/app_$i.exe"
done
cp "$TOOLS/blue.exe" "$pfx/drive_c/AfterIdle/after_idle.exe"
cp "$TOOLS/green.exe" "$pfx/drive_c/OneIdle/b_good.exe"
cp "$TOOLS/green.exe" "$pfx/drive_c/OneServer/a_good.exe"
cp "$TOOLS/green.exe" "$pfx/drive_c/LinkLink/b_good.exe"
cp "$TOOLS/green.exe" "$pfx/drive_c/Flash/healthy_exe.exe"
cp "$TOOLS/green.exe" "$pfx/drive_c/Thumb/aa_exe.exe"
cp "$TOOLS/red.exe" "$pfx/drive_c/Thumb/bb_exe.exe"
cp "$TOOLS/blue.exe" "$pfx/drive_c/Thumb/cc_exe.exe"
for c in red green blue; do cp "$TOOLS/$c.exe" "$pfx/drive_c/Programs/$c.exe"; done
for i in 1 2 3 4; do cp "$TOOLS/red.exe" "$pfx/unc/deadsrv/share$i/app.exe"; done
cp "$TOOLS/red.exe" "$pfx/drive_c/RelDir/hangrel/dead.exe"
python3 "$REPO_DIR/scripts/make-rel-lnk.py" "$pfx/drive_c/RelDir/src/rel.lnk" '..\\hangrel\\dead.exe' || exit 2

export WINEPREFIX="$pfx" XDG_DATA_HOME="$pfx/xdg-data" XDG_CONFIG_HOME="$pfx/xdg-cfg"
mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"
export PFX="$pfx" TOOLS="$TOOLS"

unshare -n bash -c '
    set -u
    ip link set lo up 2>/dev/null || true
    dispfile="'"$pfx"'/xvfb.disp"
    mkfifo "$dispfile"; exec 3<>"$dispfile"
    Xvfb -displayfd 3 -screen 0 1024x768x24 -nolisten tcp >/dev/null 2>&1 &
    xvfb=$!
    trap "exec 3>&- 2>/dev/null || true; rm -f \"$dispfile\"; WINEPREFIX=\"$WINEPREFIX\" \"$W/server/wineserver\" -k 2>/dev/null || true; kill $xvfb 2>/dev/null || true; wait $xvfb 2>/dev/null || true" EXIT
    read -t 10 -u 3 dispnum || exit 2
    exec 3>&-
    export DISPLAY=":$dispnum"
    for i in $(seq 50); do [ -e "/tmp/.X11-unix/X$dispnum" ] && break; sleep 0.1; done

    cd "$W" || exit 2
    timeout 120 ./wine wineboot -i >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1
    ./wine reg add "HKCR\\.exe" /ve /t REG_SZ /d exefile /f >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1

    ln -sfn "$PFX/troot" "$WINEPREFIX/dosdevices/t:"
    ln -sfn "$PFX/uroot" "$WINEPREFIX/dosdevices/u:"
    ln -sfn "$PFX/vroot" "$WINEPREFIX/dosdevices/v:"
    ln -sfn "$PFX/wroot" "$WINEPREFIX/dosdevices/w:"
    ln -sfn "$PFX/xroot" "$WINEPREFIX/dosdevices/x:"
    ln -sfn "$PFX/unc" "$WINEPREFIX/dosdevices/unc"

    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\Case1\\healthy_lnk.lnk" "C:\\Case1\\healthy_exe.exe" >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\Case1\\dead.lnk" "T:\\hang\\dead-app.exe" "T:\\hang\\dead-app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\HealthyDir\\sub\\z_dead.lnk" "C:\\DeadDir\\hang\\dead-folder" >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\FourDead\\d1.lnk" "U:\\hang\\sub\\app.exe" "U:\\hang\\sub\\app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\FourDead\\d2.lnk" "V:\\hang\\sub\\app.exe" "V:\\hang\\sub\\app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\FourDead\\d3.lnk" "W:\\hang\\sub\\app.exe" "W:\\hang\\sub\\app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\FourDead\\d4.lnk" "X:\\hang\\sub\\app.exe" "X:\\hang\\sub\\app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\OneIdle\\z_dead.lnk" "T:\\hang\\dead-app.exe" "T:\\hang\\dead-app.exe" 0 >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\Flash\\healthy_lnk.lnk" "C:\\Case1\\healthy_exe.exe" >/dev/null 2>&1
    timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\LinkLink\\a_link.lnk" "C:\\Case1\\healthy_lnk.lnk" >/dev/null 2>&1
    for i in 1 2 3 4; do
        timeout 30 ./wine "$TOOLS/probe.exe" mklink "C:\\OneServer\\s$i.lnk" "C:\\Case1\\healthy_exe.exe" "\\\\deadsrv\\share$i\\app.exe" 0 >/dev/null 2>&1
    done
    timeout 30 ./server/wineserver -w >/dev/null 2>&1

    RC=0
    run_case() {
        local name="$1"; shift
        echo "=== CASE $name ==="
        if "$@"; then echo "PASS $name"; else echo "FAIL $name"; RC=1; fi
    }
    want() { [ "'"$CASE"'" = "all" ] || [[ " '"$CASE"' " == *" $1 "* ]]; }

    if want healthy-during-hang; then
        touch "$PFX/gate_t"
        run_case healthy-during-hang env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/troot/hang" WEX_FREEZE_GATE="$PFX/gate_t" \
            timeout 30 ./wine "$TOOLS/cases.exe" healthy-during-hang "C:\\Case1"
        rm -f "$PFX/gate_t"
    fi

    if want same-drive-dead; then
        touch "$PFX/gate_c"
        run_case same-drive-dead env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/drive_c/DeadDir/hang" WEX_FREEZE_GATE="$PFX/gate_c" \
            timeout 30 ./wine "$TOOLS/cases.exe" same-drive-dead "C:\\HealthyDir\\sub"
        rm -f "$PFX/gate_c"
    fi

    if want four-dead; then
        mkdir -p "$PFX/hang4"
        for d in u v w x; do
            mkdir -p "$PFX/hang4/$d/sub"
            cp "$TOOLS/red.exe" "$PFX/hang4/$d/sub/app.exe"
            rm -rf "$PFX/${d}root/hang"
            ln -sfn "$PFX/hang4/$d" "$PFX/${d}root/hang"
            touch "$PFX/gate4.$d"
        done
        run_case four-dead env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/hang4" WEX_FREEZE_GATE="$PFX/gate4" \
            WEX_FREEZE_PER_SUBDIR=1 \
            timeout 30 ./wine "$TOOLS/cases.exe" four-dead "C:\\FourDead" "Z:${PFX}/gate4.v"
        rm -f "$PFX"/gate4.*
    fi

    if want close-race; then
        run_case close-race timeout 30 ./wine "$TOOLS/cases.exe" close-race "C:\\CloseRace"
    fi

    if want special-and-drive; then
        # HKCR\CLSID is another key for 32-bit programs
        for view in 32 64; do
            ./wine reg add "HKCR\\CLSID\\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\DefaultIcon" /ve /t REG_SZ /d "C:\\Custom\\green.ico,0" /f /reg:$view >/dev/null 2>&1
        done
        ./wine reg add "HKCR\\Drive\\DefaultIcon" /ve /t REG_SZ /d "C:\\Custom\\red.ico,0" /f >/dev/null 2>&1
        timeout 15 ./server/wineserver -w >/dev/null 2>&1
        run_case special-and-drive timeout 30 ./wine "$TOOLS/cases.exe" special-and-drive
        for view in 32 64; do
            ./wine reg delete "HKCR\\CLSID\\{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\DefaultIcon" /f /reg:$view >/dev/null 2>&1
        done
        ./wine reg delete "HKCR\\Drive\\DefaultIcon" /f >/dev/null 2>&1
    fi

    if want thumbnails; then
        run_case thumbnails timeout 30 ./wine "$TOOLS/cases.exe" thumbnails "C:\\Case1"
    fi

    if want idle-exit; then
        run_case idle-exit timeout 60 ./wine "$TOOLS/cases.exe" idle-exit "C:\\Case1" "C:\\AfterIdle"
    fi

    if want rel-lnk; then
        touch "$PFX/gate_rel"
        run_case rel-lnk env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/drive_c/RelDir/hangrel" WEX_FREEZE_GATE="$PFX/gate_rel" \
            timeout 30 ./wine "$TOOLS/cases.exe" rel-lnk "C:\\RelDir\\src" "Z:${PFX}/gate_rel"
        rm -f "$PFX/gate_rel"
    fi

    if want one-idle; then
        touch "$PFX/gate_t"
        run_case one-idle env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/troot/hang" WEX_FREEZE_GATE="$PFX/gate_t" \
            timeout 40 ./wine "$TOOLS/cases.exe" one-idle "C:\\AfterIdle" "C:\\OneIdle"
        rm -f "$PFX/gate_t"
    fi

    if want one-server; then
        touch "$PFX/gate_srv"
        run_case one-server env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/unc/deadsrv" WEX_FREEZE_GATE="$PFX/gate_srv" \
            timeout 30 ./wine "$TOOLS/cases.exe" one-server "C:\\OneServer"
        rm -f "$PFX/gate_srv"
    fi

    if want no-flash; then
        run_case no-flash timeout 60 ./wine "$TOOLS/cases.exe" no-flash "C:\\Flash"
    fi

    if want thumb-reuse; then
        run_case thumb-reuse timeout 90 ./wine "$TOOLS/cases.exe" thumb-reuse "C:\\Thumb" "C:\\Programs"
    fi

    if want reopen; then
        run_case reopen timeout 30 ./wine "$TOOLS/cases.exe" reopen "C:\\Case1"
    fi

    if want link-to-link; then
        run_case link-to-link timeout 30 ./wine "$TOOLS/cases.exe" link-to-link "C:\\LinkLink"
    fi

    if want named-folders; then
        # B406: a folder that the desktop does not list, from the command line: no crash, and its name in the title
        named() {
            local p
            timeout 25 ./wine explorer.exe "$1" >/dev/null 2>&1 & p=$!
            for i in $(seq 20); do sleep 1; xwininfo -root -tree | grep -qF "\"$2\"" && { kill $p; return 0; }; done
            echo "no window named $2"; xwininfo -root -tree | grep -F explorer.exe | head -5; kill $p 2>/dev/null; return 1
        }
        run_case named-folders named "::{2227A280-3AEA-1069-A2DE-08002B30309D}" "Printers and Faxes"
        run_case named-folders named "::{7007ACC7-3202-11D1-AAD2-00805FC1270E}" "Network Connections"
    fi

    if want dead-drive; then
        rm -f "$PFX/drv_freeze.log"
        run_case dead-drive env LD_PRELOAD="$TOOLS/ui-freeze-preload.so" \
            WEX_FREEZE_PATH="$PFX/troot" WEX_FREEZE_GATE="$PFX/gate_drv" \
            WEX_FREEZE_LOG="$PFX/drv_freeze.log" \
            timeout 30 ./wine "$TOOLS/cases.exe" dead-drive "Z:${PFX}/gate_drv"
        cat "$PFX/drv_freeze.log" 2>/dev/null | head -n 20 || true
        rm -f "$PFX/gate_drv"
    fi

    timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
    exit $RC
'
RC=$?
[ $RC = 0 ] && echo "PASS x11-folder-cases" || echo "FAIL x11-folder-cases"
exit $RC
