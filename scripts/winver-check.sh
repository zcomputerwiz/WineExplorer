#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# winver-check.sh: "About Wine" of winver.exe, 64 and 32 bit, names the WineExplorer that is installed, as System Properties does
# (WexReleaseGet, OS-153), beside Wine's version; without a release, or with a file that is none, only Wine's.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. Half a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/winver-out}
export WINEPREFIX=${WINEPREFIX:-/root/winver-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT"/*.png "$OUT/display"
cat >"$OUT/texts.c" <<'EOC'
#include <windows.h>
#include <stdio.h>
static BOOL CALLBACK child(HWND hwnd, LPARAM found)
{
    char text[512];
    GetClassNameA(hwnd, text, sizeof(text));
    if (lstrcmpiA(text, "Static") || !SendMessageA(hwnd, WM_GETTEXT, sizeof(text), (LPARAM)text)) return TRUE;
    puts(text);
    *(int *)found += 1;
    return TRUE;
}
int main(void)
{
    int i, found = 0;
    for (i = 0; i < 60 && !found; i++)
    {
        HWND hwnd = FindWindowA("#32770", NULL);
        Sleep(500);
        if (hwnd && IsWindowVisible(hwnd)) EnumChildWindows(hwnd, child, (LPARAM)&found);
    }
    return !found;
}
EOC
x86_64-w64-mingw32-gcc -O2 -o "$OUT/texts.exe" "$OUT/texts.c" -luser32 >"$OUT/build.log" 2>&1 || tool_failed texts "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
trap './server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"' EXIT
for _ in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.25; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
timeout 60 ./server/wineserver -w
printf '%s\n' 'NAME="WineExplorer"' 'VERSION="1.0"' 'STAGE="Preview"' 'BUILD="1276"' >"$OUT/release"
echo 'no release file' >"$OUT/other"
RC=0
# about DIRECTORY FILE WANTED NAME: WANTED is empty when WineExplorer is not to be named
about() {
    local texts result=PASS
    WEX_RELEASE_FILE="$OUT/$2" timeout 60 ./wine "C:\\windows\\$1\\winver.exe" >/dev/null 2>&1 &
    texts=$(timeout 60 ./wine "$OUT/texts.exe" 2>/dev/null | tr -d '\r')
    import -window root "$OUT/$1-$2.png"
    grep -q '^Wine [0-9]' <<<"$texts" || result=FAIL
    if [ -n "$3" ]; then grep -qxF "$3" <<<"$texts" || result=FAIL; else grep -q WineExplorer <<<"$texts" && result=FAIL; fi
    echo "$result $1: $4"
    [ $result = PASS ] || { RC=1; sed 's/^/    /' <<<"$texts"; }
    ./server/wineserver -k; timeout 30 ./server/wineserver -w
}
for dir in system32 syswow64; do
    about $dir release "WineExplorer 1.0 Preview (Build 1276)" "names WineExplorer's version and Wine's"
    about $dir missing "" "only Wine's without WineExplorer"
    about $dir other "" "only Wine's with a file that is no release"
done
[ $RC = 0 ] && { echo "PASS winver-check"; exit 0; }
echo "FAIL winver-check"; exit 1
