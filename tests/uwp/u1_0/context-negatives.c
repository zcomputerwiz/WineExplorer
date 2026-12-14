/*
 * WineExplorer U1.0: package context negative cases (Wine only)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * Exercises the Wine-private token information class the package context is created and read
 * through (TokenWinePackage, wine/include/winternl.h), bypassing the activation manager and its
 * gate, to check what the server itself refuses:
 *
 *   context-negatives.exe AUMID FULL_NAME APP_EXE OTHER_EXE CORRUPT_AUMID CONTROL_AUMID [CORRUPT_AUMID...]
 *
 * AUMID names a registered application, FULL_NAME its package, APP_EXE the executable of its
 * catalog record, OTHER_EXE any other program, CORRUPT_AUMID an application whose record is
 * malformed, CONTROL_AUMID one whose record is good but whose executable does not exist (the
 * further CORRUPT_AUMIDs: the runner writes records like the control's with a bad line of each
 * kind). It is meaningless on Windows and exits with 77 there.
 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

#define TOKEN_WINE_PACKAGE 1000
#define TOKEN_WINE_PACKAGE_FULLTRUST 1001

typedef LONG NTSTATUS;
NTSTATUS NTAPI NtSetInformationToken( HANDLE, int, void *, ULONG );
NTSTATUS NTAPI NtQueryInformationToken( HANDLE, int, void *, ULONG, ULONG * );
NTSTATUS NTAPI NtCreateLowBoxToken( HANDLE *, HANDLE, ACCESS_MASK, void *, PSID, ULONG, void *, ULONG, HANDLE * );

struct package_info
{
    ULONG full_name_len, family_name_len, app_id_len, root_len, executable_len, entry_point_len, classes_len;
    WCHAR data[2048];
};

static int failures;

static void check( int ok, const char *name, const char *fmt, ... )
{
    va_list args;

    printf( "%s %s", ok ? "PASS" : "FAIL", name );
    if (!ok)
    {
        failures++;
        printf( " (" );
        va_start( args, fmt );
        vprintf( fmt, args );
        va_end( args );
        printf( ")" );
    }
    printf( "\n" );
}

static HANDLE duplicate_token( TOKEN_TYPE type )
{
    HANDLE process, token = NULL;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process )) return NULL;
    DuplicateTokenEx( process, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, type, &token );
    CloseHandle( process );
    return token;
}

static NTSTATUS set_package( HANDLE token, const WCHAR *aumid )
{
    return NtSetInformationToken( token, TOKEN_WINE_PACKAGE, (void *)aumid, wcslen( aumid ) * sizeof(WCHAR) );
}

/* the full-trust context: "FamilyName!ApplicationId", a NUL, the group id */
static NTSTATUS set_fulltrust( HANDLE token, const WCHAR *aumid, const WCHAR *group )
{
    WCHAR data[512];
    size_t len = wcslen( aumid ), group_len = wcslen( group );

    if (len + 1 + group_len > ARRAYSIZE(data)) return -1;
    memcpy( data, aumid, len * sizeof(WCHAR) );
    data[len] = 0;
    memcpy( data + len + 1, group, group_len * sizeof(WCHAR) );
    return NtSetInformationToken( token, TOKEN_WINE_PACKAGE_FULLTRUST, data, (len + 1 + group_len) * sizeof(WCHAR) );
}

/* does a field of the token's context equal the string? (0 full name, 2 application id, 4 executable, 5 entry point) */
static int context_field_is( HANDLE token, int index, const WCHAR *expect )
{
    struct package_info info;
    ULONG size, offset = 0, lens[6];
    int i;

    memset( &info, 0, sizeof(info) );
    if (NtQueryInformationToken( token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size )) return 0;
    lens[0] = info.full_name_len; lens[1] = info.family_name_len; lens[2] = info.app_id_len;
    lens[3] = info.root_len; lens[4] = info.executable_len; lens[5] = info.entry_point_len;
    for (i = 0; i < index; i++) offset += lens[i];
    return lens[index] == wcslen( expect ) * sizeof(WCHAR) &&
           !memcmp( (char *)info.data + offset, expect, lens[index] );
}

/* start a program with the token; returns 1 when a process ran to its own exit */
static int run_with_token( HANDLE token, const WCHAR *exe, const WCHAR *args, DWORD *error, DWORD *exit_code )
{
    WCHAR cmdline[1024];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    swprintf( cmdline, ARRAYSIZE(cmdline), L"\"%ls\" %ls", exe, args );
    *error = 0;
    *exit_code = ~0u;
    if (!CreateProcessAsUserW( token, exe, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        *error = GetLastError();
        return 0;
    }
    WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, exit_code );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return 1;
}

int wmain( int argc, WCHAR **argv )
{
    struct package_info info;
    WCHAR args[512];
    HANDLE token, process_token;
    DWORD error, exit_code;
    NTSTATUS status;
    ULONG size;
    int ran, i;

    if (argc < 7) return 2;
    if (!GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "wine_get_version" )) return 77;

    /* an unpackaged process has no context */
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &process_token );
    status = NtQueryInformationToken( process_token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
    check( status == (NTSTATUS)0xc0000225, "unpackaged_no_context", "status %#lx", status );

    /* a process cannot give the token it runs with a context */
    status = set_package( process_token, argv[1] );
    check( status == (NTSTATUS)0xc0000022, "own_process_token_refused", "status %#lx", status );
    status = NtQueryInformationToken( process_token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
    check( status == (NTSTATUS)0xc0000225, "own_process_token_unchanged", "status %#lx", status );
    CloseHandle( process_token );

    /* nor an impersonation token */
    token = duplicate_token( TokenImpersonation );
    status = set_package( token, argv[1] );
    check( status == (NTSTATUS)0xc0000022, "impersonation_token_refused", "status %#lx", status );
    CloseHandle( token );

    /* names that are not in the catalog, or are not names */
    token = duplicate_token( TokenPrimary );
    status = set_package( token, L"WineExplorer.NoSuchPackage_0000000000000!App" );
    check( status == (NTSTATUS)0xc0000225, "unknown_package", "status %#lx", status );
    status = set_package( token, L"..\\..\\system32_0000000000000!App" );
    check( status == (NTSTATUS)0xc000000d, "traversal_name", "status %#lx", status );
    status = set_package( token, L"NoSeparator" );
    check( status == (NTSTATUS)0xc000000d, "malformed_name", "status %#lx", status );
    /* a malformed record is an error, not "no package" */
    status = set_package( token, argv[5] );
    check( status == (NTSTATUS)0xc0000102, "corrupt_record", "status %#lx", status );
    /* the control: the bad records' root and app line alone are good, so only the executable is missing */
    status = set_package( token, argv[6] );
    check( status == (NTSTATUS)0xc0000034, "control_record", "%ls: status %#lx", argv[6], status );
    for (i = 7; i < argc; i++)
    {
        char name[64];

        snprintf( name, sizeof(name), "corrupt_record_%d", i - 6 );
        status = set_package( token, argv[i] );
        check( status == (NTSTATUS)0xc0000102, name, "%ls: status %#lx", argv[i], status );
    }
    status = NtQueryInformationToken( token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
    check( status == (NTSTATUS)0xc0000225, "failed_attempts_leave_no_context", "status %#lx", status );

    /* the server decides the compatibility gate too: with it off (a wrong value, a wrong type, no value) a process that asks the
     * server itself gets no context, however good the application is */
    {
        static const WCHAR key[] = L"Software\\WineExplorer\\Shell", value[] = L"UwpCompatibility";
        DWORD off = 2, on = 1;

        RegSetKeyValueW( HKEY_CURRENT_USER, key, value, REG_DWORD, &off, sizeof(off) );
        status = set_package( token, argv[1] );
        check( status == (NTSTATUS)0xc00000bb, "gate_wrong_value_refused_by_server", "status %#lx", status );
        RegSetKeyValueW( HKEY_CURRENT_USER, key, value, REG_SZ, L"1", 4 );
        status = set_package( token, argv[1] );
        check( status == (NTSTATUS)0xc00000bb, "gate_wrong_type_refused_by_server", "status %#lx", status );
        RegDeleteKeyValueW( HKEY_CURRENT_USER, key, value );
        status = set_package( token, argv[1] );
        check( status == (NTSTATUS)0xc00000bb, "gate_absent_refused_by_server", "status %#lx", status );
        RegSetKeyValueW( HKEY_CURRENT_USER, key, value, REG_DWORD, &on, sizeof(on) );
        status = NtQueryInformationToken( token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
        check( status == (NTSTATUS)0xc0000225, "gate_refusals_leave_no_context", "status %#lx", status );
    }

    /* the full-trust context (TokenWinePackageFullTrust): the runner gives the application the lines
     * "fulltrust Probe probe.exe" and "fulltrust Probe probe.exe Sync=/sync now" */
    {
        WCHAR other_case[512], *bang;
        HANDLE ft, lowbox = NULL;
        SID_IDENTIFIER_AUTHORITY app_authority = { { 0, 0, 0, 0, 0, 15 } };
        PSID package_sid = NULL;

        for (i = 5; i < argc; i++)
        {
            char name[64];

            snprintf( name, sizeof(name), "fulltrust_corrupt_record_%d", i - 4 );
            ft = duplicate_token( TokenPrimary );
            status = set_fulltrust( ft, argv[i], L"" );
            /* argv[6] is the control: a good record without full-trust lines */
            check( status == (NTSTATUS)(i == 6 ? 0xc000000d : 0xc0000102), name, "%ls: status %#lx", argv[i], status );
            CloseHandle( ft );
        }

        ft = duplicate_token( TokenPrimary );
        status = NtSetInformationToken( ft, TOKEN_WINE_PACKAGE_FULLTRUST, argv[1], wcslen( argv[1] ) * sizeof(WCHAR) );
        check( status == (NTSTATUS)0xc000000d, "fulltrust_without_group_separator", "status %#lx", status );
        /* an odd length: ntdll refuses it; the server refuses an odd AUMID length on its own (not reachable from here,
         * ntdll always splits at a WCHAR) */
        {
            WCHAR odd[512] = { 0 };

            wcsncpy( odd, argv[1], 500 );
            odd[wcslen( odd ) + 1] = 'x';   /* AUMID, NUL, group "x", cut one byte short */
            status = NtSetInformationToken( ft, TOKEN_WINE_PACKAGE_FULLTRUST, odd, (wcslen( odd ) + 2) * sizeof(WCHAR) - 1 );
        }
        check( status == (NTSTATUS)0xc000000d, "fulltrust_odd_length", "status %#lx", status );
        status = set_fulltrust( ft, argv[1], L"sync" );
        check( status == (NTSTATUS)0xc000000d, "fulltrust_group_other_case", "status %#lx", status );
        status = set_fulltrust( ft, argv[1], L"NoSuchGroup" );
        check( status == (NTSTATUS)0xc000000d, "fulltrust_unknown_group", "status %#lx", status );
        status = set_fulltrust( ft, L"WineExplorer.NoSuchPackage_0000000000000!App", L"" );
        check( status == (NTSTATUS)0xc0000225, "fulltrust_unknown_package", "status %#lx", status );
        status = NtQueryInformationToken( ft, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
        check( status == (NTSTATUS)0xc0000225, "fulltrust_failures_leave_no_context", "status %#lx", status );

        status = set_fulltrust( ft, argv[1], L"Sync" );
        check( !status, "fulltrust_group", "status %#lx", status );
        check( context_field_is( ft, 0, argv[2] ), "fulltrust_group_package", "wrong full name" );
        check( context_field_is( ft, 2, L"Probe" ), "fulltrust_group_application", "wrong application id" );
        check( context_field_is( ft, 4, L"probe.exe" ), "fulltrust_group_executable", "wrong executable" );
        check( context_field_is( ft, 5, L"Windows.FullTrustApplication" ), "fulltrust_entry_point", "wrong entry point" );
        status = set_fulltrust( ft, argv[1], L"" );
        check( status == (NTSTATUS)0xc0000022, "fulltrust_context_is_immutable", "status %#lx", status );
        ran = run_with_token( ft, argv[4], L"/c exit 0", &error, &exit_code );
        check( !ran || exit_code != 0, "fulltrust_other_image_refused", "ran %d, exit code %#lx", ran, exit_code );
        CloseHandle( ft );

        /* the application id in another case: the caller's casing, as Windows gives it, and the record's line */
        wcscpy( other_case, argv[1] );
        if ((bang = wcschr( other_case, '!' ))) _wcslwr( bang + 1 );
        ft = duplicate_token( TokenPrimary );
        status = set_fulltrust( ft, other_case, L"" );
        check( !status && context_field_is( ft, 2, L"probe" ) && context_field_is( ft, 4, L"probe.exe" ),
               "fulltrust_application_other_case", "status %#lx", status );
        swprintf( args, ARRAYSIZE(args), L"positive C:\\u1out\\fulltrust-token.txt %ls", argv[2] );
        ran = run_with_token( ft, argv[3], args, &error, &exit_code );
        check( ran && !exit_code, "fulltrust_image_keeps_identity", "ran %d, error %lu, exit code %#lx", ran, error,
               exit_code );
        CloseHandle( ft );

        /* the process token and impersonation tokens stay refused; an AppContainer token too */
        OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &process_token );
        status = set_fulltrust( process_token, argv[1], L"" );
        check( status == (NTSTATUS)0xc0000022, "fulltrust_own_process_token_refused", "status %#lx", status );
        CloseHandle( process_token );
        ft = duplicate_token( TokenImpersonation );
        status = set_fulltrust( ft, argv[1], L"" );
        check( status == (NTSTATUS)0xc0000022, "fulltrust_impersonation_token_refused", "status %#lx", status );
        CloseHandle( ft );
        ft = duplicate_token( TokenPrimary );
        AllocateAndInitializeSid( &app_authority, 8, 2, 1, 2, 3, 4, 5, 6, 7, &package_sid );
        status = NtCreateLowBoxToken( &lowbox, ft, TOKEN_ALL_ACCESS, NULL, package_sid, 0, NULL, 0, NULL );
        if (!status)
        {
            status = set_fulltrust( lowbox, argv[1], L"" );
            check( status == (NTSTATUS)0xc0000022, "fulltrust_appcontainer_token_refused", "status %#lx", status );
            CloseHandle( lowbox );
        }
        else check( 0, "fulltrust_appcontainer_token_refused", "no lowbox token: status %#lx", status );
        FreeSid( package_sid );
        CloseHandle( ft );
    }

    /* a symbolic link in a middle component of a package path (the runner sets the names: LINK_CONTROL a package in
     * a real directory, LINK_APP the same layout reached through a linked directory, LINK_FT an application whose
     * full-trust executable is "sub\ft.exe" with sub a link; its application App2 has the same file through
     * "real\ft.exe") */
    {
        WCHAR control[256], via_link[256], ft_aumid[256], ft_control[260];
        HANDLE t;

        if (GetEnvironmentVariableW( L"LINK_CONTROL", control, ARRAYSIZE(control) ) &&
            GetEnvironmentVariableW( L"LINK_APP", via_link, ARRAYSIZE(via_link) ) &&
            GetEnvironmentVariableW( L"LINK_FT", ft_aumid, ARRAYSIZE(ft_aumid) ))
        {
            t = duplicate_token( TokenPrimary );
            status = set_package( t, control );
            check( !status, "link_control_real_directories", "%ls: status %#lx", control, status );
            CloseHandle( t );
            t = duplicate_token( TokenPrimary );
            status = set_package( t, via_link );
            check( status == (NTSTATUS)0xc0000034, "link_middle_component_app_refused", "%ls: status %#lx", via_link, status );
            CloseHandle( t );
            t = duplicate_token( TokenPrimary );
            status = set_package( t, ft_aumid );
            check( !status, "link_fulltrust_application_itself", "%ls: status %#lx", ft_aumid, status );
            CloseHandle( t );
            t = duplicate_token( TokenPrimary );
            status = set_fulltrust( t, ft_aumid, L"" );
            check( status == (NTSTATUS)0xc0000034, "link_middle_component_fulltrust_refused", "status %#lx", status );
            CloseHandle( t );
            swprintf( ft_control, ARRAYSIZE(ft_control), L"%ls2", ft_aumid );
            t = duplicate_token( TokenPrimary );
            status = set_fulltrust( t, ft_control, L"" );
            check( !status, "link_fulltrust_control_real_directory", "status %#lx", status );
            CloseHandle( t );
        }
        else check( 0, "link_tests", "LINK_CONTROL, LINK_APP or LINK_FT not set" );
    }

    /* the real application: the context comes from the catalog and cannot be replaced */
    status = set_package( token, argv[1] );
    check( !status, "registered_application", "status %#lx", status );
    memset( &info, 0, sizeof(info) );
    status = NtQueryInformationToken( token, TOKEN_WINE_PACKAGE, &info, sizeof(info), &size );
    check( !status && info.full_name_len == wcslen( argv[2] ) * sizeof(WCHAR) &&
           !memcmp( info.data, argv[2], info.full_name_len ), "context_from_catalog", "status %#lx", status );
    status = set_package( token, argv[1] );
    check( status == (NTSTATUS)0xc0000022, "context_is_immutable", "status %#lx", status );

    /* a process started with it from another image does not run */
    ran = run_with_token( token, argv[4], L"/c exit 0", &error, &exit_code );
    check( !ran || exit_code != 0, "other_image_refused", "ran %d, exit code %#lx", ran, exit_code );
    printf( "INFO other_image: ran %d, error %lu, exit code %#lx\n", ran, error, exit_code );

    /* the application's own executable does, and gets the identity (it checks it itself) */
    swprintf( args, ARRAYSIZE(args), L"positive C:\\u1out\\direct-token.txt %ls", argv[2] );
    ran = run_with_token( token, argv[3], args, &error, &exit_code );
    printf( "INFO application_image: ran %d, error %lu, exit code %#lx\n", ran, error, exit_code );
    check( ran && !exit_code, "application_image_keeps_identity", "ran %d, error %lu, exit code %#lx", ran, error,
           exit_code );
    CloseHandle( token );

    return failures ? 1 : 0;
}
