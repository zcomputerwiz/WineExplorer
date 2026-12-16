/*
 * How the generic rights of a descriptor given to a kernel object read back (BXSRV-1)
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
 * Usage: probe-generic-aces
 * Creates one object of each type with the descriptor below and prints its entries, then sets the same descriptor again and
 * prints the entries if they differ from the first ones. Nothing is left behind.
 * The entries for BO and PU ask for every specific and standard right, and for every bit that is not a generic right: what is
 * stored shows which rights the type has.
 */

#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>

NTSTATUS NTAPI NtCreateDirectoryObject( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES * );
NTSTATUS NTAPI NtCreateKeyedEvent( HANDLE *, ACCESS_MASK, const OBJECT_ATTRIBUTES *, ULONG );

/* @ is the user, who needs an entry of their own so that every object can be opened again */
static const WCHAR sddl[] = L"D:P(D;;GR;;;BG)(D;;0x1;;;BG)(D;;0x2;;;BG)(A;;GA;;;@)(A;;GR;;;WD)(A;;GW;;;AU)(A;;GX;;;BU)"
                            L"(A;;0x1;;;BA)(A;;0x80000002;;;IU)(A;OICIIO;GA;;;SY)(A;CI;GR;;;SY)"
                            L"(A;;0x1fffff;;;BO)(A;;0xfffffff;;;PU)";

typedef NTSTATUS (NTAPI *create3)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES * );
typedef NTSTATUS (NTAPI *create4)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, ULONG );
typedef NTSTATUS (NTAPI *create_link)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, UNICODE_STRING * );
typedef NTSTATUS (NTAPI *create_reserve)( HANDLE *, OBJECT_ATTRIBUTES *, ULONG );
typedef NTSTATUS (NTAPI *create_port)( HANDLE *, OBJECT_ATTRIBUTES *, void * );

static WCHAR me[200];
static PSECURITY_DESCRIPTOR sd;
static SECURITY_ATTRIBUTES sa = { sizeof(sa) };

static PSECURITY_DESCRIPTOR make_sd( const WCHAR *in )
{
    WCHAR text[1500], *out = text;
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

static void read_aces( HANDLE handle, char *out )
{
    BYTE buffer[2048];
    SECURITY_DESCRIPTOR_CONTROL control;
    BOOL present, def;
    DWORD size, rev, i;
    ACL *acl;
    ACCESS_ALLOWED_ACE *ace;

    if (!GetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, buffer, sizeof(buffer), &size ))
    {
        sprintf( out, " unreadable, error %lu", GetLastError() );
        return;
    }
    GetSecurityDescriptorControl( buffer, &control, &rev );
    GetSecurityDescriptorDacl( buffer, &present, &acl, &def );
    out += sprintf( out, " control %04x", control );
    if (!present || !acl) { sprintf( out, " no DACL" ); return; }
    for (i = 0; i < acl->AceCount; i++)
    {
        GetAce( acl, i, (void **)&ace );
        out += sprintf( out, " %s%02x:%08lx", ace->Header.AceType ? "D" : "A", ace->Header.AceFlags, ace->Mask );
    }
}

static void test( const char *name, HANDLE handle, DWORD error )
{
    char created[1000], set[1000];

    printf( "%s:", name );
    if (!handle || handle == INVALID_HANDLE_VALUE) { printf( " not created, error %#lx\n", error ); return; }
    read_aces( handle, created );
    printf( "%s\n", created );
    if (!SetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, sd )) printf( "  set: error %lu\n", GetLastError() );
    else
    {
        read_aces( handle, set );
        if (strcmp( created, set )) printf( "  set:%s\n", set );
        else printf( "  set: the same\n" );
    }
}

int main( void )
{
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    WCHAR *str, path[MAX_PATH], file[MAX_PATH];
    HANDLE token, handle;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    OBJECT_ATTRIBUTES attr;
    NTSTATUS status;
    DWORD size;
    HKEY key = 0;
    HDESK desk;
    HWINSTA winsta;
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
    UNICODE_STRING target;

    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token );
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &str );
    lstrcpyW( me, str );
    if (!(sd = make_sd( sddl ))) return 1;
    sa.lpSecurityDescriptor = sd;
    InitializeObjectAttributes( &attr, NULL, 0, 0, sd );

#define CREATE( name, call ) do { SetLastError( 0 ); handle = (HANDLE)(call); test( name, handle, GetLastError() ); CloseHandle( handle ); } while (0)
    CREATE( "event", CreateEventW( &sa, TRUE, FALSE, NULL ) );
    CREATE( "mutex", CreateMutexW( &sa, FALSE, NULL ) );
    CREATE( "semaphore", CreateSemaphoreW( &sa, 0, 1, NULL ) );
    CREATE( "timer", CreateWaitableTimerW( &sa, FALSE, NULL ) );
    CREATE( "section", CreateFileMappingW( INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, 4096, NULL ) );
    CREATE( "job", CreateJobObjectW( &sa, NULL ) );
    CREATE( "pipe", CreateNamedPipeW( L"\\\\.\\pipe\\bxsrv1-probe", PIPE_ACCESS_DUPLEX | WRITE_DAC, 0, 1, 0, 0, 0, &sa ) );
#undef CREATE
    status = NtCreateDirectoryObject( &handle, READ_CONTROL | WRITE_DAC, &attr );
    test( "directory object", status ? 0 : handle, status );
    status = NtCreateKeyedEvent( &handle, READ_CONTROL | WRITE_DAC, &attr, 0 );
    test( "keyed event", status ? 0 : handle, status );
    if (!DuplicateTokenEx( token, MAXIMUM_ALLOWED, &sa, SecurityImpersonation, TokenImpersonation, &handle )) handle = 0;
    test( "token", handle, GetLastError() );

    GetModuleFileNameW( NULL, path, MAX_PATH );
    if (CreateProcessW( path, NULL, &sa, &sa, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi ))
    {
        test( "process", pi.hProcess, 0 );
        test( "thread", pi.hThread, 0 );
        TerminateProcess( pi.hProcess, 0 );
    }
    else printf( "process: not created, error %lu\n", GetLastError() );

    status = RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\bxsrv1-probe", 0, NULL, REG_OPTION_VOLATILE,
                              READ_CONTROL | WRITE_DAC | DELETE, &sa, &key, NULL );
    test( "key", key, status );
    RegDeleteKeyW( HKEY_CURRENT_USER, L"Software\\bxsrv1-probe" );

    GetTempPathW( MAX_PATH, path );
    GetTempFileNameW( path, L"bx1", 0, file );
    DeleteFileW( file );
    handle = CreateFileW( file, READ_CONTROL | WRITE_DAC | DELETE, 7, &sa, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, 0 );
    test( "file", handle, GetLastError() );
    CloseHandle( handle );

    desk = CreateDesktopW( L"bxsrv1-probe", NULL, NULL, 0, READ_CONTROL | WRITE_DAC | DESKTOP_CREATEWINDOW, &sa );
    test( "desktop", desk, GetLastError() );

    winsta = CreateWindowStationW( NULL, 0, READ_CONTROL | WRITE_DAC, &sa );
    test( "window station", winsta, GetLastError() );
    handle = CreateMailslotW( L"\\\\.\\mailslot\\bxsrv1-probe", 0, 0, &sa );
    test( "mailslot", handle, GetLastError() );

#define ACCESS (READ_CONTROL | WRITE_DAC)
#define CREATE( name, type, func, ... ) do { type p = (type)GetProcAddress( ntdll, func ); handle = 0; \
        status = p ? p( &handle, __VA_ARGS__ ) : (NTSTATUS)0xc0000002; test( name, status ? 0 : handle, status ); } while (0)
    CREATE( "completion port", create4, "NtCreateIoCompletion", ACCESS, &attr, 0 );
    CREATE( "completion packet", create3, "NtCreateWaitCompletionPacket", ACCESS, &attr );
    CREATE( "debug object", create4, "NtCreateDebugObject", ACCESS, &attr, 0 );
    RtlInitUnicodeString( &target, L"\\BaseNamedObjects\\bxsrv1-probe" );
    CREATE( "symbolic link", create_link, "NtCreateSymbolicLinkObject", ACCESS, &attr, &target );
    CREATE( "apc reserve", create_reserve, "NtAllocateReserveObject", &attr, 0 );
    CREATE( "completion reserve", create_reserve, "NtAllocateReserveObject", &attr, 1 );
    CREATE( "alpc port", create_port, "NtAlpcCreatePort", &attr, NULL );
#undef CREATE
    return 0;
}
