#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Step 2 (root on the guest): elevation Helper value in the machine root, and a normal test user with a fresh prefix.
set -eu
M=/var/lib/wineexplorer/machine
R=/home/debian/development-validation-20261101/memory-runtime2/build/wow64
S0_USER="${WEX_SESSION0_USER:-wexsys}"
WINE_BIN="${WEX_WINE_BIN:-}"
if [ -z "$WINE_BIN" ] && [ -r /etc/wineexplorer/sysrun.conf ]; then
  WINE_BIN=$(awk -F= '$1 == "loader" { print $2; exit }' /etc/wineexplorer/sysrun.conf)
fi
if [ -z "$WINE_BIN" ]; then
  if [ -x /opt/wex-rt2/build/wow64/loader/wine ]; then WINE_BIN=/opt/wex-rt2/build/wow64/loader/wine
  elif [ -x "$R/loader/wine" ]; then WINE_BIN="$R/loader/wine"
  else WINE_BIN=/usr/local/bin/wine; fi
fi
S0_HOME=
cleanup() { [ -z "$S0_HOME" ] || rm -rf "$S0_HOME"; }
trap cleanup EXIT
s0_reg() {
  # B241: session 0's programs start through root's wex-s0-run (its account is sysrun.conf's session0_user)
  (cd / && /usr/local/sbin/wex-s0-run --prefix "$M" --home "$S0_HOME" --wine "$WINE_BIN" \
    --path /usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WINEDEBUG=-all \
    WINEDLLOVERRIDES=winemenubuilder.exe=d "$@" </dev/null 2>/dev/null)
}
# Session 0 holds the machine hive and reads Helper once at start (boot setting): write through session 0 and
# restart it when active; append to system.reg only when no session 0 server is running.
if [ -d /run/systemd/system ] && systemctl is-active --quiet wex-session0.service 2>/dev/null; then
  S0_HOME=$(mktemp -d /tmp/wex-gsr-home.XXXXXX)
  chown "$S0_USER": "$S0_HOME"
  elev_helper=$({ s0_reg reg.exe query 'HKLM\Software\Wine\Elevation' /v Helper || true; } | tr -d '\r' |
    awk '$1 == "Helper" && NF >= 3 { $1 = $2 = ""; sub(/^[ \t]+/, ""); print }')
  if [ -n "$elev_helper" ]; then
    echo "Elevation Helper already set through session 0 ($elev_helper); skipping add and restart"
  else
    s0_reg reg.exe add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ \
      /d 'C:\windows\system32\consent.exe' /f >/dev/null
    systemctl restart wex-session0.service
    systemctl start wex-session0-services.service
  fi
elif pgrep -f 'wineserver --session0' >/dev/null 2>&1; then
  S0_HOME=$(mktemp -d /tmp/wex-gsr-home.XXXXXX)
  chown "$S0_USER": "$S0_HOME"
  elev_helper=$({ s0_reg reg.exe query 'HKLM\Software\Wine\Elevation' /v Helper || true; } | tr -d '\r' |
    awk '$1 == "Helper" && NF >= 3 { $1 = $2 = ""; sub(/^[ \t]+/, ""); print }')
  if [ -z "$elev_helper" ]; then
    s0_reg reg.exe add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ \
      /d 'C:\windows\system32\consent.exe' /f >/dev/null
    echo "NOTE: session 0 is running outside wex-session0.service; restart it so Helper takes effect" >&2
  fi
elif ! grep -q 'Software\\\\Wine\\\\Elevation' "$M/system.reg"; then
  cp -p "$M/system.reg" "$M/system.reg.bak-gsr"
  printf '\n[Software\\\\Wine\\\\Elevation] 1700000000\n#time=1d9a0000000000\n"Helper"="C:\\\\windows\\\\system32\\\\consent.exe"\n' >> "$M/system.reg"
fi
grep -n -A3 'Software\\\\Wine\\\\Elevation' "$M/system.reg" | head -6 || true
id wextest >/dev/null 2>&1 || useradd -m -s /bin/bash wextest
id wextest
ls -la /home/wextest/.wine 2>&1 | head -5
