#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# account-picture-check.sh: the picture of an account as User Accounts, the Welcome screen and the Start menu show it
# (src/dlls/wexres/picture.c), without a display server's help: the middle square of a wide one, white under the transparent
# parts, and nothing at all, at once, for a small file that says it is 40000 x 40000 pixels, for one over 16 MB, for a
# broken one and for a path that is not absolute. A GIF only where the user browses for a picture, and none whose frames are
# larger than it says or too many. 64- and 32-bit.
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
png('large.png', 5000, 5000, 1, 0, [b'\0' * 626] * 5000)     # black; the logon screen's limit is 4096
def gif(name, w, h, frames):       # frames (WIDTH, HEIGHT, COLOUR) of one colour: 1 is green
    def lzw(n, c):                 # n pixels of colour c: the code k stands for k - 4 of them
        bits = acc = 0; raw = bytearray(); width = 3
        def put(code):
            nonlocal bits, acc
            acc |= code << bits; bits += width
            while bits >= 8: raw.append(acc & 255); acc >>= 8; bits -= 8
        while n:
            put(4); width = 3; put(c); n -= 1
            for k in range(6, 4000):
                if n < k - 4: break
                put(k); n -= k - 4
                if k + 1 == 1 << width and width < 12: width += 1
            else: continue
            if n: put(c if n == 1 else n + 4)
            break
        put(5); raw.append(acc & 255)
        return b''.join(bytes([len(raw[i:i + 255])]) + raw[i:i + 255] for i in range(0, len(raw), 255)) + b'\0'
    data = b'GIF89a' + struct.pack('<HHBBB', w, h, 0x81, 0, 0) + bytes([0, 0, 0, 0, 255, 0, 255, 0, 0, 0, 0, 255])
    data += b'\x21\xfe\x04test\0'  # a comment
    for fw, fh, c in frames: data += b'\x2c' + struct.pack('<HHHHB', 0, 0, fw, fh, 0) + b'\x02' + lzw(fw * fh, c)
    open(out + '/' + name, 'wb').write(data + b'\x3b')
gif('small.gif', 48, 48, [(48, 48, 1)] * 2)
gif('frame.gif', 48, 48, [(8000, 8000, 1)])
gif('frames.gif', 8000, 8000, [(8000, 8000, 1)] * 3)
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
picture() {   # picture BITS FILE EXPECTED [file: as User Accounts reads what the user browses for]
    local got how=${4:-unix} path=$2
    [ $how = unix ] || path="Z:$2"
    got=$(timeout 120 ./wine "Z:$OUT/test$1.exe" $how "$path" 2>/dev/null | tr -d '\r' | tr '\n' ' ')
    case "$got" in "picture=$3 "*) echo "PASS $1 $how ${2##*/}: $got" ;; *) echo "FAIL $1 $how ${2##*/}: $got, not $3"; FAIL=1 ;; esac
    LAST=$got
}
costs_nothing() {   # costs_nothing BITS WHAT
    local ms mb
    ms=$(sed 's/.*ms=\([0-9]*\).*/\1/' <<<"$LAST"); mb=$(sed 's/.*peak_mb=\([0-9]*\).*/\1/' <<<"$LAST")
    [ "$ms" -lt 5000 ] && [ "$mb" -lt 100 ] && echo "PASS $1 $2 costs nothing" || { echo "FAIL $1 $2: $LAST"; FAIL=1; }
}
for bits in 64 32; do   # GetPixel's colours are blue, green, red
    picture $bits "$OUT/wide.png" "48x48 00ff00 00ff00 00ff00"
    picture $bits "$OUT/clear.png" "48x48 ffffff ff0000 ff0000"
    picture $bits "$OUT/top.bmp" "48x48 ff0000 ff0000 ff0000"
    picture $bits "$OUT/huge.jpg" none
    picture $bits "$OUT/huge.bmp" none
    picture $bits "$OUT/huge.png" none
    costs_nothing $bits "the huge one"
    picture $bits "$OUT/large.png" none
    picture $bits "$OUT/large.png" "48x48 000000 000000 000000" file
    picture $bits "$OUT/small.gif" none
    picture $bits "$OUT/small.gif" "48x48 00ff00 00ff00 00ff00" file
    for f in frame.gif frames.gif; do
        for how in unix file; do picture $bits "$OUT/$f" none $how; costs_nothing $bits "$how $f"; done
    done
    picture $bits "$OUT/broken.png" none
    picture $bits "$OUT/long.png" none
    picture $bits "wide.png" none
done
# what a reader without the limit makes of the same small file, for comparison; no verdict
[ -z "$COMPARE" ] || echo "without the limit: $(timeout 300 ./wine "Z:$OUT/test64.exe" gdiplus "Z:$OUT/huge.png" 2>/dev/null | tr -d '\r' | tr '\n' ' ')"
[ $FAIL = 0 ] && echo "PASS account-picture-check" || { echo "FAIL account-picture-check"; exit 1; }
