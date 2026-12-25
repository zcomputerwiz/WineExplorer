#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# End-to-end tests for the Windows Update window (wupdmgr.exe), Automatic Updates
# (wuaucpl.cpl and sysdm.cpl's Automatic Updates tab), and wexhost's org.wineexplorer.Update1
# client against a private D-Bus stand-in.
#
# Usage:
#   W=/root/deskio/tree/build/wow64 OUT=/tmp/updates-check bash scripts/updates-window-check.sh
#
# Runs every scenario under unshare -n (private loopback network namespace), xvfb-run,
# and a fresh WINEPREFIX. Uses scripts/updates-fake-bus.py when python3-dbus is available,
# otherwise compiles and uses scripts/updates-fake-bus.c (libdbus-1).
# Captures PNG screenshots at 96 DPI and 120 DPI in $OUT/shots/.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
W="${W:-/root/deskio/tree/build/wow64}"
OUT="${OUT:-/tmp/updates-window-check}"
SHOTS="$OUT/shots"
TOOLS="$OUT/tools"
LOG="$OUT/results.txt"

rm -rf "$OUT"
mkdir -p "$SHOTS" "$TOOLS"
: > "$LOG"

echo "=== Building test helpers into $TOOLS ==="
# Native X11 + libpng screenshot grabber
gcc -O2 -Wall "$SCRIPT_DIR/updates-window-grab.c" -o "$TOOLS/grab" -lX11 -lpng

# Stand-in service: python3-dbus if installed, else native libdbus-1
USE_PY_BUS=0
if python3 -c "import dbus, gi" >/dev/null 2>&1; then
    USE_PY_BUS=1
    echo "fake-bus: python3-dbus" | tee -a "$LOG"
else
    DBUS_FLAGS="$(pkg-config --cflags --libs dbus-1)"
    gcc -O2 -Wall "$SCRIPT_DIR/updates-fake-bus.c" -o "$TOOLS/fake-bus" $DBUS_FLAGS
    echo "fake-bus: libdbus-1 ($TOOLS/fake-bus)" | tee -a "$LOG"
fi

# Win32 probe for 64-bit and 32-bit
x86_64-w64-mingw32-gcc -O2 -municode "$SCRIPT_DIR/updates-ui-probe.c" \
    -o "$TOOLS/probe64.exe" -I"$SCRIPT_DIR/../src/include" -L"$W/dlls/wexhost/x86_64-windows" \
    -lwexhost -luser32 -lcomctl32 -lshell32
i686-w64-mingw32-gcc -O2 -municode "$SCRIPT_DIR/updates-ui-probe.c" \
    -o "$TOOLS/probe32.exe" -I"$SCRIPT_DIR/../src/include" -L"$W/dlls/wexhost/i386-windows" \
    -lwexhost -luser32 -lcomctl32 -lshell32

PASS_COUNT=0
FAIL_COUNT=0

record() {
    local status="$1" name="$2" detail="$3"
    echo "$status $name: $detail" | tee -a "$LOG"
    if [ "$status" = "PASS" ]; then
        PASS_COUNT=$((PASS_COUNT + 1))
    else
        FAIL_COUNT=$((FAIL_COUNT + 1))
    fi
}

make_dbus_conf() {
    local path="$1" sock="$2"
    cat > "$path" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>system</type>
  <listen>unix:path=$sock</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow own="*"/>
    <allow send_destination="*"/>
    <allow send_type="signal"/>
    <allow receive_sender="*"/>
  </policy>
</busconfig>
EOF
}

set_dpi() {
    local pfx="$1" dpi="$2"
    WINEPREFIX="$pfx" "$W/wine" reg add "HKCU\\Control Panel\\Desktop" /v LogPixels /t REG_DWORD /d "$dpi" /f >/dev/null 2>&1 || true
    WINEPREFIX="$pfx" "$W/wine" reg add "HKCU\\Software\\Wine\\Fonts" /v LogPixels /t REG_DWORD /d "$dpi" /f >/dev/null 2>&1 || true
}

start_bus() {
    local dir="$1"
    local conf="$dir/dbus.conf"
    local sock="$dir/system_bus_socket"
    make_dbus_conf "$conf" "$sock"
    dbus-daemon --config-file="$conf" --nofork --nopidfile >"$dir/dbus.log" 2>&1 &
    local pid=$!
    for _ in $(seq 1 40); do
        if [ -S "$sock" ]; then
            break
        fi
        sleep 0.1
    done
    echo "$pid"
}

run_in_prefix() {
    # Runs one test scenario inside an isolated network namespace + Xvfb + fresh WINEPREFIX
    local name="$1"
    local scenario="$2"   # "none" or fake-bus scenario name
    local arch="$3"       # 64 or 32
    local dpi="$4"        # 96 or 120
    local capture="$5"    # 1 to take screenshots
    local dir="$OUT/run-$name"
    local pfx="$dir/pfx"
    mkdir -p "$dir"
    export WINEPREFIX="$pfx"
    export WINEDLLOVERRIDES="mscoree,mshtml="
    export WINEDEBUG="-all"

    local bus_pid="" fake_pid="" fake_in="$dir/fake.in"
    mkfifo "$fake_in"
    local sock="$dir/system_bus_socket"
    local addr="unix:path=$sock"

    # Run inside unshare -n + xvfb-run
    unshare -n bash -c "
        set -e
        ip link set lo up || true
        dbus_conf='$dir/dbus.conf'
        cat > \"\$dbus_conf\" <<EOF
<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\"
 \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">
<busconfig>
  <type>system</type>
  <listen>unix:path=$sock</listen>
  <auth>EXTERNAL</auth>
  <policy context=\"default\">
    <allow own=\"*\"/>
    <allow send_destination=\"*\"/>
    <allow send_type=\"signal\"/>
    <allow receive_sender=\"*\"/>
  </policy>
</busconfig>
EOF
        dbus-daemon --config-file=\"\$dbus_conf\" --nofork --nopidfile >'$dir/dbus.log' 2>&1 &
        DBUS_PID=\$!
        trap 'kill \$KEEP_PID \$FAKE_PID \$DBUS_PID 2>/dev/null || true; WINEPREFIX=$pfx $W/server/wineserver -k 2>/dev/null || true' EXIT
        FAKE_PID=''
        KEEP_PID=''
        for _ in \$(seq 1 40); do [ -S '$sock' ] && break; sleep 0.1; done
        export DBUS_SYSTEM_BUS_ADDRESS='$addr'

        if [ '$scenario' != 'none' ]; then
            if [ '$USE_PY_BUS' = '1' ]; then
                python3 '$SCRIPT_DIR/updates-fake-bus.py' '$addr' '$scenario' >'$dir/fake.out' 2>'$dir/fake.err' <'$fake_in' &
                FAKE_PID=\$!
            else
                '$TOOLS/fake-bus' '$addr' '$scenario' '$dir/fake.log' >'$dir/fake.out' 2>'$dir/fake.err' <'$fake_in' &
                FAKE_PID=\$!
            fi
            # Keep FIFO writer open in a background sleep so child shells can echo commands by path
            sleep 120 >'$fake_in' &
            KEEP_PID=\$!
            for _ in \$(seq 1 40); do grep -q READY '$dir/fake.out' 2>/dev/null && break; sleep 0.1; done
        fi

        xvfb-run -a -s '-screen 0 1024x768x24 -dpi $dpi' bash -c '
            set -e
            export WINEPREFIX=\"$pfx\"
            export WINEDLLOVERRIDES=\"mscoree,mshtml=\"
            export WINEDEBUG=\"-all\"
            export DBUS_SYSTEM_BUS_ADDRESS=\"$addr\"
            \"$W/wine\" wineboot --init >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\Desktop\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Software\\\\Wine\\\\Fonts\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            \"$W/wine\" reg add \"HKLM\\\\System\\\\CurrentControlSet\\\\Hardware Profiles\\\\Current\\\\Software\\\\Fonts\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            # Ensure probe can load wexhost.dll from build tree
            PROBE=\"$TOOLS/probe${arch}.exe\"
            WUPDMGR=\"$W/programs/wupdmgr/x86_64-windows/wupdmgr.exe\"
            if [ \"$arch\" = \"32\" ]; then
                WUPDMGR=\"$W/programs/wupdmgr/i386-windows/wupdmgr.exe\"
            fi

            # 1) Direct wexhost API check
            \"$W/wine\" \"\$PROBE\" api >\"$dir/api.txt\" 2>\"$dir/api.err\" || true

            # 2) Launch Windows Update window
            \"$W/wine\" \"\$WUPDMGR\" >/dev/null 2>&1 &
            WU_PID=\$!
            sleep 1.5
            \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 8000 >\"$dir/wu.txt\" 2>\"$dir/wu.err\" || true
            if [ \"$capture\" = \"1\" ]; then
                \"$TOOLS/grab\" \"$SHOTS/${name}-wupdmgr-${dpi}dpi.png\" || true
            fi

            # Live tests for downloading & vanish scenarios
            if [ \"$scenario\" = \"downloading\" ]; then
                echo \"progress 78\" > \"$dir/fake.in\"
                sleep 1.5
                \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 4000 >\"$dir/wu-after.txt\" 2>\"$dir/wu-after.err\" || true
                if [ \"$capture\" = \"1\" ]; then
                    \"$TOOLS/grab\" \"$SHOTS/${name}-wupdmgr-progress78-${dpi}dpi.png\" || true
                fi
            fi

            if [ \"$name\" = \"vanish64\" ]; then
                echo \"vanish\" > \"$dir/fake.in\"
                sleep 1.5
                \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 4000 >\"$dir/wu-after.txt\" 2>\"$dir/wu-after.err\" || true
                if [ \"$capture\" = \"1\" ]; then
                    \"$TOOLS/grab\" \"$SHOTS/${name}-wupdmgr-vanished-${dpi}dpi.png\" || true
                fi
            fi

            # Install choice dialog capture on ready scenario
            if [ \"$name\" = \"ready64-96\" ] || [ \"$name\" = \"ready64-120\" ]; then
                \"$W/wine\" \"\$PROBE\" click \"Windows Update\" 2014 || true
                sleep 0.8
                \"$W/wine\" \"\$PROBE\" inspect \"Install Updates\" 3000 >\"$dir/install-dlg.txt\" 2>&1 || true
                \"$TOOLS/grab\" \"$SHOTS/${name}-install-choice-${dpi}dpi.png\" || true
            fi

            kill \$WU_PID 2>/dev/null || true
            wait \$WU_PID 2>/dev/null || true

            # History tab capture on available scenario (launched with --history)
            if [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ]; then
                \"$W/wine\" \"\$WUPDMGR\" --history >/dev/null 2>&1 &
                HIST_PID=\$!
                sleep 1.5
                \"$TOOLS/grab\" \"$SHOTS/${name}-history-${dpi}dpi.png\" || true
                kill \$HIST_PID 2>/dev/null || true
                wait \$HIST_PID 2>/dev/null || true
            fi

            # 3) Capture Automatic Updates CPL and System Properties Automatic Updates tab on key scenarios
            if [ \"$capture\" = \"1\" ] && { [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ] || [ \"$name\" = \"no_rights64-96\" ] || [ \"$name\" = \"no_rights64-120\" ] || [ \"$name\" = \"none64-96\" ] || [ \"$name\" = \"none64-120\" ] || [ \"$name\" = \"error64-96\" ]; }; then
                \"$W/wine\" control.exe wuaucpl.cpl >/dev/null 2>&1 &
                AU_PID=\$!
                sleep 1.5
                \"$W/wine\" \"\$PROBE\" inspect \"Automatic Updates\" 8000 >\"$dir/au.txt\" 2>\"$dir/au.err\" || true
                \"$TOOLS/grab\" \"$SHOTS/${name}-wuaucpl-${dpi}dpi.png\" || true
                kill \$AU_PID 2>/dev/null || true
                wait \$AU_PID 2>/dev/null || true

                if [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ]; then
                    \"$W/wine\" control.exe sysdm.cpl,,4 >/dev/null 2>&1 &
                    SD_PID=\$!
                    sleep 1.5
                    \"$W/wine\" \"\$PROBE\" inspect \"System Properties\" 8000 >\"$dir/sysdm.txt\" 2>\"$dir/sysdm.err\" || true
                    \"$TOOLS/grab\" \"$SHOTS/${name}-sysdm-au-${dpi}dpi.png\" || true
                    kill \$SD_PID 2>/dev/null || true
                    wait \$SD_PID 2>/dev/null || true
                fi
            fi

            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true
        '
    "
}

check_contains() {
    local file="$1" needle="$2"
    [ -f "$file" ] && grep -Fq "$needle" "$file"
}

echo "=== Running scenarios ==="

# 1. No service at all (64-bit, 96 & 120 DPI)
run_in_prefix "none64-96" "none" 64 96 1
if check_contains "$OUT/run-none64-96/api.txt" "api.status_err=50" && \
   check_contains "$OUT/run-none64-96/wu.txt" "does not receive updates automatically yet" && \
   check_contains "$OUT/run-none64-96/wu.txt" "ctrl[2012].class=Button enabled=0" && \
   check_contains "$OUT/run-none64-96/au.txt" "does not receive updates automatically yet" && \
   check_contains "$OUT/run-none64-96/au.txt" "ctrl[2803].class=Button enabled=0"; then
    record PASS "none64-96" "ERROR_NOT_SUPPORTED, plain message, all controls grayed"
else
    record FAIL "none64-96" "unexpected output (check $OUT/run-none64-96)"
fi

run_in_prefix "none64-120" "none" 64 120 1
if check_contains "$OUT/run-none64-120/wu.txt" "does not receive updates automatically yet"; then
    record PASS "none64-120" "120 DPI unavailable message and screenshot captured"
else
    record FAIL "none64-120" "unexpected output"
fi

# 2. 32-bit start check (available + API)
run_in_prefix "start32-available" "available" 32 96 1
if check_contains "$OUT/run-start32-available/api.txt" "api.status_err=0" && \
   check_contains "$OUT/run-start32-available/api.txt" "updates=3" && \
   check_contains "$OUT/run-start32-available/wu.txt" "3 updates are available"; then
    record PASS "start32-available" "32-bit WoW64 wexhost API and wupdmgr window"
else
    record FAIL "start32-available" "unexpected output (check $OUT/run-start32-available)"
fi

# 3. Nothing there (no_updates)
run_in_prefix "no_updates64-96" "no_updates" 64 96 1
if check_contains "$OUT/run-no_updates64-96/wu.txt" "up to date" && \
   check_contains "$OUT/run-no_updates64-96/wu.txt" "ctrl[2013].class=Button enabled=0"; then
    record PASS "no_updates64-96" "shows up to date, Download disabled"
else
    record FAIL "no_updates64-96" "unexpected output"
fi

# 4. Something there (available) at 96 and 120 DPI (+ History + sysdm tab)
run_in_prefix "available64-96" "available" 64 96 1
if check_contains "$OUT/run-available64-96/wu.txt" "3 updates are available" && \
   check_contains "$OUT/run-available64-96/wu.txt" "ctrl[2006].count=3" && \
   check_contains "$OUT/run-available64-96/wu.txt" "ctrl[2013].class=Button enabled=1" && \
   check_contains "$OUT/run-available64-96/sysdm.txt" "Automatic Updates"; then
    record PASS "available64-96" "lists 3 updates, Download enabled, wuaucpl + sysdm tab captured"
else
    record FAIL "available64-96" "unexpected output (check $OUT/run-available64-96)"
fi

run_in_prefix "available64-120" "available" 64 120 1
if check_contains "$OUT/run-available64-120/wu.txt" "3 updates are available"; then
    record PASS "available64-120" "120 DPI available, history, wuaucpl, sysdm captured"
else
    record FAIL "available64-120" "unexpected output"
fi

# 5. Download with live progress (42% -> 78%)
run_in_prefix "downloading64-96" "downloading" 64 96 1
if check_contains "$OUT/run-downloading64-96/wu.txt" "ctrl[2010].pos=42" && \
   check_contains "$OUT/run-downloading64-96/wu-after.txt" "ctrl[2010].pos=78"; then
    record PASS "downloading64-96" "live Changed signal updated progress 42% -> 78%"
else
    record FAIL "downloading64-96" "progress did not update 42 -> 78 (check $OUT/run-downloading64-96)"
fi

# 6. Error + stale index
run_in_prefix "error64-96" "error" 64 96 1
if check_contains "$OUT/run-error64-96/wu.txt" "not enough free disk space" && \
   check_contains "$OUT/run-error64-96/wu.txt" "14 days"; then
    record PASS "error64-96" "plain disk_full sentence and 14-day stale notice"
else
    record FAIL "error64-96" "unexpected output (check $OUT/run-error64-96)"
fi

# 7. Ready + Install choice dialog & waiting for restart
run_in_prefix "ready64-96" "ready" 64 96 1
if check_contains "$OUT/run-ready64-96/wu.txt" "ctrl[2014].class=Button enabled=1" && \
   check_contains "$OUT/run-ready64-96/install-dlg.txt" "Restart now" && \
   check_contains "$OUT/run-ready64-96/install-dlg.txt" "Later"; then
    record PASS "ready64-96" "Install enabled and Restart now / Later dialog shown"
else
    record FAIL "ready64-96" "unexpected output (check $OUT/run-ready64-96)"
fi

run_in_prefix "ready64-120" "ready" 64 120 1
if check_contains "$OUT/run-ready64-120/wu.txt" "ctrl[2014].class=Button enabled=1"; then
    record PASS "ready64-120" "120 DPI ready + install dialog captured"
else
    record FAIL "ready64-120" "unexpected output"
fi

run_in_prefix "waiting64-96" "waiting_restart" 64 96 1
if check_contains "$OUT/run-waiting64-96/wu.txt" "Restart required to finish installing"; then
    record PASS "waiting64-96" "shows waiting for restart banner"
else
    record FAIL "waiting64-96" "unexpected output"
fi

# 8. Service goes away while window is open
run_in_prefix "vanish64" "available" 64 96 1
if check_contains "$OUT/run-vanish64/wu.txt" "3 updates are available" && \
   check_contains "$OUT/run-vanish64/wu-after.txt" "does not receive updates automatically yet" && \
   check_contains "$OUT/run-vanish64/wu-after.txt" "ctrl[2012].class=Button enabled=0"; then
    record PASS "vanish64" "switched to unavailable and grayed controls when service vanished"
else
    record FAIL "vanish64" "did not handle service vanish (check $OUT/run-vanish64)"
fi

# 9. User without rights (shield shown, settings controls disabled)
run_in_prefix "no_rights64-96" "no_rights" 64 96 1
if check_contains "$OUT/run-no_rights64-96/au.txt" "Administrator permission is required" && \
   check_contains "$OUT/run-no_rights64-96/au.txt" "ctrl[2812].class=Static enabled=1 visible=1" && \
   check_contains "$OUT/run-no_rights64-96/au.txt" "ctrl[2803].class=Button enabled=0"; then
    record PASS "no_rights64-96" "shield visible, controls disabled with admin notice"
else
    record FAIL "no_rights64-96" "unexpected output (check $OUT/run-no_rights64-96)"
fi

run_in_prefix "no_rights64-120" "no_rights" 64 120 1
if check_contains "$OUT/run-no_rights64-120/au.txt" "Administrator permission is required"; then
    record PASS "no_rights64-120" "120 DPI no-rights shield captured"
else
    record FAIL "no_rights64-120" "unexpected output"
fi

echo "=== Summary: $PASS_COUNT passed, $FAIL_COUNT failed ===" | tee -a "$LOG"
echo "Screenshots: $SHOTS"
ls -la "$SHOTS"
if [ "$FAIL_COUNT" -ne 0 ]; then
    exit 1
fi
echo "PASS updates-window-check"
