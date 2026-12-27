#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# web-tls-check.sh: runs dlls/windows.web.http's test_tls_validation() (64-bit and 32-bit)
# against a local self-signed HTTPS server on 127.0.0.1 (CN=probe.example, O=Probe Org,
# serial 0x0102030405) and checks which case requests reached the server.
# W: the Wine build under test. Last line: PASS web-tls-check or FAIL web-tls-check.
set -u

[ -n "${W:-}" ] || { echo "refusing to run: W is not set (the Wine build under test)"; exit 2; }
for tool in openssl python3 xvfb-run; do
    command -v "$tool" >/dev/null 2>&1 || { echo "missing tool: $tool"; exit 2; }
done

TMP=$(mktemp -d /tmp/web-tls-check.XXXXXX) || exit 2
export WINEPREFIX="$TMP/pfx"
export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR

SPID=""
cleanup() {
    if [ -n "$SPID" ]; then
        kill "$SPID" 2>/dev/null || true
        wait "$SPID" 2>/dev/null || true
    fi
    "$W/server/wineserver" -k >/dev/null 2>&1 || true
    rm -rf "${TMP:?}"
}
trap cleanup EXIT

FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; }

# 1. Generate key and self-signed certificate (CN=probe.example, O=Probe Org, serial 0x0102030405).
openssl req -x509 -newkey rsa:2048 -nodes \
    -keyout "$TMP/key.pem" \
    -out "$TMP/cert.pem" \
    -days 2 \
    -sha256 \
    -subj "/CN=probe.example/O=Probe Org" \
    -set_serial 0x0102030405 \
    >/dev/null 2>&1 || { bad "openssl certificate generation"; echo "FAIL web-tls-check"; exit 1; }

openssl x509 -in "$TMP/cert.pem" -outform DER -out "$TMP/cert.der" || { bad "openssl DER export"; echo "FAIL web-tls-check"; exit 1; }

# Export serial in Windows.Security.Cryptography.Certificates.Certificate byte order (LSB first).
read -r WINETEST_TLS_SERIAL WINETEST_TLS_SHA1 WINETEST_TLS_SHA256 <<EOF
$(python3 - "$TMP/cert.der" <<'PY'
import hashlib, sys
der = open(sys.argv[1], 'rb').read()
serial = bytes.fromhex('0102030405')[::-1].hex()
sha1 = hashlib.sha1(der).hexdigest()
sha256 = hashlib.sha256(der).hexdigest()
print(serial, sha1, sha256)
PY
)
EOF
export WINETEST_TLS_SERIAL WINETEST_TLS_SHA1 WINETEST_TLS_SHA256

# 2. Write and launch local HTTPS server bound strictly to 127.0.0.1.
cat >"$TMP/tls_server.py" <<'PY'
import http.server, re, ssl, sys

cert, key, log_path, ready_path = sys.argv[1:5]

class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        with open(log_path, 'a', encoding='utf-8') as f:
            f.write(f"{self.command} {self.path} {self.request_version}\n")
            f.flush()
        m = re.match(r'^/redirect(\d+)$', self.path)
        if m:
            port = self.server.server_address[1]
            self.send_response(302)
            self.send_header('Location', f'https://localhost:{port}/case{m.group(1)}')
            self.send_header('Content-Length', '0')
            self.send_header('Connection', 'close')
            self.end_headers()
            return
        body = b'ok'
        self.send_response(200)
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)

server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(certfile=cert, keyfile=key)
server.socket = ctx.wrap_socket(server.socket, server_side=True)
with open(ready_path, 'w', encoding='utf-8') as f:
    f.write(f"{server.server_address[1]}\n")
    f.flush()
server.serve_forever()
PY

: >"$TMP/server.log"
python3 "$TMP/tls_server.py" "$TMP/cert.pem" "$TMP/key.pem" "$TMP/server.log" "$TMP/port.txt" \
    >"$TMP/server.out" 2>"$TMP/server.err" &
SPID=$!

WINETEST_TLS_PORT=""
for _ in $(seq 1 50); do
    if [ -s "$TMP/port.txt" ]; then
        WINETEST_TLS_PORT=$(cat "$TMP/port.txt")
        break
    fi
    sleep 0.1
done
[ -n "$WINETEST_TLS_PORT" ] || { cat "$TMP/server.err"; bad "HTTPS server did not start"; echo "FAIL web-tls-check"; exit 1; }
export WINETEST_TLS_PORT

# 3. Initialize private prefix.
cd "$W" || exit 2
xvfb-run -a ./wine wineboot -i >/dev/null 2>&1
timeout 60 ./server/wineserver -w

check_log() {
    local arch="$1"
    local log="$2"
    local c
    for c in case1 case2 case5 case8 redirect11 case11; do
        if grep -qE "^GET /${c} " "$log"; then
            pass "$arch server saw /$c"
        else
            bad "$arch server did NOT see /$c"
        fi
    done
    for c in case3 case4 case6 case7 case9 case10; do
        if grep -qE "^GET /${c} " "$log"; then
            bad "$arch server unexpectedly saw /$c"
        else
            pass "$arch server did not see /$c"
        fi
    done
}

run_arch() {
    local arch="$1"
    local exe="$W/dlls/windows.web.http/tests/${arch}-windows/windows.web.http_test.exe"
    local out="$TMP/test-${arch}.txt"
    local err="$TMP/test-${arch}.err"

    if [ ! -f "$exe" ]; then
        bad "$arch missing test binary: $exe"
        return
    fi

    : >"$TMP/server.log"
    xvfb-run -a env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR \
        ./wine "$exe" http >"$out" 2>"$err"
    local rc=$?
    cat "$out"
    if [ "$rc" -eq 0 ]; then
        pass "$arch windows.web.http_test.exe http"
    else
        bad "$arch windows.web.http_test.exe http (rc=$rc)"
        cat "$err"
    fi
    check_log "$arch" "$TMP/server.log"
}

run_arch x86_64
run_arch i386

if [ "$FAIL" -eq 0 ]; then
    echo "PASS web-tls-check"
    exit 0
else
    echo "FAIL web-tls-check"
    exit 1
fi
