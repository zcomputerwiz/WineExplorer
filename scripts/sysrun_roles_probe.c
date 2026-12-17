/*
 * Windows-side probe for scripts/test_sysrun_server.sh: the system role (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, C3).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * Usage: probe.exe <mode> [arguments]
 *   token                      print the facts of the process token (user=, integrity=, admins=, priv=...)
 *   svc <name> <out> <root>    run as a service: write the token facts and whether the machine root can be
 *                              written to <out>, then wait for the stop control
 *   service-tokens             create the three service tokens (needs the system role) and print their facts
 *   proc-denied <image>        the limited or standard user cannot open <image> with any right that matters
 *   proc-open <image>          the process can open <image> for everything
 *   proc-token <image>         print the token facts of every process with this image
 *   admin-open <image>         turn the process token into an administrator token, enable SeDebugPrivilege and open <image>
 *   scm-denied <service>       cannot create or reconfigure a service, cannot set its security
 *   start-service <name> <err> StartService and expect the error <err> (0 for success)
 *   svc-start <name> <allowed|denied>   OpenService(SERVICE_START) follows the descriptor of the service
 *   svc-sd-set <name>          give Authenticated Users SERVICE_START through SetServiceObjectSecurity
 *   svc-sd-set <name> denied   the same is refused (access denied at the open or the set) and the DACL stays
 *   scm-allowed                can connect to the SCM and enumerate (positive control)
 *   token-denied               cannot create a token or a service token
 *   low-token                  a Low integrity copy (low-child <pid>) can read this process's token with the limited
 *                              query, but not duplicate, impersonate or assign it
 *   token-rights <img> <expect> (R7) the token rights this caller gets on <img>'s processes opened with the limited query:
 *                              "none", "service" (TOKEN_QUERY only) or "system" (assign, duplicate, impersonate, query,
 *                              query source, read control)
 *   admin-token-rights <img> <expect>  the same with an administrator token (a system role process turns its own)
 *   grants <expect>            write Control\ServiceCurrent and ComputerName\ActiveComputerName; expect is "denied" or "allowed"
 *   svc-table <name> [create|-] [out]  (Services snap-in survey) one "row|<name>|<operation>|<error>|<detail>" line per service
 *                              control operation, with the error code each returns (0 is success); never fails on an
 *                              error, only on the probe's own mistakes; "create" makes the service first (and deletes it)
 *   hkcu-secret                write values to this account's own HKCU, also where credentials and private keys are, and
 *                              read them back (run as the system role)
 *   hkcu-child                 the same in a child, which has its token from the start
 *   hku-private                of SYSTEM's HKCU a user reads an ordinary value only, never where credentials and private
 *                              keys are; LocalService's and NetworkService's cannot be opened
 *   hold                       sleep 120 seconds
 * Prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL"; exit status 0 only if everything passed.
 */
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int failures;

static void check(int ok, const char *what)
{
    printf(ok ? "ok %s\n" : "FAIL %s (error %lu)\n", what, GetLastError());
    if (!ok) failures++;
}

/* ---- token facts ---------------------------------------------------------------------------------------- */

static void token_facts(FILE *out, HANDLE token)
{
    BYTE buf[4096];
    DWORD len, i, value;
    char *str;

    if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidA(((TOKEN_USER *)buf)->User.Sid, &str))
    {
        fprintf(out, "user=%s\n", str);
        LocalFree(str);
    }
    if (GetTokenInformation(token, TokenOwner, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidA(((TOKEN_OWNER *)buf)->Owner, &str))
    {
        fprintf(out, "owner=%s\n", str);
        LocalFree(str);
    }
    if (GetTokenInformation(token, TokenType, &value, sizeof(value), &len)) fprintf(out, "type=%lu\n", value);
    if (GetTokenInformation(token, TokenElevationType, &value, sizeof(value), &len)) fprintf(out, "elevation=%lu\n", value);
    if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len))
    {
        SID *sid = ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid;
        fprintf(out, "integrity=%lu\n", sid->SubAuthority[sid->SubAuthorityCount - 1]);
    }
    if (GetTokenInformation(token, TokenGroups, buf, sizeof(buf), &len))
    {
        TOKEN_GROUPS *groups = (TOKEN_GROUPS *)buf;
        const char *admins = "absent";

        for (i = 0; i < groups->GroupCount; i++)
        {
            const SID_AND_ATTRIBUTES *g = &groups->Groups[i];

            if (!ConvertSidToStringSidA(g->Sid, &str)) continue;
            fprintf(out, "group=%s:%s\n", str, (g->Attributes & SE_GROUP_USE_FOR_DENY_ONLY) ? "denyonly" :
                    (g->Attributes & SE_GROUP_ENABLED) ? "enabled" : "disabled");
            if (!strcmp(str, "S-1-5-32-544"))
                admins = (g->Attributes & SE_GROUP_USE_FOR_DENY_ONLY) ? "denyonly" :
                         (g->Attributes & SE_GROUP_ENABLED) ? "enabled" : "disabled";
            LocalFree(str);
        }
        fprintf(out, "admins=%s\n", admins);
    }
    if (GetTokenInformation(token, TokenPrivileges, buf, sizeof(buf), &len))
    {
        TOKEN_PRIVILEGES *privs = (TOKEN_PRIVILEGES *)buf;

        for (i = 0; i < privs->PrivilegeCount; i++)
        {
            char name[64];
            DWORD n = sizeof(name);

            if (LookupPrivilegeNameA(NULL, &privs->Privileges[i].Luid, name, &n))
                fprintf(out, "priv=%s:%c\n", name, (privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 'E' : 'D');
        }
    }
    {
        HANDLE linked;

        SetLastError(0);
        if (GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &len))
        {
            fprintf(out, "linked=present\n");
            CloseHandle(linked);
        }
        else fprintf(out, "linked=none\n");
    }
}

static void token_mode(void)
{
    HANDLE token;

    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token), "open own token");
    token_facts(stdout, token);
    CloseHandle(token);
}

/* ---- service mode --------------------------------------------------------------------------------------- */

static char svc_name[256], svc_out[MAX_PATH], svc_root[MAX_PATH];
static SERVICE_STATUS_HANDLE status_handle;
static HANDLE stop_event;
static SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_START_PENDING, 0, 0, 0, 0, 3000 };

static DWORD WINAPI service_handler(DWORD control, DWORD type, void *data, void *context)
{
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN)
    {
        status.dwCurrentState = SERVICE_STOP_PENDING;
        SetServiceStatus(status_handle, &status);
        SetEvent(stop_event);
    }
    return NO_ERROR;
}

/* a service named WexLrpc*: an ncalrpc-like endpoint, the pipe lrpc\<its name>, made by the service's own process and
 * kept listening (one instance at a time), so the bridge test sees whose endpoint it is */
static DWORD WINAPI lrpc_endpoint_thread(void *arg)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    char path[MAX_PATH];

    /* the descriptor rpcrt4 gives an ncalrpc endpoint (B167): a pipe made without one is read-only for other accounts
     * since B165, as on Windows */
    ConvertStringSecurityDescriptorToSecurityDescriptorA("D:(A;;0x12019b;;;WD)(A;;0x12019b;;;AN)(A;;FA;;;SY)",
                                                         SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
    snprintf(path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", svc_name);
    for (;;)
    {
        HANDLE pipe = CreateNamedPipeA(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                       PIPE_UNLIMITED_INSTANCES, 1024, 1024, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE) return 1;
        if (ConnectNamedPipe(pipe, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
    return 0;
}

static void WINAPI service_main(DWORD argc, char **argv)
{
    char file[MAX_PATH];
    HANDLE token, h;
    FILE *out;

    stop_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    status_handle = RegisterServiceCtrlHandlerExA(svc_name, service_handler, NULL);
    status.dwCurrentState = SERVICE_RUNNING;
    status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    SetServiceStatus(status_handle, &status);
    if (!strncmp(svc_name, "WexLrpc", 7)) CloseHandle(CreateThread(NULL, 0, lrpc_endpoint_thread, NULL, 0, NULL));

    /* write to a temporary name first: the test script waits for the final one */
    snprintf(file, sizeof(file), "%s.tmp", svc_out);
    if ((out = fopen(file, "wb")))
    {
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        {
            token_facts(out, token);
            CloseHandle(token);
        }
        snprintf(file, sizeof(file), "%s\\drive_c\\windows\\wex_service_%s.txt", svc_root, svc_name);
        h = CreateFileA(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        fprintf(out, "machine_root_write=%s\n", h == INVALID_HANDLE_VALUE ? "denied" : "allowed");
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            DeleteFileA(file);
        }
        /* B65: the account's own profile root is a hive root, which cannot be deleted (STATUS_CANNOT_DELETE) */
        {
            NTSTATUS (WINAPI *pNtDeleteKey)(HANDLE) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtDeleteKey");
            HKEY profile;
            LONG r = RegOpenCurrentUser(DELETE, &profile);

            if (r) fprintf(out, "profile_root_delete=open-%ld\n", r);
            else
            {
                fprintf(out, "profile_root_delete=%#lx\n", (unsigned long)pNtDeleteKey(profile));
                RegCloseKey(profile);
            }
        }
        fclose(out);
        snprintf(file, sizeof(file), "%s.tmp", svc_out);
        MoveFileExA(file, svc_out, MOVEFILE_REPLACE_EXISTING);
    }
    WaitForSingleObject(stop_event, INFINITE);
    status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(status_handle, &status);
}

/* lrpc-open NAME found|notfound: open the pipe lrpc\NAME as an ncalrpc client does (bridged to session 0 when this
 * session has no such pipe); found: it opens; notfound: ERROR_FILE_NOT_FOUND */
static void lrpc_open(const char *name, const char *expect)
{
    char path[MAX_PATH], what[160];
    HANDLE pipe;
    DWORD err = 0;

    snprintf(path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", name);
    pipe = CreateFileA(path, GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (pipe == INVALID_HANDLE_VALUE) err = GetLastError();
    else CloseHandle(pipe);
    snprintf(what, sizeof(what), "lrpc\\%s is %s (error %lu)", name, expect, err);
    check(!strcmp(expect, "found") ? !err : err == ERROR_FILE_NOT_FOUND, what);
}

static void service_mode(const char *name, const char *out, const char *root)
{
    SERVICE_TABLE_ENTRYA table[] = { { svc_name, service_main }, { NULL, NULL } };

    snprintf(svc_name, sizeof(svc_name), "%s", name);
    snprintf(svc_out, sizeof(svc_out), "%s", out);
    snprintf(svc_root, sizeof(svc_root), "%s", root);
    StartServiceCtrlDispatcherA(table);
}

/* ---- service tokens ------------------------------------------------------------------------------------- */

#ifdef _WIN64
static NTSTATUS create_service_token(ULONG account, HANDLE *token)
{
    static NTSTATUS (WINAPI *set_info)(HANDLE, ULONG, void *, ULONG);
    HANDLE h = (HANDLE)(ULONG_PTR)account;
    NTSTATUS status;

    if (!set_info) set_info = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");
    status = set_info(GetCurrentProcess(), 1003 /* ProcessWineCreateServiceToken */, &h, sizeof(h));
    if (!status) *token = h;
    return status;
}
#endif

static void service_tokens(void)
{
#ifndef _WIN64
    /* ProcessWineCreateServiceToken is not passed through WoW64: only the native services.exe uses it */
    printf("ok service tokens are made by the native services.exe only (32-bit probe skips)\n");
    return;
#else
    static const char *names[] = { "system", "localservice", "networkservice" };
    HANDLE token;
    ULONG i;
    char what[64];

    for (i = 0; i < 3; i++)
    {
        NTSTATUS status = create_service_token(i, &token);

        snprintf(what, sizeof(what), "create the %s token (0x%lx)", names[i], (unsigned long)status);
        check(!status, what);
        if (status) continue;
        printf("--- %s\n", names[i]);
        token_facts(stdout, token);
        CloseHandle(token);
    }
    check(create_service_token(3, &token) == 0xC000000D /* STATUS_INVALID_PARAMETER */, "account 3 is refused");
#endif
}

/* B201: a child of the system role with a restricted copy of its token, SYSTEM disabled (a sandboxed child), is no
 * system role: the service token request is refused (on Windows its user matches deny ACEs only) */
static void svctoken_denied(void)
{
#ifndef _WIN64
    printf("ok service tokens are made by the native services.exe only (32-bit probe skips)\n");
#else
    char what[120];
    HANDLE token;
    NTSTATUS status = create_service_token(0, &token);

    snprintf(what, sizeof(what), "a restricted SYSTEM child's service token request is refused (0x%lx)",
             (unsigned long)status);
    check(status != 0, what);
    if (!status) CloseHandle(token);
#endif
}

static void restricted_child(void)
{
    char image[MAX_PATH], cmdline[MAX_PATH + 32], what[160];
    HANDLE process_token, restricted;
    SID_AND_ATTRIBUTES disable;
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    BYTE user_buf[256];
    DWORD len, code = 1;

    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token);
    GetTokenInformation(process_token, TokenUser, user_buf, sizeof(user_buf), &len);
    disable.Sid = ((TOKEN_USER *)user_buf)->User.Sid;
    disable.Attributes = 0;
    if (!CreateRestrictedToken(process_token, 0, 1, &disable, 0, NULL, 0, NULL, &restricted))
    {
        snprintf(what, sizeof(what), "CreateRestrictedToken (error %lu)", GetLastError());
        check(0, what);
        return;
    }
    GetModuleFileNameA(NULL, image, sizeof(image));
    snprintf(cmdline, sizeof(cmdline), "\"%s\" svctoken-denied", image);
    if (!CreateProcessAsUserA(restricted, image, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        snprintf(what, sizeof(what), "CreateProcessAsUser with the restricted token (error %lu)", GetLastError());
        check(0, what);
        return;
    }
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &code);
    snprintf(what, sizeof(what), "the restricted child was refused as system role (its exit %lu)", code);
    check(code == 0, what);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(restricted);
    CloseHandle(process_token);
}

/* ---- processes ------------------------------------------------------------------------------------------ */

/* every process with this image name (the probe's own process excluded) */
static int find_pids(const char *image, DWORD *pids, int max)
{
    PROCESSENTRY32 pe = { sizeof(pe) };
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int count = 0;

    if (snap == INVALID_HANDLE_VALUE) return 0;
    if (Process32First(snap, &pe))
        do
            if (!lstrcmpiA(pe.szExeFile, image) && pe.th32ProcessID != GetCurrentProcessId() && count < max)
                pids[count++] = pe.th32ProcessID;
        while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return count;
}

static DWORD find_tid(DWORD pid)
{
    THREADENTRY32 te = { sizeof(te) };
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    DWORD tid = 0;

    if (snap == INVALID_HANDLE_VALUE) return 0;
    if (Thread32First(snap, &te))
        do
            if (te.th32OwnerProcessID == pid) { tid = te.th32ThreadID; break; }
        while (Thread32Next(snap, &te));
    CloseHandle(snap);
    return tid;
}

static void proc_denied_pid(const char *image, DWORD pid)
{
    static const struct { DWORD access; const char *name; } rights[] =
    {
        { PROCESS_VM_WRITE, "PROCESS_VM_WRITE" }, { PROCESS_CREATE_THREAD, "PROCESS_CREATE_THREAD" },
        { PROCESS_DUP_HANDLE, "PROCESS_DUP_HANDLE" }, { PROCESS_SET_INFORMATION, "PROCESS_SET_INFORMATION" },
        { PROCESS_VM_OPERATION, "PROCESS_VM_OPERATION" }, { PROCESS_VM_READ, "PROCESS_VM_READ" },
        { PROCESS_TERMINATE, "PROCESS_TERMINATE" }, { PROCESS_SUSPEND_RESUME, "PROCESS_SUSPEND_RESUME" },
        { PROCESS_CREATE_PROCESS, "PROCESS_CREATE_PROCESS" }, { PROCESS_QUERY_INFORMATION, "PROCESS_QUERY_INFORMATION" },
        { PROCESS_VM_WRITE | PROCESS_CREATE_THREAD | PROCESS_DUP_HANDLE, "write, thread, dup (together)" },
        { PROCESS_ALL_ACCESS, "PROCESS_ALL_ACCESS" },
    };
    static const struct { DWORD access; const char *name; } thread_rights[] =
    {
        { THREAD_SET_CONTEXT, "THREAD_SET_CONTEXT" }, { THREAD_GET_CONTEXT, "THREAD_GET_CONTEXT" },
        { THREAD_SUSPEND_RESUME, "THREAD_SUSPEND_RESUME" }, { THREAD_SET_INFORMATION, "THREAD_SET_INFORMATION" },
        { THREAD_TERMINATE, "THREAD_TERMINATE" }, { THREAD_ALL_ACCESS, "THREAD_ALL_ACCESS" },
    };
    static const struct { DWORD access; const char *name; } token_rights[] =
    {
        { TOKEN_DUPLICATE, "TOKEN_DUPLICATE" }, { TOKEN_IMPERSONATE, "TOKEN_IMPERSONATE" },
        { TOKEN_ASSIGN_PRIMARY, "TOKEN_ASSIGN_PRIMARY" }, { TOKEN_ADJUST_PRIVILEGES, "TOKEN_ADJUST_PRIVILEGES" },
        { TOKEN_QUERY | TOKEN_DUPLICATE, "TOKEN_QUERY | TOKEN_DUPLICATE" }, { GENERIC_READ, "GENERIC_READ" },
        { MAXIMUM_ALLOWED, "MAXIMUM_ALLOWED" }, { TOKEN_ALL_ACCESS, "TOKEN_ALL_ACCESS" },
    };
    NTSTATUS (WINAPI *get_next)(HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE *);
    DWORD tid, err;
    HANDLE h, next, last;
    char what[128];
    unsigned int i;
    int found;

    for (i = 0; i < sizeof(rights) / sizeof(rights[0]); i++)
    {
        SetLastError(0);
        h = OpenProcess(rights[i].access, FALSE, pid);
        err = GetLastError();
        snprintf(what, sizeof(what), "OpenProcess(%s) of %s %lu is denied (handle %p, error %lu)", rights[i].name, image, pid, h, err);
        check(!h && err == ERROR_ACCESS_DENIED, what);
        if (h) CloseHandle(h);
    }
    /* what a task manager needs is still granted */
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    snprintf(what, sizeof(what), "OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) of %s %lu works (error %lu)", image, pid, GetLastError());
    check(h != NULL, what);
    /* the limited query opens a token for reading only: never a right that copies, uses or changes a SYSTEM token */
    for (i = 0; h && i < sizeof(token_rights) / sizeof(token_rights[0]); i++)
    {
        HANDLE token = NULL;

        SetLastError(0);
        if (OpenProcessToken(h, token_rights[i].access, &token)) err = 0;
        else err = GetLastError();
        snprintf(what, sizeof(what), "OpenProcessToken(%s) of %s %lu with the limited query is denied (error %lu)",
                 token_rights[i].name, image, pid, err);
        check(err == ERROR_ACCESS_DENIED, what);
        if (token) CloseHandle(token);
    }
    if (h) CloseHandle(h);
    tid = find_tid(pid);
    if (tid)
    {
        h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, tid);
        snprintf(what, sizeof(what), "OpenThread(THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) of %s %lu works (error %lu)", image, pid, GetLastError());
        check(h != NULL, what);
        if (h) CloseHandle(h);
    }
    snprintf(what, sizeof(what), "%s %lu has a thread in the thread list (tid %lu)", image, pid, tid);
    check(tid != 0, what);
    for (i = 0; tid && i < sizeof(thread_rights) / sizeof(thread_rights[0]); i++)
    {
        SetLastError(0);
        h = OpenThread(thread_rights[i].access, FALSE, tid);
        err = GetLastError();
        snprintf(what, sizeof(what), "OpenThread(%s) of %s %lu is denied (handle %p, error %lu)", thread_rights[i].name, image, pid, h, err);
        check(!h && err == ERROR_ACCESS_DENIED, what);
        if (h) CloseHandle(h);
    }
    /* QueueUserAPC, CreateRemoteThread, WriteProcessMemory and DuplicateHandle all need one of the handles above */

    /* the other ways to get a handle: enumerate the processes with the rights that matter */
    get_next = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtGetNextProcess");
    found = 0;
    last = NULL;
    while (get_next && !get_next(last, PROCESS_VM_WRITE | PROCESS_CREATE_THREAD | PROCESS_DUP_HANDLE, 0, 0, &next))
    {
        if (last) CloseHandle(last);
        last = next;
        if (GetProcessId(next) == pid) found = 1;
    }
    if (last) CloseHandle(last);
    check(get_next && !found, "NtGetNextProcess does not hand out a handle with write, thread and dup rights");

    /* attach to its console */
    FreeConsole();
    SetLastError(0);
    check(!AttachConsole(pid), "AttachConsole to the process fails");
}

static void proc_denied(const char *image)
{
    DWORD pids[16];
    int i, n = find_pids(image, pids, 16);
    char what[128];

    snprintf(what, sizeof(what), "%s is in the process list (%d found)", image, n);
    check(n > 0, what);
    for (i = 0; i < n; i++) proc_denied_pid(image, pids[i]);
}

static void proc_open_pid(const char *image, DWORD pid)
{
    DWORD tid;
    HANDLE h;
    char what[128];

    h = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    snprintf(what, sizeof(what), "OpenProcess(PROCESS_ALL_ACCESS) of %s %lu works", image, pid);
    check(h != NULL, what);
    if (h)
    {
        void *mem = VirtualAllocEx(h, NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

        check(mem != NULL, "VirtualAllocEx in it works");
        if (mem) VirtualFreeEx(h, mem, 0, MEM_RELEASE);
        CloseHandle(h);
    }
    if ((tid = find_tid(pid)))
    {
        h = OpenThread(THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
        check(h != NULL, "OpenThread(THREAD_SET_CONTEXT) works");
        if (h) CloseHandle(h);
    }
}

static void proc_open(const char *image)
{
    DWORD pids[16];
    int i, n = find_pids(image, pids, 16);
    char what[128];

    snprintf(what, sizeof(what), "%s is in the process list (%d found)", image, n);
    check(n > 0, what);
    for (i = 0; i < n; i++) proc_open_pid(image, pids[i]);
}

/* print the token facts of every process with this image name, one "--- pid" block each */
static void proc_token(const char *image)
{
    DWORD pids[16];
    int i, n = find_pids(image, pids, 16);
    char what[128];

    snprintf(what, sizeof(what), "%s is in the process list (%d found)", image, n);
    check(n > 0, what);
    for (i = 0; i < n; i++)
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pids[i]), token;

        snprintf(what, sizeof(what), "open %s %lu", image, pids[i]);
        check(process != NULL, what);
        if (!process) continue;
        printf("--- %s %lu\n", image, pids[i]);
        if (OpenProcessToken(process, TOKEN_QUERY, &token))
        {
            token_facts(stdout, token);
            CloseHandle(token);
        }
        else check(0, "open its token");
        CloseHandle(process);
    }
}

static void admin_open(const char *image)
{
    NTSTATUS (WINAPI *set_info)(HANDLE, ULONG, void *, ULONG) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");
    TOKEN_PRIVILEGES tp;
    HANDLE token;
    NTSTATUS status = set_info(GetCurrentProcess(), 1002 /* ProcessWineGrantAdminToken */, NULL, 0);

    check(!status, "the system role process turns its token into an administrator token");
    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &token), "open the new token");
    token_facts(stdout, token);
    {
        DWORD pids[16];
        int i, n = find_pids(image, pids, 16);
        HANDLE h;

        for (i = 0; i < n; i++)
        {
            SetLastError(0);
            h = OpenProcess(PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, pids[i]);
            check(!h && GetLastError() == ERROR_ACCESS_DENIED, "an administrator token without SeDebugPrivilege is denied PROCESS_VM_WRITE");
            if (h) CloseHandle(h);
            h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | READ_CONTROL, FALSE, pids[i]);
            check(h != NULL, "an administrator token without SeDebugPrivilege can query it");
            if (h) CloseHandle(h);
        }
    }
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    LookupPrivilegeValueA(NULL, "SeDebugPrivilege", &tp.Privileges[0].Luid);
    check(AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL) && GetLastError() == 0, "SeDebugPrivilege is enabled");
    CloseHandle(token);
    proc_open(image);
}

/* ---- SCM and tokens -------------------------------------------------------------------------------------- */

static void scm_denied(const char *service)
{
    SC_HANDLE scm, svc;
    DWORD err;
    char what[128];

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
    check(scm != NULL, "OpenSCManager(connect, enumerate) works");
    if (scm) CloseServiceHandle(scm);

    SetLastError(0);
    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    err = GetLastError();
    snprintf(what, sizeof(what), "OpenSCManager(SC_MANAGER_CREATE_SERVICE) is denied (error %lu)", err);
    check(!scm && err == ERROR_ACCESS_DENIED, what);
    if (scm) CloseServiceHandle(scm);

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return;
    SetLastError(0);
    svc = CreateServiceA(scm, "WexProbeNew", NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                         SERVICE_ERROR_NORMAL, "C:\\windows\\system32\\cmd.exe", NULL, NULL, NULL, NULL, NULL);
    err = GetLastError();
    snprintf(what, sizeof(what), "CreateService is denied (error %lu)", err);
    check(!svc && err == ERROR_ACCESS_DENIED, what);
    if (svc) CloseServiceHandle(svc);

    {
        static const struct { DWORD access; const char *name; } rights[] =
        {
            { SERVICE_CHANGE_CONFIG, "SERVICE_CHANGE_CONFIG" }, { SERVICE_START, "SERVICE_START" },
            { SERVICE_STOP, "SERVICE_STOP" }, { WRITE_DAC, "WRITE_DAC" }, { WRITE_OWNER, "WRITE_OWNER" },
            { DELETE, "DELETE" },
        };
        unsigned int i;

        for (i = 0; i < sizeof(rights) / sizeof(rights[0]); i++)
        {
            SetLastError(0);
            svc = OpenServiceA(scm, service, rights[i].access);
            err = GetLastError();
            snprintf(what, sizeof(what), "OpenService(%s) of %s is denied (error %lu)", rights[i].name, service, err);
            check(!svc && err == ERROR_ACCESS_DENIED, what);
            if (svc) CloseServiceHandle(svc);
        }
    }
    svc = OpenServiceA(scm, service, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG | READ_CONTROL);
    snprintf(what, sizeof(what), "OpenService(query) of %s works (error %lu)", service, GetLastError());
    check(svc != NULL, what);
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
}

/* start a service and expect an error code (0 for success) */
static void start_service(const char *name, DWORD expect)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    DWORD err = 0;
    char what[128];

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, SERVICE_START | SERVICE_QUERY_STATUS);
    check(svc != NULL, "OpenService(SERVICE_START) works");
    if (svc)
    {
        if (!StartServiceA(svc, 0, NULL)) err = GetLastError();
        snprintf(what, sizeof(what), "StartService(%s) gives error %lu, expected %lu", name, err, expect);
        check(err == expect, what);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

/* OpenService(SERVICE_START) is allowed or denied by the descriptor of the service */
static void svc_start(const char *name, const char *expect)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    int want_allowed = !strcmp(expect, "allowed");
    DWORD err;
    char what[160];

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    SetLastError(0);
    svc = OpenServiceA(scm, name, SERVICE_START);
    err = GetLastError();
    snprintf(what, sizeof(what), "OpenService(SERVICE_START) of %s is %s (error %lu)", name, expect, err);
    check(want_allowed ? svc != NULL : (!svc && err == ERROR_ACCESS_DENIED), what);
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
}

static int service_dacl(SC_HANDLE svc, char **sddl)
{
    BYTE buf[1024];
    DWORD needed;

    return QueryServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)buf, sizeof(buf), &needed) &&
           ConvertSecurityDescriptorToStringSecurityDescriptorA((PSECURITY_DESCRIPTOR)buf, SDDL_REVISION_1,
                                                                DACL_SECURITY_INFORMATION, sddl, NULL);
}

/* read the descriptor of a service, give Authenticated Users SERVICE_START, read it back */
static void svc_sd_set(const char *name)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    PSECURITY_DESCRIPTOR sd;
    char *before, *after;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, WRITE_DAC | READ_CONTROL);
    check(svc != NULL, "OpenService(WRITE_DAC | READ_CONTROL) works for the system role");
    if (svc)
    {
        check(service_dacl(svc, &before), "QueryServiceObjectSecurity returns the DACL");
        printf("before=%s\n", before);
        check(strstr(before, ";;;AU)") != NULL, "the default descriptor has an entry for Authenticated Users");
        check(strstr(before, "(A;;RP;;;AU)") == NULL, "Authenticated Users cannot start the service by default");
        check(ConvertStringSecurityDescriptorToSecurityDescriptorA("D:(A;;0x2018d;;;AU)(A;;0x10;;;AU)(A;;0x201fd;;;SY)(A;;0xf01ff;;;BA)",
                                                                   SDDL_REVISION_1, &sd, NULL), "build the new DACL");
        check(SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd), "SetServiceObjectSecurity(DACL) works for the system role");
        LocalFree(sd);
        check(service_dacl(svc, &after), "QueryServiceObjectSecurity returns the DACL again");
        printf("after=%s\n", after);
        check(strstr(after, "(A;;RP;;;AU)") != NULL, "the new DACL is what the service has now");
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

/* svc-sd-set NAME denied: the caller may not change the service's descriptor. Windows refuses the
 * OpenService(WRITE_DAC); a WineExplorer session opens its own instance unchecked and session 0 refuses the
 * SetServiceObjectSecurity it forwards (F1). Either refusal must be access denied, and the DACL must stay as it was. */
static void svc_sd_denied(const char *name)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    PSECURITY_DESCRIPTOR sd;
    char *before = NULL, *after = NULL, what[160];
    DWORD err;
    BOOL set;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    SetLastError(0);
    svc = OpenServiceA(scm, name, WRITE_DAC | READ_CONTROL);
    err = GetLastError();
    if (!svc)
    {
        snprintf(what, sizeof(what), "OpenService(WRITE_DAC) of %s is denied (error %lu)", name, err);
        check(err == ERROR_ACCESS_DENIED, what);
        CloseServiceHandle(scm);
        return;
    }
    check(service_dacl(svc, &before), "QueryServiceObjectSecurity returns the DACL");
    check(ConvertStringSecurityDescriptorToSecurityDescriptorA("D:(A;;0x2018d;;;AU)(A;;0x10;;;AU)(A;;0x201fd;;;SY)(A;;0xf01ff;;;BA)",
                                                               SDDL_REVISION_1, &sd, NULL), "build the new DACL");
    SetLastError(0);
    set = SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd);
    err = GetLastError();
    LocalFree(sd);
    snprintf(what, sizeof(what), "SetServiceObjectSecurity(DACL) of %s is denied (error %lu)", name, err);
    check(!set && err == ERROR_ACCESS_DENIED, what);
    check(service_dacl(svc, &after), "QueryServiceObjectSecurity returns the DACL again");
    check(before && after && !strcmp(before, after), "the DACL did not change");
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
}

/* F1, one descriptor (the reviewer's rule 3):
 *   svc-dacl-get NAME           print the service's DACL as "dacl=SDDL" (QueryServiceObjectSecurity)
 *   svc-dacl-set NAME SDDL      set the service's DACL to SDDL (SetServiceObjectSecurity) and print it read back
 *   svc-stop NAME allowed|denied  OpenService(SERVICE_STOP) and ControlService(STOP): allowed gets the handle (the stop
 *                               itself may fail, the service need not run), denied fails the open with access denied */
static void svc_dacl_get(const char *name)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    char *sddl;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, READ_CONTROL);
    check(svc != NULL, "OpenService(READ_CONTROL) works");
    if (svc)
    {
        if (service_dacl(svc, &sddl)) printf("dacl=%s\n", sddl);
        else check(0, "QueryServiceObjectSecurity returns the DACL");
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static void svc_dacl_set(const char *name, const char *sddl)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    PSECURITY_DESCRIPTOR sd;
    char *after;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, WRITE_DAC | READ_CONTROL);
    check(svc != NULL, "OpenService(WRITE_DAC | READ_CONTROL) works");
    if (svc)
    {
        BOOL built = ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sd, NULL);

        check(built, "build the DACL");
        if (built)
        {
            check(SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd), "SetServiceObjectSecurity(DACL) works");
            LocalFree(sd);
        }
        if (service_dacl(svc, &after)) printf("dacl=%s\n", after);
        else check(0, "QueryServiceObjectSecurity returns the DACL");
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static void svc_stop(const char *name, const char *expect)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    int want_allowed = !strcmp(expect, "allowed");
    SERVICE_STATUS status;
    DWORD err;
    char what[160];

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    SetLastError(0);
    svc = OpenServiceA(scm, name, SERVICE_STOP);
    err = GetLastError();
    snprintf(what, sizeof(what), "OpenService(SERVICE_STOP) of %s is %s (error %lu)", name, expect, err);
    check(want_allowed ? svc != NULL : (!svc && err == ERROR_ACCESS_DENIED), what);
    if (svc)
    {
        err = ControlService(svc, SERVICE_CONTROL_STOP, &status) ? 0 : GetLastError();
        printf("control_stop=%lu\n", err);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

/* B119 (1), the Recovery page's rule without the UI: a restart failure action needs SERVICE_START on the handle (Wine's
 * test_failure_actions), "Take No Action" does not.
 *   svc-fa-grant NAME   (system role) Authenticated Users get read, query and SERVICE_CHANGE_CONFIG, not SERVICE_START
 *   svc-fa-run NAME     (a standard user) the grant above: no action saves, a restart gives ERROR_ACCESS_DENIED, nothing changed
 *   svc-fa-run NAME full  (system role) CHANGE_CONFIG | START: a restart action saves
 * The DACL gives SY 0x201fd, which has no SERVICE_CHANGE_CONFIG: the system role's "full" run and its WRITE_DAC open succeed
 * on purpose through the Administrators entry (0xf01ff) that the system role's token holds. The "denied" expectation of
 * svc-fa-run relies on the caller's token being the filtered, non-elevated one (a standard user, or the administrator's
 * limited token, where BA is deny-only): an elevated administrator would legitimately save the restart. */
static void svc_fa_grant(const char *name)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    PSECURITY_DESCRIPTOR sd;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, WRITE_DAC | READ_CONTROL);
    check(svc != NULL, "OpenService(WRITE_DAC | READ_CONTROL) works for the system role");
    if (svc)
    {
        check(ConvertStringSecurityDescriptorToSecurityDescriptorA("D:(A;;0x2018f;;;AU)(A;;0x201fd;;;SY)(A;;0xf01ff;;;BA)",
                                                                   SDDL_REVISION_1, &sd, NULL), "build the DACL");
        check(SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd), "SetServiceObjectSecurity(DACL) works for the system role");
        LocalFree(sd);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static void svc_fa_run(const char *name, int full)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SC_ACTION none = { SC_ACTION_NONE, 0 }, restart = { SC_ACTION_RESTART, 60000 };
    SERVICE_FAILURE_ACTIONSW set_none = { 86400, NULL, NULL, 1, &none }, set_restart = { 86400, NULL, NULL, 1, &restart };
    BYTE buf[1024];
    SERVICE_FAILURE_ACTIONSW *fa = (SERVICE_FAILURE_ACTIONSW *)buf;
    DWORD needed, err;

    check(scm != NULL, "OpenSCManager works");
    if (!scm) return;
    svc = OpenServiceA(scm, name, SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | (full ? SERVICE_START : 0));
    check(svc != NULL, full ? "OpenService(QUERY_CONFIG | CHANGE_CONFIG | START) works" : "OpenService(QUERY_CONFIG | CHANGE_CONFIG) works");
    if (svc)
    {
        err = ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &set_none) ? 0 : GetLastError();
        check(err == 0, "Take No Action saves without SERVICE_START");
        err = ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &set_restart) ? 0 : GetLastError();
        printf("restart action: error %lu\n", err);
        if (full) check(err == 0, "Restart the Service saves with SERVICE_START");
        else check(err == ERROR_ACCESS_DENIED, "Restart the Service is access denied without SERVICE_START");
        memset(buf, 0, sizeof(buf));
        if (QueryServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, buf, sizeof(buf), &needed) && fa->cActions == 1)
            check(fa->lpsaActions[0].Type == (full ? SC_ACTION_RESTART : SC_ACTION_NONE),
                  full ? "the stored action is the restart" : "the refused restart changed nothing: the action is still none");
        else check(0, "the failure actions can be read back");
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static void scm_allowed(void)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);

    check(scm != NULL, "OpenSCManager(connect, enumerate) works");
    if (scm) CloseServiceHandle(scm);
}

/* ---- the Services snap-in survey: what a caller gets from the service manager, row by row ---------------------- */

static void row(const char *name, const char *op, DWORD err, const char *fmt, ...)
{
    char detail[256] = "";
    va_list ap;

    if (fmt)
    {
        va_start(ap, fmt);
        vsnprintf(detail, sizeof(detail), fmt, ap);
        va_end(ap);
    }
    printf("row|%s|%s|%lu|%s\n", name, op, err, detail);
}

static SC_HANDLE open_row(SC_HANDLE scm, const char *name, const char *op, DWORD access)
{
    SC_HANDLE svc = OpenServiceA(scm, name, access);

    row(name, op, svc ? 0 : GetLastError(), "access=0x%lx", access);
    return svc;
}

static void svc_state(SC_HANDLE svc, const char *name, const char *op)
{
    SERVICE_STATUS_PROCESS st;
    DWORD needed;

    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (BYTE *)&st, sizeof(st), &needed))
        row(name, op, 0, "state=%lu pid=%s controls=0x%lx exit=%lu", st.dwCurrentState, st.dwProcessId ? "yes" : "no",
            st.dwControlsAccepted, st.dwWin32ExitCode);
    else row(name, op, GetLastError(), NULL);
}

static DWORD wait_state(SC_HANDLE svc, DWORD want)
{
    SERVICE_STATUS_PROCESS st;
    DWORD needed, i;

    for (i = 0; i < 40; i++)
    {
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (BYTE *)&st, sizeof(st), &needed) && st.dwCurrentState == want)
            return want;
        Sleep(250);
    }
    return 0;
}

static void svc_table_one(SC_HANDLE scm, const char *name)
{
    BYTE buf[4096];
    DWORD needed, err;
    QUERY_SERVICE_CONFIGW *cfg = (QUERY_SERVICE_CONFIGW *)buf;
    SERVICE_DESCRIPTIONW *desc = (SERVICE_DESCRIPTIONW *)buf;
    SERVICE_FAILURE_ACTIONSW *fa = (SERVICE_FAILURE_ACTIONSW *)buf;
    SC_HANDLE svc;
    DWORD start_before = 0;
    SC_ACTION action = { SC_ACTION_RESTART, 1000 };
    SERVICE_FAILURE_ACTIONSW set_fa = { 86400, NULL, NULL, 1, &action };
    SERVICE_DESCRIPTIONW set_desc = { (WCHAR *)L"Wine services probe" };
    SERVICE_STATUS status;

    /* the access rights the snap-in asks for, one open each */
    svc = open_row(scm, name, "open_query", SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_INTERROGATE);
    if (svc)
    {
        if (QueryServiceConfigW(svc, cfg, sizeof(buf), &needed))
        {
            start_before = cfg->dwStartType;
            row(name, "query_config", 0, "type=0x%lx start=%lu account=%ls", cfg->dwServiceType, cfg->dwStartType,
                cfg->lpServiceStartName ? cfg->lpServiceStartName : L"(null)");
        }
        else row(name, "query_config", GetLastError(), NULL);
        memset(buf, 0, sizeof(buf));
        if (QueryServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, buf, sizeof(buf), &needed))
            row(name, "query_description", 0, "text=%ls", desc->lpDescription ? desc->lpDescription : L"(none)");
        else row(name, "query_description", GetLastError(), NULL);
        memset(buf, 0, sizeof(buf));
        if (QueryServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, buf, sizeof(buf), &needed))
            row(name, "query_failure_actions", 0, "actions=%lu reset=%lu", fa->cActions, fa->dwResetPeriod);
        else row(name, "query_failure_actions", GetLastError(), NULL);
        svc_state(svc, name, "query_status");
        CloseServiceHandle(svc);
    }
    svc = open_row(scm, name, "open_change", SERVICE_CHANGE_CONFIG | SERVICE_QUERY_CONFIG);
    if (svc)
    {
        err = ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_DISABLED, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                                   NULL, NULL, NULL) ? 0 : GetLastError();
        row(name, "change_start_type", err, "to=disabled");
        if (QueryServiceConfigW(svc, cfg, sizeof(buf), &needed))
            row(name, "query_after_change", 0, "start=%lu", cfg->dwStartType);
        err = ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, start_before ? start_before : SERVICE_DEMAND_START,
                                   SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL) ? 0 : GetLastError();
        row(name, "restore_start_type", err, "to=%lu", start_before);
        err = ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &set_desc) ? 0 : GetLastError();
        row(name, "change_description", err, NULL);
        memset(buf, 0, sizeof(buf));
        if (QueryServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, buf, sizeof(buf), &needed))
            row(name, "query_description_after", 0, "text=%ls", desc->lpDescription ? desc->lpDescription : L"(none)");
        err = ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &set_fa) ? 0 : GetLastError();
        row(name, "change_failure_actions", err, NULL);
        memset(buf, 0, sizeof(buf));
        if (QueryServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, buf, sizeof(buf), &needed))
            row(name, "query_failure_actions_after", 0, "actions=%lu reset=%lu", fa->cActions, fa->dwResetPeriod);
        else row(name, "query_failure_actions_after", GetLastError(), NULL);
        CloseServiceHandle(svc);
    }
    svc = open_row(scm, name, "open_start", SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc)
    {
        err = StartServiceA(svc, 0, NULL) ? 0 : GetLastError();
        row(name, "start", err, NULL);
        row(name, "wait_running", 0, "reached=%lu", wait_state(svc, SERVICE_RUNNING));
        svc_state(svc, name, "query_status_running");
        CloseServiceHandle(svc);
    }
    svc = open_row(scm, name, "open_stop", SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_PAUSE_CONTINUE | SERVICE_INTERROGATE);
    if (svc)
    {
        err = ControlService(svc, SERVICE_CONTROL_INTERROGATE, &status) ? 0 : GetLastError();
        row(name, "control_interrogate", err, "state=%lu", status.dwCurrentState);
        err = ControlService(svc, SERVICE_CONTROL_STOP, &status) ? 0 : GetLastError();
        row(name, "control_stop", err, "state=%lu", status.dwCurrentState);
        row(name, "wait_stopped", 0, "reached=%lu", wait_state(svc, SERVICE_STOPPED));
        svc_state(svc, name, "query_status_stopped");
        CloseServiceHandle(svc);
    }
    svc = open_row(scm, name, "open_all", SERVICE_ALL_ACCESS);
    if (svc) CloseServiceHandle(svc);
    svc = open_row(scm, name, "open_delete", DELETE);
    if (svc) CloseServiceHandle(svc);
}

static void svc_table(const char *name, int create)
{
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT | (create ? SC_MANAGER_CREATE_SERVICE : 0)), mine = NULL;
    char image[MAX_PATH + 64];

    row(name, "open_scm", scm ? 0 : GetLastError(), NULL);
    if (!scm) return;
    if (create)
    {
        GetModuleFileNameA(NULL, image, MAX_PATH);
        strcat(image, " svc WexSvcMine Z:\\tmp\\wexsvc\\mine.txt Z:\\var\\lib\\wexsys-c2\\machine");
        mine = CreateServiceA(scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_NORMAL, image, NULL, NULL, NULL, NULL, NULL);
        row(name, "create_service", mine ? 0 : GetLastError(), NULL);
        if (!mine) { CloseServiceHandle(scm); return; }
        CloseServiceHandle(mine);
    }
    svc_table_one(scm, name);
    if (create)
    {
        SC_HANDLE svc = OpenServiceA(scm, name, DELETE);
        row(name, "delete_service", svc ? (DeleteService(svc) ? 0 : GetLastError()) : GetLastError(), NULL);
        if (svc) CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

/* ---- a Low integrity program and the token of a normal one ---------------------------------------------- */

static DWORD token_integrity(HANDLE token)
{
    BYTE buf[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    DWORD len;
    SID *sid;

    if (!GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len)) return 0;
    sid = ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid;
    return sid->SubAuthority[sid->SubAuthorityCount - 1];
}

/* in the Low integrity child: as on Windows, the limited query opens the parent's token for reading (what a client
 * needs to check a pipe's server), but not for copying or using it */
static void low_child(DWORD parent)
{
    static const struct { DWORD access; const char *name; } denied[] =
    {
        { TOKEN_DUPLICATE, "TOKEN_DUPLICATE" }, { TOKEN_IMPERSONATE, "TOKEN_IMPERSONATE" },
        { TOKEN_ASSIGN_PRIMARY, "TOKEN_ASSIGN_PRIMARY" }, { TOKEN_QUERY | TOKEN_DUPLICATE, "TOKEN_QUERY | TOKEN_DUPLICATE" },
        { MAXIMUM_ALLOWED, "MAXIMUM_ALLOWED" },
    };
    HANDLE own, process, token;
    char what[160];
    DWORD err, value, len;
    unsigned int i;

    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own) && token_integrity(own) == SECURITY_MANDATORY_LOW_RID,
          "the child runs at Low integrity");
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
    check(process != NULL, "a Low integrity program opens a normal one with PROCESS_QUERY_LIMITED_INFORMATION");
    if (!process) return;
    if (OpenProcessToken(process, TOKEN_QUERY, &token))
    {
        check(token_integrity(token) == SECURITY_MANDATORY_MEDIUM_RID, "it reads the normal program's token: Medium integrity");
        BOOL wow64 = FALSE, restricted_ok;

        IsWow64Process(GetCurrentProcess(), &wow64);
        /* Windows refuses TokenIsRestricted to a 32-bit process under WoW64 (BNPAD-2) */
        if (wow64)
            restricted_ok = !GetTokenInformation(token, TokenIsRestricted, &value, sizeof(value), &len) &&
                            GetLastError() == ERROR_INVALID_PARAMETER;
        else
            restricted_ok = GetTokenInformation(token, TokenIsRestricted, &value, sizeof(value), &len) && !value;
        check(GetTokenInformation(token, TokenIsAppContainer, &value, sizeof(value), &len) && !value && restricted_ok,
              "it reads whether that token is an AppContainer or restricted one (WoW64: TokenIsRestricted refused)");
        CloseHandle(token);
    }
    else check(0, "OpenProcessToken(TOKEN_QUERY) of the normal program from Low integrity works");
    for (i = 0; i < sizeof(denied) / sizeof(denied[0]); i++)
    {
        token = NULL;
        SetLastError(0);
        if (OpenProcessToken(process, denied[i].access, &token)) err = 0;
        else err = GetLastError();
        snprintf(what, sizeof(what), "OpenProcessToken(%s) of the normal program from Low integrity is denied (error %lu)",
                 denied[i].name, err);
        check(err == ERROR_ACCESS_DENIED, what);
        if (token) CloseHandle(token);
    }

    /* B99: a TOKEN_QUERY handle upgraded with DuplicateHandle (Windows grants that, and these rights directly) is no
     * way up: impersonating the copy gives an identification token (route 2), and neither a new process nor this
     * process may get it as primary token (route 3: Windows refuses with ERROR_PRIVILEGE_NOT_HELD) */
    if (OpenProcessToken(process, TOKEN_QUERY, &own))
    {
        NTSTATUS (WINAPI *set_info)(HANDLE, ULONG, void *, ULONG) =
            (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");
        HANDLE up = NULL, copy, thread_token;
        SECURITY_IMPERSONATION_LEVEL level = -1;

        if (DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &up,
                            TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY, FALSE, 0))
        {
            if (DuplicateTokenEx(up, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation, TokenImpersonation, &copy))
            {
                check(SetThreadToken(NULL, copy), "SetThreadToken with a copy of the normal program's token works");
                if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &thread_token))
                {
                    GetTokenInformation(thread_token, TokenImpersonationLevel, &level, sizeof(level), &len);
                    CloseHandle(thread_token);
                }
                snprintf(what, sizeof(what), "but its thread gets an identification token only (level %d)", (int)level);
                check(level == SecurityIdentification, what);
                RevertToSelf();
                CloseHandle(copy);
            }
            else check(0, "DuplicateTokenEx(SecurityImpersonation) of the upgraded handle works");
            if (DuplicateTokenEx(up, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT |
                                 TOKEN_ADJUST_SESSIONID, NULL, SecurityImpersonation, TokenPrimary, &copy))
            {
                STARTUPINFOA si = { sizeof(si) };
                PROCESS_INFORMATION pi;
                char cmd[] = "cmd.exe /c exit 0";
                struct { HANDLE token, thread; } pat = { copy, NULL };  /* PROCESS_ACCESS_TOKEN (not in MinGW's headers) */
                NTSTATUS status;

                SetLastError(0);
                if (CreateProcessAsUserA(copy, NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
                {
                    TerminateProcess(pi.hProcess, 0);
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                    err = 0;
                }
                else err = GetLastError();
                snprintf(what, sizeof(what), "CreateProcessAsUser with a primary copy of the normal program's token is "
                         "refused with ERROR_PRIVILEGE_NOT_HELD (error %lu)", err);
                check(err == ERROR_PRIVILEGE_NOT_HELD, what);
                status = set_info ? set_info(GetCurrentProcess(), 9 /* ProcessAccessToken */, &pat, sizeof(pat)) : 1;
                snprintf(what, sizeof(what), "NtSetInformationProcess(ProcessAccessToken) with it is refused with "
                         "STATUS_PRIVILEGE_NOT_HELD (0x%lx)", (unsigned long)status);
                check(status == 0xC0000061, what);
                CloseHandle(copy);
            }
            else check(0, "DuplicateTokenEx(TokenPrimary) of the upgraded handle works");
            CloseHandle(up);
        }
        else printf("note: the TOKEN_QUERY handle could not be upgraded (error %lu): nothing more to check\n", GetLastError());
        CloseHandle(own);
    }
    CloseHandle(process);
}

/* start a copy of this program with the own token lowered to Low integrity; it checks the token of this process */
static void low_token(void)
{
    SID_IDENTIFIER_AUTHORITY label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL tml = { { 0, SE_GROUP_INTEGRITY } };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char path[MAX_PATH], cmd[MAX_PATH + 64], what[128];
    HANDLE own, low;
    DWORD code = 1;
    PSID sid;

    check(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &own) &&
          token_integrity(own) == SECURITY_MANDATORY_MEDIUM_RID, "this program runs at Medium integrity");
    if (!DuplicateTokenEx(own, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &low))
    {
        check(0, "duplicate the own token");
        return;
    }
    AllocateAndInitializeSid(&label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid);
    tml.Label.Sid = sid;
    check(SetTokenInformation(low, TokenIntegrityLevel, &tml, sizeof(tml)), "lower the duplicate to Low");
    FreeSid(sid);
    GetModuleFileNameA(NULL, path, sizeof(path));
    snprintf(cmd, sizeof(cmd), "\"%s\" low-child %lu", path, GetCurrentProcessId());
    fflush(stdout);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (CreateProcessAsUserA(low, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        check(!WaitForSingleObject(pi.hProcess, 60000), "the Low integrity child finishes");
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    snprintf(what, sizeof(what), "the Low integrity child ran and passed (exit code %lu)", code);
    check(code == 0, what);
    CloseHandle(low);
    CloseHandle(own);
}

/* R7: the token rights this caller gets on the tokens of an image's processes, opened with the limited query right
 * only (Windows' rule: the token's descriptor decides). expect: "none" (nothing, also not TOKEN_QUERY), "service"
 * (TOKEN_QUERY only: an administrator and a service's token) or "system" (assign, duplicate, impersonate, query, query
 * source and read control, not adjust or WRITE_DAC: an administrator and the token of a system process that is not a
 * service), as measured on Windows 10 */
static void token_rights(const char *image, const char *expect)
{
    static const struct { DWORD right; const char *name; int service, system; } rights[] =
    {
        { TOKEN_QUERY, "TOKEN_QUERY", 1, 1 },
        { TOKEN_QUERY_SOURCE, "TOKEN_QUERY_SOURCE", 0, 1 },
        { READ_CONTROL, "READ_CONTROL", 0, 1 },
        { TOKEN_DUPLICATE, "TOKEN_DUPLICATE", 0, 1 },
        { TOKEN_IMPERSONATE, "TOKEN_IMPERSONATE", 0, 1 },
        { TOKEN_ASSIGN_PRIMARY, "TOKEN_ASSIGN_PRIMARY", 0, 1 },
        { TOKEN_ADJUST_PRIVILEGES, "TOKEN_ADJUST_PRIVILEGES", 0, 0 },
        { TOKEN_ADJUST_DEFAULT, "TOKEN_ADJUST_DEFAULT", 0, 0 },
        { WRITE_DAC, "WRITE_DAC", 0, 0 },
    };
    int service = !strcmp(expect, "service"), system = !strcmp(expect, "system");
    DWORD pids[16];
    int i, j, n = find_pids(image, pids, 16);
    char what[160];

    snprintf(what, sizeof(what), "%s is in the process list (%d found)", image, n);
    check(n > 0, what);
    for (i = 0; i < n; i++)
    {
        HANDLE process, token;

        if (pids[i] == GetCurrentProcessId()) continue;  /* the stand-in itself may have the image's name */
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pids[i]);
        snprintf(what, sizeof(what), "open %s %lu with the limited query right", image, pids[i]);
        check(process != NULL, what);
        if (!process) continue;
        for (j = 0; j < sizeof(rights) / sizeof(rights[0]); j++)
        {
            int want = service ? rights[j].service : system ? rights[j].system : 0;
            BOOL ok;

            SetLastError(0);
            ok = OpenProcessToken(process, rights[j].right, &token);
            snprintf(what, sizeof(what), "the token of %s %lu %s with %s (error %lu)", image, pids[i],
                     want ? "opens" : "does not open", rights[j].name, ok ? 0 : GetLastError());
            check(want ? ok : !ok && GetLastError() == ERROR_ACCESS_DENIED, what);
            if (ok) CloseHandle(token);
        }
        CloseHandle(process);
    }
}

/* the same, with an administrator token (a system role process turns its own into one, as admin-open does) */
static void admin_token_rights(const char *image, const char *expect)
{
    NTSTATUS (WINAPI *set_info)(HANDLE, ULONG, void *, ULONG) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");

    check(!set_info(GetCurrentProcess(), 1002 /* ProcessWineGrantAdminToken */, NULL, 0),
          "the system role process turns its token into an administrator token");
    token_rights(image, expect);
}

static void token_denied(void)
{
    NTSTATUS (WINAPI *create)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, TOKEN_TYPE, LUID *, LARGE_INTEGER *,
                              TOKEN_USER *, TOKEN_GROUPS *, TOKEN_PRIVILEGES *, TOKEN_OWNER *, TOKEN_PRIMARY_GROUP *,
                              TOKEN_DEFAULT_DACL *, TOKEN_SOURCE *) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateToken");
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    OBJECT_ATTRIBUTES attr = { sizeof(attr) };
    TOKEN_USER user;
    TOKEN_GROUPS groups = { 1 };
    TOKEN_PRIVILEGES privs = { 0 };
    TOKEN_OWNER owner;
    TOKEN_PRIMARY_GROUP pgroup;
    TOKEN_DEFAULT_DACL dacl = { 0 };
    TOKEN_SOURCE source = { "wexprobe", { 1, 0 } };
    LARGE_INTEGER expire = { { 0, 0 } };
    LUID luid = { 1, 0 };
    PSID sid;
    HANDLE token;
    NTSTATUS status;
    char what[128];

    AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sid);
    user.User.Sid = sid;
    user.User.Attributes = 0;
    groups.Groups[0].Sid = sid;
    groups.Groups[0].Attributes = SE_GROUP_ENABLED;
    owner.Owner = sid;
    pgroup.PrimaryGroup = sid;
    status = create ? create(&token, TOKEN_ALL_ACCESS, &attr, TokenPrimary, &luid, &expire, &user, &groups, &privs,
                             &owner, &pgroup, &dacl, &source) : 1;
    snprintf(what, sizeof(what), "NtCreateToken is refused with STATUS_PRIVILEGE_NOT_HELD (0x%lx)", (unsigned long)status);
    check(status == 0xC0000061, what);
    if (!status) CloseHandle(token);
    FreeSid(sid);

#ifdef _WIN64
    {
        HANDLE own, copy;
        DWORD level;
        SID_IDENTIFIER_AUTHORITY label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
        static const DWORD levels[] = { SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_SYSTEM_RID };
        unsigned int i;

        check(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &own), "open own token");
        check(DuplicateTokenEx(own, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &copy), "duplicate it");
        for (i = 0; i < 2; i++)
        {
            TOKEN_MANDATORY_LABEL tml = { { 0, SE_GROUP_INTEGRITY } };
            PSID sid;

            AllocateAndInitializeSid(&label, 1, levels[i], 0, 0, 0, 0, 0, 0, 0, &sid);
            tml.Label.Sid = sid;
            SetLastError(0);
            check(!SetTokenInformation(copy, TokenIntegrityLevel, &tml, sizeof(tml)) && GetLastError() == ERROR_PRIVILEGE_NOT_HELD,
                  levels[i] == SECURITY_MANDATORY_HIGH_RID ? "raising a duplicate to High is refused with ERROR_PRIVILEGE_NOT_HELD"
                                                           : "raising a duplicate to System is refused with ERROR_PRIVILEGE_NOT_HELD");
            SetLastError(0);
            check(!SetTokenInformation(own, TokenIntegrityLevel, &tml, sizeof(tml)) && GetLastError() == ERROR_PRIVILEGE_NOT_HELD,
                  "raising the process token itself is refused");
            FreeSid(sid);
        }
        {
            TOKEN_MANDATORY_LABEL tml = { { 0, SE_GROUP_INTEGRITY } };
            PSID sid;

            AllocateAndInitializeSid(&label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid);
            tml.Label.Sid = sid;
            check(SetTokenInformation(copy, TokenIntegrityLevel, &tml, sizeof(tml)), "lowering a duplicate to Low is allowed");
            FreeSid(sid);
        }
        (void)level;
        CloseHandle(copy);
        CloseHandle(own);
    }

    status = create_service_token(0, &token);
    snprintf(what, sizeof(what), "creating a service token is refused with STATUS_PRIVILEGE_NOT_HELD (0x%lx)", (unsigned long)status);
    check(status == 0xC0000061, what);
    if (!status) CloseHandle(token);
#endif
}

static void grants(const char *expect)
{
    static const WCHAR *keys[] =
    {
        L"System\\CurrentControlSet\\Control\\ServiceCurrent",
        L"System\\CurrentControlSet\\Control\\ComputerName\\ActiveComputerName",
    };
    int want_denied = !strcmp(expect, "denied");
    unsigned int i;

    for (i = 0; i < 2; i++)
    {
        HKEY key;
        DWORD disp, one = 1;
        LONG ret = RegCreateKeyExW(HKEY_LOCAL_MACHINE, keys[i], 0, NULL, 0, KEY_SET_VALUE, NULL, &key, &disp);
        char what[200];

        if (!ret)
        {
            ret = RegSetValueExW(key, L"WexProbe", 0, REG_DWORD, (BYTE *)&one, sizeof(one));
            RegDeleteValueW(key, L"WexProbe");
            RegCloseKey(key);
        }
        snprintf(what, sizeof(what), "HKLM\\%ls write is %s (error %ld)", keys[i], expect, ret);
        check(want_denied ? ret == ERROR_ACCESS_DENIED : ret == ERROR_SUCCESS, what);
    }
}

/* keys of SYSTEM's HKCU: an ordinary one, then one below each of those where secrets are kept */
static const char * const hkcu_keys[] =
{
    "Software\\WexSysPlain", "Software\\Wine\\Credential Manager\\WexSysSecret",
    "Software\\Wine\\Crypto\\RSA\\WexSysSecret", "Software\\Wine\\Crypto\\DSS\\WexSysSecret",
};

/* a value in each of them in this account's own HKCU, written and read back; they stay until the server ends */
static void hkcu_secret(void)
{
    char what[160];
    int i;

    for (i = 0; i < ARRAYSIZE(hkcu_keys); i++)
    {
        HKEY key;
        char buf[16] = "";
        DWORD size = sizeof(buf);
        LONG ret = RegCreateKeyExA(HKEY_CURRENT_USER, hkcu_keys[i], 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);

        if (!ret)
        {
            ret = RegSetValueExA(key, "Value", 0, REG_SZ, (const BYTE *)"hidden", 7);
            if (!ret) ret = RegQueryValueExA(key, "Value", NULL, NULL, (BYTE *)buf, &size);
            RegCloseKey(key);
        }
        snprintf(what, sizeof(what), "HKCU\\%s is written and read back: %ld", hkcu_keys[i], ret);
        SetLastError(ret);
        check(!ret && !strcmp(buf, "hidden"), what);
    }
}

/* hkcu-secret in a child, which is SYSTEM from its start, as a service; this process became it when its image was mapped */
static void hkcu_child(void)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR image[MAX_PATH], cmd[MAX_PATH + 32];
    DWORD code = ~0u;
    BOOL ret;

    GetModuleFileNameW(NULL, image, MAX_PATH);
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" hkcu-secret", image);
    fflush(stdout);
    ret = CreateProcessW(image, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    check(ret, "the child starts");
    if (!ret) return;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    SetLastError(code);
    check(!code, "a child that is SYSTEM from its start uses its HKCU");
}

static void hku_refused(const char *path, REGSAM access)
{
    char what[200];
    HKEY key;
    LONG ret = RegOpenKeyExA(HKEY_USERS, path, 0, access, &key);

    if (!ret) RegCloseKey(key);
    snprintf(what, sizeof(what), "HKU\\%s is refused for access %lx: %ld", path, (unsigned long)access, ret);
    SetLastError(ret);
    check(ret == ERROR_ACCESS_DENIED, what);
}

/* a user and SYSTEM's HKCU (hkcu-secret ran as SYSTEM before): the ordinary key can be read and not written, as on
 * Windows, those with secrets cannot be opened for anything; LocalService's and NetworkService's HKCU neither */
static void hku_private(void)
{
    static const char * const closed[] = { "S-1-5-18\\Software\\Wine\\Credential Manager", "S-1-5-18\\Software\\Wine\\Crypto",
                                           "S-1-5-18\\Software\\Wine\\Crypto\\RSA", "S-1-5-18\\Software\\Wine\\Crypto\\DSS",
                                           "S-1-5-19", "S-1-5-20" };
    static const REGSAM access[] = { KEY_READ, KEY_QUERY_VALUE, KEY_ENUMERATE_SUB_KEYS, READ_CONTROL, KEY_SET_VALUE,
                                     MAXIMUM_ALLOWED };
    char path[160], buf[16] = "";
    DWORD size = sizeof(buf);
    LONG ret;
    int i, j;

    for (j = 0; j < ARRAYSIZE(access); j++)
    {
        for (i = 0; i < ARRAYSIZE(closed); i++) hku_refused(closed[i], access[j]);
        for (i = 1; i < ARRAYSIZE(hkcu_keys); i++)
        {
            snprintf(path, sizeof(path), "S-1-5-18\\%s", hkcu_keys[i]);
            hku_refused(path, access[j]);
        }
    }
    snprintf(path, sizeof(path), "S-1-5-18\\%s", hkcu_keys[0]);
    ret = RegGetValueA(HKEY_USERS, path, "Value", RRF_RT_REG_SZ, NULL, buf, &size);
    SetLastError(ret);
    check(!ret && !strcmp(buf, "hidden"), "an ordinary value of SYSTEM's HKCU can be read");
    hku_refused(path, KEY_SET_VALUE);
    hku_refused(path, KEY_CREATE_SUB_KEY);
    hku_refused(path, DELETE);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    const char *arg = argc > 2 ? argv[2] : "";

    if (!strcmp(mode, "token")) token_mode();
    else if (!strcmp(mode, "svc") && argc > 4) { service_mode(argv[2], argv[3], argv[4]); return 0; }
    else if (!strcmp(mode, "lrpc-open") && argc > 3) lrpc_open(argv[2], argv[3]);
    else if (!strcmp(mode, "service-tokens")) service_tokens();
    else if (!strcmp(mode, "svctoken-denied")) svctoken_denied();
    else if (!strcmp(mode, "restricted-child")) restricted_child();
    else if (!strcmp(mode, "proc-denied")) proc_denied(arg);
    else if (!strcmp(mode, "proc-open")) proc_open(arg);
    else if (!strcmp(mode, "proc-token")) proc_token(arg);
    else if (!strcmp(mode, "admin-open")) admin_open(arg);
    else if (!strcmp(mode, "scm-denied")) scm_denied(arg);
    else if (!strcmp(mode, "scm-allowed")) scm_allowed();
    else if (!strcmp(mode, "svc-start") && argc > 3) svc_start(argv[2], argv[3]);
    else if (!strcmp(mode, "svc-sd-set") && argc > 3 && !strcmp(argv[3], "denied")) svc_sd_denied(argv[2]);
    else if (!strcmp(mode, "svc-sd-set")) svc_sd_set(arg);
    else if (!strcmp(mode, "svc-dacl-get") && argc > 2) svc_dacl_get(argv[2]);
    else if (!strcmp(mode, "svc-dacl-set") && argc > 3) svc_dacl_set(argv[2], argv[3]);
    else if (!strcmp(mode, "svc-stop") && argc > 3) svc_stop(argv[2], argv[3]);
    else if (!strcmp(mode, "svc-fa-grant")) svc_fa_grant(arg);
    else if (!strcmp(mode, "svc-fa-run")) svc_fa_run(arg, argc > 3 && !strcmp(argv[3], "full"));
    else if (!strcmp(mode, "start-service") && argc > 3) start_service(argv[2], atoi(argv[3]));
    else if (!strcmp(mode, "svc-table") && argc > 2)
    {
        /* svc-table NAME [create|-] [OUTFILE]: the rows go to OUTFILE when one is given (an elevated process has no console) */
        if (argc > 4 && !freopen(argv[4], "w", stdout)) return 2;
        svc_table(argv[2], argc > 3 && !strcmp(argv[3], "create"));
    }
    else if (!strcmp(mode, "token-denied")) token_denied();
    else if (!strcmp(mode, "low-token")) low_token();
    else if (!strcmp(mode, "token-rights") && argc > 3) token_rights(argv[2], argv[3]);
    else if (!strcmp(mode, "admin-token-rights") && argc > 3) admin_token_rights(argv[2], argv[3]);
    else if (!strcmp(mode, "low-child")) low_child(strtoul(arg, NULL, 10));
    else if (!strcmp(mode, "grants")) grants(arg);
    else if (!strcmp(mode, "hkcu-secret")) hkcu_secret();
    else if (!strcmp(mode, "hkcu-child")) hkcu_child();
    else if (!strcmp(mode, "hku-private")) hku_private();
    else if (!strcmp(mode, "hold")) Sleep(120000);
    else { printf("usage: probe <mode> [arguments]\n"); return 2; }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures != 0;
}
