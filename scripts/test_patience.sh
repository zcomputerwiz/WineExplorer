#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# test_patience.sh: src/include/wexpatience.h with a clock of its own: how long Setup asks a service again that never answers in time.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d); trap 'rm -rf -- "$T"' EXIT
cat > "$T/windows.h" <<'C'
typedef unsigned int DWORD;
typedef unsigned long long ULONGLONG;
#define ERROR_TIMEOUT 1460
extern ULONGLONG now;
static inline ULONGLONG GetTickCount64( void ) { return now; }
static inline void Sleep( DWORD ms ) { now += ms; }
C
cat > "$T/test.c" <<'C'
#include <stdio.h>
#include "wexpatience.h"
ULONGLONG now = 1000;
/* minutes until it gives up, when each call takes so many seconds */
static unsigned int minutes( WexPatience patience, unsigned int seconds, DWORD err )
{
    ULONGLONG start = now;
    do now += seconds * 1000; while (wex_try_again( &patience, err ));
    return (now - start) / 60000;
}
int main( void )
{
    WexPatience hour = {0}, brief = { .limit = WEX_PATIENCE_SHORT };
    unsigned int a = minutes( hour, 120, ERROR_TIMEOUT ), b = minutes( brief, 120, ERROR_TIMEOUT );
    unsigned int c = minutes( brief, 0, ERROR_TIMEOUT ), d = minutes( brief, 120, 5 );

    printf( "an hour: %u, ten minutes: %u, a service that crashes at once: %u, refused: %u\n", a, b, c, d );
    return !(a >= 60 && a <= 66 && b >= 10 && b <= 16 && c == 0 && d == 2);
}
C
gcc -Wall -Werror -I "$T" -I "$ROOT/src/include" -o "$T/test" "$T/test.c"
"$T/test"
# the computer's name and the time zone wait the short time, the password the long one
flat=$(tr -s ' \n\r\t' ' ' < "$ROOT/src/programs/setup/setup.c")
for call in WexHostnameSet WexTimedateSetTimezone; do
    [[ $flat == *"WexPatience patience = { .limit = WEX_PATIENCE_SHORT }; do err = $call("* ]] || { echo "FAIL: $call waits an hour"; exit 1; }
done
[[ $flat == *"WexPatience patience = {0}; do err = WexRootPasswordSet("* ]] || { echo "FAIL: WexRootPasswordSet"; exit 1; }
echo "patience=PASS"
