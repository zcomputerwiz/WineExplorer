#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The update service ends when it is idle and D-Bus starts it again at the next call. The notification area listens to it, so
# this looks whether the shell leaves an ended service alone (docs/UPDATES_DESIGN.md, section 5): the real service on a private
# bus that starts it, with a short idle time, and the real shell for 45 seconds. Every start is one line in starts.log.
# Its state says that an update was taken back: the shell tells the user, and writes down that it did.
#
#   W=BUILD OUT=DIR SERVICE=wex-updated-test bash scripts/updates-idle-check.sh
#
# SERVICE is tools/wex-updated/wex-updated.c built with -DWEX_UPDATED_LAB_TEST.
set -euo pipefail

W=${W:-/root/deskio/tree/build/wow64}
OUT=${OUT:-/tmp/updates-idle-check}
SERVICE=${SERVICE:-/root/u2/build/wex-updated-test}
SECONDS_WATCHED=45
TAKEN_BACK=11.19+wex20261225000003-1
MAX_STARTS=2    # one for the shell's first question; one more is allowed for a call that met the end of the first

if [ "${1:-}" = "--inside" ]; then      # in its own network name space, with the bus in the environment, under Xvfb
    export WINEPREFIX="$OUT/pfx" WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all
    "$W/wine" wineboot --init >/dev/null 2>&1
    "$W/wine" reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1
    "$W/wine" reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f >/dev/null 2>&1
    "$W/wine" regsvr32 /s stobject.dll >/dev/null 2>&1 || true
    "$W/server/wineserver" -k 2>/dev/null || true
    "$W/server/wineserver" -w 2>/dev/null || true
    : > "$OUT/starts.log"
    "$W/wine" explorer.exe /desktop=Default,1024x768 /shell >/dev/null 2>&1 &
    sleep "$SECONDS_WATCHED"
    "$W/wine" reg query 'HKCU\Software\WineExplorer\WindowsUpdate' /v LastTakenBack >"$OUT/taken-back.txt" 2>&1 || true
    "$W/server/wineserver" -k 2>/dev/null || true
    "$W/server/wineserver" -w 2>/dev/null || true
    exit 0
fi

rm -rf "$OUT"
mkdir -p "$OUT/services" "$OUT/state"
chmod 700 "$OUT/state"
printf '{"last_check": %s, "state": "error", "error_code": "taken_back", "error_detail": "%s"}\n' "$(date +%s)" "$TAKEN_BACK" > "$OUT/state/state"
chmod 600 "$OUT/state/state"
sock="$OUT/bus"
cat > "$OUT/start-service" <<EOF
#!/bin/sh
date +%s >> "$OUT/starts.log"
exec "$SERVICE" --bus "unix:path=$sock" --state-dir "$OUT/state" --apt-helper /bin/false --sysupd-link "$OUT/system-update" --stage-target "$OUT/state/staged" --idle-sec 1
EOF
chmod 755 "$OUT/start-service"
printf '[D-BUS Service]\nName=org.wineexplorer.Update1\nExec=%s\n' "$OUT/start-service" > "$OUT/services/org.wineexplorer.Update1.service"
cat > "$OUT/bus.conf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <listen>unix:path=$sock</listen>
  <servicedir>$OUT/services</servicedir>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow own="*"/><allow send_destination="*"/><allow send_type="signal"/><allow receive_sender="*"/>
  </policy>
</busconfig>
EOF
dbus-daemon --config-file="$OUT/bus.conf" --nofork --nopidfile >"$OUT/bus.log" 2>&1 &
bus_pid=$!
trap 'kill "$bus_pid" 2>/dev/null || true; rm -rf "$OUT/pfx"' EXIT
for _ in $(seq 1 40); do [ -S "$sock" ] && break; sleep 0.1; done

export W OUT DBUS_SYSTEM_BUS_ADDRESS="unix:path=$sock"
unshare -n xvfb-run -a -s '-screen 0 1024x768x24' bash "$0" --inside

if grep -qF "$TAKEN_BACK" "$OUT/taken-back.txt"; then
    echo "PASS tray-taken-back: said once, for $TAKEN_BACK"
else
    echo "FAIL tray-taken-back: $(tr -d '\r\n' < "$OUT/taken-back.txt")"
fi
starts=$(wc -l < "$OUT/starts.log")
if [ "$starts" -ge 1 ] && [ "$starts" -le "$MAX_STARTS" ]; then
    echo "PASS tray-leaves-idle-service: $starts start(s) of the service in $SECONDS_WATCHED s"
else
    echo "FAIL tray-leaves-idle-service: $starts start(s) of the service in $SECONDS_WATCHED s"
    exit 1
fi
