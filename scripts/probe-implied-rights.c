/*
 * The rights that others imply, in the access check of processes and threads (BXSRV-1)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 *
 * Usage: probe-implied-rights [list]
 * Starts itself suspended, gives the process and its thread each descriptor below in turn, opens them for each access and prints
 * the status and the rights the handle got. It turns its debug privilege off first. Nothing is left behind.
 * With "list": opens every process of the snapshot for 0x1000, 0x400 and 0x401, and asks for its image's name.
 */

#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <tlhelp32.h>
#include <stdio.h>

static WCHAR me[200];

static PSECURITY_DESCRIPTOR make_sd( const WCHAR *in )
{
    WCHAR text[1000], *out = text;
    PSECURITY_DESCRIPTOR ret = NULL;

    for (; *in; in++)
    {
        if (*in == '@') { lstrcpyW( out, me ); out += lstrlenW( out ); }
        else *out++ = *in;
    }
    *out = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( text, SDDL_REVISION_1, &ret, NULL ))
        printf( "bad SDDL, error %lu\n", GetLastError() );
    return ret;
}

static void show( HANDLE handle, DWORD asked )
{
    struct { ULONG attributes, access, counts[2], reserved[10]; } info = { 0 };

    printf( " %lx=", asked );
    if (!handle) { printf( "error%lu", GetLastError() ); return; }
    NtQueryObject( handle, ObjectBasicInformation, &info, sizeof(info), NULL );
    printf( "%lx", info.access );
    CloseHandle( handle );
}

static void list_processes(void)
{
    static const DWORD asked[] = { 0x1000, 0x400, 0x401 };
    HANDLE process, snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
    PROCESSENTRY32W entry = { sizeof(entry) };
    WCHAR image[MAX_PATH];
    DWORD size;
    unsigned int i;
    BOOL ret;

    for (ret = Process32FirstW( snapshot, &entry ); ret; ret = Process32NextW( snapshot, &entry ))
    {
        printf( "%ls:", entry.szExeFile );
        for (i = 0; i < ARRAYSIZE(asked); i++) show( OpenProcess( asked[i], FALSE, entry.th32ProcessID ), asked[i] );
        size = ARRAYSIZE(image);
        process = OpenProcess( 0x1000, FALSE, entry.th32ProcessID );
        printf( " image=%s\n", process && QueryFullProcessImageNameW( process, 0, image, &size ) ? "ok" : "no" );
        if (process) CloseHandle( process );
    }
    CloseHandle( snapshot );
}

int main( int argc, char **argv )
{
    static const WCHAR *process_sd[] =
    {
        L"D:P(A;;0x400;;;@)", L"D:P(A;;0x1000;;;@)", L"D:P(A;;0x200;;;@)", L"D:P(A;;0x28;;;@)", L"D:P(A;;GR;;;@)", L"D:P(A;;GW;;;@)",
        L"D:P(D;;0x1000;;;@)(A;;GA;;;@)", L"D:P(D;;0x400;;;@)(A;;GA;;;@)", L"D:P(D;;GR;;;@)(A;;GA;;;@)",
    };
    static const DWORD process_access[] = { 0x400, 0x1000, 0x1400, 0x200, 0x2000, 0x28, 0x8, GENERIC_READ, GENERIC_WRITE, MAXIMUM_ALLOWED };
    static const WCHAR *thread_sd[] =
    {
        L"D:P(A;;0x40;;;@)", L"D:P(A;;0x800;;;@)", L"D:P(A;;0x20;;;@)", L"D:P(A;;0x2;;;@)", L"D:P(A;;GR;;;@)", L"D:P(A;;GW;;;@)",
        L"D:P(D;;0x800;;;@)(A;;GA;;;@)", L"D:P(D;;0x40;;;@)(A;;GA;;;@)", L"D:P(D;;GR;;;@)(A;;GA;;;@)",
    };
    static const DWORD thread_access[] = { 0x40, 0x800, 0x840, 0x20, 0x400, 0x2, 0x1000, GENERIC_READ, GENERIC_WRITE, MAXIMUM_ALLOWED };
    static const struct { BOOL thread; DWORD source; const WCHAR *sd; DWORD asked[5]; } dup[] =
    {
        { FALSE, 0x1000, L"D:P(A;;0x400;;;@)", { 0x400, 0x1000, 0x1400, GENERIC_READ, MAXIMUM_ALLOWED } },
        { FALSE, 0x1000, L"D:P(A;;0x200;;;@)", { 0x200, 0x2000, 0x400, 0x1200, MAXIMUM_ALLOWED } },
        { FALSE, 0x400, L"D:P(A;;GR;;;@)", { 0x400, 0x1000, 0x1400, GENERIC_READ, MAXIMUM_ALLOWED } },
        { FALSE, 0x8, L"D:P(A;;0x28;;;@)", { 0x28, 0x20, 0x1000, 0x1028, MAXIMUM_ALLOWED } },
        { TRUE, 0x800, L"D:P(A;;0x40;;;@)", { 0x40, 0x800, 0x840, GENERIC_READ, MAXIMUM_ALLOWED } },
        { TRUE, 0x1000, L"D:P(A;;0x2;;;@)", { 0x2, 0x1000, 0x1002, 0x40, MAXIMUM_ALLOWED } },
    };
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    WCHAR *str, path[MAX_PATH];
    HANDLE token;
    TOKEN_PRIVILEGES privs = { 1, { { { 20 /* SeDebugPrivilege */, 0 }, 0 } } };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    PSECURITY_DESCRIPTOR sd;
    DWORD size;
    unsigned int i, j;

    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &token );
    AdjustTokenPrivileges( token, FALSE, &privs, 0, NULL, NULL );
    if (argc > 1) { list_processes(); return 0; }
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &str );
    lstrcpyW( me, str );
    GetModuleFileNameW( NULL, path, MAX_PATH );
    if (!CreateProcessW( path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi )) return 1;

    for (i = 0; i < ARRAYSIZE(process_sd); i++)
    {
        sd = make_sd( process_sd[i] );
        printf( "process %ls:", process_sd[i] + 3 );
        if (!SetKernelObjectSecurity( pi.hProcess, DACL_SECURITY_INFORMATION, sd )) printf( " not set %lu", GetLastError() );
        for (j = 0; j < ARRAYSIZE(process_access); j++) show( OpenProcess( process_access[j], FALSE, pi.dwProcessId ), process_access[j] );
        printf( "\n" );
        LocalFree( sd );
    }
    for (i = 0; i < ARRAYSIZE(thread_sd); i++)
    {
        sd = make_sd( thread_sd[i] );
        printf( "thread %ls:", thread_sd[i] + 3 );
        if (!SetKernelObjectSecurity( pi.hThread, DACL_SECURITY_INFORMATION, sd )) printf( " not set %lu", GetLastError() );
        for (j = 0; j < ARRAYSIZE(thread_access); j++) show( OpenThread( thread_access[j], FALSE, pi.dwThreadId ), thread_access[j] );
        printf( "\n" );
        LocalFree( sd );
    }
    /* duplicates that ask for more than the source handle has are checked again */
    for (i = 0; i < ARRAYSIZE(dup); i++)
    {
        HANDLE source, copy = NULL, object = dup[i].thread ? pi.hThread : pi.hProcess;

        sd = make_sd( L"D:P(A;;GA;;;@)" );
        SetKernelObjectSecurity( object, DACL_SECURITY_INFORMATION, sd );
        LocalFree( sd );
        if (dup[i].thread) source = OpenThread( dup[i].source, FALSE, pi.dwThreadId );
        else source = OpenProcess( dup[i].source, FALSE, pi.dwProcessId );
        sd = make_sd( dup[i].sd );
        SetKernelObjectSecurity( object, DACL_SECURITY_INFORMATION, sd );
        LocalFree( sd );
        printf( "duplicate %s %lx %ls:", dup[i].thread ? "thread" : "process", dup[i].source, dup[i].sd + 3 );
        for (j = 0; j < ARRAYSIZE(dup[i].asked); j++)
        {
            copy = NULL;
            if (!DuplicateHandle( GetCurrentProcess(), source, GetCurrentProcess(), &copy, dup[i].asked[j], FALSE, 0 )) copy = NULL;
            show( copy, dup[i].asked[j] );
        }
        printf( "\n" );
        CloseHandle( source );
    }
    TerminateProcess( pi.hProcess, 0 );
    return 0;
}
