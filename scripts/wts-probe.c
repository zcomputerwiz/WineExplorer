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
 *   utoken SESSION SID FILE  (B216 step 2, session 0) the user token of SESSION: its user is SID, its session,
 *                            medium integrity, Administrators absent or deny-only; impersonating it works and FILE
 *                            (a Unix-side path in the user's home as Z:\..., or "-") still gives 5
 *   utoken-notcb SESSION     a child with a restricted copy of this token (no SeTcbPrivilege) gets 1314
 */
#include <windows.h>
#include <sddl.h>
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

/* B216 step 2: the user token session 0 hands a TCB caller, and what it may do with it */
static int mode_utoken(DWORD session, const char *expect_user, const char *home_file)
{
    TOKEN_ELEVATION_TYPE type = 0;
    DWORD tsession = ~0u, len = 0, i, integrity = 0, admins_attrs = ~0u;
    char buf[4096], *sidstr = NULL;
    WCHAR name[64];
    DWORD name_len = ARRAYSIZE(name);
    HANDLE token = NULL, file;
    TOKEN_GROUPS *groups = (TOKEN_GROUPS *)buf;
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins;

    if (!WTSQueryUserToken(session, &token))
    {
        check(0, "WTSQueryUserToken", GetLastError());
        return 0;
    }
    GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len);
    ConvertSidToStringSidA(((TOKEN_USER *)buf)->User.Sid, &sidstr);
    printf("user %s\n", sidstr ? sidstr : "?");
    check(sidstr && !strcmp(sidstr, expect_user), "the token's user is the session's account", 0);
    LocalFree(sidstr);
    GetTokenInformation(token, TokenSessionId, &tsession, sizeof(tsession), &len);
    check(tsession == session, "the token's session", tsession);
    GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &len);
    printf("elevation type %d\n", type);
    if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len))
    {
        PSID sid = ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid;
        integrity = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    }
    check(integrity == SECURITY_MANDATORY_MEDIUM_RID, "medium integrity", integrity);
    AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins);
    if (GetTokenInformation(token, TokenGroups, buf, sizeof(buf), &len))
        for (i = 0; i < groups->GroupCount; i++)
            if (EqualSid(groups->Groups[i].Sid, admins)) admins_attrs = groups->Groups[i].Attributes;
    FreeSid(admins);
    printf("administrators attrs 0x%lx\n", admins_attrs);
    check(admins_attrs == ~0u || admins_attrs == SE_GROUP_USE_FOR_DENY_ONLY, "Administrators absent or deny-only",
          admins_attrs);
    if (type == TokenElevationTypeLimited)
        check(1, "an administrator's token is the limited one", type);
    /* condition (ii) and B215: impersonating gives the user's identity in session 0, never the user's files */
    check(ImpersonateLoggedOnUser(token), "ImpersonateLoggedOnUser", GetLastError());
    GetUserNameW(name, &name_len);
    printf("impersonated user %ls\n", name);
    if (strcmp(home_file, "-"))
    {
        file = CreateFileA(home_file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED,
              "a file in the user's home still gives 5 while impersonating", GetLastError());
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    RevertToSelf();
    CloseHandle(token);
    return 0;
}

/* B216 step 2: a session 0 caller without SeTcbPrivilege gets 1314: this program again, with a restricted copy of its
 * own token that keeps no privilege but SeChangeNotify (CreateRestrictedToken, DISABLE_MAX_PRIVILEGE) */
static int mode_utoken_notcb(const char *self, DWORD session)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE own, restricted;
    char cmd[MAX_PATH + 64];
    DWORD code = ~0u;

    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own);
    if (!CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &restricted))
    {
        check(0, "CreateRestrictedToken", GetLastError());
        return 0;
    }
    snprintf(cmd, sizeof(cmd), "\"%s\" token %lu 1314", self, session);
    if (!CreateProcessAsUserA(restricted, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        check(0, "CreateProcessAsUser with the restricted token", GetLastError());
        return 0;
    }
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    check(code == 0, "without SeTcbPrivilege the query gives 1314", code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(restricted);
    CloseHandle(own);
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp(mode, "token") && argc == 4) mode_token((DWORD)strtol(argv[2], NULL, 0), strtol(argv[3], NULL, 0));
    else if (!strcmp(mode, "console") && argc == 3) mode_console(argv[2]);
    else if (!strcmp(mode, "enum") && argc == 3) mode_enum(argv[2]);
    else if (!strcmp(mode, "enum-has") && argc == 5) mode_enum_has(argv[2], atoi(argv[3]), argv[4]);
    else if (!strcmp(mode, "utoken") && argc == 5) mode_utoken(strtoul(argv[2], NULL, 0), argv[3], argv[4]);
    else if (!strcmp(mode, "utoken-notcb") && argc == 3) mode_utoken_notcb(argv[0], strtoul(argv[2], NULL, 0));
    else if (!strcmp(mode, "hold") && argc == 3)
    {
        printf("holding\n");
        fflush(stdout);
        Sleep(atoi(argv[2]) * 1000);
    }
    else if (!strcmp(mode, "own") && argc == 2)
    {
        DWORD id = ~0u, len = 0;
        char buf[256], *sidstr = NULL;
        HANDLE own;

        ProcessIdToSessionId(GetCurrentProcessId(), &id);
        printf("own session %lu\n", id);
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own) &&
            GetTokenInformation(own, TokenUser, buf, sizeof(buf), &len) &&
            ConvertSidToStringSidA(((TOKEN_USER *)buf)->User.Sid, &sidstr))
        {
            printf("own sid %s\n", sidstr);
            LocalFree(sidstr);
        }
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
