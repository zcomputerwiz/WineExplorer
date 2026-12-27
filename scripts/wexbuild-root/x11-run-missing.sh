#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-run-missing.sh: the Run dialog's error for something that is not there names the program, as on Windows XP: without its
# parameters, in the box's title and in its text; Run stays open with the whole line. And Services' names for Wine's driver hosts.
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. Under a minute.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11runmissing-out}
export WINEPREFIX=${WINEPREFIX:-/root/x11runmissing-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import x86_64-w64-mingw32-gcc
mkdir -p "$OUT"; rm -f "$OUT"/*.png "$OUT/display"
cat >"$OUT/box.c" <<'EOC'
#include <windows.h>
#include <stdio.h>
/* the names that Services shows for the programs winedevice.exe */
static int hosts(void)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE), svc;
    static char buffer[65536], config[8192];
    ENUM_SERVICE_STATUS_PROCESSA *all = (void *)buffer;
    SERVICE_DESCRIPTIONA *desc = (void *)config;
    DWORD needed, count = 0, resume = 0, i;

    EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, (BYTE *)buffer, sizeof(buffer), &needed, &count,
                          &resume, NULL);
    for (i = 0; i < count; i++)
    {
        if (_strnicmp(all[i].lpServiceName, "Winedevice", 10)) continue;
        memset(config, 0, sizeof(config));
        svc = OpenServiceA(scm, all[i].lpServiceName, SERVICE_QUERY_CONFIG);
        QueryServiceConfig2A(svc, SERVICE_CONFIG_DESCRIPTION, (BYTE *)config, sizeof(config), &needed);
        printf("%s|%s|%s\n", all[i].lpServiceName, all[i].lpDisplayName, desc->lpDescription ? desc->lpDescription : "");
    }
    return 0;
}

static HWND dialog(BOOL box)
{
    HWND hwnd;
    int i;
    for (i = 0; i < 60; i++, Sleep(250))
        for (hwnd = NULL; (hwnd = FindWindowExA(NULL, hwnd, "#32770", NULL)); )
            if (IsWindowVisible(hwnd) && !GetDlgItem(hwnd, 0xffff) == !box) return hwnd;
    return NULL;
}

/* gives Run the line in RUN_LINE; the title and the text of the message box that comes, and what Run has in its line then */
int main(int argc, char **argv)
{
    char text[2048];
    HWND box, run, line;

    if (argc > 1) return hosts();
    if (!(run = dialog(FALSE)) || !(line = FindWindowExA(run, NULL, "ComboBox", NULL))) return 1;
    GetEnvironmentVariableA("RUN_LINE", text, sizeof(text));
    SendMessageA(line, WM_SETTEXT, 0, (LPARAM)text);
    PostMessageA(run, WM_COMMAND, IDOK, 0);
    if (!(box = dialog(TRUE))) return 1;
    GetWindowTextA(box, text, sizeof(text));
    printf("title: %s\n", text);
    SendMessageA(GetDlgItem(box, 0xffff), WM_GETTEXT, sizeof(text), (LPARAM)text);
    printf("text: %s\n", text);
    if (IsWindowVisible(run) && SendMessageA(line, WM_GETTEXT, sizeof(text), (LPARAM)text)) printf("run: %s\n", text);
    return 0;
}
EOC
x86_64-w64-mingw32-gcc -O2 -o "$OUT/box.exe" "$OUT/box.c" -luser32 -ladvapi32 >"$OUT/build.log" 2>&1 || tool_failed box "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 800x600x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
trap './server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"' EXIT
for _ in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.25; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
RC=0
bad() { RC=1; echo "FAIL $*"; }

names=$(./wine "$OUT/box.exe" hosts 2>/dev/null | tr -d '\r')
grep -q . <<<"$names" || bad "no driver host runs"
if grep -qi '^[^|]*|winedevice' <<<"$names"; then bad "Services shows a driver host by its internal name"; else echo "PASS the driver hosts have a name for people"; fi
if grep -q '|$' <<<"$names"; then bad "a driver host has no description"; else echo "PASS and a description"; fi
sed 's/^/    /' <<<"$names"
[ -z "$(cut -d'|' -f2 <<<"$names" | sort | uniq -d)" ] || bad "two hosts have the same name"
timeout 60 ./server/wineserver -w

# missing LINE NAME
i=0 dir=system32
missing() {
    local got
    i=$((i + 1))
    timeout 60 ./wine "C:\\windows\\$dir\\rundll32.exe" 'shell32.dll,#61' >/dev/null 2>&1 &
    got=$(RUN_LINE=$1 timeout 60 ./wine "$OUT/box.exe" 2>/dev/null | tr -d '\r')
    import -window root "$OUT/$i.png"
    if grep -qxF "title: $2" <<<"$got" && grep -qF "'$2'" <<<"$got" && grep -qxF "run: $1" <<<"$got"; then echo "PASS $dir: $1"
    else bad "$1: should name $2"; sed 's/^/    /' <<<"$got"; fi
    ./server/wineserver -k; timeout 30 ./server/wineserver -w
}
missing 'wexnosuchprogram' 'wexnosuchprogram'
missing 'wexnosuchprogram /x' 'wexnosuchprogram'
missing '"C:\No such folder\x.exe" /y' 'C:\No such folder\x.exe'
missing 'C:\No such folder\x.exe' 'C:\No'
missing 'C:\windows\nosuch.exe %OS%' 'C:\windows\nosuch.exe'
dir=syswow64
missing 'wexnosuchprogram /x' 'wexnosuchprogram'
missing '"C:\No such folder\x.exe" /y' 'C:\No such folder\x.exe'

[ $RC = 0 ] && { echo "PASS x11-run-missing"; exit 0; }
echo "FAIL x11-run-missing"; exit 1
