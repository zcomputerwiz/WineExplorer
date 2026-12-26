/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * BXSRV-37 and 38 (docs/KNOWN_BUGS.md), for the suite sections c7_links, run elevated, and s0_links, run in session 0.
 *   rename DIR COUNT OUT        opens DIR\f.txt and renames it to g.txt through the handle, and back, and m.txt to n.txt, COUNT times,
 *                               while another program exchanges DIR; writes renamed=N failed=N
 *   twice DIR rename|delete OUT through one handle of DIR\f.txt: renames it to g.txt, then renames it to h.txt or deletes it; writes
 *                               first=ERROR second=ERROR
 *   deep DIR OUT CASE           makes folders in DIR until the path is longer than Linux allows (4096), and there a file that is deleted on
 *                               close; CASE 0: with one handle, 1: with three, 2: the first of the three holds a lock; writes
 *                               length=N file=STATUS after=ERROR (after: win.ini opened then, by the same server)
 *   gone FILE COUNT OUT         opens FILE COUNT times with delete on close, while another program makes and removes it all the time;
 *                               writes opened=N after=ERROR
 *   hold PATH close|later READY GO OUT  opens PATH to remove it, with delete on close or by a request on the handle, tries to change it
 *                               through the handle, makes the file READY and waits for GO before it closes; writes open=ERROR delete=ERROR
 *                               changed=BITS (1 read, 2 written, 4 times, 8 attributes, 16 security)
 *   time COUNT OUT PATH...      opens each PATH COUNT times, whether it is there or not; writes "NANOSECONDS ERROR PATH"
 */
#include <windows.h>
#include <winternl.h>
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xc0000001)
#endif
#include <stdio.h>
#include <stdlib.h>

static HANDLE open_file(const WCHAR *dir, const WCHAR *name)
{
    WCHAR path[MAX_PATH];

    swprintf(path, MAX_PATH, L"%ls\\%ls", dir, name);
    return CreateFileW(path, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
}

static BOOL rename_handle(HANDLE file, const WCHAR *dir, const WCHAR *to)
{
    struct { FILE_RENAME_INFO info; WCHAR space[MAX_PATH]; } buffer = {{{0}}};
    WCHAR target[MAX_PATH];

    swprintf(target, MAX_PATH, L"%ls\\%ls", dir, to);
    buffer.info.ReplaceIfExists = TRUE;
    buffer.info.FileNameLength = lstrlenW(target) * sizeof(WCHAR);
    memcpy(buffer.info.FileName, target, buffer.info.FileNameLength + sizeof(WCHAR));
    return SetFileInformationByHandle(file, FileRenameInfo, &buffer.info, sizeof(buffer));
}

static BOOL move(const WCHAR *dir, const WCHAR *from, const WCHAR *to)
{
    HANDLE file = open_file(dir, from);
    BOOL ret;

    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ret = rename_handle(file, dir, to);
    CloseHandle(file);
    return ret;
}

static NTSTATUS create_in(HANDLE dir, const WCHAR *name, ACCESS_MASK access, ULONG options, HANDLE *handle)
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING str;
    IO_STATUS_BLOCK io;

    RtlInitUnicodeString(&str, name);
    InitializeObjectAttributes(&attr, &str, OBJ_CASE_INSENSITIVE, dir, NULL);
    return NtCreateFile(handle, access | SYNCHRONIZE, &attr, &io, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_OPEN_IF, options | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
}

/* the server still answers: 0 */
static DWORD open_after(void)
{
    HANDLE file = CreateFileW(L"C:\\windows\\win.ini", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    CloseHandle(file);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    int i, j, count, done = 0, failed = 0;
    LARGE_INTEGER freq, start, end;
    HANDLE file;
    DWORD error;
    FILE *out;

    if (argc == 5 && !wcscmp(argv[1], L"rename"))
    {
        count = _wtoi(argv[3]);
        for (i = 0; i < count; i++)
        {
            if (move(argv[2], L"f.txt", L"g.txt")) done++;
            else failed++;
            if (move(argv[2], L"g.txt", L"f.txt")) done++;
            else failed++;
            if (move(argv[2], L"m.txt", L"n.txt")) done++;
            else failed++;
            if (move(argv[2], L"n.txt", L"m.txt")) done++;
            else failed++;
        }
        if (!(out = _wfopen(argv[4], L"w"))) return 1;
        fprintf(out, "renamed=%d failed=%d\n", done, failed);
        return fclose(out);
    }
    if (argc == 5 && !wcscmp(argv[1], L"twice"))
    {
        FILE_DISPOSITION_INFO del = { TRUE };
        DWORD first, second;

        if ((file = open_file(argv[2], L"f.txt")) == INVALID_HANDLE_VALUE) first = second = GetLastError();
        else
        {
            first = rename_handle(file, argv[2], L"g.txt") ? 0 : GetLastError();
            if (!wcscmp(argv[3], L"rename")) second = rename_handle(file, argv[2], L"h.txt") ? 0 : GetLastError();
            else second = SetFileInformationByHandle(file, FileDispositionInfo, &del, sizeof(del)) ? 0 : GetLastError();
            CloseHandle(file);
        }
        if (!(out = _wfopen(argv[4], L"w"))) return 1;
        fprintf(out, "first=%lu second=%lu\n", first, second);
        return fclose(out);
    }
    if (argc == 7 && !wcscmp(argv[1], L"hold"))
    {
        const BOOL on_close = !wcscmp(argv[3], L"close");
        DWORD open_error = 0, delete_error = 0, bytes;
        FILE_BASIC_INFO basic = {{{0}}};
        FILE_DISPOSITION_INFO del = { TRUE };
        FILETIME old = { 0, 0x01c00000 };
        SECURITY_DESCRIPTOR sd;
        int changed = 0;
        char byte = 'x';

        file = CreateFileW(argv[2], DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | (on_close ? FILE_FLAG_DELETE_ON_CLOSE : 0), NULL);
        if (file == INVALID_HANDLE_VALUE) open_error = GetLastError();
        else
        {
            if (!on_close && !SetFileInformationByHandle(file, FileDispositionInfo, &del, sizeof(del))) delete_error = GetLastError();
            if (ReadFile(file, &byte, 1, &bytes, NULL)) changed |= 1;
            if (WriteFile(file, &byte, 1, &bytes, NULL)) changed |= 2;
            if (SetFileTime(file, NULL, NULL, &old)) changed |= 4;
            basic.FileAttributes = FILE_ATTRIBUTE_READONLY;
            if (SetFileInformationByHandle(file, FileBasicInfo, &basic, sizeof(basic))) changed |= 8;
            InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
            SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);
            if (SetKernelObjectSecurity(file, DACL_SECURITY_INFORMATION, &sd)) changed |= 16;
        }
        if ((out = _wfopen(argv[4], L"w"))) fclose(out);
        for (i = 0; i < 600 && GetFileAttributesW(argv[5]) == INVALID_FILE_ATTRIBUTES; i++) Sleep(50);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!(out = _wfopen(argv[6], L"w"))) return 1;
        fprintf(out, "open=%lu delete=%lu changed=%d\n", open_error, delete_error, changed);
        return fclose(out);
    }
    if (argc == 5 && !wcscmp(argv[1], L"deep"))
    {
        HANDLE dir = CreateFileW(argv[2], GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, NULL), next;
        NTSTATUS status = 0;
        WCHAR name[201];
        int length = 0;

        if (dir == INVALID_HANDLE_VALUE) return 3;
        for (i = 0; i < 200; i++) name[i] = 'a' + i % 26;
        name[200] = 0;
        while (length < 4600 && !(status = create_in(dir, name, FILE_LIST_DIRECTORY | FILE_TRAVERSE, FILE_DIRECTORY_FILE, &next)))
        {
            CloseHandle(dir);
            dir = next;
            length += 201;
        }
        if (!status && !(status = create_in(dir, L"f.txt", DELETE | FILE_READ_DATA | FILE_WRITE_DATA, FILE_NON_DIRECTORY_FILE | FILE_DELETE_ON_CLOSE, &file)))
        {
            /* the server keeps the closed handles of a file that is still open or locked, and compares their names */
            i = _wtoi(argv[4]);
            if (i == 2 && !LockFile(file, 0, 0, 1, 0)) status = STATUS_UNSUCCESSFUL;
            for (j = 0; i && j < 2 && !status; j++)
                if (!(status = create_in(dir, L"f.txt", DELETE, FILE_NON_DIRECTORY_FILE | FILE_DELETE_ON_CLOSE, &next))) CloseHandle(next);
            CloseHandle(file);
        }
        CloseHandle(dir);
        error = open_after();
        if (!(out = _wfopen(argv[3], L"w"))) return 1;
        fprintf(out, "length=%d file=%08lx after=%lu\n", length, status, error);
        return fclose(out);
    }
    if (argc == 5 && !wcscmp(argv[1], L"gone"))
    {
        count = _wtoi(argv[3]);
        for (i = 0; i < count; i++)
        {
            file = CreateFileW(argv[2], DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_DELETE_ON_CLOSE, NULL);
            if (file == INVALID_HANDLE_VALUE) continue;
            done++;
            CloseHandle(file);
        }
        error = open_after();
        if (!(out = _wfopen(argv[4], L"w"))) return 1;
        fprintf(out, "opened=%d after=%lu\n", done, error);
        return fclose(out);
    }
    if (argc >= 5 && !wcscmp(argv[1], L"time"))
    {
        count = _wtoi(argv[2]);
        if (!(out = _wfopen(argv[3], L"w"))) return 1;
        QueryPerformanceFrequency(&freq);
        for (j = 4; j < argc; j++)
        {
            error = 0;
            QueryPerformanceCounter(&start);
            for (i = 0; i < count; i++)
            {
                file = CreateFileW(argv[j], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                if (file == INVALID_HANDLE_VALUE) error = GetLastError();
                else CloseHandle(file);
            }
            QueryPerformanceCounter(&end);
            fprintf(out, "%lld %lu %ls\n", (end.QuadPart - start.QuadPart) * 1000000000 / freq.QuadPart / count, error, argv[j]);
        }
        return fclose(out);
    }
    return 2;
}
