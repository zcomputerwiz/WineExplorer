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
 *   report OUT               (B216 step 2, the user's session) session, user, integrity, elevation, groups and
 *                            directory into OUT; exit 0
 *   svcrun SCRIPT SELF       (B241) as a service: its own report to SELF, then the Unix script SCRIPT (Windows path)
 *   svcrun-asuser SCRIPT SELF  the same, with the script started through CreateProcessAsUser (a copy of its token)
 *   jobkill SCRIPT           (B241 R2) in a job of its own: starts SCRIPT, then terminates the job (and itself)
 *   svcrun-jobkill SCRIPT SELF  svcrun, with the script started as jobkill starts it
 *   sessid IMAGE SESSION OUT (B216 step 2, N3, session 0) SYSTEM's token copy with TokenSessionId SESSION starts
 *                            "IMAGE report OUT" (not a launch: it runs in session 0's server)
 *   launch SESSION IMAGE OUT HOW ARG   (B216 step 2, session 0) start "IMAGE report OUT" in SESSION; HOW: plain,
 *                            suspended, a1, outside, cwd (ARG the directory), noassign, cap (see mode_launch)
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

/* B216 step 2, in the user's session: this process's identity into a file (the session 0 launch's proof) */
static int mode_report(const char *path)
{
    char buf[4096], *sidstr = NULL, cwd[MAX_PATH];
    TOKEN_GROUPS *groups = (TOKEN_GROUPS *)buf;
    TOKEN_ELEVATION_TYPE type = 0;
    DWORD session = ~0u, len = 0, i, integrity = 0;
    HANDLE token;
    FILE *f;

    if (!(f = fopen(path, "wb"))) return 1;  /* LF lines: the suite matches them whole */
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    fprintf(f, "session %lu\n", session);
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidA(((TOKEN_USER *)buf)->User.Sid, &sidstr))
    {
        fprintf(f, "user %s\n", sidstr);
        LocalFree(sidstr);
    }
    if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len))
    {
        PSID sid = ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid;
        integrity = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    }
    fprintf(f, "integrity 0x%lx\n", integrity);
    GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &len);
    fprintf(f, "elevation %d\n", type);
    if (GetTokenInformation(token, TokenGroups, buf, sizeof(buf), &len))
        for (i = 0; i < groups->GroupCount; i++)
        {
            /* the logon SID (S-1-5-5-x-y) differs per logon: written as its kind, not its value */
            if (groups->Groups[i].Attributes & SE_GROUP_LOGON_ID)
            {
                fprintf(f, "group logon-sid 0x%lx\n", groups->Groups[i].Attributes);
                continue;
            }
            if (ConvertSidToStringSidA(groups->Groups[i].Sid, &sidstr))
            {
                fprintf(f, "group %s 0x%lx\n", sidstr, groups->Groups[i].Attributes);
                LocalFree(sidstr);
            }
        }
    GetCurrentDirectoryA(sizeof(cwd), cwd);
    fprintf(f, "cwd %s\n", cwd);
    {
        static const char *vars[] = { "USERPROFILE", "APPDATA", "LOCALAPPDATA", "TEMP", "USERNAME", "HOMEDRIVE",
                                      "HOMEPATH" };
        char value[MAX_PATH];

        for (i = 0; i < ARRAYSIZE(vars); i++)
        {
            if (!GetEnvironmentVariableA(vars[i], value, sizeof(value))) strcpy(value, "-");
            fprintf(f, "env %s %s\n", vars[i], value);
        }
        /* B216 step 2: the profile exists in this process's own view */
        if (GetEnvironmentVariableA("USERPROFILE", value, sizeof(value)))
            fprintf(f, "profile-exists %d\n",
                    (GetFileAttributesA(value) != INVALID_FILE_ATTRIBUTES &&
                     (GetFileAttributesA(value) & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0);
    }
    {
        /* the Unix environment this process runs with (its prefix and the session's variables) */
        static const char *names[] = { "WINEPREFIX=", "HOME=", "USER=", "XDG_RUNTIME_DIR=", "WAYLAND_DISPLAY=",
                                       "DISPLAY=", "DBUS_SESSION_BUS_ADDRESS=", "LANG=" };
        static char unix_env[65536];
        HANDLE h = CreateFileA("Z:\\proc\\self\\environ", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got = 0, j;
        char *p;

        if (h != INVALID_HANDLE_VALUE)
        {
            ReadFile(h, unix_env, sizeof(unix_env) - 2, &got, NULL);
            CloseHandle(h);
        }
        unix_env[got] = unix_env[got + 1] = 0;
        for (j = 0; j < ARRAYSIZE(names); j++)
        {
            const char *found = "-";
            for (p = unix_env; p < unix_env + got && *p; p += strlen(p) + 1)
                if (!strncmp(p, names[j], strlen(names[j]))) { found = p + strlen(names[j]); break; }
            fprintf(f, "unix %.*s %s\n", (int)strlen(names[j]) - 1, names[j], found);
        }
    }
    fclose(f);
    CloseHandle(token);
    return 0;
}

/* B216 step 2, in session 0 (LocalSystem): start "IMAGE report OUT" in SESSION as its user, and check the handles.
 * how: plain (wait, exit code 0, TerminateProcess 5, close the thread handle) | suspended (not running for 2 s, then
 * ResumeThread) | a1 (suspended, the job refused with 5, the handles closed: it never runs) | outside (an image outside
 * the shared trees: 2) | cwd CWD (a working directory outside them: the child reports its profile directory) |
 * noassign (without SeAssignPrimaryTokenPrivilege: 1314) | cap (31 launches a minute: the last gives 1450) */
static int mode_launch(const char *self, DWORD session, const char *image, const char *out, const char *how,
                       const char *arg)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE token = NULL, job;
    char cmd[MAX_PATH * 2 + 64];
    DWORD code = ~0u, flags = 0, i;
    BOOL ret;

    if (!WTSQueryUserToken(session, &token))
    {
        check(0, "WTSQueryUserToken", GetLastError());
        return 0;
    }
    snprintf(cmd, sizeof(cmd), "\"%s\" report \"%s\"", image, out);
    if (!strcmp(how, "noassign"))
    {
        /* this program again in session 0, with its own token less SeAssignPrimaryTokenPrivilege */
        HANDLE own, restricted;
        LUID_AND_ATTRIBUTES del;
        char cmd2[MAX_PATH * 2 + 64];

        OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own);
        LookupPrivilegeValueA(NULL, "SeAssignPrimaryTokenPrivilege", &del.Luid);
        del.Attributes = 0;
        if (!CreateRestrictedToken(own, 0, 0, NULL, 1, &del, 0, NULL, &restricted))
        {
            check(0, "CreateRestrictedToken", GetLastError());
            return 0;
        }
        snprintf(cmd2, sizeof(cmd2), "\"%s\" launch %lu \"%s\" \"%s\" expect1314 -", self, session, image, out);
        if (!CreateProcessAsUserA(restricted, NULL, cmd2, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        {
            check(0, "CreateProcessAsUser of the restricted copy", GetLastError());
            return 0;
        }
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &code);
        check(code == 0, "without SeAssignPrimaryTokenPrivilege the launch gives 1314", code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return 0;
    }
    if (!strcmp(how, "expect1314"))
    {
        ret = CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        check(!ret && GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "the launch gives 1314", ret ? 0 : GetLastError());
        return 0;
    }
    if (!strcmp(how, "cap"))
    {
        DWORD last = 0;
        for (i = 0; i < 31; i++)
        {
            if (!CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi))
            {
                last = GetLastError();
                break;
            }
            CloseHandle(pi.hThread);  /* never resumed: ended there (A1) */
            CloseHandle(pi.hProcess);
        }
        printf("launches before the limit: %lu\n", i);
        check(i == 30 && last == ERROR_NO_SYSTEM_RESOURCES, "the 31st launch in a minute gives 1450", last);
        return 0;
    }
    if (!strcmp(how, "outside"))
    {
        ret = CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        check(!ret && GetLastError() == ERROR_FILE_NOT_FOUND, "an image outside the shared trees gives 2",
              ret ? 0 : GetLastError());
        if (ret) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
        return 0;
    }
    if (!strcmp(how, "suspended") || !strcmp(how, "a1")) flags = CREATE_SUSPENDED;
    if (!CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, flags, NULL,
                              !strcmp(how, "cwd") ? arg : NULL, &si, &pi))
    {
        check(0, "CreateProcessAsUser into the session", GetLastError());
        return 0;
    }
    printf("launched pid %04lx tid %04lx\n", pi.dwProcessId, pi.dwThreadId);
    if (!strcmp(how, "a1"))
    {
        job = CreateJobObjectA(NULL, NULL);
        ret = AssignProcessToJobObject(job, pi.hProcess);
        check(!ret && GetLastError() == ERROR_ACCESS_DENIED, "a job cannot take the launch (5)", ret ? 0 : GetLastError());
        CloseHandle(job);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        /* the suite checks the user's side: the report never appears and no such process is left */
        return 0;
    }
    if (flags & CREATE_SUSPENDED)
    {
        check(WaitForSingleObject(pi.hProcess, 2000) == WAIT_TIMEOUT, "suspended: it does not end before the resume", 0);
        check(ResumeThread(pi.hThread) == 1, "ResumeThread on the stand-in (the one RESUME)", GetLastError());
    }
    /* the stand-in carries exactly one resume: kernelbase's own (no CREATE_SUSPENDED) or the service's first */
    check(ResumeThread(pi.hThread) == (DWORD)-1 && GetLastError() == ERROR_ACCESS_DENIED,
          "a further ResumeThread on the stand-in gives 5", GetLastError());
    check(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0, "the service waits for it", GetLastError());
    check(GetExitCodeProcess(pi.hProcess, &code) && code == 0, "its exit code", code);
    ret = TerminateProcess(pi.hProcess, 1);
    check(!ret && GetLastError() == ERROR_ACCESS_DENIED, "TerminateProcess on the stand-in gives 5",
          ret ? 0 : GetLastError());
    check(CloseHandle(pi.hThread), "closing the thread stand-in", GetLastError());
    CloseHandle(pi.hProcess);
    CloseHandle(token);
    return 0;
}

/* B216 step 2, the review's N3, in session 0: SYSTEM's own token copied, its TokenSessionId set to SESSION, then
 * CreateProcessAsUser of "IMAGE report OUT": not a launch (no session 0 user token), so it is created in session 0's
 * server; the suite reads the report (its session id and its prefix) */
static int mode_sessid(const char *image, DWORD session, const char *out)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE own, copy;
    char cmd[MAX_PATH * 2 + 32];
    DWORD code = ~0u;

    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own);
    if (!DuplicateTokenEx(own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy))
    {
        check(0, "DuplicateTokenEx", GetLastError());
        return 0;
    }
    check(SetTokenInformation(copy, TokenSessionId, &session, sizeof(session)), "SetTokenInformation(TokenSessionId)",
          GetLastError());
    snprintf(cmd, sizeof(cmd), "\"%s\" report \"%s\"", image, out);
    if (!CreateProcessAsUserA(copy, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        check(0, "CreateProcessAsUser with the copy", GetLastError());
        return 0;
    }
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    check(code == 0, "the child ran", code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return 0;
}

/* B241: a service (any account) that writes its own report to SELF, then starts the Unix script SCRIPT (a Windows
 * path to a non-PE file: ntdll's Unix spawn, which hands it session 0's launch capability) and stops */
static SERVICE_STATUS_HANDLE svc_handle;
static const char *svc_script, *svc_self;
static BOOL svc_asuser;   /* svcrun-asuser: the script through CreateProcessAsUser */
static BOOL svc_jobkill;  /* svcrun-jobkill: the script from a job that is then terminated */
static int mode_jobkill(const char *script);

static DWORD WINAPI svc_ctrl(DWORD ctrl, DWORD type, void *data, void *ctx)
{
    return NO_ERROR;
}

static void svc_status(DWORD state)
{
    SERVICE_STATUS st = { SERVICE_WIN32_OWN_PROCESS, state, 0, NO_ERROR, 0, 0, 0 };
    SetServiceStatus(svc_handle, &st);
}

static void WINAPI svc_main(DWORD argc, char **argv)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 4];

    svc_handle = RegisterServiceCtrlHandlerExA("", svc_ctrl, NULL);
    svc_status(SERVICE_RUNNING);
    mode_report(svc_self);
    snprintf(cmd, sizeof(cmd), "\"%s\"", svc_script);
    if (svc_jobkill) mode_jobkill(svc_script);  /* ends this process */
    if (svc_asuser)
    {
        /* with a token of its own (a copy of the service's): the script gets no launch capability */
        HANDLE token = NULL, dup = NULL;
        BOOL ok = OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token) &&
                  DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &dup) &&
                  CreateProcessAsUserA(dup, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        if (token) CloseHandle(token);
        if (dup) CloseHandle(dup);
        if (!ok) pi.hProcess = pi.hThread = NULL;
    }
    else if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        if (pi.hProcess) CloseHandle(pi.hProcess);
        if (pi.hThread) CloseHandle(pi.hThread);
    }
    svc_status(SERVICE_STOPPED);
}

/* B241 R2: in a job of its own, starts the Unix script SCRIPT (its launch capability bound to that job), then
 * terminates the job, which ends this process too; the script's later Wine programs must be refused */
static int mode_jobkill(const char *script)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 4];
    HANDLE job = CreateJobObjectA(NULL, NULL);

    if (!job || !AssignProcessToJobObject(job, GetCurrentProcess())) return 2;
    snprintf(cmd, sizeof(cmd), "\"%s\"", script);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 3;
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (pi.hThread) CloseHandle(pi.hThread);
    TerminateJobObject(job, 9);
    return 4;  /* not reached */
}

static int mode_svcrun(const char *script, const char *self)
{
    SERVICE_TABLE_ENTRYA table[] = { { (char *)"", svc_main }, { NULL, NULL } };

    svc_script = script;
    svc_self = self;
    return StartServiceCtrlDispatcherA(table) ? 0 : 1;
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
    else if (!strcmp(mode, "report") && argc == 3) return mode_report(argv[2]);
    else if (!strcmp(mode, "sessid") && argc == 5) mode_sessid(argv[2], strtoul(argv[3], NULL, 0), argv[4]);
    else if (!strcmp(mode, "svcrun") && argc == 4) return mode_svcrun(argv[2], argv[3]);
    else if (!strcmp(mode, "jobkill") && argc == 3) return mode_jobkill(argv[2]);
    else if (!strcmp(mode, "svcrun-jobkill") && argc == 4)
    {
        svc_jobkill = TRUE;
        return mode_svcrun(argv[2], argv[3]);
    }
    else if (!strcmp(mode, "svcrun-asuser") && argc == 4)
    {
        svc_asuser = TRUE;
        return mode_svcrun(argv[2], argv[3]);
    }
    else if (!strcmp(mode, "launch") && argc == 7)
        mode_launch(argv[0], strtoul(argv[2], NULL, 0), argv[3], argv[4], argv[5], argv[6]);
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
