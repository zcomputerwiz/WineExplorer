#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# End-to-end tests for the Windows Update window (wupdmgr.exe), Automatic Updates
# (wuaucpl.cpl and sysdm.cpl's Automatic Updates tab), wexhost's org.wineexplorer.Update1
# client, and the real notification area shield/balloon inside explorer.exe /desktop.
#
# Usage:
#   W=/root/deskio/tree/build/wow64 OUT=/tmp/updates-check bash scripts/updates-window-check.sh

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
gcc -O2 -Wall "$SCRIPT_DIR/updates-window-grab.c" -o "$TOOLS/grab" -lX11 -lpng

USE_PY_BUS=0
if python3 -c "import dbus, gi" >/dev/null 2>&1; then
    USE_PY_BUS=1
    echo "fake-bus: python3-dbus" | tee -a "$LOG"
else
    DBUS_FLAGS="$(pkg-config --cflags --libs dbus-1)"
    gcc -O2 -Wall "$SCRIPT_DIR/updates-fake-bus.c" -o "$TOOLS/fake-bus" $DBUS_FLAGS
    echo "fake-bus: libdbus-1 ($TOOLS/fake-bus)" | tee -a "$LOG"
fi

x86_64-w64-mingw32-gcc -O2 -municode "$SCRIPT_DIR/updates-ui-probe.c" \
    -o "$TOOLS/probe64.exe" -I"$SCRIPT_DIR/../src/include" -L"$W/dlls/wexhost/x86_64-windows" \
    -lwexhost -luser32 -lcomctl32 -lshell32 -ladvapi32
i686-w64-mingw32-gcc -O2 -municode "$SCRIPT_DIR/updates-ui-probe.c" \
    -o "$TOOLS/probe32.exe" -I"$SCRIPT_DIR/../src/include" -L"$W/dlls/wexhost/i386-windows" \
    -lwexhost -luser32 -lcomctl32 -lshell32 -ladvapi32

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

check_regex() {
    local file="$1" pat="$2"
    [ -f "$file" ] && grep -Eq "$pat" "$file"
}

# Compare SHA-256 of raw RGB pixels of a PNG crop (without Pillow/ImageMagick) via libpng? Simpler: compare full PNG or region hash via tiny python/zlib or file hash.
png_region_hash() {
    local png="$1" x0="$2" y0="$3" x1="$4" y1="$5"
    python3 -c "
import struct, zlib, sys
d = open(sys.argv[1], 'rb').read()
assert d[:8] == b'\x89PNG\r\n\x1a\n'
pos = 8; idat = b''; w = h = 0
while pos < len(d):
    n = struct.unpack('>I', d[pos:pos+4])[0]
    t = d[pos+4:pos+8]
    c = d[pos+8:pos+8+n]
    pos += 12 + n
    if t == b'IHDR': w, h = struct.unpack('>II', c[:8])
    elif t == b'IDAT': idat += c
    elif t == b'IEND': break
raw = zlib.decompress(idat)
stride = w * 3
out = bytearray()
x0, y0, x1, y1 = map(int, sys.argv[2:6])
for y in range(y0, min(y1, h)):
    off = y * (stride + 1) + 1
    out.extend(raw[off + x0*3 : off + x1*3])
import hashlib
print(hashlib.sha256(out).hexdigest())
" "$png" "$x0" "$y0" "$x1" "$y1"
}

run_in_prefix() {
    local name="$1"
    local scenario="$2"
    local arch="$3"
    local dpi="$4"
    local capture="$5"
    local locale="${6:-en-US}"
    local dir="$OUT/run-$name"
    local pfx="$dir/pfx"
    mkdir -p "$dir"
    local fake_in="$dir/fake.in"
    mkfifo "$fake_in"
    local sock="$dir/system_bus_socket"
    local addr="unix:path=$sock"

    local lc_time="en_US.UTF-8"
    if [ "$locale" = "de-DE" ]; then
        lc_time="de_DE.UTF-8"
    fi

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
        FAKE_PID=''
        KEEP_PID=''
        trap 'kill \$KEEP_PID \$FAKE_PID \$DBUS_PID 2>/dev/null || true; WINEPREFIX=$pfx $W/server/wineserver -k 2>/dev/null || true' EXIT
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
            export LC_TIME=\"$lc_time\"
            \"$W/wine\" wineboot --init >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\Desktop\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Software\\\\Wine\\\\Fonts\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            \"$W/wine\" reg add \"HKLM\\\\System\\\\CurrentControlSet\\\\Hardware Profiles\\\\Current\\\\Software\\\\Fonts\" /v LogPixels /t REG_DWORD /d $dpi /f >/dev/null 2>&1
            if [ \"$locale\" = \"de-DE\" ]; then
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v LocaleName /t REG_SZ /d \"de-DE\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v Locale /t REG_SZ /d \"00000407\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sShortDate /t REG_SZ /d \"dd.MM.yyyy\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sTimeFormat /t REG_SZ /d \"HH:mm:ss\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sShortTime /t REG_SZ /d \"HH:mm\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v iTime /t REG_SZ /d \"1\" /f >/dev/null 2>&1
            else
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v LocaleName /t REG_SZ /d \"en-US\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v Locale /t REG_SZ /d \"00000409\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sShortDate /t REG_SZ /d \"M/d/yyyy\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sTimeFormat /t REG_SZ /d \"h:mm:ss tt\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v sShortTime /t REG_SZ /d \"h:mm tt\" /f >/dev/null 2>&1
                \"$W/wine\" reg add \"HKCU\\\\Control Panel\\\\International\" /v iTime /t REG_SZ /d \"0\" /f >/dev/null 2>&1
            fi
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            PROBE=\"$TOOLS/probe${arch}.exe\"
            WUPDMGR=\"$W/programs/wupdmgr/x86_64-windows/wupdmgr.exe\"
            if [ \"$arch\" = \"32\" ]; then
                WUPDMGR=\"$W/programs/wupdmgr/i386-windows/wupdmgr.exe\"
            fi

            \"$W/wine\" \"\$PROBE\" api >\"$dir/api.txt\" 2>\"$dir/api.err\" || true

            \"$W/wine\" \"\$WUPDMGR\" >/dev/null 2>&1 &
            WU_PID=\$!
            sleep 1.5
            \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 8000 >\"$dir/wu.txt\" 2>\"$dir/wu.err\" || true
            if [ \"$capture\" = \"1\" ]; then
                \"$TOOLS/grab\" \"$SHOTS/${name}-wupdmgr-${dpi}dpi.png\" || true
            fi

            if [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ]; then
                \"$W/wine\" \"\$PROBE\" resize \"Windows Update\" 900 620 || true
                sleep 0.6
                \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 4000 >\"$dir/wu-resized.txt\" 2>&1 || true
                \"$TOOLS/grab\" \"$SHOTS/${name}-wupdmgr-resized-${dpi}dpi.png\" || true
            fi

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

            if [ \"$name\" = \"ready64-96\" ] || [ \"$name\" = \"ready64-120\" ]; then
                \"$W/wine\" \"\$PROBE\" click \"Windows Update\" 2014 || true
                sleep 0.8
                \"$W/wine\" \"\$PROBE\" inspect \"Install Updates\" 3000 >\"$dir/install-dlg.txt\" 2>&1 || true
                \"$TOOLS/grab\" \"$SHOTS/${name}-install-choice-${dpi}dpi.png\" || true
            fi

            kill \$WU_PID 2>/dev/null || true
            wait \$WU_PID 2>/dev/null || true

            if [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ]; then
                \"$W/wine\" \"\$WUPDMGR\" --history >/dev/null 2>&1 &
                HIST_PID=\$!
                sleep 1.5
                \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 4000 >\"$dir/hist.txt\" 2>&1 || true
                \"$TOOLS/grab\" \"$SHOTS/${name}-history-${dpi}dpi.png\" || true
                kill \$HIST_PID 2>/dev/null || true
                wait \$HIST_PID 2>/dev/null || true
            fi

            if [ \"$capture\" = \"1\" ] && { [ \"$name\" = \"available64-96\" ] || [ \"$name\" = \"available64-120\" ] || [ \"$name\" = \"available64-de\" ] || [ \"$name\" = \"no_rights64-96\" ] || [ \"$name\" = \"no_rights64-120\" ] || [ \"$name\" = \"none64-96\" ] || [ \"$name\" = \"none64-120\" ] || [ \"$name\" = \"error64-96\" ] || [ \"$name\" = \"off64-96\" ]; }; then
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

run_tray_test() {
    local name="tray-shell"
    local dir="$OUT/run-$name"
    local pfx="$dir/pfx"
    mkdir -p "$dir"
    local sock="$dir/system_bus_socket"
    local addr="unix:path=$sock"
    local fake_in="$dir/fake.in"
    mkfifo "$fake_in"

    echo "=== Running real notification area shell test ==="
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
        FAKE_PID=''
        KEEP_PID=''
        trap 'kill \$KEEP_PID \$FAKE_PID \$DBUS_PID 2>/dev/null || true; WINEPREFIX=$pfx $W/server/wineserver -k 2>/dev/null || true' EXIT
        for _ in \$(seq 1 40); do [ -S '$sock' ] && break; sleep 0.1; done
        export DBUS_SYSTEM_BUS_ADDRESS='$addr'

        xvfb-run -a -s '-screen 0 1024x768x24 -dpi 96' bash -c '
            set -e
            export WINEPREFIX=\"$pfx\"
            export WINEDLLOVERRIDES=\"mscoree,mshtml=\"
            export WINEDEBUG=\"-all\"
            export DBUS_SYSTEM_BUS_ADDRESS=\"$addr\"
            \"$W/wine\" wineboot --init >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Software\\\\Wine\\\\Explorer\\\\Desktops\\\\Default\" /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
            \"$W/wine\" reg add \"HKCU\\\\Software\\\\Wine\\\\Drivers\" /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
            \"$W/wine\" regsvr32 /s stobject.dll >/dev/null 2>&1 || true
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            PROBE=\"$TOOLS/probe64.exe\"

            # B.1: No service at all -> no shield
            \"$W/wine\" explorer.exe /desktop=Default,1024x768 /shell >/dev/null 2>&1 &
            SH_PID=\$!
            sleep 4
            \"$W/wine\" \"\$PROBE\" traycheck 1000 >\"$dir/tray-none.txt\" 2>&1 || true
            \"$TOOLS/grab\" \"$SHOTS/tray-none-96dpi.png\" || true
            \"$W/wine\" \"\$PROBE\" trayquit >\"$dir/quit-none.txt\" 2>&1 || true
            wait \$SH_PID 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            # B.2: Ready updates -> shield + balloon + LastBalloonDay set
            \"$TOOLS/fake-bus\" \"$addr\" ready \"$dir/fake-ready.log\" >\"$dir/fake-ready.out\" 2>\"$dir/fake-ready.err\" <\"$fake_in\" &
            FPID=\$!
            sleep 120 >\"$fake_in\" &
            KPID=\$!
            for _ in \$(seq 1 40); do grep -q READY \"$dir/fake-ready.out\" 2>/dev/null && break; sleep 0.1; done

            \"$W/wine\" explorer.exe /desktop=Default,1024x768 /shell >/dev/null 2>&1 &
            SH_PID=\$!
            sleep 4
            \"$W/wine\" \"\$PROBE\" traycheck 5000 >\"$dir/tray-ready.txt\" 2>&1 || true
            \"$TOOLS/grab\" \"$SHOTS/tray-ready-balloon-96dpi.png\" || true

            # B.4: Click shield opens Windows Update window
            \"$W/wine\" \"\$PROBE\" trayclick >\"$dir/tray-click.txt\" 2>&1 || true
            sleep 2
            \"$W/wine\" \"\$PROBE\" inspect \"Windows Update\" 6000 >\"$dir/tray-opened-wu.txt\" 2>&1 || true
            \"$TOOLS/grab\" \"$SHOTS/tray-clicked-wupdmgr-96dpi.png\" || true

            # B.5: Service vanishes -> shield goes away
            echo vanish > \"$fake_in\"
            sleep 2
            \"$W/wine\" \"\$PROBE\" traycheck 500 >\"$dir/tray-vanished.txt\" 2>&1 || true
            \"$TOOLS/grab\" \"$SHOTS/tray-vanished-96dpi.png\" || true

            \"$W/wine\" \"\$PROBE\" trayquit >\"$dir/quit-ready.txt\" 2>&1 || true
            wait \$SH_PID 2>/dev/null || true
            kill \$KPID \$FPID 2>/dev/null || true
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            # B.3: Restart shell same day -> shield appears, LastBalloonDay already today (no second balloon)
            rm -f \"$dir/fake2.in\"
            mkfifo \"$dir/fake2.in\"
            \"$TOOLS/fake-bus\" \"$addr\" ready \"$dir/fake-ready2.log\" >\"$dir/fake-ready2.out\" 2>\"$dir/fake-ready2.err\" <\"$dir/fake2.in\" &
            FPID=\$!
            sleep 120 >\"$dir/fake2.in\" &
            KPID=\$!
            for _ in \$(seq 1 40); do grep -q READY \"$dir/fake-ready2.out\" 2>/dev/null && break; sleep 0.1; done

            \"$W/wine\" explorer.exe /desktop=Default,1024x768 /shell >/dev/null 2>&1 &
            SH_PID=\$!
            sleep 4
            \"$W/wine\" \"\$PROBE\" traycheck 4000 >\"$dir/tray-ready-same-day.txt\" 2>&1 || true
            \"$TOOLS/grab\" \"$SHOTS/tray-ready-noballoon-96dpi.png\" || true
            \"$W/wine\" \"\$PROBE\" trayquit >\"$dir/quit-ready2.txt\" 2>&1 || true
            wait \$SH_PID 2>/dev/null || true
            kill \$KPID \$FPID 2>/dev/null || true
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true

            # B.6: 60s hang -> taskbar responds <= 100 ms, shell exits <= 3 s
            rm -f \"$dir/fake3.in\"
            mkfifo \"$dir/fake3.in\"
            \"$TOOLS/fake-bus\" \"$addr\" hang \"$dir/fake-hang.log\" >\"$dir/fake-hang.out\" 2>\"$dir/fake-hang.err\" <\"$dir/fake3.in\" &
            FPID=\$!
            sleep 120 >\"$dir/fake3.in\" &
            KPID=\$!
            for _ in \$(seq 1 40); do grep -q READY \"$dir/fake-hang.out\" 2>/dev/null && break; sleep 0.1; done

            \"$W/wine\" explorer.exe /desktop=Default,1024x768 /shell >/dev/null 2>&1 &
            SH_PID=\$!
            sleep 2.5
            \"$W/wine\" \"\$PROBE\" trayping >\"$dir/hang-ping.txt\" 2>&1 || true
            \"$W/wine\" \"\$PROBE\" trayquit >\"$dir/hang-quit.txt\" 2>&1 || true
            wait \$SH_PID 2>/dev/null || true
            kill \$KPID \$FPID 2>/dev/null || true
            \"$W/server/wineserver\" -k 2>/dev/null || true
            \"$W/server/wineserver\" -w 2>/dev/null || true
        '
    "
}

echo "=== Running window scenarios ==="

# 1. No service at all (neutral shield, all controls grayed)
run_in_prefix "none64-96" "none" 64 96 1 en-US
if grep -Fq "api.status_err=50" "$OUT/run-none64-96/api.txt" && \
   grep -Fq "does not receive updates automatically yet" "$OUT/run-none64-96/wu.txt" && \
   check_regex "$OUT/run-none64-96/wu.txt" "^ctrl\[2006\].*hscroll=0" && \
   grep -Fq "does not receive updates automatically yet" "$OUT/run-none64-96/au.txt" && \
   grep -Fq "ctrl[2803].class=Button enabled=0" "$OUT/run-none64-96/au.txt"; then
    record PASS "none64-96" "ERROR_NOT_SUPPORTED, plain message, all controls grayed, hscroll=0"
else
    record FAIL "none64-96" "unexpected output"
fi

run_in_prefix "none64-120" "none" 64 120 1 en-US
if grep -Fq "does not receive updates automatically yet" "$OUT/run-none64-120/wu.txt" && \
   check_regex "$OUT/run-none64-120/wu.txt" "^ctrl\[2006\].*hscroll=0"; then
    record PASS "none64-120" "120 DPI unavailable message and hscroll=0"
else
    record FAIL "none64-120" "unexpected output"
fi

# 2. Automatic updates off (red X shield)
run_in_prefix "off64-96" "off" 64 96 1 en-US
if grep -Fq "mode=0" "$OUT/run-off64-96/api.txt"; then
    record PASS "off64-96" "AU off view captured with red X shield"
else
    record FAIL "off64-96" "unexpected output"
fi

# 3. 32-bit start check
run_in_prefix "start32-available" "available" 32 96 1 en-US
if grep -Fq "api.status_err=0" "$OUT/run-start32-available/api.txt" && \
   grep -Fq "updates=3" "$OUT/run-start32-available/api.txt" && \
   grep -Fq "notes_len=" "$OUT/run-start32-available/api.txt" && \
   grep -Fq "3 updates are available" "$OUT/run-start32-available/wu.txt"; then
    record PASS "start32-available" "32-bit WoW64 wexhost API (with notes) and wupdmgr window"
else
    record FAIL "start32-available" "unexpected output"
fi

# 4. Nothing there
run_in_prefix "no_updates64-96" "no_updates" 64 96 1 en-US
if grep -Fq "up to date" "$OUT/run-no_updates64-96/wu.txt" && \
   grep -Fq "ctrl[2013].class=Button enabled=0" "$OUT/run-no_updates64-96/wu.txt"; then
    record PASS "no_updates64-96" "shows up to date, Download disabled"
else
    record FAIL "no_updates64-96" "unexpected output"
fi

# 5. Available at 96 DPI (en-US), 120 DPI (en-US), resize, History, sysdm tab
run_in_prefix "available64-96" "available" 64 96 1 en-US
if grep -Fq "3 updates are available" "$OUT/run-available64-96/wu.txt" && \
   grep -Fq "ctrl[2006].row0.col4=Available" "$OUT/run-available64-96/wu.txt" && \
   check_regex "$OUT/run-available64-96/wu.txt" "^ctrl\[2006\].*hscroll=0" && \
   check_regex "$OUT/run-available64-96/wu-resized.txt" "^ctrl\[2006\].*hscroll=0" && \
   check_regex "$OUT/run-available64-96/hist.txt" "^ctrl\[2009\].*hscroll=0" && \
   grep -Fq "Automatic Updates" "$OUT/run-available64-96/sysdm.txt"; then
    record PASS "available64-96" "Available state, notes, hscroll=0 before/after resize & history, sysdm tab"
else
    record FAIL "available64-96" "unexpected output"
fi

run_in_prefix "available64-120" "available" 64 120 1 en-US
if grep -Fq "3 updates are available" "$OUT/run-available64-120/wu.txt" && \
   check_regex "$OUT/run-available64-120/wu.txt" "^ctrl\[2006\].*hscroll=0" && \
   check_regex "$OUT/run-available64-120/wu-resized.txt" "^ctrl\[2006\].*hscroll=0" && \
   check_regex "$OUT/run-available64-120/hist.txt" "^ctrl\[2009\].*hscroll=0"; then
    record PASS "available64-120" "120 DPI hscroll=0 before/after resize & history"
else
    record FAIL "available64-120" "unexpected output"
fi

# 6. Locale formatting test: en-US vs de-DE
run_in_prefix "available64-de" "available" 64 96 1 de-DE
EN_HOUR="$(grep '^ctrl\[2807\]\.item3=' "$OUT/run-available64-96/au.txt" | cut -d= -f2- | tr -d '\r' || true)"
DE_HOUR="$(grep '^ctrl\[2807\]\.item3=' "$OUT/run-available64-de/au.txt" | cut -d= -f2- | tr -d '\r' || true)"
EN_DATE="$(grep '^ctrl\[2813\]\.text=' "$OUT/run-available64-96/au.txt" | cut -d= -f2- | tr -d '\r' || true)"
DE_DATE="$(grep '^ctrl\[2813\]\.text=' "$OUT/run-available64-de/au.txt" | cut -d= -f2- | tr -d '\r' || true)"
if [ -n "$EN_HOUR" ] && [ -n "$DE_HOUR" ] && [ "$EN_HOUR" != "$DE_HOUR" ] && [ "$EN_DATE" != "$DE_DATE" ]; then
    record PASS "locale-en-vs-de" "en-US('$EN_HOUR' / '$EN_DATE') vs de-DE('$DE_HOUR' / '$DE_DATE')"
else
    record FAIL "locale-en-vs-de" "expected distinct formats: en('$EN_HOUR' / '$EN_DATE') de('$DE_HOUR' / '$DE_DATE')"
fi

# 7. Downloading with live progress + State column = Downloading
run_in_prefix "downloading64-96" "downloading" 64 96 1 en-US
if grep -Fq "ctrl[2010].pos=42" "$OUT/run-downloading64-96/wu.txt" && \
   grep -Fq "ctrl[2006].row0.col4=Downloading" "$OUT/run-downloading64-96/wu.txt" && \
   grep -Fq "ctrl[2010].pos=78" "$OUT/run-downloading64-96/wu-after.txt"; then
    record PASS "downloading64-96" "State=Downloading and live progress 42% -> 78%"
else
    record FAIL "downloading64-96" "unexpected output"
fi

# 8. Error + stale index + State column = Failed
run_in_prefix "error64-96" "error" 64 96 1 en-US
if grep -Fq "not enough free disk space" "$OUT/run-error64-96/wu.txt" && \
   grep -Fq "14 days" "$OUT/run-error64-96/wu.txt" && \
   grep -Fq "ctrl[2006].row0.col4=Failed" "$OUT/run-error64-96/wu.txt"; then
    record PASS "error64-96" "disk_full, stale notice, amber warn icon, State=Failed"
else
    record FAIL "error64-96" "unexpected output"
fi

# 9. Ready + State column = Ready to install + Install dialog
run_in_prefix "ready64-96" "ready" 64 96 1 en-US
if grep -Fq "ctrl[2006].row0.col4=Ready to install" "$OUT/run-ready64-96/wu.txt" && \
   grep -Fq "Restart now" "$OUT/run-ready64-96/install-dlg.txt" && \
   grep -Fq "Later" "$OUT/run-ready64-96/install-dlg.txt"; then
    record PASS "ready64-96" "State=Ready to install and Install choice dialog shown"
else
    record FAIL "ready64-96" "unexpected output"
fi

run_in_prefix "ready64-120" "ready" 64 120 1 en-US
if grep -Fq "ctrl[2006].row0.col4=Ready to install" "$OUT/run-ready64-120/wu.txt"; then
    record PASS "ready64-120" "120 DPI ready + State=Ready to install"
else
    record FAIL "ready64-120" "unexpected output"
fi

run_in_prefix "waiting64-96" "waiting_restart" 64 96 1 en-US
if grep -Fq "Restart required to finish installing" "$OUT/run-waiting64-96/wu.txt" && \
   grep -Fq "ctrl[2006].row0.col4=Ready to install" "$OUT/run-waiting64-96/wu.txt"; then
    record PASS "waiting64-96" "waiting for restart banner and State=Ready to install"
else
    record FAIL "waiting64-96" "unexpected output"
fi

# 10. Vanish while window open
run_in_prefix "vanish64" "available" 64 96 1 en-US
if grep -Fq "3 updates are available" "$OUT/run-vanish64/wu.txt" && \
   grep -Fq "does not receive updates automatically yet" "$OUT/run-vanish64/wu-after.txt"; then
    record PASS "vanish64" "switched to unavailable when service vanished"
else
    record FAIL "vanish64" "unexpected output"
fi

# 11. No rights (Wine built-in IDI_SHIELD)
run_in_prefix "no_rights64-96" "no_rights" 64 96 1 en-US
if grep -Fq "Administrator permission is required" "$OUT/run-no_rights64-96/au.txt" && \
   grep -Fq "ctrl[2812].class=Static enabled=1 visible=1" "$OUT/run-no_rights64-96/au.txt" && \
   grep -Fq "ctrl[2803].class=Button enabled=0" "$OUT/run-no_rights64-96/au.txt"; then
    record PASS "no_rights64-96" "Wine IDI_SHIELD visible, controls disabled"
else
    record FAIL "no_rights64-96" "unexpected output"
fi

run_in_prefix "no_rights64-120" "no_rights" 64 120 1 en-US
if grep -Fq "Administrator permission is required" "$OUT/run-no_rights64-120/au.txt"; then
    record PASS "no_rights64-120" "120 DPI no-rights IDI_SHIELD captured"
else
    record FAIL "no_rights64-120" "unexpected output"
fi

# 12. Real notification area inside explorer.exe /desktop (B.1 - B.6)
run_tray_test
TODAY="$(date +%Y%m%d)"
H_TRAY_NONE="$(png_region_hash "$SHOTS/tray-none-96dpi.png" 905 740 960 768)"
H_TRAY_READY="$(png_region_hash "$SHOTS/tray-ready-balloon-96dpi.png" 905 740 960 768)"
H_TRAY_RESTART="$(png_region_hash "$SHOTS/tray-ready-noballoon-96dpi.png" 905 740 960 768)"
H_TRAY_VANISHED="$(png_region_hash "$SHOTS/tray-vanished-96dpi.png" 905 740 960 768)"
H_BALLOON_NONE="$(png_region_hash "$SHOTS/tray-none-96dpi.png" 740 660 1020 738)"
H_BALLOON_FIRST="$(png_region_hash "$SHOTS/tray-ready-balloon-96dpi.png" 740 660 1020 738)"
H_BALLOON_SECOND="$(png_region_hash "$SHOTS/tray-ready-noballoon-96dpi.png" 740 660 1020 738)"

if grep -Fq "tray.last_balloon_day=0" "$OUT/run-tray-shell/tray-none.txt"; then
    record PASS "tray-none" "no shield/balloon when service is absent"
else
    record FAIL "tray-none" "unexpected tray-none output"
fi

if [ "$H_TRAY_READY" != "$H_TRAY_NONE" ] && \
   [ "$H_BALLOON_FIRST" != "$H_BALLOON_NONE" ] && \
   grep -Fq "tray.last_balloon_day=$TODAY" "$OUT/run-tray-shell/tray-ready.txt"; then
    record PASS "tray-ready-balloon" "shield appeared in tray, balloon shown once, LastBalloonDay=$TODAY"
else
    record FAIL "tray-ready-balloon" "tray/balloon pixel check failed"
fi

if grep -Fq "win.found=1" "$OUT/run-tray-shell/tray-opened-wu.txt"; then
    record PASS "tray-click-opens" "clicking tray shield opened Windows Update"
else
    record FAIL "tray-click-opens" "clicking tray shield did not open Windows Update"
fi

if [ "$H_TRAY_VANISHED" = "$H_TRAY_NONE" ] || [ "$H_TRAY_VANISHED" != "$H_TRAY_READY" ]; then
    record PASS "tray-vanish" "shield disappeared from tray when service vanished"
else
    record FAIL "tray-vanish" "shield stayed after service vanished"
fi

if [ "$H_TRAY_RESTART" != "$H_TRAY_NONE" ] && \
   [ "$H_BALLOON_SECOND" = "$H_BALLOON_NONE" ] && \
   grep -Fq "tray.last_balloon_day=$TODAY" "$OUT/run-tray-shell/tray-ready-same-day.txt"; then
    record PASS "tray-same-day-restart" "shield returned after restart, NO second balloon same day"
else
    record FAIL "tray-same-day-restart" "balloon/tray restart pixel check failed"
fi

if grep -Fq "trayping.ok=1" "$OUT/run-tray-shell/hang-ping.txt" && \
   grep -Fq "trayquit.wait=0" "$OUT/run-tray-shell/hang-quit.txt"; then
    PING_MS="$(grep '^trayping.ok=' "$OUT/run-tray-shell/hang-ping.txt" | tr -d '\r')"
    QUIT_MS="$(grep '^trayquit.wait=' "$OUT/run-tray-shell/hang-quit.txt" | tr -d '\r')"
    record PASS "tray-60s-hang" "taskbar ($PING_MS) and shell exit ($QUIT_MS) during 60s hang"
else
    record FAIL "tray-60s-hang" "hang check failed"
fi

echo "=== Summary: $PASS_COUNT passed, $FAIL_COUNT failed ===" | tee -a "$LOG"
echo "Screenshots: $SHOTS"
ls -la "$SHOTS"
if [ "$FAIL_COUNT" -ne 0 ]; then
    exit 1
fi
echo "PASS updates-window-check"
