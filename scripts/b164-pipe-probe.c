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

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp(mode, "serve") && argc > 5) mode_serve(argv[2], argv[3], argv[4], strtoul(argv[5], NULL, 0));
    else if (!strcmp(mode, "open") && argc > 4) mode_open(argv[2], strtoul(argv[3], NULL, 16), argv[4]);
    else if (!strcmp(mode, "proxy") && argc > 2) mode_proxy(argv[2]);
    else if (!strcmp(mode, "instance") && argc > 2) mode_instance(argv[2]);
    else
    {
        printf("FAIL usage\n");
        failures++;
    }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
