#!/bin/bash
set -u
W=/root/small/tree/build/wow64
OUT=/root/small/diag-hang
TOOLS=/root/small/after-late-120/tools
TMPBASE=/root/small/tmp
mkdir -p "$OUT" "$TMPBASE"
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
. /mnt/d/DeepThought/Projects/copilot-work/WineExplorer-2/scripts/wexbuild-root/lib-lab-tools.sh
SELF_DIR=/mnt/d/DeepThought/Projects/copilot-work/WineExplorer-2/scripts/wexbuild-root
WEX_OWN_X11_DIR=${WEX_OWN_X11_DIR:-} own_x11_dir "$@"

pfx=$(mktemp -d "$TMPBASE/pfx-diag-XXXXXX")
trap 'rm -f "$pfx/gate"; WINEPREFIX="$pfx" "$W/server/wineserver" -k 2>/dev/null || true; rm -rf "$pfx"' EXIT
mkdir -p "$pfx/troot/hang/dead-folder" "$pfx/drive_c/LateTest" "$pfx/drive_c/Healthy"
cp "$TOOLS/dead-app.exe" "$pfx/troot/hang/dead-app.exe"
cp "$TOOLS/green.ico" "$pfx/troot/hang/dead-folder/folder.ico"
printf '[.ShellClassInfo]\r\nIconFile=T:\\hang\\dead-folder\\folder.ico\r\nIconIndex=0\r\n' > "$pfx/troot/hang/dead-folder/desktop.ini"
for i in 0 1 2 3 4 5 6 7 8 9; do printf 'f%d\n' "$i" > "$pfx/drive_c/LateTest/file0$i.txt"; done

export WINEPREFIX="$pfx" XDG_DATA_HOME="$pfx/xdg-data" XDG_CONFIG_HOME="$pfx/xdg-cfg"
mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"

unshare -n bash -c '
    set -u
    ip link set lo up 2>/dev/null || true
    dispfile="'"$pfx"'/xvfb.disp"
    mkfifo "$dispfile"; exec 3<>"$dispfile"
    Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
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
    ln -sfn "'"$pfx/troot"'" "$WINEPREFIX/dosdevices/t:"
    timeout 30 ./wine "'"$TOOLS/probe64.exe"'" mklink "C:\\LateTest\\dead-folder.lnk" "T:\\hang\\dead-folder" >/dev/null 2>&1
    timeout 30 ./wine "'"$TOOLS/probe64.exe"'" mklink "C:\\LateTest\\dead-app.lnk" "T:\\hang\\dead-app.exe" >/dev/null 2>&1
    timeout 30 ./wine "'"$TOOLS/probe64.exe"'" mklink "C:\\LateTest\\dead-app-icon.lnk" "T:\\hang\\dead-app.exe" "T:\\hang\\dead-app.exe" 0 >/dev/null 2>&1
    timeout 30 ./server/wineserver -w >/dev/null 2>&1

    touch "'"$pfx/gate"'"
    rm -f "'"$OUT/freeze.log"'" "'"$OUT/probe.log"'"
    WINEDEBUG=+shell env LD_PRELOAD="'"$TOOLS/ui-freeze-preload.so"'" \
        WEX_FREEZE_PATH="'"$pfx/troot/hang"'" \
        WEX_FREEZE_GATE="'"$pfx/gate"'" \
        WEX_FREEZE_LOG="'"$OUT/freeze.log"'" \
        ./wine "'"$TOOLS/probe64.exe"'" ebrowser "C:\\LateTest" "'"$OUT/probe.log"'" "C:\\Healthy" 5000 1000 1 >"'"$OUT/shell.log"'" 2>&1 &
    sleep 2.5
    echo "=== FREEZE LOG ==="
    cat "'"$OUT/freeze.log"'"
    echo "=== PROBE LOG ==="
    cat "'"$OUT/probe.log"'"
    echo "=== LAST 50 SHELL TRACE ==="
    tail -n 50 "'"$OUT/shell.log"'"
    pid=$(awk -F/ "NR==1{print \$1}" "'"$OUT/freeze.log"'")
    if [ -n "$pid" ]; then
        echo "=== GDB BT of $pid ==="
        gdb -batch -nx -p "$pid" -ex "thread apply all bt 20" 2>&1 | head -n 120
    fi
    rm -f "'"$pfx/gate"'"
    timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
'
