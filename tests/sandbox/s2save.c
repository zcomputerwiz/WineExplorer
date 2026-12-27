/*
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Lab probe (sandbox checks, reviewer's S2): one Low program saves a file over the old one again and again (a new file,
 * then MoveFileEx over it, as editors save), another Low program reads it meanwhile. Counts what the reader gets.
 * s2save.exe parent N        the parent: makes the file, starts both as Low children, prints their counts
 * s2save.exe late N          the same without the file, the reader started first (the start race on purpose)
 * s2save.exe writer|reader N  a child
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shlobj.h>

static char dir[MAX_PATH];

static void child_writer( int n )
{
    char path[MAX_PATH], tmp[MAX_PATH], data[4096];
    int i, fails = 0, cfails = 0;
    DWORD w, last = 0, clast = 0;
    HANDLE h;

    sprintf( path, "%s\\s2-saved.txt", dir );
    sprintf( tmp, "%s\\s2-saved.tmp", dir );
    for (i = 0; i < n; i++)
    {
        memset( data, 'a' + i % 26, sizeof(data) );
        h = CreateFileA( tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
        if (h == INVALID_HANDLE_VALUE) { cfails++; clast = GetLastError(); continue; }
        WriteFile( h, data, sizeof(data), &w, NULL );
        CloseHandle( h );
        if (!MoveFileExA( tmp, path, MOVEFILE_REPLACE_EXISTING )) { fails++; last = GetLastError(); }
    }
    printf( "writer: %d saves, MoveFileEx failed %d (last %lu), CreateFile failed %d (last %lu)\n", n, fails, last, cfails, clast );
}

static void child_reader( int n )
{
    char path[MAX_PATH], data[4096];
    int i, ok = 0, denied = 0, notfound = 0, sharing = 0, other = 0, last = 0, nf_first = -1, nf_last = -1, first_read = -1;
    DWORD r;
    HANDLE h;

    sprintf( path, "%s\\s2-saved.txt", dir );
    for (i = 0; i < n; i++)
    {
        h = CreateFileA( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
        if (h == INVALID_HANDLE_VALUE)
        {
            DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED) denied++;
            else if (err == ERROR_FILE_NOT_FOUND) { notfound++; if (nf_first < 0) nf_first = i; nf_last = i; }
            else if (err == ERROR_SHARING_VIOLATION) sharing++;
            else { other++; last = err; }
            continue;
        }
        ReadFile( h, data, sizeof(data), &r, NULL );
        CloseHandle( h );
        if (first_read < 0) first_read = i;
        ok++;
    }
    printf( "reader: %d opens: read %d, denied %d, not found %d (opens %d to %d; first read at %d), sharing %d, other %d (last %d)\n",
            n, ok, denied, notfound, nf_first, nf_last, first_read, sharing, other, last );
}

static HANDLE start_low( const char *self, const char *args )
{
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL label = {{0}};
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    HANDLE primary, token;
    char cmd[MAX_PATH + 64];
    PSID low;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY, &primary ))
        return NULL;
    DuplicateTokenEx( primary, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &token );
    CloseHandle( primary );
    AllocateAndInitializeSid( &authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low );
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    SetTokenInformation( token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( low ) );
    FreeSid( low );
    sprintf( cmd, "\"%s\" %s", self, args );
    if (!CreateProcessAsUserA( token, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi ))
    {
        printf( "CreateProcessAsUser failed, error %lu\n", GetLastError() );
        CloseHandle( token );
        return NULL;
    }
    CloseHandle( token );
    CloseHandle( pi.hThread );
    return pi.hProcess;
}

int main( int argc, char **argv )
{
    char self[MAX_PATH], args[64];
    HANDLE w, r;
    int n = argc > 2 ? atoi( argv[2] ) : 5000;

    if (FAILED( SHGetFolderPathA( NULL, CSIDL_PROFILE, NULL, 0, dir ) )) return 1;
    strcat( dir, "\\AppData\\LocalLow" );
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc > 1 && !strcmp( argv[1], "writer" )) { child_writer( n ); return 0; }
    if (argc > 1 && !strcmp( argv[1], "reader" )) { child_reader( n * 4 ); return 0; }

    GetModuleFileNameA( NULL, self, sizeof(self) );
    {
        char path[MAX_PATH];
        HANDLE h;
        DWORD wr;

        sprintf( path, "%s\\s2-saved.txt", dir );
        DeleteFileA( path );
        if (argc > 1 && !strcmp( argv[1], "late" ))  /* the start race on purpose: no file yet, the reader first */
        {
            sprintf( args, "reader %d", n );
            r = start_low( self, args );
            Sleep( 300 );
            sprintf( args, "writer %d", n );
            w = start_low( self, args );
            goto wait;
        }
        /* The file exists before either child starts, so that "not found" can only come from the opens. Without it the
         * reader may open before the writer's first save and count "not found" for a file that is not there yet: the
         * probe's own start race, not the checks. Windows 11 and Wine both give 8000 of 8000 "not found" in "late" mode,
         * and Wine none when the file is made first (also with openat2 forced to ENOENT: those end as access denied). */
        h = CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
        if (h != INVALID_HANDLE_VALUE) { WriteFile( h, "x", 1, &wr, NULL ); CloseHandle( h ); }
    }
    sprintf( args, "writer %d", n );
    w = start_low( self, args );
    sprintf( args, "reader %d", n );
    r = start_low( self, args );
wait:
    if (w) WaitForSingleObject( w, 600000 );
    if (r) WaitForSingleObject( r, 600000 );
    printf( "parent: done\n" );
    return 0;
}
