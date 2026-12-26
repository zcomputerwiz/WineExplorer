#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# account-picture-check.sh: the picture of an account as User Accounts, the Welcome screen and the Start menu show it
# (src/dlls/wexres/picture.c), without a display server's help: the middle square of a wide one, white under the transparent
# parts, and nothing at all, at once, for a small file that says it is 40000 x 40000 pixels, for one over 16 MB, for a
# broken one and for a path that is not absolute. 64- and 32-bit.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-/root/accpicture-out}
export WINEPREFIX=${WINEPREFIX:-/root/accpicture-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
rm -rf "$OUT"; mkdir -p "$OUT"
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -O2 -Wall -municode -o "$OUT/test${a#*:}.exe" "$SELF_DIR/account-picture-test.c" -lgdi32 -lpsapi \
        >"$OUT/build.log" 2>&1 || tool_failed "account-picture-test (${a#*:} bit)" "$OUT/build.log"
done
python3 - "$OUT" <<'PY' || { echo "FAIL no pictures"; exit 1; }
import struct, sys, zlib
out = sys.argv[1]
def png(name, w, h, bits, colour, rows):
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    z = zlib.compressobj(9)
    data = b''.join(z.compress(r) for r in rows) + z.flush()
    head = struct.pack('>IIBBBBB', w, h, bits, colour, 0, 0, 0)
    open(out + '/' + name, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', head) + chunk(b'IDAT', data) + chunk(b'IEND', b''))
red, green, blue = b'\xff\0\0', b'\0\xff\0', b'\0\0\xff'
png('wide.png', 144, 48, 8, 2, [b'\0' + red * 48 + green * 48 + blue * 48] * 48)     # only the green square shows
png('clear.png', 48, 48, 8, 6, [b'\0' + b'\0\0\0\0' * 24 + b'\0\0\xff\xff' * 24] * 48)
png('huge.png', 40000, 40000, 1, 0, [b'\0' * 5001] * 40000)
# a JPEG file's frame header for 65000 x 65000, after a comment, with nothing behind it
open(out + '/huge.jpg', 'wb').write(bytes.fromhex('ffd8fffe00046162ffc0001108fde8fde803012200021101031101') + bytes(100))
bmp = lambda w, h: b'BM' + struct.pack('<IHHIIiiHHIIiiII', 54 + 48 * 48 * 3, 0, 0, 54, 40, w, h, 1, 24, 0, 0, 0, 0, 0, 0)
open(out + '/top.bmp', 'wb').write(bmp(48, -48) + b'\xff\0\0' * 48 * 48)      # blue, the rows from the top
open(out + '/huge.bmp', 'wb').write(bmp(40000, 40000) + bytes(48 * 48 * 3))
open(out + '/broken.png', 'wb').write(open(out + '/wide.png', 'rb').read()[:60])
open(out + '/long.png', 'wb').write(open(out + '/wide.png', 'rb').read() + bytes(17 << 20))
PY
echo "huge.png has $(stat -c %s "$OUT/huge.png") bytes"

export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" LC_ALL=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY XDG_RUNTIME_DIR
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for _ in $(seq 80); do [ -s "$OUT/display" ] && break; sleep 0.25; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i

FAIL=0
picture() {   # picture BITS FILE EXPECTED
    local got
    got=$(timeout 120 ./wine "Z:$OUT/test$1.exe" unix "$2" 2>/dev/null | tr -d '\r' | tr '\n' ' ')
    case "$got" in "picture=$3 "*) echo "PASS $1 ${2##*/}: $got" ;; *) echo "FAIL $1 ${2##*/}: $got, not $3"; FAIL=1 ;; esac
    LAST=$got
}
for bits in 64 32; do   # GetPixel's colours are blue, green, red
    picture $bits "$OUT/wide.png" "48x48 00ff00 00ff00 00ff00"
    picture $bits "$OUT/clear.png" "48x48 ffffff ff0000 ff0000"
    picture $bits "$OUT/top.bmp" "48x48 ff0000 ff0000 ff0000"
    picture $bits "$OUT/huge.jpg" none
    picture $bits "$OUT/huge.bmp" none
    picture $bits "$OUT/huge.png" none
    ms=$(sed 's/.*ms=\([0-9]*\).*/\1/' <<<"$LAST"); mb=$(sed 's/.*peak_mb=\([0-9]*\).*/\1/' <<<"$LAST")
    [ "$ms" -lt 5000 ] && [ "$mb" -lt 100 ] && echo "PASS $bits the huge one costs nothing" || { echo "FAIL $bits the huge one: $LAST"; FAIL=1; }
    picture $bits "$OUT/broken.png" none
    picture $bits "$OUT/long.png" none
    picture $bits "wide.png" none
done
# what a reader without the limit makes of the same small file, for comparison; no verdict
[ -z "$COMPARE" ] || echo "without the limit: $(timeout 300 ./wine "Z:$OUT/test64.exe" gdiplus "Z:$OUT/huge.png" 2>/dev/null | tr -d '\r' | tr '\n' ' ')"
[ $FAIL = 0 ] && echo "PASS account-picture-check" || { echo "FAIL account-picture-check"; exit 1; }
