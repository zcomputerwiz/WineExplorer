#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Tests for scripts/wex-pc-report.sh using stand-in commands (no real hardware needed).

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SCRIPT="$REPO_ROOT/scripts/wex-pc-report.sh"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/wex-pc-report-test.XXXXXX")"
chmod 755 "$WORK"
trap 'rm -rf "$WORK"' EXIT

PASS=0
FAIL=0

ok() {
    echo "PASS: $1"
    PASS=$((PASS + 1))
}

fail() {
    echo "FAIL: $1" >&2
    FAIL=$((FAIL + 1))
}

assert_eq() {
    if [ "$1" = "$2" ]; then ok "$3"; else fail "$3 (got '$1', expected '$2')"; fi
}

assert_contains() {
    if grep -qF -- "$2" "$1"; then ok "$3"; else fail "$3 (missing '$2' in $1)"; fi
}

assert_not_contains() {
    if grep -qF -- "$2" "$1"; then fail "$3 (unexpected '$2' found in $1)"; else ok "$3"; fi
}

# Syntax check
if bash -n "$SCRIPT"; then
    ok "bash -n syntax check"
else
    fail "bash -n syntax check"
    exit 1
fi

# ------------------------------------------------------------------ 1. Redaction & formatting
make_fake_env() {
    local base="$1"
    mkdir -p "$base/bin" "$base/home/.wine/drive_c/users/video/Documents" "$base/docs" \
             "$base/nm" "$base/usb/wex-report" "$base/etc"
    ln -sfn "$base/docs" "$base/home/.wine/drive_c/users/video/Documents"
    echo "my-secret-laptop" > "$base/etc/hostname"
    echo "0123456789abcdef0123456789abcdef" > "$base/etc/machine-id"
    printf 'video:x:1000:1000:Video User:/home/video:/bin/bash\n' > "$base/etc/passwd"
    printf 'müller:x:1001:1001:Hans Müller:/home/müller:/bin/bash\n' >> "$base/etc/passwd"
    echo "top-secret-tax-return.pdf" > "$base/docs/top-secret-tax-return.pdf"
    cat > "$base/nm/home-wifi.nmconnection" <<'EOF'
[connection]
id=SuperSecretHomeWiFi
type=wifi
[wifi]
ssid=SuperSecretHomeWiFi
[wifi-security]
psk=MyHunter2Passphrase!
EOF
}

ENV1="$WORK/env1"
make_fake_env "$ENV1"
mkdir -p "$ENV1/nm-run" "$ENV1/by-id"
printf '[wifi]\nssid=66;121;116;101;78;101;116;\n' > "$ENV1/nm/bytes"
printf '[wifi]\nssid=RuntimeNet\n' > "$ENV1/nm-run/runtime"
ln -s /dev/null "$ENV1/by-id/ata-PrivateDisk-ID"

# R3, R6. The graphical session is not the tty or another user's session.
cat > "$ENV1/bin/lsblk" <<'EOF'
#!/bin/sh
if [ "$*" = "-dno SERIAL,WWN" ]; then
    echo 'DiskSecret987 0x5000abcd12345678'
fi
EOF
cat > "$ENV1/bin/systemctl" <<'EOF'
#!/bin/sh
case "$*" in
    "show lightdm.service -p ActiveEnterTimestampMonotonic") echo ActiveEnterTimestampMonotonic=11250000 ;;
    "show wex-startup-check.service "*)
        echo ExecMainExitTimestampMonotonic=23750000
        echo "Result=${FAKE_RESULT:-success}" ;;
esac
EOF
cat > "$ENV1/bin/loginctl" <<'EOF'
#!/bin/sh
uid=$(id -u)
case "$1 $2" in
    "list-sessions "*) printf '1 %s tty\n2 %s greeter\n3 %s desktop\n' "$uid" "$uid" "$uid" ;;
    "show-session 1") printf 'User=%s\nType=tty\nTimestampMonotonic=1000000\n' "$uid" ;;
    "show-session 2") printf 'User=999999\nType=x11\nTimestampMonotonic=2000000\n' ;;
    "show-session 3") printf 'User=%s\nType=wayland\nClass=user\nActive=yes\nTimestampMonotonic=12500000\n' "$uid" ;;
esac
EOF
python3 - "$ENV1/proc" <<'PYEOF'
import os, pathlib, sys
for pid, name, seconds in [(10, "explorer.exe", 19), (20, "other ) shell", 1), (30, "explorer.exe", 14)]:
    path = pathlib.Path(sys.argv[1], str(pid))
    path.mkdir(parents=True)
    ticks = seconds * os.sysconf("SC_CLK_TCK")
    (path / "stat").write_text(f"{pid} ({name}) S " + "0 " * 18 + f"{ticks} 0\n")
PYEOF
cat > "$ENV1/bin/journalctl" <<'EOF'
#!/bin/sh
[ "$1" = -q ] || exit 7
if [ "$2" = --list-boots ]; then
    for n in 5 4 3 2 1 0; do
        printf '%d %032d Thu\n' "$((-n))" "$n"
    done
elif [ "$2" = -b ] && [ "$4" = -o ] && [ "$5" = short-monotonic ]; then
    printf '[  9.125000] systemd[1]: Started lightdm.service - Light Display Manager.\n'
    python3 -c 'print("unrelated log line\n" * 16000)'
    printf '[  2%s.875000] systemd[1]: Finished wex-startup-check.service - Start-up check.\n' "${3#0000000000000000000000000000000}"
fi
EOF
chmod +x "$ENV1/bin/"*

# Stand-in commands emitting planted sensitive data + MAC in 3 spellings + umlaut + "video" + long line
cat > "$ENV1/bin/lspci" <<'EOF'
#!/bin/sh
echo "00:02.0 VGA compatible video controller: Intel HD Graphics 520 (uvcvideo /dev/video0)"
echo "owner=video host=my-secret-laptop path=/home/video/Documents/top-secret-tax-return.pdf"
printf '%s\n' 'winpath=C:\Users\video\Desktop\secret-notes.txt'
printf 'umlaut user m\303\274ller and decomposed mu\314\210ller logged in\n'
echo "MAC1 colon aa:bb:cc:dd:ee:ff dash AA-BB-CC-DD-EE-FF dot aabb.ccdd.eeff"
echo "MAC2 colon 11:22:33:44:55:66"
echo "IPv4 192.168.178.42 and public 203.0.113.7"
echo "IPv6 fe80::1ff:fe23:4567:890a%eth0 and 2001:db8::1"
echo "UUID 123e4567-e89b-12d3-a456-426614174000"
echo "Serial Number: SN-XYZ-987654"
echo "machine-id=0123456789abcdef0123456789abcdef"
echo "email=alice.smith@example.org"
echo "product key ABCDE-12345-FGHIJ-67890-KLMNO"
echo "password=SuperSecretPassword123 psk=WiFiPass999"
echo "WiFi: SuperSecretHomeWiFi"
cat <<'DATA'
SerialNumber: UsbPrivate988
SerialNumber=KernelSecretX
U: Uniq=Private Input Device
disk DiskSecret987 0x5000abcd12345678 ata-PrivateDisk-ID
dev-disk-by\x2duuid-124e4567\x2de89b\x2d12d3\x2da456\x2d426614174000.device
dev-disk-by\x2did-ata\x2dPrivateDisk\x2dID.device
enx001122334455 wlx123456abcdef dev_AA_BB_CC_DD_EE_FF
/dev/disk/by-uuid/C0DE-FEED UUID="A01F-3245" UUID=BEEF-C001
wifi Cafe:West\Wing Saved:Profile\Net ByteNet RuntimeNet
SSID 'Forgot One' ssid="Forgot Two" 'ssid' value 'Forgot Three'
connection 'Forgot Four' Connected to wireless network "Forgot Five"
words homer linuxbox enduser home linux user
wex-x@y.service wex-x@y.socket wex-x@y.device wex-x@y.mount wex-x@y.swap
wex-x@y.target wex-x@y.timer wex-x@y.slice wex-x@y.scope wex-x@y.path
Linux 6.12.1.2 package test-pkg 2.3.4.5 version 7.8.9.10 wineexplorer installed 4.3.2.1
DATA
printf 'LONG_LINE: %0250d\n' 1
EOF
chmod +x "$ENV1/bin/lspci"

cat > "$ENV1/bin/nmcli" <<'EOF'
#!/bin/sh
if [ "$1" = "-t" ] && [ "$3" = "SSID" ]; then
    echo "SuperSecretHomeWiFi"
    echo "CafeGuestNet"
    printf '%s\n' 'Cafe\:West\\Wing' home linux user
elif [ "$3" = "NAME,TYPE" ]; then
    printf '%s\n' 'Saved\:Profile\\Net:802-11-wireless'
fi
EOF
chmod +x "$ENV1/bin/nmcli"

cat > "$ENV1/bin/lsusb" <<'EOF'
#!/bin/sh
echo "Bus 001 Device 001: ID 1d6b:0002 Linux Foundation 2.0 root hub"
echo "Connected to CafeGuestNet"
EOF
chmod +x "$ENV1/bin/lsusb"

cat > "$ENV1/bin/glxinfo" <<'EOF'
#!/bin/sh
echo "OpenGL renderer string: Mesa Intel(R) HD Graphics 520"
EOF
chmod +x "$ENV1/bin/glxinfo"

# Retain the old fallback fixture and exercise both preferred log paths.
echo "session started by video for müller at 192.168.178.42" > "$ENV1/home/.xsession-errors"

mkdir -p "$ENV1/home/.local/state/wineexplorer-wayland"
for mode in x11 wayland; do
    log="$ENV1/home/.wine-session.log"
    if [ "$mode" = wayland ]; then log="$ENV1/home/.local/state/wineexplorer-wayland/session.log"; fi
    {
        echo "$mode-discarded"
        for ((i=1; i<=299; i++)); do echo "$mode-session-row-$i"; done
        echo "$mode-session-row-300 $(cat "$ENV1/home/.xsession-errors")"
    } > "$log"
done

# Test 1: full run with redaction, USB copy, line length cap, 2 MB cap
out1=$(env \
    PATH="$ENV1/bin:$PATH" \
    HOME="$ENV1/home" \
    USER="video" \
    LOGNAME="video" \
    HOSTNAME="my-secret-laptop" \
    WEX_PC_REPORT_NO_ROOT=1 \
    WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
    WEX_PC_REPORT_DOCS_DIR="$ENV1/docs" \
    WEX_PC_REPORT_USB_ROOTS="$ENV1/usb" \
    WEX_PC_REPORT_NM_DIR="$ENV1/nm" \
    WEX_PC_REPORT_NM_RUN_DIR="$ENV1/nm-run" \
    WEX_PC_REPORT_BY_ID="$ENV1/by-id" \
    WEX_PC_REPORT_PROC="$ENV1/proc" \
    XDG_SESSION_ID=1 XDG_SESSION_TYPE=x11 \
    WEX_PC_REPORT_PASSWD="$ENV1/etc/passwd" \
    WEX_PC_REPORT_HOSTNAME="my-secret-laptop" \
    WEX_PC_REPORT_MACHINE_ID="$ENV1/etc/machine-id" \
    WEX_PC_REPORT_CMD_TIMEOUT=5 \
    WEX_PC_REPORT_TOTAL_TIMEOUT=45 \
    bash "$SCRIPT" --no-wait 2>&1)

rep1=$(ls "$ENV1/docs"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
if [ -f "$rep1" ]; then ok "report saved to Documents"; else fail "report saved to Documents ($out1)"; exit 1; fi
assert_contains "$ENV1/usb/wex-report/$(basename "$rep1")" "WineExplorer PC Report" "report copied to USB stick wex-report/"

# Banner message check
if grep -qF "Please read the file before you send it to anybody." <<<"$out1"; then
    ok "banner reminder printed"
else
    fail "banner reminder printed"
fi

# Verify NO leaks of planted secrets
for secret in \
    "my-secret-laptop" \
    "SuperSecretHomeWiFi" \
    "CafeGuestNet" \
    "aa:bb:cc:dd:ee:ff" \
    "AA-BB-CC-DD-EE-FF" \
    "aabb.ccdd.eeff" \
    "11:22:33:44:55:66" \
    "192.168.178.42" \
    "203.0.113.7" \
    "fe80::1ff:fe23:4567:890a" \
    "2001:db8::1" \
    "123e4567-e89b-12d3-a456-426614174000" \
    "SN-XYZ-987654" \
    "0123456789abcdef0123456789abcdef" \
    "alice.smith@example.org" \
    "ABCDE-12345-FGHIJ-67890-KLMNO" \
    "SuperSecretPassword123" \
    "WiFiPass999" \
    "top-secret-tax-return.pdf" \
    "secret-notes.txt" \
    "müller" \
    "Müller"; do
    assert_not_contains "$rep1" "$secret" "redacted: $secret"
done

# R3–R7. Require positive evidence that each stand-in ran as well as no leaks.
for secret in UsbPrivate988 KernelSecretX 'Private Input Device' DiskSecret987 0x5000abcd12345678 \
    ata-PrivateDisk-ID PrivateDisk 124e4567 '\x2d' 001122334455 123456abcdef AA_BB_CC_DD_EE_FF \
    C0DE-FEED A01F-3245 BEEF-C001 'Cafe:West\Wing' 'Saved:Profile\Net' ByteNet RuntimeNet \
    'Forgot One' 'Forgot Two' 'Forgot Three' 'Forgot Four' 'Forgot Five'; do
    assert_not_contains "$rep1" "$secret" "alternate spelling redacted: $secret"
done
for expected in 'U: Uniq=<serial' 'disk <serial' 'dev-disk-by-uuid-<uuid' 'enx<mac' 'wifi <ssid' \
    'words homer linuxbox enduser <ssid' '<user1>' '<computer1>' '<file1>' \
    6.12.1.2 2.3.4.5 7.8.9.10 4.3.2.1 \
    'Logon screen shown: 11.250 s' 'Session begun: 12.500 s' 'Shell started: 14.000 s' \
    'Desktop ready: 23.750 s' 'POSIX_FADV_DONTNEED' 'x11-session-row-1' 'x11-session-row-300'; do
    assert_contains "$rep1" "$expected" "report includes $expected"
done
assert_contains "$rep1" 'SerialNumber: <serial' "kernel serial field retained"
assert_contains "$rep1" 'SerialNumber=<serial' "USB serial field retained"
assert_contains "$rep1" 'connection <ssid' "historical connection redacted"
assert_contains "$rep1" 'Connected to wireless network <ssid' "historical network redacted"
for suffix in service socket device mount swap target timer slice scope path; do
    assert_contains "$rep1" "wex-x@y.$suffix" "systemd $suffix survives"
done
assert_eq "$(grep -c '^x11-session-row-' "$rep1")" 300 "X11 session log tail"
assert_not_contains "$rep1" x11-discarded "X11 skips row 301 from the end"
assert_not_contains "$rep1" wayland-session-row "X11 prefers its own session log"
assert_eq "$(grep -c '^Boot .*: logon ' "$rep1")" 5 "only the five most recent boots"
for n in 0 1 2 3 4; do
    assert_contains "$rep1" "Boot $((-n)): logon 9.125000 s, startup check 2$n.875000 s" "boot $n beyond 256 KiB"
done

# Verify standalone "video" is gone while compound "uvcvideo" and "video0" stay
python3 - "$rep1" <<'PYEOF'
import re, sys
text = open(sys.argv[1], encoding="utf-8").read()
if re.search(r"(?<!\w)video(?!\w)", text, re.IGNORECASE):
    print("FAIL: standalone 'video' leaked", file=sys.stderr)
    sys.exit(1)
if "mu\u0308ller" in text:
    sys.exit("FAIL: decomposed name leaked")
if "uvcvideo" not in text or "video0" not in text:
    print("FAIL: compound uvcvideo/video0 should stay intact", file=sys.stderr)
    sys.exit(1)
# All 3 spellings of MAC1 must map to the SAME placeholder
m_line = next((l for l in text.splitlines() if l.startswith("MAC1 ")), "")
tags = re.findall(r"<mac\d+>", m_line)
if len(tags) != 3 or len(set(tags)) != 1:
    print(f"FAIL: MAC1 spellings did not share placeholder: {m_line}", file=sys.stderr)
    sys.exit(1)
# MAC2 must have a DIFFERENT placeholder
m2_line = next((l for l in text.splitlines() if l.startswith("MAC2 ")), "")
tags2 = re.findall(r"<mac\d+>", m2_line)
if len(tags2) != 1 or tags2[0] == tags[0]:
    print(f"FAIL: MAC2 should get distinct placeholder: {m2_line}", file=sys.stderr)
    sys.exit(1)
# Line lengths < 200 chars
too_long = [len(l) for l in text.splitlines() if len(l) >= 200]
if too_long:
    print(f"FAIL: found lines >= 200 chars: {too_long[:3]}", file=sys.stderr)
    sys.exit(1)
# Total size <= 2 MB
sz = len(text.encode("utf-8"))
if sz > 2 * 1024 * 1024:
    print(f"FAIL: report exceeded 2 MB ({sz} bytes)", file=sys.stderr)
    sys.exit(1)
print("PASS: video/uvcvideo, MAC normalization, line length < 200, size <= 2 MB")
PYEOF
PASS=$((PASS + 1))

# ------------------------------------------------------------------ 2. Missing, failing, hanging, 50 MB output
ENV2="$WORK/env2"
mkdir -p "$ENV2/bin" "$ENV2/emptybin" "$ENV2/home" "$ENV2/docs"

# R8. Put the byte limit in the middle of a long name on both paths.
cat > "$ENV2/bin/uname" <<'EOF'
#!/bin/sh
printf 'command-complete\nCommandHalfSecret%070000d\n' 1
EOF
chmod +x "$ENV2/bin/uname"
printf 'log-complete\nLogHalfSecret%070000d\n' 1 > "$ENV2/home/.wine-session.log"

# Hanging command
cat > "$ENV2/bin/lspci" <<'EOF'
#!/bin/sh
sleep 30
EOF
chmod +x "$ENV2/bin/lspci"

# Failing command
cat > "$ENV2/bin/lsusb" <<'EOF'
#!/bin/sh
echo "lsusb exploded" >&2
exit 42
EOF
chmod +x "$ENV2/bin/lsusb"

# 50 MB stdout command
cat > "$ENV2/bin/lsmod" <<'EOF'
#!/bin/sh
python3 -c 'import sys; chunk = b"mod_alpha 1234 0\n" * 4096; [sys.stdout.buffer.write(chunk) for _ in range(800)]'
EOF
chmod +x "$ENV2/bin/lsmod"

# Symlink python3, bash, coreutils into a restricted PATH so e.g. glxinfo/smartctl/vintner are missing
for tool in bash env python3 date readlink dirname basename mktemp chmod cat cp mv rm mkdir ls awk grep sed head tail tr wc id sort find timeout sleep; do
    p="$(command -v "$tool" || true)"
    [ -n "$p" ] && ln -sfn "$p" "$ENV2/bin/$tool"
done

env \
    PATH="$ENV2/bin" \
    HOME="$ENV2/home" \
    USER="tester" \
    WEX_PC_REPORT_NO_ROOT=1 \
    WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
    WEX_PC_REPORT_DOCS_DIR="$ENV2/docs" \
    WEX_PC_REPORT_USB_ROOTS="$ENV2/nousb" \
    WEX_PC_REPORT_CMD_TIMEOUT=2 \
    WEX_PC_REPORT_TOTAL_TIMEOUT=45 \
    WEX_PC_REPORT_CMD_MAX_BYTES=65536 \
    bash "$SCRIPT" --no-wait >/dev/null 2>&1

rep2=$(ls "$ENV2/docs"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
assert_contains "$rep2" "[cut: command timed out" "hanging command cut after timeout"
assert_contains "$rep2" "[command exited with status 42]" "failing command recorded"
assert_contains "$rep2" "[cut: output exceeded" "50 MB output capped"
assert_contains "$rep2" "unavailable (vintner not installed)" "missing command handled"
assert_contains "$rep2" "MISSING OR FAILED PARTS" "missing parts summary emitted"

assert_contains "$rep2" command-complete "keep whole command line"
assert_contains "$rep2" log-complete "keep whole session log line"
assert_not_contains "$rep2" CommandHalfSecret "drop partial command line"
assert_not_contains "$rep2" LogHalfSecret "drop partial file line"
assert_contains "$rep2" "Session begun: unavailable" "missing loginctl"
assert_contains "$rep2" "Logon screen shown: unavailable" "missing systemctl"

# ------------------------------------------------------------------ 3. Refused password (pkexec)
ENV3="$WORK/env3"
mkdir -p "$ENV3/bin" "$ENV3/home" "$ENV3/docs"
chmod 777 "$ENV3/home" "$ENV3/docs"
cat > "$ENV3/bin/pkexec" <<'EOF'
#!/bin/sh
exit 126
EOF
chmod +x "$ENV3/bin/pkexec"

if [ "$(id -u)" -eq 0 ] && command -v runuser >/dev/null 2>&1; then
    runuser -u nobody -- env \
        PATH="$ENV3/bin:$PATH" \
        DISPLAY=":0" \
        HOME="$ENV3/home" \
        USER="tester" \
        WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
        WEX_PC_REPORT_DOCS_DIR="$ENV3/docs" \
        WEX_PC_REPORT_USB_ROOTS="$ENV3/nousb" \
        WEX_PC_REPORT_CMD_TIMEOUT=3 \
        bash "$SCRIPT" --no-wait >/dev/null 2>&1
else
    env \
        PATH="$ENV3/bin:$PATH" \
        DISPLAY=":0" \
        HOME="$ENV3/home" \
        USER="tester" \
        WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
        WEX_PC_REPORT_DOCS_DIR="$ENV3/docs" \
        WEX_PC_REPORT_USB_ROOTS="$ENV3/nousb" \
        WEX_PC_REPORT_CMD_TIMEOUT=3 \
        bash "$SCRIPT" --no-wait >/dev/null 2>&1
fi
rep3=$(ls "$ENV3/docs"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
assert_contains "$rep3" "Root access: refused or failed (pkexec)" "refused pkexec password handled gracefully"
assert_contains "$rep3" "SMART health: skipped (requires root)" "root-only missing part named"

# ------------------------------------------------------------------ 4. Unwritable Documents folder + USB fallback
ENV4="$WORK/env4"
mkdir -p "$ENV4/home" "$ENV4/docs_ro" "$ENV4/usb/wex-report"
chmod 777 "$ENV4/home" "$ENV4/usb/wex-report"
chmod 555 "$ENV4/docs_ro"

set +e
if [ "$(id -u)" -eq 0 ] && command -v runuser >/dev/null 2>&1; then
    runuser -u nobody -- env \
        HOME="$ENV4/home" \
        USER="tester" \
        WEX_PC_REPORT_NO_ROOT=1 \
        WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
        WEX_PC_REPORT_DOCS_DIR="$ENV4/docs_ro" \
        WEX_PC_REPORT_USB_ROOTS="$ENV4/usb" \
        WEX_PC_REPORT_CMD_TIMEOUT=3 \
        bash "$SCRIPT" --no-wait >"$ENV4/out.txt" 2>&1
    rc4=$?
else
    env \
        HOME="$ENV4/home" \
        USER="tester" \
        WEX_PC_REPORT_NO_ROOT=1 \
        WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
        WEX_PC_REPORT_DOCS_DIR="$ENV4/docs_ro" \
        WEX_PC_REPORT_USB_ROOTS="$ENV4/usb" \
        WEX_PC_REPORT_CMD_TIMEOUT=3 \
        bash "$SCRIPT" --no-wait >"$ENV4/out.txt" 2>&1
    rc4=$?
fi
set -e
chmod 755 "$ENV4/docs_ro"

rep4=$(ls "$ENV4/usb/wex-report"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
if [ -f "$rep4" ] && [ "$rc4" -ne 0 ]; then
    ok "unwritable Documents warned and still saved to USB stick"
else
    fail "unwritable Documents handling (rc=$rc4, rep4=$rep4)"
fi

# ------------------------------------------------------------------ 5. --compare FILE
ENV5="$WORK/env5"
mkdir -p "$ENV5/docs"
cmp_out=$(env \
    PATH="$ENV1/bin:$PATH" FAKE_RESULT=exit-code XDG_SESSION_TYPE=wayland \
    HOME="$ENV1/home" \
    USER="video" \
    WEX_PC_REPORT_NO_ROOT=1 \
    WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
    WEX_PC_REPORT_DOCS_DIR="$ENV5/docs" \
    WEX_PC_REPORT_USB_ROOTS="$ENV5/nousb" \
    WEX_PC_REPORT_CMD_TIMEOUT=3 \
    bash "$SCRIPT" --no-wait --compare "$rep1" 2>&1)
rep5=$(ls "$ENV5/docs"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
assert_contains "$rep5" 'Desktop ready: startup check failed (exit-code), exit at 23.750 s' "failed startup check"
assert_eq "$(grep -c '^wayland-session-row-' "$rep5")" 300 "Wayland session log tail"
assert_not_contains "$rep5" wayland-discarded "Wayland skips row 301 from the end"
assert_not_contains "$rep5" x11-session-row "Wayland prefers its own session log"
assert_contains "$rep5" "Earlier" "--compare table written to report"
assert_contains "$rep5" "Delta" "--compare Delta column present"
if grep -qF "Comparison with earlier report" <<<"$cmp_out"; then
    ok "--compare summary printed to stdout"
else
    fail "--compare summary printed to stdout"
fi

# ------------------------------------------------------------------ 6. Pass 2 verification gate refuses leaks
python3 - "$SCRIPT" <<'PYEOF'
import re, sys, unicodedata
src = open(sys.argv[1], encoding="utf-8").read()
# Extract the Pass 2 block and confirm a surviving leak triggers REFUSED + exit 3
m = re.search(r"(# -+ Pass 2:.*?sys\.exit\(0\))", src, re.S)
if not m:
    print("FAIL: could not locate Pass 2 block", file=sys.stderr)
    sys.exit(1)
code = m.group(1)
if "REFUSED: personal data check found remaining:" not in code or "sys.exit(3)" not in code:
    print("FAIL: Pass 2 block missing refusal gate", file=sys.stderr)
    sys.exit(1)
# Test firing the gate with planted leaked MAC & SSID
import io, contextlib
ns = {
    "final_text": "SSID SuperSecretLeak aa:bb:cc:dd:ee:ff",
    "usernames": {"video"},
    "hostnames": {"my-laptop"},
    "ssids": {"SuperSecretLeak"},
    "machine_ids": set(),
    "serials": set(),
    "with_unicode_forms": lambda s: sorted(s),
    "MAC_COLON_RE": re.compile(r"\b(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b"),
    "MAC_DASH_RE": re.compile(r"\b(?:[0-9A-Fa-f]{2}-){5}[0-9A-Fa-f]{2}\b"),
    "MAC_DOT_RE": re.compile(r"\b[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\b"),
    "EMAIL_RE": re.compile(r"\b[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}\b"),
    "PRODUCT_KEY_RE": re.compile(r"\b[A-Z0-9]{5}(?:-[A-Z0-9]{5}){4}\b"),
    "unicodedata": unicodedata,
    "re": re,
    "sys": sys,
    "out_path": "/dev/null",
    "compare_path": "",
    "summary_lines": [],
}
# Load the real expressions, including the additional device spellings.
exec(src[src.index("# ---------------- Helper regexes"):src.index("def norm_mac")], ns)
buf = io.StringIO()
try:
    with contextlib.redirect_stderr(buf):
        exec(code, ns)
    print("FAIL: Pass 2 did not exit 3 on leak", file=sys.stderr)
    sys.exit(1)
except SystemExit as e:
    if e.code != 3 or "MAC address" not in buf.getvalue() or "Wi-Fi SSID" not in buf.getvalue():
        print(f"FAIL: unexpected Pass 2 exit {e.code}: {buf.getvalue()}", file=sys.stderr)
        sys.exit(1)
print("PASS: Pass 2 privacy gate refuses leaked MAC and SSID with exit 3")
for value, expected in [(r"dev-disk-by\x2duuid-124e4567\x2de89b\x2d12d3\x2da456\x2d426614174000.device", "disk UUID"),
                        (r"ata\x2dPrivateDisk", "serial number"),
                        (r"dev-disk-by\x2did-usb\x2dAbsent.device", "disk by-id name"),
                        ("enx001122334455", "MAC address"), ("dev_AA_BB_CC_DD_EE_FF", "MAC address"),
                        ("by-uuid/ABCD-1234", "disk UUID")]:
    ns.update(final_text=value, serials={"ata-PrivateDisk"})
    buf = io.StringIO()
    try:
        with contextlib.redirect_stderr(buf):
            exec(code, ns)
    except SystemExit as exc:
        if exc.code == 3 and expected in buf.getvalue():
            continue
    sys.exit(f"FAIL: Pass 2 accepted {value}: {buf.getvalue()}")
ns.update(final_text="<user1> <computer1> <file1> <ssid1> usernames files computers linuxbox",
          usernames={"user", "file"}, hostnames={"computer"}, ssids={"linux", "ssid1", "user1"})
try:
    exec(code, ns)
except SystemExit as exc:
    if exc.code != 0:
        raise
print("PASS: escaped device names rejected, ordinary words and placeholders accepted")
PYEOF
PASS=$((PASS + 1))

# ------------------------------------------------------------------ 7. R1. Frame validation and obsolete directory argument
mkdir -p "$WORK/old"
echo untouched > "$WORK/canary"
ln -s "$WORK/canary" "$WORK/old/smart.txt"
if bash "$SCRIPT" --root-collect "$WORK/old" > "$WORK/rejected" 2>&1; then
    fail "obsolete root directory argument accepted"
else
    assert_eq "$?" 2 "obsolete root directory argument rejected"
fi
assert_eq "$(cat "$WORK/canary")" untouched "root collection leaves links alone"

python3 - "$SCRIPT" "$WORK" <<'PYEOF'
import contextlib, io, pathlib, sys, tempfile
from unittest.mock import patch

src = pathlib.Path(sys.argv[1]).read_text()
program = src.split("<<'PYEOF'\n", 1)[1].split('if mode == "receive":', 1)[0]
ns = {}
exec(program, ns)
for payload, good in [(b"smart.txt 4\nab\nc", True), (b"dmi.txt 2\nxxdmi.txt 1\ny", False),
                      (b"../escape.txt 0\n", False), (b"unknown.txt 0\n", False),
                      (b"smart.txt 262145\n" + b"x" * 262145, False), (b"dmi.txt 5\nxx", False)]:
    with tempfile.TemporaryDirectory(dir=sys.argv[2]) as temp:
        folder = pathlib.Path(temp)
        missing = io.StringIO()
        with patch("os.fdopen", return_value=io.BytesIO(b"WEX1\n" + payload)), contextlib.redirect_stdout(missing):
            accepted = ns["receive"](folder) == 0
        if accepted != good:
            sys.exit(f"FAIL: incorrect stream acceptance for {payload[:32]!r}")
        if good:
            if (folder / "smart.txt").read_bytes() != b"ab\nc" or len(missing.getvalue().splitlines()) != len(ns["names"]) - 1:
                sys.exit("FAIL: frame length or missing part count")
if "sudo -E" in src or "timeout -k 2 60" in src or "/usr/bin/env -i" not in src:
    sys.exit("FAIL: elevation must reset environment and leave the prompt untimed")
PYEOF
ok "root stream has fixed unique names, bounded lengths and individual missing parts"

# ------------------------------------------------------------------ 8. R2. Slow prompt, partial root success, separate user budget
ENV8="$WORK/env8"
mkdir -p "$ENV8/bin" "$ENV8/docs" "$ENV8/home" "$ENV8/nm"
chmod 777 "$ENV8/docs" "$ENV8/home"
cp "$SCRIPT" "$ENV8/report"
chmod 755 "$ENV8/report"
cat > "$ENV8/bin/pkexec" <<'EOF'
#!/bin/sh
[ "$#" = 2 ] && [ "$2" = --root-collect ] || exit 125
sleep 3
# No privilege change. Allow a shortened deadline only for this direct fixture.
exec "$@"
EOF
cat > "$ENV8/bin/lsblk" <<'EOF'
#!/bin/sh
case "$*" in
    *NAME,TYPE) echo '/dev/test disk' ;;
esac
EOF
cat > "$ENV8/bin/smartctl" <<'EOF'
#!/bin/sh
printf 'Health-from-helper\nRootHalfSecret%0300000d\n' 1
EOF
cat > "$ENV8/bin/journalctl" <<'EOF'
#!/bin/sh
case "$*" in
    *--list-boots*) sleep 15 ;;
esac
EOF
cat > "$ENV8/bin/uname" <<'EOF'
#!/bin/sh
echo fresh-budget-marker
EOF
# No host Wi-Fi scan should consume the small post-prompt budget.
printf '#!/bin/sh\nexit 0\n' > "$ENV8/bin/nmcli"
chmod +x "$ENV8/bin/"*
as_user=()
if (( EUID == 0 )); then
    as_user=(runuser -u nobody --)
fi
"${as_user[@]}" env -u SUDO_UID -u SUDO_USER -u PKEXEC_UID \
    PATH="$ENV8/bin:$PATH" DISPLAY=:0 HOME="$ENV8/home" USER=tester \
    WEX_PC_REPORT_NM_DIR="$ENV8/nm" WEX_PC_REPORT_NM_RUN_DIR="$ENV8/nm" \
    WEX_PC_REPORT_DOCS_DIR="$ENV8/docs" WEX_PC_REPORT_USB_ROOTS="$ENV8/nousb" \
    WEX_PC_REPORT_ROOT_TIMEOUT=1 WEX_PC_REPORT_TOTAL_TIMEOUT=3 WEX_PC_REPORT_CMD_TIMEOUT=10 \
    WEX_PC_REPORT_SKIP_GFX_BENCH=1 "$ENV8/report" --no-wait > "$ENV8/out" 2>&1
reports=("$ENV8/docs"/WineExplorer\ report\ *.txt)
rep8=${reports[0]}
assert_contains "$rep8" 'Root access: obtained via pkexec' "prompt and partial helper succeed"
assert_contains "$rep8" Health-from-helper "completed root data survives deadline"
assert_not_contains "$rep8" RootHalfSecret "root truncation drops partial line"
assert_contains "$rep8" 'root part journal-boots.txt' "unfinished history named"
assert_contains "$rep8" 'root part journal-warn.txt' "later journal named"
assert_contains "$rep8" 'root part vintner.txt' "last unavailable part named"
assert_contains "$rep8" fresh-budget-marker "user budget starts after prompt and root collection"

# ------------------------------------------------------------------ 9. A domain account: its plain name, and its own Documents
ENV9="$WORK/env9"
mkdir -p "$ENV9/bin" "$ENV9/home/.wine/drive_c/users/quillfeather/Documents" "$ENV9/etc"
echo 'root:x:0:0:root:/root:/bin/bash' > "$ENV9/etc/passwd"
printf '#!/bin/sh\necho "kernel of C:/users/quillfeather/AppData and TESTLAB\\\\quillfeather"\n' > "$ENV9/bin/uname"
printf '#!/bin/sh\necho "$@" >> "%s/synced"\nexec /bin/sync "$@"\n' "$ENV9" > "$ENV9/bin/sync"
printf '#!/bin/sh\nexit 0\n' > "$ENV9/bin/nmcli"
chmod +x "$ENV9/bin/"*
env PATH="$ENV9/bin:$PATH" HOME="$ENV9/home" USER='TESTLAB\quillfeather' LOGNAME='TESTLAB\quillfeather' \
    WEX_PC_REPORT_PASSWD="$ENV9/etc/passwd" WEX_PC_REPORT_NO_ROOT=1 WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
    WEX_PC_REPORT_USB_ROOTS="$ENV9/nousb" WEX_PC_REPORT_CMD_TIMEOUT=3 \
    bash "$SCRIPT" --no-wait > "$ENV9/out" 2>&1 || true
rep9=$(find "$ENV9/home" -name 'WineExplorer report *.txt' -print -quit)
case $rep9 in
"$ENV9/home/.wine/drive_c/users/quillfeather/Documents/"*) ok "a domain account's report is in its own Documents folder" ;;
*) fail "a domain account's report is in '$rep9', not in its own Documents folder"; tail -n 5 "$ENV9/out" ;;
esac
assert_contains "$rep9" 'kernel of ' "the domain account's report has the line with the name"
if grep -qi quillfeather "$rep9"; then fail "the plain name of a domain account is in the report"; else ok "the plain name of a domain account is hidden"; fi
assert_contains "$ENV9/synced" wex-pc-report "the report reaches the disk before it is called saved"

echo "=== $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ]
