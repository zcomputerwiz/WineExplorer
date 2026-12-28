#!/bin/bash
# the skin loader's test, 64 and 32 bit, with the loader from SRC
SELF_DIR=$(cd "$(dirname "$0")" && pwd); . "$SELF_DIR/lib-lab-tools.sh"
R=$OUT/r; mkdir -p "$R/installer/tests" "$R/src/dlls/wexshell" "$OUT/log"; cd "$W"; ./wine wineboot -i >/dev/null 2>&1
for f in run_startskin_fuzz.sh test_startskin_fuzz.c; do tr -d '\r' </mnt/d/WSL/t1wt/installer/tests/$f >"$R/installer/tests/$f"; done
for f in startskin.c startskin.h shell_dpi.h; do tr -d '\r' <"${SRC:-/mnt/d/WSL/t1wt/src/dlls/wexshell}/$f" >"$R/src/dlls/wexshell/$f"; done
rc=0
for c in x86_64 i686; do
    echo "== $c"
    CC=$c-w64-mingw32-gcc WINE=$W/wine LOG_DIR=$OUT/log TEST_DIR=$OUT/t-$c bash "$R/installer/tests/run_startskin_fuzz.sh" >"$OUT/$c.txt" 2>&1 || rc=1
    grep "FAIL\|Summary\|rror" "$OUT/$c.txt"
done
./server/wineserver -k; rm -rf "${WINEPREFIX:?}"
[ $rc = 0 ] && echo "PASS fuzz" || echo "FAIL fuzz"
