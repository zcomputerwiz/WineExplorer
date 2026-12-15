/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * B164 (docs/B164_BRIDGED_PIPE_ACCESS.md): a session's open of a session 0 pipe is checked in session 0 with the
 * client's own access, and the client's handle never holds more than session 0 granted. For the suite section
 * s0_bridge. Each mode prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL".
 *   serve NAME SDDL duplex|outbound SECONDS  (session 0) the pipe lrpc\NAME with that descriptor, 32 instances
 *                                             listening; prints serving=NAME; holds SECONDS
 *   open NAME ACCESS EXPECT                   open lrpc\NAME with ACCESS (hex); EXPECT: the granted access (hex,
 *                                             NtQueryObject) or eN (the open fails with error N)
 *   proxy NAME                                on a pipe granting WRITE_DAC: an explicit WRITE_DAC open fails (5), a
 *                                             MAXIMUM_ALLOWED handle has no WRITE_DAC, SetSecurityInfo fails, and
 *                                             NtQuerySecurityObject shows the end's own descriptor (the grant, to
 *                                             everyone)
 *   instance NAME                             a handle with only FILE_CREATE_PIPE_INSTANCE cannot write, read or set
 *                                             the pipe's state (5 each)
 * B104: the client's security quality of service reaches session 0's pipe server through the bridge.
 *   impserve NAME SDDL SECONDS                (session 0) the pipe lrpc\NAME; for each client: read a byte,
 *                                             ImpersonateNamedPipeClient, answer with the thread token's level
 *                                             (4 bytes; 0x8000xxxx: error xxxx where impersonation or the token
 *                                             failed); prints serving=NAME; holds SECONDS
 *   implevel NAME QOS EXPECT                  open lrpc\NAME with QOS (none, anonymous, identification,
 *                                             impersonation, delegation; "-effective" adds EffectiveOnly); EXPECT:
 *                                             the level session 0 saw (0-3), then "e" if the token it saw must hold
 *                                             no disabled privilege or "d" if it must hold some, or x (the server
 *                                             could not impersonate)
 * Round 6: the bridged client end's server process id, and the server's disconnect seen as a disconnect.
 *   endserve NAME SDDL SECONDS                (session 0) the pipe lrpc\NAME; for each client: write its own process
 *                                             id (4 bytes), read a byte: 1 DisconnectNamedPipe, 2 close the instance
 *                                             (and make a new one); prints serving=NAME; holds SECONDS
 *   endclient NAME disconnect|close           GetNamedPipeServerProcessId is the id the server wrote; after the
 *                                             server's disconnect a read fails with 233 and the id query too, after
 *                                             its close a read fails with 109 and the id is still answered
 */
#include <windows.h>
#include <winternl.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) failures++;
}

static void pipe_path(char *buf, size_t size, const char *name)
{
    snprintf(buf, size, "\\\\.\\pipe\\lrpc\\%s", name);
}

static DWORD granted_access(HANDLE h)
{
    static NTSTATUS (WINAPI *query)(HANDLE, OBJECT_INFORMATION_CLASS, void *, ULONG, ULONG *);
    struct { ULONG Attributes; ACCESS_MASK GrantedAccess; ULONG pad[12]; } info;

    if (!query) query = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
    memset(&info, 0, sizeof(info));
    if (query(h, ObjectBasicInformation, &info, sizeof(info), NULL)) return 0;
    return info.GrantedAccess;
}

static void mode_serve(const char *name, const char *sddl, const char *kind, DWORD seconds)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    DWORD open_mode = (!strcmp(kind, "outbound") ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_DUPLEX) | FILE_FLAG_OVERLAPPED;
    char path[MAX_PATH];
    int i, made = 0;

    pipe_path(path, sizeof(path), name);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
    {
        check(0, "the descriptor converts");
        return;
    }
    for (i = 0; i < 32; i++)
    {
        static OVERLAPPED ov[32];
        HANDLE h = CreateNamedPipeA(path, open_mode, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 512, 512,
                                    0, &sa);
        if (h == INVALID_HANDLE_VALUE) break;
        ov[i].hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
        ConnectNamedPipe(h, &ov[i]);
        made++;
    }
    check(made == 32, "32 instances listening");
    printf("serving=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
}

static HANDLE open_pipe(const char *name, DWORD access, DWORD *err)
{
    char path[MAX_PATH];
    HANDLE h;

    pipe_path(path, sizeof(path), name);
    SetLastError(0xdeadbeef);
    h = CreateFileA(path, access, 0, NULL, OPEN_EXISTING, 0, NULL);
    *err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    return h;
}

static void mode_open(const char *name, DWORD access, const char *expect)
{
    char what[200];
    DWORD err, granted = 0;
    HANDLE h = open_pipe(name, access, &err);

    if (!err)
    {
        granted = granted_access(h);
        CloseHandle(h);
    }
    if (expect[0] == 'e')
    {
        snprintf(what, sizeof(what), "open with %#lx: error %lu (granted %#lx), expected %s", access, err, granted,
                 expect + 1);
        check(err == strtoul(expect + 1, NULL, 10), what);
    }
    else
    {
        snprintf(what, sizeof(what), "open with %#lx: error %lu, granted %#lx, expected %s", access, err, granted,
                 expect);
        check(!err && granted == strtoul(expect, NULL, 16), what);
    }
}

static void mode_proxy(const char *name)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL, empty = NULL;
    ACCESS_ALLOWED_ACE *ace;
    char what[200];
    DWORD err, granted, res;
    HANDLE h;

    h = open_pipe(name, READ_CONTROL | WRITE_DAC, &err);
    snprintf(what, sizeof(what), "an explicit WRITE_DAC open is refused (error %lu)", err);
    check(err == ERROR_ACCESS_DENIED, what);
    if (!err) CloseHandle(h);

    h = open_pipe(name, MAXIMUM_ALLOWED, &err);
    snprintf(what, sizeof(what), "a MAXIMUM_ALLOWED open (error %lu)", err);
    check(!err, what);
    if (err) return;
    granted = granted_access(h);
    snprintf(what, sizeof(what), "the MAXIMUM_ALLOWED handle has no WRITE_DAC, WRITE_OWNER (%#lx)", granted);
    check(granted && !(granted & (WRITE_DAC | WRITE_OWNER)), what);
    CloseHandle(h);

    h = open_pipe(name, FILE_GENERIC_READ | FILE_WRITE_DATA | READ_CONTROL, &err);
    check(!err, "a read, write and READ_CONTROL open");
    if (err) return;
    res = SetSecurityInfo(h, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, empty, NULL);
    snprintf(what, sizeof(what), "SetSecurityInfo on the end fails (%lu)", res);
    check(res == ERROR_ACCESS_DENIED, what);
    res = GetSecurityInfo(h, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
    granted = granted_access(h);
    ace = (res || !dacl || !dacl->AceCount) ? NULL : (ACCESS_ALLOWED_ACE *)(dacl + 1);
    snprintf(what, sizeof(what), "the end's own descriptor: %lu, %u ACEs, the first %#lx, the grant %#lx", res,
             dacl ? dacl->AceCount : 0, ace ? ace->Mask : 0, granted);
    check(!res && ace && ace->Mask == granted, what);
    LocalFree(sd);
    CloseHandle(h);
}

static void mode_instance(const char *name)
{
    char buf[4] = "abc", what[160];
    DWORD err, n, mode = PIPE_READMODE_BYTE;
    HANDLE h = open_pipe(name, FILE_CREATE_PIPE_INSTANCE, &err);

    snprintf(what, sizeof(what), "a FILE_CREATE_PIPE_INSTANCE open (error %lu)", err);
    check(!err, what);
    if (err) return;
    SetLastError(0xdeadbeef);
    check(!WriteFile(h, buf, 3, &n, NULL) && GetLastError() == ERROR_ACCESS_DENIED, "it cannot write");
    SetLastError(0xdeadbeef);
    check(!ReadFile(h, buf, 3, &n, NULL) && GetLastError() == ERROR_ACCESS_DENIED, "it cannot read");
    SetLastError(0xdeadbeef);
    check(!SetNamedPipeHandleState(h, &mode, NULL, NULL) && GetLastError() == ERROR_ACCESS_DENIED,
          "it cannot set the pipe's state");
    CloseHandle(h);
}

static DWORD WINAPI impserve_thread(void *arg)
{
    HANDLE h = arg;
    char byte;
    DWORD n, answer;
    HANDLE token;
    SECURITY_IMPERSONATION_LEVEL level;

    for (;;)
    {
        if (!ConnectNamedPipe(h, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) return 0;
        if (ReadFile(h, &byte, 1, &n, NULL))
        {
            if (!ImpersonateNamedPipeClient(h)) answer = 0x80000000 | GetLastError();
            else
            {
                if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) answer = 0x80000000 | GetLastError();
                else
                {
                    TOKEN_PRIVILEGES *privs = malloc(4096);
                    DWORD i, enabled = 0;

                    answer = GetTokenInformation(token, TokenImpersonationLevel, &level, sizeof(level), &n) ?
                             (DWORD)level : 0x80000000 | GetLastError();
                    /* the privileges the server sees: count (bits 8-15) and enabled ones (bits 16-23) */
                    if (!(answer & 0x80000000) && privs &&
                        GetTokenInformation(token, TokenPrivileges, privs, 4096, &n))
                    {
                        for (i = 0; i < privs->PrivilegeCount; i++)
                            if (privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) enabled++;
                        answer |= (min(privs->PrivilegeCount, 255) << 8) | (min(enabled, 255) << 16);
                    }
                    free(privs);
                    CloseHandle(token);
                }
                RevertToSelf();
            }
            WriteFile(h, &answer, sizeof(answer), &n, NULL);
            FlushFileBuffers(h);
        }
        DisconnectNamedPipe(h);
    }
}

static void mode_impserve(const char *name, const char *sddl, DWORD seconds)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    char path[MAX_PATH];
    int i, made = 0;

    pipe_path(path, sizeof(path), name);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
    {
        check(0, "the descriptor converts");
        return;
    }
    for (i = 0; i < 4; i++)
    {
        HANDLE h = CreateNamedPipeA(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                                    512, 512, 0, &sa);
        if (h == INVALID_HANDLE_VALUE) break;
        CloseHandle(CreateThread(NULL, 0, impserve_thread, h, 0, NULL));
        made++;
    }
    check(made == 4, "4 instances listening");
    printf("serving=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
}

static void mode_implevel(const char *name, const char *qos, const char *expect)
{
    static const char *names[] = { "anonymous", "identification", "impersonation", "delegation" };
    DWORD flags = 0, n, answer = 0xdeadbeef, i, privs, enabled, io_error = 0;
    const char *io_call = NULL;
    char path[MAX_PATH], what[240], byte = 1;
    HANDLE h;

    for (i = 0; i < 4; i++)
        if (!strncmp(qos, names[i], strlen(names[i]))) flags = SECURITY_SQOS_PRESENT | (i << 16);
    /* "-effective": EffectiveOnly (the server sees no disabled privilege) */
    if (flags && strstr(qos, "-effective")) flags |= SECURITY_EFFECTIVE_ONLY;
    if (strcmp(qos, "none") && !flags)
    {
        check(0, "a known quality of service");
        return;
    }
    pipe_path(path, sizeof(path), name);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, flags, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        snprintf(what, sizeof(what), "open with %s: error %lu", qos, GetLastError());
        check(0, what);
        return;
    }
    /* the client's own failure, kept for the report (an intermittent 0xdeadbeef: which call, which error) */
    if (!WriteFile(h, &byte, 1, &n, NULL)) { io_error = GetLastError(); io_call = "write"; answer = 0xdeadbeef; }
    else if (!ReadFile(h, &answer, sizeof(answer), &n, NULL)) { io_error = GetLastError(); io_call = "read"; answer = 0xdeadbeef; }
    else if (n != sizeof(answer)) { io_error = n; io_call = "short read, bytes"; answer = 0xdeadbeef; }
    CloseHandle(h);
    privs = (answer >> 8) & 0xff;
    enabled = (answer >> 16) & 0xff;
    snprintf(what, sizeof(what), "a client asking %s: session 0's server saw %#lx (level %lu, %lu privileges, %lu "
             "enabled), expected %s%s%s%s", qos, answer, answer & 0xff, privs, enabled, expect,
             io_call ? " (client " : "", io_call ? io_call : "", io_call ? ")" : "");
    if (io_call) printf("client_io=%s %lu\n", io_call, io_error);
    /* EXPECT: a level, then optionally "e" (only enabled privileges: none disabled) or "d" (some disabled kept) */
    if (expect[0] == 'x') check((answer & 0x80000000) && answer != 0xdeadbeef, what);
    else check(!(answer & 0x80000000) && (answer & 0xff) == strtoul(expect, NULL, 10) &&
               (expect[1] != 'e' || privs == enabled) && (expect[1] != 'd' || privs > enabled), what);
}

struct endserve { char path[MAX_PATH]; SECURITY_ATTRIBUTES sa; HANDLE h; };

static DWORD WINAPI endserve_thread(void *arg)
{
    struct endserve *s = arg;
    DWORD n, pid = GetCurrentProcessId();
    char byte;

    for (;;)
    {
        if (!ConnectNamedPipe(s->h, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) return 0;
        if (WriteFile(s->h, &pid, sizeof(pid), &n, NULL) && ReadFile(s->h, &byte, 1, &n, NULL) && byte == 2)
        {
            CloseHandle(s->h);
            s->h = CreateNamedPipeA(s->path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                                    512, 512, 0, &s->sa);
            if (s->h == INVALID_HANDLE_VALUE) return 0;
        }
        else DisconnectNamedPipe(s->h);
    }
}

static void mode_endserve(const char *name, const char *sddl, DWORD seconds)
{
    static struct endserve s[4];
    int i, made = 0;

    for (i = 0; i < 4; i++)
    {
        pipe_path(s[i].path, sizeof(s[i].path), name);
        s[i].sa.nLength = sizeof(s[i].sa);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1,
                                                                  &s[i].sa.lpSecurityDescriptor, NULL))
            break;
        s[i].h = CreateNamedPipeA(s[i].path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                                  512, 512, 0, &s[i].sa);
        if (s[i].h == INVALID_HANDLE_VALUE) break;
        CloseHandle(CreateThread(NULL, 0, endserve_thread, &s[i], 0, NULL));
        made++;
    }
    check(made == 4, "4 instances listening");
    printf("serving=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
}

static void mode_endclient(const char *name, const char *how)
{
    int disconnect = !strcmp(how, "disconnect");
    DWORD err, n, pid = 0, reported = 0, read_err, query_err;
    char what[200], byte = disconnect ? 1 : 2, buf[4];
    HANDLE h = open_pipe(name, GENERIC_READ | GENERIC_WRITE, &err);

    snprintf(what, sizeof(what), "the open (error %lu)", err);
    check(!err, what);
    if (err) return;
    if (!ReadFile(h, &pid, sizeof(pid), &n, NULL) || n != sizeof(pid)) pid = 0;
    SetLastError(0xdeadbeef);
    if (!GetNamedPipeServerProcessId(h, &reported)) reported = 0x80000000 | GetLastError();
    snprintf(what, sizeof(what), "GetNamedPipeServerProcessId %#lx is the server's id %#lx", reported, pid);
    check(pid && reported == pid, what);
    WriteFile(h, &byte, 1, &n, NULL);
    SetLastError(0xdeadbeef);
    read_err = ReadFile(h, buf, sizeof(buf), &n, NULL) ? 0 : GetLastError();
    SetLastError(0xdeadbeef);
    query_err = GetNamedPipeServerProcessId(h, &reported) ? 0 : GetLastError();
    snprintf(what, sizeof(what), "after the server's %s: read error %lu, id query error %lu (id %#lx)", how, read_err,
             query_err, reported);
    if (disconnect) check(read_err == ERROR_PIPE_NOT_CONNECTED && query_err == ERROR_PIPE_NOT_CONNECTED, what);
    else check(read_err == ERROR_BROKEN_PIPE && !query_err && reported == pid, what);
    CloseHandle(h);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp(mode, "serve") && argc > 5) mode_serve(argv[2], argv[3], argv[4], strtoul(argv[5], NULL, 0));
    else if (!strcmp(mode, "open") && argc > 4) mode_open(argv[2], strtoul(argv[3], NULL, 16), argv[4]);
    else if (!strcmp(mode, "proxy") && argc > 2) mode_proxy(argv[2]);
    else if (!strcmp(mode, "instance") && argc > 2) mode_instance(argv[2]);
    else if (!strcmp(mode, "impserve") && argc > 4) mode_impserve(argv[2], argv[3], strtoul(argv[4], NULL, 0));
    else if (!strcmp(mode, "implevel") && argc > 4) mode_implevel(argv[2], argv[3], argv[4]);
    else if (!strcmp(mode, "endserve") && argc > 4) mode_endserve(argv[2], argv[3], strtoul(argv[4], NULL, 0));
    else if (!strcmp(mode, "endclient") && argc > 3) mode_endclient(argv[2], argv[3]);
    else
    {
        printf("FAIL usage\n");
        failures++;
    }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
