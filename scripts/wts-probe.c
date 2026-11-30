/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Terminal Services session queries as a service sees them (docs/KNOWN_BUGS.md B216; the suite section s0_wts). Each
 * mode prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL"; exit status 0 only if all passed.
 *   token SESSION EXPECT     WTSQueryUserToken(SESSION; -1: WTSGetActiveConsoleSessionId()): EXPECT is 0 (a token,
 *                            whose session is printed) or the error it must fail with (1008 ERROR_NO_TOKEN)
 *   console EXPECT           WTSGetActiveConsoleSessionId() must be EXPECT (any: only print it)
 *   enum EXPECT              WTSEnumerateSessionsW: print "session ID STATE NAME" per entry; EXPECT is the id that must
 *                            be listed as WTSActive (any: only print)
 *   enum-has ID STATE NAME   the list has session ID (own: this process's session) in STATE (0 WTSActive,
 *                            4 WTSDisconnected) named NAME ("-" for an empty name)
 *   own                      print this process's session ("own session N")
 *   hold SECONDS             print "holding" and sleep (keeps a user's server, and its link to session 0, alive)
 */
#include <windows.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int cond, const char *what, unsigned long got)
{
    if (cond) printf("ok %s (%lu)\n", what, got);
    else { printf("FAIL %s (got %lu)\n", what, got); failures++; }
}

static int mode_token(DWORD session, long expect)
{
    HANDLE token = (HANDLE)0xdeadbeef;
    DWORD err, tsession = ~0u, len = 0;
    BOOL ret;

    if (session == (DWORD)-1) session = WTSGetActiveConsoleSessionId();
    SetLastError(0xdeadbeef);
    ret = WTSQueryUserToken(session, &token);
    err = ret ? 0 : GetLastError();
    printf("query session %lu: ret %d error %lu\n", session, ret, err);
    if (ret)
    {
        GetTokenInformation(token, TokenSessionId, &tsession, sizeof(tsession), &len);
        printf("token session %lu\n", tsession);
        CloseHandle(token);
    }
    check(err == (DWORD)expect, "WTSQueryUserToken result", err);
    if (!ret) check(token == NULL, "no handle on failure", (unsigned long)(ULONG_PTR)token);
    return 0;
}

static int mode_console(const char *expect)
{
    DWORD id = WTSGetActiveConsoleSessionId();
    printf("console session %lu\n", id);
    if (strcmp(expect, "any")) check(id == strtoul(expect, NULL, 0), "WTSGetActiveConsoleSessionId", id);
    return 0;
}

static int mode_enum(const char *expect)
{
    WTS_SESSION_INFOW *info;
    DWORD count = 0, i;
    int found = 0;

    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count))
    {
        check(0, "WTSEnumerateSessionsW", GetLastError());
        return 0;
    }
    for (i = 0; i < count; i++)
    {
        printf("session %lu %d %ls\n", info[i].SessionId, info[i].State, info[i].pWinStationName);
        if (strcmp(expect, "any") && info[i].SessionId == strtoul(expect, NULL, 0) && info[i].State == WTSActive)
            found = 1;
    }
    WTSFreeMemory(info);
    if (strcmp(expect, "any")) check(found, "the session is listed as active", count);
    return 0;
}

static int mode_enum_has(const char *id_arg, int state, const char *name)
{
    WTS_SESSION_INFOW *info;
    DWORD count = 0, i, id;
    WCHAR wname[64];
    int found = 0;

    if (!strcmp(id_arg, "own")) ProcessIdToSessionId(GetCurrentProcessId(), &id);
    else id = strtoul(id_arg, NULL, 0);
    MultiByteToWideChar(CP_ACP, 0, strcmp(name, "-") ? name : "", -1, wname, 64);
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count))
    {
        check(0, "WTSEnumerateSessionsW", GetLastError());
        return 0;
    }
    for (i = 0; i < count; i++)
    {
        printf("session %lu %d %ls\n", info[i].SessionId, info[i].State, info[i].pWinStationName);
        if (info[i].SessionId == id && info[i].State == state && !wcscmp(info[i].pWinStationName, wname)) found = 1;
    }
    WTSFreeMemory(info);
    check(found, "the session is listed with that state and name", id);
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp(mode, "token") && argc == 4) mode_token((DWORD)strtol(argv[2], NULL, 0), strtol(argv[3], NULL, 0));
    else if (!strcmp(mode, "console") && argc == 3) mode_console(argv[2]);
    else if (!strcmp(mode, "enum") && argc == 3) mode_enum(argv[2]);
    else if (!strcmp(mode, "enum-has") && argc == 5) mode_enum_has(argv[2], atoi(argv[3]), argv[4]);
    else if (!strcmp(mode, "hold") && argc == 3)
    {
        printf("holding\n");
        fflush(stdout);
        Sleep(atoi(argv[2]) * 1000);
    }
    else if (!strcmp(mode, "own") && argc == 2)
    {
        DWORD id = ~0u;
        ProcessIdToSessionId(GetCurrentProcessId(), &id);
        printf("own session %lu\n", id);
    }
    else
    {
        fprintf(stderr, "usage: wts-probe token SESSION EXPECT | console EXPECT | enum EXPECT | "
                "enum-has ID STATE NAME | own\n");
        return 2;
    }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
