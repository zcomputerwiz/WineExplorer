/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * X5 (docs/SESSION0_CROSS_SERVER.md, "X5 design"): global sections across servers, for the suite section s0_xsection.
 * Each mode prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL"; exit status 0 only if all passed.
 *   create NAME SIZE SDDL|- PATTERN SECONDS   create Global\NAME (SEC_COMMIT), write PATTERN at 0, hold SECONDS
 *   reserve NAME SIZE SECONDS                 create Global\NAME with SEC_RESERVE (nothing committed), hold SECONDS
 *   open NAME read|write PATTERN [NEW]        open, check PATTERN at 0; write: write NEW at 0 (or at page 1 if NEW
 *                                             starts with '+')
 *   readonly NAME                             opened for read: writing, VirtualProtect, DuplicateHandle for write or
 *                                             execute and a map with execute are refused
 *   denied NAME                               the open is refused (5)
 *   create-denied NAME [file]                 the creation is refused (5), anonymous or over a file
 *   exec-create NAME                          a creation with each PAGE_EXECUTE* protection is refused (5)
 *   sd-create NAME SDDL ERROR                 a creation with that descriptor gives ERROR (0: created)
 *   local-create NAME SECONDS                 create Local\NAME, print created=, hold SECONDS
 *   local-absent NAME                         Local\NAME (another session's) is not visible (2)
 *   nodir DIR LEAF                            Global\DIR\LEAF (no DIR): the creation and the open give 3
 *   huge NAME                                 NtCreateSection of a size within a page of 2^64 is refused
 *   cap PREFIX COUNT                        COUNT sections fit the creator's cap, the next is refused (1450)
 *   event NAME SECONDS                       create the event Global\NAME and hold it
 *   hold-open NAME SECONDS [PATTERN]          open and map Global\NAME for read, print pid=, hold; PATTERN: at 0
 *                                             at the start and still at the end
 *   exists NAME PATTERN                       CreateFileMapping of an existing name: ERROR_ALREADY_EXISTS, same memory
 *   proxy NAME                                B183: the holder's section has no WRITE_DAC/WRITE_OWNER (MAXIMUM_ALLOWED,
 *                                             DuplicateHandle) and a 2-entry proxy descriptor
 *   mismatch NAME                            OpenFileMapping of a non-section name gives 6
 *   name NAME                                 NtQueryObject(ObjectNameInformation) is \BaseNamedObjects\NAME
 *   wait-gone NAME SECONDS                    the open fails within SECONDS (the section went away)
 */
#include <windows.h>
#include <winternl.h>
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

static void global_name(char *buf, size_t size, const char *name)
{
    snprintf(buf, size, "Global\\%s", name);
}

static HANDLE create(const char *name, DWORD protect, DWORD size, const char *sddl, HANDLE file)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    char full[128];
    HANDLE h;

    global_name(full, sizeof(full), name);
    if (sddl && strcmp(sddl, "-") &&
        !ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
    {
        printf("FAIL bad sddl %s\n", sddl);
        failures++;
        return NULL;
    }
    h = CreateFileMappingA(file, sa.lpSecurityDescriptor ? &sa : NULL, protect, 0, size, full);
    if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
    return h;
}

static void mode_create(const char *name, DWORD size, const char *sddl, const char *pattern, DWORD seconds, DWORD flags)
{
    char what[160];
    HANDLE h = create(name, PAGE_READWRITE | flags, size, sddl, INVALID_HANDLE_VALUE);
    DWORD err = GetLastError();
    char *p;

    snprintf(what, sizeof(what), "create Global\\%s (error %lu)", name, h ? 0 : err);
    check(h != NULL, what);
    if (!h) return;
    check(err != ERROR_ALREADY_EXISTS, "it is a new section");
    if (pattern)
    {
        p = MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, 0);
        snprintf(what, sizeof(what), "map it for write (error %lu)", p ? 0 : GetLastError());
        check(p != NULL, what);
        if (p) strcpy(p, pattern);
    }
    printf("created=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
}

static void mode_open(const char *name, const char *how, const char *pattern, const char *newpat)
{
    char full[128], what[200];
    int write = !strcmp(how, "write");
    HANDLE h;
    char *p;

    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(write ? FILE_MAP_WRITE | FILE_MAP_READ : FILE_MAP_READ, FALSE, full);
    snprintf(what, sizeof(what), "open %s for %s (error %lu)", full, how, h ? 0 : GetLastError());
    check(h != NULL, what);
    if (!h) return;
    p = MapViewOfFile(h, write ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, 0);
    snprintf(what, sizeof(what), "map it (error %lu)", p ? 0 : GetLastError());
    check(p != NULL, what);
    if (!p) return;
    if (strcmp(pattern, "-"))
    {
        const char *at = pattern[0] == '+' ? p + 4096 : p;  /* '+': page 1 */
        const char *want = pattern[0] == '+' ? pattern + 1 : pattern;

        snprintf(what, sizeof(what), "the section holds [%.40s], expected [%s]", at, want);
        check(!strcmp(at, want), what);
    }
    if (write && newpat)
    {
        if (newpat[0] == '+') strcpy(p + 4096, newpat + 1);  /* page 1 (SEC_RESERVE: nobody committed it) */
        else strcpy(p, newpat);
    }
    UnmapViewOfFile(p);
    CloseHandle(h);
}

static void mode_readonly(const char *name)
{
    char full[128], what[160];
    HANDLE h, dup;
    DWORD old;
    char *p;

    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    snprintf(what, sizeof(what), "open for read (error %lu)", h ? 0 : GetLastError());
    check(h != NULL, what);
    if (!h) return;
    p = MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, 0);
    snprintf(what, sizeof(what), "a map for write is refused (error %lu)", p ? 0 : GetLastError());
    check(!p && GetLastError() == ERROR_ACCESS_DENIED, what);
    p = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    check(p != NULL, "a map for read works");
    if (p)
    {
        BOOL ret = VirtualProtect(p, 4096, PAGE_READWRITE, &old);
        snprintf(what, sizeof(what), "VirtualProtect to write is refused (error %lu)", ret ? 0 : GetLastError());
        check(!ret, what);
    }
    dup = NULL;
    check(!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, SECTION_MAP_WRITE, FALSE, 0) &&
          GetLastError() == ERROR_ACCESS_DENIED, "DuplicateHandle for SECTION_MAP_WRITE is refused");
    if (dup) CloseHandle(dup);
    dup = NULL;
    check(!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, SECTION_MAP_EXECUTE, FALSE, 0) &&
          GetLastError() == ERROR_ACCESS_DENIED, "DuplicateHandle for SECTION_MAP_EXECUTE is refused");
    if (dup) CloseHandle(dup);
    p = MapViewOfFile(h, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0);
    snprintf(what, sizeof(what), "a map with execute is refused (error %lu)", p ? 0 : GetLastError());
    check(!p, what);
    CloseHandle(h);
}

static void mode_denied(const char *name)
{
    char full[128], what[160];
    HANDLE h;

    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    snprintf(what, sizeof(what), "the open of %s is refused (error %lu)", full, h ? 0 : GetLastError());
    check(!h && GetLastError() == ERROR_ACCESS_DENIED, what);
    if (h) CloseHandle(h);
}

static void mode_create_denied(const char *name, int over_file)
{
    char what[160], path[MAX_PATH];
    HANDLE file = INVALID_HANDLE_VALUE, h;

    if (over_file)
    {
        /* /tmp (the prefix's temporary directory may be the template account's) */
        snprintf(path, sizeof(path), "Z:\\tmp\\x5-section-probe-%lu.bin", GetCurrentProcessId());
        file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
        snprintf(what, sizeof(what), "a temporary file %s (error %lu)", path,
                 file == INVALID_HANDLE_VALUE ? GetLastError() : 0);
        check(file != INVALID_HANDLE_VALUE, what);
        if (file == INVALID_HANDLE_VALUE) return;
    }
    h = create(name, PAGE_READWRITE, 65536, NULL, file);
    snprintf(what, sizeof(what), "the %s creation of Global\\%s is refused (error %lu)", over_file ? "file-backed" :
             "anonymous", name, h ? 0 : GetLastError());
    check(!h && GetLastError() == ERROR_ACCESS_DENIED, what);
    if (h) CloseHandle(h);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}

static void mode_exec_create(const char *name)
{
    static const DWORD prots[] = { PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_WRITECOPY };
    char what[160];
    unsigned int i;

    for (i = 0; i < ARRAYSIZE(prots); i++)
    {
        HANDLE h = create(name, prots[i], 65536, NULL, INVALID_HANDLE_VALUE);
        snprintf(what, sizeof(what), "a creation with protection %#lx is refused (error %lu)", prots[i],
                 h ? 0 : GetLastError());
        check(!h && GetLastError() == ERROR_ACCESS_DENIED, what);
        if (h) CloseHandle(h);
    }
}

static void mode_sd_create(const char *name, const char *sddl, DWORD expect)
{
    char what[200];
    HANDLE h = create(name, PAGE_READWRITE, 65536, sddl, INVALID_HANDLE_VALUE);
    DWORD err = h ? 0 : GetLastError();

    snprintf(what, sizeof(what), "a creation with %s gives error %lu, expected %lu", sddl, err, expect);
    check(err == expect, what);
    if (h) CloseHandle(h);
}

/* the creating uid's cap: COUNT 64 KiB sections are created, the next gives ERROR_NO_SYSTEM_RESOURCES, closing one
 * frees its place; a section over the byte cap is refused before anything is allocated */
static void mode_cap(const char *prefix, DWORD count)
{
    static HANDLE held[1024];
    char name[96], what[200];
    DWORD i, made = 0, err = 0;
    HANDLE h;

    if (count >= ARRAYSIZE(held)) count = ARRAYSIZE(held) - 1;
    for (i = 0; i <= count; i++)
    {
        snprintf(name, sizeof(name), "%s%lu", prefix, i);
        if (!(h = create(name, PAGE_READWRITE, 65536, NULL, INVALID_HANDLE_VALUE)))
        {
            err = GetLastError();
            break;
        }
        held[made++] = h;
    }
    snprintf(what, sizeof(what), "%lu sections made, then error %lu (expected %lu, then %lu)", made, err, count,
             (DWORD)ERROR_NO_SYSTEM_RESOURCES);
    check(made == count && err == ERROR_NO_SYSTEM_RESOURCES, what);
    if (made)
    {
        CloseHandle(held[--made]);
        snprintf(name, sizeof(name), "%sagain", prefix);
        h = create(name, PAGE_READWRITE, 65536, NULL, INVALID_HANDLE_VALUE);
        snprintf(what, sizeof(what), "a closed section frees its place (error %lu)", h ? 0 : GetLastError());
        check(h != NULL, what);
        if (h) CloseHandle(h);
    }
    while (made) CloseHandle(held[--made]);
    snprintf(name, sizeof(name), "%sbig", prefix);
    h = create(name, PAGE_READWRITE, 0x40010000, NULL, INVALID_HANDLE_VALUE);
    err = h ? 0 : GetLastError();
    snprintf(what, sizeof(what), "a section over the byte cap gives error %lu, expected %lu", err,
             (DWORD)ERROR_NO_SYSTEM_RESOURCES);
    check(err == ERROR_NO_SYSTEM_RESOURCES, what);
    if (h) CloseHandle(h);
}

/* a deeper name under Global\ whose directory does not exist: the creation and the open give 3, as on Windows */
static void mode_nodir(const char *dir, const char *leaf)
{
    char full[160], what[200];
    HANDLE h;
    DWORD err;

    snprintf(full, sizeof(full), "Global\\%s\\%s", dir, leaf);
    h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 65536, full);
    err = h ? 0 : GetLastError();
    snprintf(what, sizeof(what), "the creation of %s gives error %lu, expected 3", full, err);
    check(err == ERROR_PATH_NOT_FOUND, what);
    if (h) CloseHandle(h);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    err = h ? 0 : GetLastError();
    snprintf(what, sizeof(what), "the open of %s gives error %lu, expected 3", full, err);
    check(err == ERROR_PATH_NOT_FOUND, what);
    if (h) CloseHandle(h);
}

/* NtCreateSection of \BaseNamedObjects\NAME with a size within a page of 2^64 is refused */
static void mode_huge(const char *name)
{
    NTSTATUS (WINAPI *create_section)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, LARGE_INTEGER *, ULONG, ULONG,
                                      HANDLE) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateSection");
    WCHAR wname[128] = {0};
    UNICODE_STRING str;
    OBJECT_ATTRIBUTES attr;
    LARGE_INTEGER size;
    HANDLE h = NULL;
    NTSTATUS status;
    char what[160];

    _snwprintf(wname, ARRAYSIZE(wname) - 1, L"\\BaseNamedObjects\\%hs", name);
    str.Buffer = wname;
    str.Length = (USHORT)(wcslen(wname) * sizeof(WCHAR));
    str.MaximumLength = str.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&attr, &str, 0, NULL, NULL);
    size.QuadPart = (LONGLONG)0xfffffffffffff001ull;
    status = create_section(&h, SECTION_ALL_ACCESS, &attr, &size, PAGE_READWRITE, SEC_COMMIT, NULL);
    snprintf(what, sizeof(what), "a section of 0xfffffffffffff001 bytes is refused (status %08lx)", (unsigned long)status);
    check(status < 0, what);
    if (status >= 0) CloseHandle(h);
}

/* Local\ stays in the caller's session: created and held here, absent in another session */
static void mode_local_create(const char *name, DWORD seconds)
{
    char full[128];
    HANDLE h;

    snprintf(full, sizeof(full), "Local\\%s", name);
    h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 65536, full);
    check(h != NULL && GetLastError() != ERROR_ALREADY_EXISTS, "create a new Local\\ section");
    printf("created=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
    if (h) CloseHandle(h);
}

static void mode_local_absent(const char *name)
{
    char full[128], what[160];
    HANDLE h;

    snprintf(full, sizeof(full), "Local\\%s", name);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    snprintf(what, sizeof(what), "another session's Local\\%s is not visible (error %lu)", name,
             h ? 0 : GetLastError());
    check(!h && GetLastError() == ERROR_FILE_NOT_FOUND, what);
    if (h) CloseHandle(h);
}

static void mode_event(const char *name, DWORD seconds)
{
    char full[128];
    HANDLE h;

    global_name(full, sizeof(full), name);
    h = CreateEventA(NULL, TRUE, FALSE, full);
    check(h != NULL, "create the event");
    printf("created=%s\n", name);
    fflush(stdout);
    Sleep(seconds * 1000);
}

/* map for read and hold, so that root can look at the backing in /proc/<pid>/map_files */
static void mode_hold_open(const char *name, DWORD seconds, const char *pattern)
{
    char full[128];
    HANDLE h;
    char *p = NULL;

    global_name(full, sizeof(full), name);
    if ((h = OpenFileMappingA(FILE_MAP_READ, FALSE, full))) p = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    check(p != NULL, "open and map it");
    if (p && pattern) check(!strcmp(p, pattern), "the pattern is there");
    printf("pid=%lu\n", GetCurrentProcessId());
    fflush(stdout);
    Sleep(seconds * 1000);
    /* the view outlives its owner (session 0 may have restarted meanwhile): the memory is still there */
    if (p && pattern) check(!strcmp(p, pattern), "the pattern is still there at the end");
}

static void mode_exists(const char *name, const char *pattern)
{
    char what[200];
    HANDLE h = create(name, PAGE_READWRITE, 65536, NULL, INVALID_HANDLE_VALUE);
    DWORD err = GetLastError();
    char *p;

    snprintf(what, sizeof(what), "the creation of an existing name gives it, ERROR_ALREADY_EXISTS (%lu)", err);
    check(h && err == ERROR_ALREADY_EXISTS, what);
    if (!h) return;
    p = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    check(p && !strcmp(p, pattern), "it is the same memory");
    if (p) UnmapViewOfFile(p);
    CloseHandle(h);
}

/* B183: the holder's section has the proxy descriptor: a MAXIMUM_ALLOWED open has no WRITE_DAC or WRITE_OWNER (even
 * where session 0's descriptor grants them), DuplicateHandle to WRITE_DAC fails (5), and the descriptor has two
 * entries (Everyone and OWNER RIGHTS) */
static void mode_proxy(const char *name)
{
    static NTSTATUS (WINAPI *query)(HANDLE, OBJECT_INFORMATION_CLASS, void *, ULONG, ULONG *);
    struct { ULONG Attributes; ACCESS_MASK GrantedAccess; ULONG pad[12]; } info;
    char full[128], what[160];
    BYTE buf[1024];
    PSECURITY_DESCRIPTOR sd = (PSECURITY_DESCRIPTOR)buf;
    BOOL present = FALSE, defaulted;
    PACL dacl = NULL;
    DWORD needed;
    HANDLE h, dup;

    if (!query) query = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(MAXIMUM_ALLOWED, FALSE, full);
    snprintf(what, sizeof(what), "a MAXIMUM_ALLOWED open (error %lu)", h ? 0 : GetLastError());
    check(h != NULL, what);
    if (!h) return;
    memset(&info, 0, sizeof(info));
    query(h, ObjectBasicInformation, &info, sizeof(info), NULL);
    snprintf(what, sizeof(what), "no WRITE_DAC or WRITE_OWNER on the holder's section (%#lx)", info.GrantedAccess);
    check(info.GrantedAccess && !(info.GrantedAccess & (WRITE_DAC | WRITE_OWNER)), what);
    SetLastError(0xdeadbeef);
    if (DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, WRITE_DAC, FALSE, 0)) CloseHandle(dup);
    else dup = NULL;
    snprintf(what, sizeof(what), "DuplicateHandle to WRITE_DAC fails (error %lu)", dup ? 0 : GetLastError());
    check(!dup && GetLastError() == ERROR_ACCESS_DENIED, what);
    if (GetKernelObjectSecurity(h, DACL_SECURITY_INFORMATION, sd, sizeof(buf), &needed) &&
        GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl)
    {
        snprintf(what, sizeof(what), "the proxy descriptor has 2 entries (%u)", dacl->AceCount);
        check(dacl->AceCount == 2, what);
    }
    else check(0, "the holder's descriptor reads");
    CloseHandle(h);
}

static void mode_mismatch(const char *name)
{
    char full[128], what[160];
    HANDLE h;

    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    snprintf(what, sizeof(what), "OpenFileMapping of the event %s gives 6 (error %lu)", full, h ? 0 : GetLastError());
    check(!h && GetLastError() == ERROR_INVALID_HANDLE, what);
    if (h) CloseHandle(h);
}

static void mode_name(const char *name)
{
    typedef NTSTATUS (WINAPI *qo_fn)(HANDLE, OBJECT_INFORMATION_CLASS, void *, ULONG, ULONG *);
    qo_fn qo = (qo_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
    char full[128], what[320], expect[160];
    BYTE buf[1024];
    UNICODE_STRING *us = (UNICODE_STRING *)buf;
    ULONG len = 0;
    NTSTATUS st;
    HANDLE h;

    global_name(full, sizeof(full), name);
    h = OpenFileMappingA(FILE_MAP_READ, FALSE, full);
    check(h != NULL, "open it");
    if (!h) return;
    st = qo(h, 1 /* ObjectNameInformation */, buf, sizeof(buf), &len);
    snprintf(expect, sizeof(expect), "\\BaseNamedObjects\\%s", name);
    snprintf(what, sizeof(what), "its name is %.*ls (status %#lx), expected %s", st ? 0 : us->Length / 2,
             st ? L"" : us->Buffer, (unsigned long)st, expect);
    {
        char got[160] = "";
        if (!st) WideCharToMultiByte(CP_ACP, 0, us->Buffer, us->Length / 2, got, sizeof(got) - 1, NULL, NULL);
        check(!st && !strcmp(got, expect), what);
    }
    CloseHandle(h);
}

static void mode_wait_gone(const char *name, DWORD seconds)
{
    char full[128], what[160];
    DWORD i;
    HANDLE h = NULL;

    global_name(full, sizeof(full), name);
    for (i = 0; i < seconds * 4; i++)
    {
        if (!(h = OpenFileMappingA(FILE_MAP_READ, FALSE, full))) break;
        CloseHandle(h);
        Sleep(250);
    }
    snprintf(what, sizeof(what), "%s is gone (error %lu)", full, h ? 0 : GetLastError());
    check(!h, what);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(mode, "create") && argc > 6)
        mode_create(argv[2], strtoul(argv[3], NULL, 0), argv[4], strcmp(argv[5], "-") ? argv[5] : NULL,
                    strtoul(argv[6], NULL, 0), SEC_COMMIT);
    else if (!strcmp(mode, "reserve") && argc > 4)
        mode_create(argv[2], strtoul(argv[3], NULL, 0), "-", NULL, strtoul(argv[4], NULL, 0), SEC_RESERVE);
    else if (!strcmp(mode, "open") && argc > 4) mode_open(argv[2], argv[3], argv[4], argc > 5 ? argv[5] : NULL);
    else if (!strcmp(mode, "readonly") && argc > 2) mode_readonly(argv[2]);
    else if (!strcmp(mode, "denied") && argc > 2) mode_denied(argv[2]);
    else if (!strcmp(mode, "create-denied") && argc > 2) mode_create_denied(argv[2], argc > 3 && !strcmp(argv[3], "file"));
    else if (!strcmp(mode, "exec-create") && argc > 2) mode_exec_create(argv[2]);
    else if (!strcmp(mode, "sd-create") && argc > 4) mode_sd_create(argv[2], argv[3], strtoul(argv[4], NULL, 0));
    else if (!strcmp(mode, "local-create") && argc > 3) mode_local_create(argv[2], strtoul(argv[3], NULL, 0));
    else if (!strcmp(mode, "local-absent") && argc > 2) mode_local_absent(argv[2]);
    else if (!strcmp(mode, "nodir") && argc > 3) mode_nodir(argv[2], argv[3]);
    else if (!strcmp(mode, "huge") && argc > 2) mode_huge(argv[2]);
    else if (!strcmp(mode, "cap") && argc > 3) mode_cap(argv[2], strtoul(argv[3], NULL, 0));
    else if (!strcmp(mode, "event") && argc > 3) mode_event(argv[2], strtoul(argv[3], NULL, 0));
    else if (!strcmp(mode, "hold-open") && argc > 3) mode_hold_open(argv[2], strtoul(argv[3], NULL, 0), argc > 4 ? argv[4] : NULL);
    else if (!strcmp(mode, "exists") && argc > 3) mode_exists(argv[2], argv[3]);
    else if (!strcmp(mode, "mismatch") && argc > 2) mode_mismatch(argv[2]);
    else if (!strcmp(mode, "proxy") && argc > 2) mode_proxy(argv[2]);
    else if (!strcmp(mode, "name") && argc > 2) mode_name(argv[2]);
    else if (!strcmp(mode, "wait-gone") && argc > 3) mode_wait_gone(argv[2], strtoul(argv[3], NULL, 0));
    else
    {
        printf("FAIL usage\n");
        failures++;
    }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
