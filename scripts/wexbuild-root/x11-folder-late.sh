#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-folder-late.sh: prove that a folder window (and file dialog) does not wait
# for dead shortcut/icon targets while remaining responsive (WM_NULL <= 100 ms).
#
# Env:
#   W         Path to WoW64 Wine build dir (required)
#   OUT       Output directory for logs and screenshots (default /root/small/folder-late-out)
#   BITS      "64", "32", or "both" (default "both")
#   DPI       96 or 120 (default 96)
#   TMPBASE   Parent directory for temporary Wine prefixes (default /root/small/tmp)
set -u

[ -n "${W:-}" ] || { echo "refusing to run: W is not set"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_DIR=$(cd "$SELF_DIR/../.." && pwd)
OUT=${OUT:-/root/small/folder-late-out}
BITS=${BITS:-both}
DPI=${DPI:-96}
TMPBASE=${TMPBASE:-/root/small/tmp}
export TMPDIR="$TMPBASE"

mkdir -p "$OUT" "$TMPBASE"
. "$SELF_DIR/lib-lab-tools.sh"
WEX_OWN_X11_DIR=${WEX_OWN_X11_DIR:-} own_x11_dir "$@"
export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY

# Build helpers once into $OUT/tools
TOOLS="$OUT/tools"
mkdir -p "$TOOLS"
gcc -shared -fPIC -O2 -o "$TOOLS/ui-freeze-preload.so" "$REPO_DIR/scripts/ui-freeze-preload.c" -ldl || { echo "FAIL build preload"; exit 2; }
gcc -O2 -o "$TOOLS/wex-xgrab" "$REPO_DIR/scripts/wex-xgrab.c" -lX11 || { echo "FAIL build wex-xgrab"; exit 2; }
x86_64-w64-mingw32-gcc -O2 -municode -o "$TOOLS/probe64.exe" "$REPO_DIR/scripts/folder-late-probe.c" \
    -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lshlwapi -luuid || { echo "FAIL build probe64"; exit 2; }
i686-w64-mingw32-gcc -O2 -municode -o "$TOOLS/probe32.exe" "$REPO_DIR/scripts/folder-late-probe.c" \
    -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lshlwapi -luuid || { echo "FAIL build probe32"; exit 2; }

# Build a dummy app with a bright red custom icon and a dummy .ico for the folder
python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/red.ico" 220 30 30 || { echo "FAIL make red.ico"; exit 2; }
python3 "$REPO_DIR/scripts/make-test-ico.py" "$TOOLS/green.ico" 30 180 60 || { echo "FAIL make green.ico"; exit 2; }
printf '1 ICON "%s/red.ico"\n' "$TOOLS" > "$TOOLS/app.rc"
x86_64-w64-mingw32-windres "$TOOLS/app.rc" -o "$TOOLS/app.o" || { echo "FAIL windres"; exit 2; }
x86_64-w64-mingw32-gcc -O2 -mwindows -o "$TOOLS/dead-app.exe" "$REPO_DIR/scripts/folder-late-app.c" "$TOOLS/app.o" || { echo "FAIL build dead-app"; exit 2; }

grab_png() {
    local dst="$1"
    "$TOOLS/wex-xgrab" "$dst.ppm" && python3 -c "from PIL import Image; Image.open('$dst.ppm').save('$dst')" && rm -f "$dst.ppm"
}

RC=0
ok()  { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }

run_one_width() {
    local bits="$1"
    local probe="$TOOLS/probe${bits}.exe"
    local pfx
    pfx=$(mktemp -d "$TMPBASE/pfx-late-${bits}-XXXXXX")
    local freeze_root="$pfx/troot"
    local freeze_dir="$freeze_root/hang"
    local gate="$pfx/gate"
    local flog="$OUT/freeze-${bits}.log"
    local plog="$OUT/probe-${bits}.log"
    local disp=":$(( 40 + ($$ % 40) + (bits == 32 ? 1 : 0) ))"
    local xvfb_pid=""
    local saved_dir="$PWD"

    rm -f "$flog" "$plog" "$OUT/steps-${bits}.log"
    mkdir -p "$freeze_dir/dead-folder" "$pfx/drive_c/LateTest" "$pfx/drive_c/Healthy"
    cp "$TOOLS/dead-app.exe" "$freeze_dir/dead-app.exe"
    cp "$TOOLS/green.ico" "$freeze_dir/dead-folder/folder.ico"
    printf '[.ShellClassInfo]\r\nIconFile=T:\\hang\\dead-folder\\folder.ico\r\nIconIndex=0\r\n' > "$freeze_dir/dead-folder/desktop.ini"

    for i in 0 1 2 3 4 5 6 7 8 9; do
        printf 'Ordinary file %d\n' "$i" > "$pfx/drive_c/LateTest/file0$i.txt"
    done
    printf 'Healthy file\n' > "$pfx/drive_c/Healthy/ok.txt"
    cp "$TOOLS/dead-app.exe" "$pfx/drive_c/Healthy/app.exe"

    cleanup_one() {
        rm -f "$gate"
        if [ -n "$xvfb_pid" ]; then kill "$xvfb_pid" 2>/dev/null || true; wait "$xvfb_pid" 2>/dev/null || true; fi
        WINEPREFIX="$pfx" "$W/server/wineserver" -k 2>/dev/null || true
        rm -rf "$pfx"
        cd "$saved_dir" || true
    }
    trap cleanup_one RETURN

    export WINEPREFIX="$pfx"
    export XDG_DATA_HOME="$pfx/xdg-data"
    export XDG_CONFIG_HOME="$pfx/xdg-cfg"
    mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"

    # Run inside a private network namespace with its own Xvfb
    unshare -n bash -c '
        set -u
        ip link set lo up 2>/dev/null || true
        dispfile="'"$pfx"'/xvfb.disp"
        rm -f "$dispfile"
        mkfifo "$dispfile"
        exec 3<>"$dispfile"
        Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp >"'"$OUT/xvfb-${bits}.log"'" 2>&1 &
        xvfb=$!
        trap "exec 3>&- 2>/dev/null || true; rm -f \"$dispfile\"; WINEPREFIX=\"$WINEPREFIX\" \"$W/server/wineserver\" -k 2>/dev/null || true; kill $xvfb 2>/dev/null || true; wait $xvfb 2>/dev/null || true" EXIT
        read -t 10 -u 3 dispnum || { echo "FAIL Xvfb did not report display" >>"'"$plog"'"; cat "'"$OUT/xvfb-${bits}.log"'" >>"'"$plog"'"; exit 2; }
        exec 3>&-
        export DISPLAY=":$dispnum"
        for i in $(seq 50); do
            [ -e "/tmp/.X11-unix/X$dispnum" ] && break
            kill -0 "$xvfb" 2>/dev/null || { echo "FAIL Xvfb died" >>"'"$plog"'"; cat "'"$OUT/xvfb-${bits}.log"'" >>"'"$plog"'"; exit 2; }
            sleep 0.1
        done
        if ! kill -0 "$xvfb" 2>/dev/null || [ ! -e "/tmp/.X11-unix/X$dispnum" ]; then
            echo "FAIL Xvfb socket missing on $DISPLAY" >>"'"$plog"'"
            cat "'"$OUT/xvfb-${bits}.log"'" >>"'"$plog"'"
            exit 2
        fi

        cd "$W" || exit 2
        echo "[step] wineboot" >>"'"$OUT/steps-${bits}.log"'"
        timeout 120 ./wine wineboot -i >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "[step] wineboot rc=$?" >>"'"$OUT/steps-${bits}.log"'"
        timeout 30 ./server/wineserver -w >/dev/null 2>&1
        ./wine reg add "HKCU\\Software\\Wine\\Drivers" /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
        ./wine reg add "HKCU\\Software\\Wine\\Explorer\\Desktops\\Default" /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
        ./wine reg add "HKCU\\Control Panel\\Desktop" /v LogPixels /t REG_DWORD /d "'"$DPI"'" /f >/dev/null 2>&1
        ./wine reg add "HKCU\\Software\\Wine\\Fonts" /v LogPixels /t REG_DWORD /d "'"$DPI"'" /f >/dev/null 2>&1
        ./wine reg add "HKCR\\.exe" /ve /t REG_SZ /d exefile /f >/dev/null 2>&1
        timeout 30 ./server/wineserver -w >/dev/null 2>&1

        # Start a healthy Explorer desktop window manager so folder windows are properly sized & framed
        start_desktop() {
            ./wine explorer.exe /desktop=Default,1280x800 /shell >>"'"$OUT/steps-${bits}.log"'" 2>&1 &
            for i in $(seq 40); do
                xwininfo -root -tree 2>/dev/null | grep -q "explorer.exe" && break
                sleep 0.25
            done
            sleep 2
        }

        # Map T: to freeze_root (so dosdevices/t: itself does not hang during process startup)
        ln -sfn "'"$freeze_root"'" "$WINEPREFIX/dosdevices/t:"

        # Create shortcuts BEFORE arming the gate
        echo "[step] mklink" >>"'"$OUT/steps-${bits}.log"'"
        timeout 30 ./wine "'"$probe"'" mklink "C:\\LateTest\\dead-folder.lnk" "T:\\hang\\dead-folder" >>"'"$OUT/steps-${bits}.log"'" 2>&1
        timeout 30 ./wine "'"$probe"'" mklink "C:\\LateTest\\dead-app.lnk" "T:\\hang\\dead-app.exe" >>"'"$OUT/steps-${bits}.log"'" 2>&1
        timeout 30 ./wine "'"$probe"'" mklink "C:\\LateTest\\dead-app-icon.lnk" "T:\\hang\\dead-app.exe" "T:\\hang\\dead-app.exe" 0 >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "[step] mklink done" >>"'"$OUT/steps-${bits}.log"'"
        timeout 30 ./server/wineserver -w >/dev/null 2>&1

        # --- Reference healthy icon indices (no gate; trigger load then wait for async icons) ---
        echo "[step] healthy" >>"'"$OUT/steps-${bits}.log"'"
        echo "=== HEALTHY ===" >>"'"$plog"'"
        start_desktop
        timeout 30 ./wine explorer.exe "C:\\LateTest" >>"'"$OUT/steps-${bits}.log"'" 2>&1 &
        sleep 2
        timeout 15 ./wine "'"$TOOLS/probe64.exe"'" resize "LateTest" >>"'"$OUT/steps-${bits}.log"'" 2>&1 || true
        sleep 1
        timeout 30 ./wine "'"$TOOLS/probe64.exe"'" dump "LateTest" "'"$plog"'" HEALTHY_INIT >>"'"$OUT/steps-${bits}.log"'" 2>&1
        sleep 2
        xwininfo -root -tree >>"'"$OUT/xwin-${bits}.log"'" 2>&1 || true
        timeout 30 ./wine "'"$TOOLS/probe64.exe"'" dump "LateTest" "'"$plog"'" HEALTHY >>"'"$OUT/steps-${bits}.log"'" 2>&1
        "'"$TOOLS/wex-xgrab"'" "'"$OUT/healthy-${bits}-${DPI}.ppm"'" 2>/dev/null || true
        timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
        sleep 1

        # --- Test 1: Explorer folder window with dead shortcuts ---
        echo "[step] explorer_hang" >>"'"$OUT/steps-${bits}.log"'"
        echo "=== EXPLORER_HANG ===" >>"'"$plog"'"
        start_desktop
        touch "'"$gate"'"
        env LD_PRELOAD="'"$TOOLS/ui-freeze-preload.so"'" \
            WEX_FREEZE_PATH="'"$freeze_dir"'" \
            WEX_FREEZE_GATE="'"$gate"'" \
            WEX_FREEZE_LOG="'"$flog"'" \
            timeout 30 ./wine explorer.exe "C:\\LateTest" >>"'"$OUT/steps-${bits}.log"'" 2>&1 &
        sleep 0.2
        timeout 30 ./wine "'"$TOOLS/probe64.exe"'" ping "LateTest" "'"$plog"'" 2500 0 >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "PING_RC=$?" >>"'"$plog"'"
        "'"$TOOLS/wex-xgrab"'" "'"$OUT/during-${bits}-${DPI}.ppm"'" 2>/dev/null || true

        # Release gate and verify real icons follow
        rm -f "'"$gate"'"
        sleep 2
        timeout 30 ./wine "'"$TOOLS/probe64.exe"'" dump "LateTest" "'"$plog"'" AFTER >>"'"$OUT/steps-${bits}.log"'" 2>&1
        "'"$TOOLS/wex-xgrab"'" "'"$OUT/after-${bits}-${DPI}.ppm"'" 2>/dev/null || true
        timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
        sleep 1

        # --- Test 2: Close window while target hangs ---
        echo "[step] explorer_close" >>"'"$OUT/steps-${bits}.log"'"
        echo "=== EXPLORER_CLOSE ===" >>"'"$plog"'"
        start_desktop
        touch "'"$gate"'"
        env LD_PRELOAD="'"$TOOLS/ui-freeze-preload.so"'" \
            WEX_FREEZE_PATH="'"$freeze_dir"'" \
            WEX_FREEZE_GATE="'"$gate"'" \
            WEX_FREEZE_LOG="'"$flog"'" \
            timeout 30 ./wine explorer.exe "C:\\LateTest" >>"'"$OUT/steps-${bits}.log"'" 2>&1 &
        sleep 0.2
        timeout 30 ./wine "'"$probe"'" ping "LateTest" "'"$plog"'" 1000 1 >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "CLOSE_PING_RC=$?" >>"'"$plog"'"
        rm -f "'"$gate"'"
        timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
        sleep 1

        # --- Test 3: ExplorerBrowser navigate away while hanging ---
        echo "[step] ebrowser" >>"'"$OUT/steps-${bits}.log"'"
        echo "=== EBROWSER_NAV ===" >>"'"$plog"'"
        touch "'"$gate"'"
        env LD_PRELOAD="'"$TOOLS/ui-freeze-preload.so"'" \
            WEX_FREEZE_PATH="'"$freeze_dir"'" \
            WEX_FREEZE_GATE="'"$gate"'" \
            WEX_FREEZE_LOG="'"$flog"'" \
            timeout 30 ./wine "'"$probe"'" ebrowser "C:\\LateTest" "'"$plog"'" "C:\\Healthy" 3500 800 1 >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "EB_RC=$?" >>"'"$plog"'"
        rm -f "'"$gate"'"
        timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
        sleep 1

        # --- Test 4: File Open dialog (IFileOpenDialog) while hanging ---
        echo "[step] itemdlg" >>"'"$OUT/steps-${bits}.log"'"
        echo "=== ITEMDLG ===" >>"'"$plog"'"
        touch "'"$gate"'"
        env LD_PRELOAD="'"$TOOLS/ui-freeze-preload.so"'" \
            WEX_FREEZE_PATH="'"$freeze_dir"'" \
            WEX_FREEZE_GATE="'"$gate"'" \
            WEX_FREEZE_LOG="'"$flog"'" \
            timeout 30 ./wine "'"$probe"'" itemdlg "C:\\LateTest" "'"$plog"'" 2500 >>"'"$OUT/steps-${bits}.log"'" 2>&1
        echo "ITEMDLG_RC=$?" >>"'"$plog"'"
        rm -f "'"$gate"'"
        timeout 15 ./server/wineserver -k >/dev/null 2>&1 || true
        echo "[step] done" >>"'"$OUT/steps-${bits}.log"'"
    '

    # Convert PPM captures to PNG
    for kind in healthy during after; do
        if [ -f "$OUT/${kind}-${bits}-${DPI}.ppm" ]; then
            python3 -c "from PIL import Image; Image.open('$OUT/${kind}-${bits}-${DPI}.ppm').save('$OUT/${kind}-${bits}-${DPI}.png')" 2>/dev/null || true
            rm -f "$OUT/${kind}-${bits}-${DPI}.ppm"
        fi
    done

    # Normalize CRLF from Windows probe output
    tr -d '\r' < "$plog" > "$plog.lf" && mv "$plog.lf" "$plog"

    echo "--- [$bits-bit ${DPI} DPI] probe log summary ---"
    grep -E '^(===|FOUND|PING_SUMMARY|PING_RC|CLOSE_|EBROWSER_|BROWSE|ITEMDLG_|FAIL)' "$plog" || true
    echo "--- [$bits-bit ${DPI} DPI] freeze log (first 20 lines) ---"
    head -n 20 "$flog" 2>/dev/null || echo "(no freeze log entries)"

    # Assertions
    if [ -s "$flog" ]; then ok "[$bits] preload intercepted hung target calls"; else bad "[$bits] preload intercepted nothing"; fi
    local after_ms
    after_ms=$(awk '/^=== EXPLORER_HANG ===/{f=1} f && /^FOUND /{for(i=1;i<=NF;i++) if($i~/^after_ms=/) {sub("after_ms=","",$i); print $i; exit}}' "$plog")
    if [ -n "$after_ms" ] && [ "$after_ms" -le 2000 ]; then ok "[$bits] explorer window up in ${after_ms}ms"; else bad "[$bits] explorer window slow/missing (${after_ms:-none}ms)"; fi
    if awk '/^=== EXPLORER_HANG ===/{f=1} /^=== EXPLORER_CLOSE ===/{f=0} f && /^PING_SUMMARY /{if($0~/timeouts=0 /) found=1} END{exit !found}' "$plog"; then
        ok "[$bits] explorer replied within 100ms throughout hang"
    else
        bad "[$bits] explorer timed out during hang"
    fi
    if awk '/^=== EXPLORER_CLOSE ===/{f=1} /^=== EBROWSER_NAV ===/{f=0} f && /^CLOSE_RESULT /{if($0~/wait=0 /) found=1} END{exit !found}' "$plog"; then
        ok "[$bits] explorer exited within 3s while target hung"
    else
        bad "[$bits] explorer did not exit within 3s while target hung"
    fi
    if awk '/^=== EBROWSER_NAV ===/{f=1} /^=== ITEMDLG ===/{f=0} f && /^EBROWSER_EXIT /{if($0~/timeouts=0 /) found=1} END{exit !found}' "$plog"; then
        ok "[$bits] explorerbrowser navigate stayed responsive"
    else
        bad "[$bits] explorerbrowser navigate timed out"
    fi
    if awk '/^=== ITEMDLG ===/{f=1} f && /^ITEMDLG_DONE /{if($0~/timeouts=0 /) found=1} END{exit !found}' "$plog"; then
        ok "[$bits] file dialog stayed responsive"
    else
        bad "[$bits] file dialog timed out"
    fi

    # Check ordinary .txt files had their healthy icon index during the hang, and dead shortcuts
    # stayed generic during hang and updated to real icons (matching HEALTHY set) after release.
    local ref_txt ref_gen ref_app1 ref_app2 ref_fld dur_txt_bad bef_app1 bef_app2 bef_fld aft_app1 aft_app2 aft_fld
    ref_txt=$(awk '/^ITEM HEALTHY .*name=file00(\.txt)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    ref_gen=$(awk '/^ITEM HEALTHY_INIT .*name=dead-app(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    ref_app1=$(awk '/^ITEM HEALTHY .*name=dead-app(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    ref_app2=$(awk '/^ITEM HEALTHY .*name=dead-app-icon(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    ref_fld=$(awk '/^ITEM HEALTHY .*name=dead-folder(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    dur_txt_bad=$(awk -v r="$ref_txt" '/^ITEM BEFORE .*name=file0[0-9](\.txt)?$/{seen++; for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); if($i!=r) bad++}} END{if(seen!=10) print "missing:"seen; else print bad+0}' "$plog")
    bef_app1=$(awk '/^ITEM BEFORE .*name=dead-app(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    bef_app2=$(awk '/^ITEM BEFORE .*name=dead-app-icon(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    bef_fld=$(awk '/^ITEM BEFORE .*name=dead-folder(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    aft_app1=$(awk '/^ITEM AFTER .*name=dead-app(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    aft_app2=$(awk '/^ITEM AFTER .*name=dead-app-icon(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    aft_fld=$(awk '/^ITEM AFTER .*name=dead-folder(\.lnk)?$/{for(i=1;i<=NF;i++) if($i~/^img=/) {sub("img=","",$i); print $i; exit}}' "$plog")
    if [ -n "$ref_txt" ] && [ "$dur_txt_bad" = "0" ]; then
        ok "[$bits] 10 ordinary files had their icon ($ref_txt) during hang"
    else
        bad "[$bits] ordinary file icons wrong during hang (ref=${ref_txt:-none} bad=$dur_txt_bad)"
    fi
    if [ -n "$ref_app2" ] && [ -n "$bef_app2" ] && [ -n "$aft_app2" ] && [ "$ref_app2" != "$bef_app2" ] && \
       [ "$bef_app2" != "$aft_app2" ] && [ "$aft_app1" = "$aft_app2" ] && \
       { [ "$aft_app2" = "$ref_app2" ] || [ "$aft_app2" = "$ref_fld" ]; }; then
        ok "[$bits] dead-app-icon.lnk updated from generic ($bef_app2) to healthy icon (ref=$ref_app2 after=$aft_app2)"
    else
        bad "[$bits] dead-app-icon.lnk did not match healthy icon (gen=${ref_gen:-none} ref=${ref_app2:-none} bef=${bef_app2:-none} after=${aft_app1:-none}/${aft_app2:-none})"
    fi
    if [ -n "$ref_fld" ] && [ -n "$bef_fld" ] && [ -n "$aft_fld" ] && [ "$ref_fld" != "$bef_fld" ] && \
       [ "$bef_fld" != "$aft_fld" ] && [ "$aft_fld" != "$aft_app2" ] && \
       { [ "$aft_fld" = "$ref_fld" ] || [ "$aft_fld" = "$ref_app2" ]; }; then
        ok "[$bits] dead-folder.lnk updated from generic ($bef_fld) to healthy icon (ref=$ref_fld after=$aft_fld)"
    else
        bad "[$bits] dead-folder.lnk did not match healthy icon (gen=${ref_gen:-none} ref=${ref_fld:-none} bef=${bef_fld:-none} after=${aft_fld:-none})"
    fi
    # Check preload log: hung calls must NOT run on any Linux main thread (pid == tid)
    local main_hits
    main_hits=$(awk 'NF>0 {split($1,a,"/"); if(a[1]==a[2]) n++} END{print n+0}' "$flog" 2>/dev/null || echo 0)
    if [ -s "$flog" ] && [ "$main_hits" = "0" ]; then
        ok "[$bits] hung calls ran only on worker threads (0 main-thread hits)"
    else
        bad "[$bits] hung calls hit a main thread ($main_hits hits in $flog)"
    fi
}

if [ "$BITS" = "both" ]; then
    run_one_width 64
    run_one_width 32
else
    run_one_width "$BITS"
fi

if [ "$RC" = "0" ]; then
    echo "PASS x11-folder-late"
else
    echo "FAIL x11-folder-late (outputs in $OUT)"
fi
exit "$RC"
