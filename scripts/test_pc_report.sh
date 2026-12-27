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

# Stand-in commands emitting planted sensitive data + MAC in 3 spellings + umlaut + "video" + long line
cat > "$ENV1/bin/lspci" <<'EOF'
#!/bin/sh
echo "00:02.0 VGA compatible video controller: Intel HD Graphics 520 (uvcvideo /dev/video0)"
echo "owner=video host=my-secret-laptop path=/home/video/Documents/top-secret-tax-return.pdf"
printf '%s\n' 'winpath=C:\Users\video\Desktop\secret-notes.txt'
printf 'umlaut user m\xc3\xbcller and decomposed mu\xcc\x88ller logged in\n'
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
printf 'LONG_LINE: %0250d\n' 1
EOF
chmod +x "$ENV1/bin/lspci"

cat > "$ENV1/bin/nmcli" <<'EOF'
#!/bin/sh
if [ "$1" = "-t" ] && [ "$3" = "SSID" ]; then
    echo "SuperSecretHomeWiFi"
    echo "CafeGuestNet"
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

# Add a second fake session log with sensitive data
echo "session started by video for müller at 192.168.178.42" > "$ENV1/home/.xsession-errors"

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
if printf '%s' "$out1" | grep -qF "Please read the file before you send it to anybody."; then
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

# Verify standalone "video" is gone while compound "uvcvideo" and "video0" stay
python3 - "$rep1" <<'PYEOF'
import re, sys
text = open(sys.argv[1], encoding="utf-8").read()
if re.search(r"(?<!\w)video(?!\w)", text, re.IGNORECASE):
    print("FAIL: standalone 'video' leaked", file=sys.stderr)
    sys.exit(1)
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
    HOME="$ENV1/home" \
    USER="video" \
    WEX_PC_REPORT_NO_ROOT=1 \
    WEX_PC_REPORT_SKIP_GFX_BENCH=1 \
    WEX_PC_REPORT_DOCS_DIR="$ENV5/docs" \
    WEX_PC_REPORT_USB_ROOTS="$ENV5/nousb" \
    WEX_PC_REPORT_CMD_TIMEOUT=3 \
    bash "$SCRIPT" --no-wait --compare "$rep1" 2>&1)
rep5=$(ls "$ENV5/docs"/WineExplorer\ report\ *.txt 2>/dev/null | head -n 1 || true)
assert_contains "$rep5" "Earlier" "--compare table written to report"
assert_contains "$rep5" "Delta" "--compare Delta column present"
if printf '%s' "$cmp_out" | grep -qF "Comparison with earlier report"; then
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
PYEOF
PASS=$((PASS + 1))

echo "=== $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ]
