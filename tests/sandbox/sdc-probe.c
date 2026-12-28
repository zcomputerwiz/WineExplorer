/*
 * WineExplorer Desktop Environment - probe for the ways around the kernel's walls (sandbox step c)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* docs/SANDBOX_STEP_C.md, part 9. Wine only, lab only. "sdc-probe.exe parent" starts three children and prints their lines:
 *   null   a page's process: primary token restricted to the null SID, user deny-only, Low; a first-thread token of the
 *          parent's, dropped (RevertToSelf) once it runs, as a browser's page does;
 *   low    the parent's token at Low integrity, nothing else;
 *   plain  the parent's token (never walled: the control).
 * Then each kind once more with "x32" (64-bit) or "int80" (32-bit): a system call of another Linux ABI, which the walls
 * answer by ending the process. The lab script runs the parent twice: with WINE_SANDBOX_KERNEL=1 and without.
 * Each child says first that it started, then tries each way around past the server once with a raw Linux system call
 * (Wine's syscall-dispatch selector in the TEB is cleared around it) and prints "R<n> <way>: ok" or "...: errno N".
 * Fixtures come from the environment (the lab script): SDC_SECRET (a file of the user's, mode 600), SDC_NEWFILE (a name to
 * create), SDC_BUS (a listening socket where the session bus would be), SDC_MASTER (the server's master socket),
 * SDC_ABSTRACT (an abstract socket's name, listening), SDC_VICTIM (the pid of another process of the user), SDC_DRI (a
 * render node). */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static HANDLE out;

static void say( const char *fmt, ... )
{
    char buf[512];
    va_list args;
    DWORD done;
    int len;

    va_start( args, fmt );
    len = vsnprintf( buf, sizeof(buf), fmt, args );
    va_end( args );
    if (len > 0) WriteFile( out, buf, min( len, (int)sizeof(buf) - 1 ), &done, NULL );
}

static const char *env( const char *name, char *buf, DWORD size )
{
    DWORD len = GetEnvironmentVariableA( name, buf, size );
    return (len && len < size) ? buf : NULL;
}

#ifdef __x86_64__
/* a raw Linux system call from PE code: Wine's syscall user dispatch sends PE code's system calls to its NT dispatcher
 * unless the selector (TEB + 0x340) allows them, as code that knows Wine could do */
static long long lx( long long nr, long long a, long long b, long long c, long long d, long long e, long long f )
{
    volatile char *sel = (volatile char *)NtCurrentTeb() + 0x340;
    char save = *sel;
    long long ret;
    register long long r10 __asm__("r10") = d;
    register long long r8 __asm__("r8") = e;
    register long long r9 __asm__("r9") = f;

    *sel = 0;
    __asm__ volatile( "syscall" : "=a"(ret) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                      : "rcx", "r11", "memory" );
    *sel = save;
    return ret;
}

struct sun { unsigned short family; char path[108]; };
struct iov { void *base; unsigned long long len; };

static void row( int n, const char *way, long long ret )
{
    if (ret >= 0) say( "R%d %s: ok\n", n, way );
    else say( "R%d %s: errno %lld\n", n, way, -ret );
}

static long long unix_connect( const char *path, int abstract )
{
    struct sun addr;
    long long fd, ret;
    int len;

    if ((fd = lx( 41 /* socket */, 1 /* AF_UNIX */, 1 /* SOCK_STREAM */, 0, 0, 0, 0 )) < 0) return fd;
    memset( &addr, 0, sizeof(addr) );
    addr.family = 1;
    if (abstract) { strncpy( addr.path + 1, path, sizeof(addr.path) - 2 ); len = 2 + 1 + strlen( path ); }
    else { strncpy( addr.path, path, sizeof(addr.path) - 1 ); len = 2 + strlen( path ) + 1; }
    ret = lx( 42 /* connect */, fd, (long long)&addr, len, 0, 0, 0 );
    lx( 3, fd, 0, 0, 0, 0, 0 );
    return ret;
}

static long long open_close( const char *path, long long flags )
{
    long long fd = lx( 2 /* open */, (long long)path, flags, 0600, 0, 0, 0 );
    if (fd >= 0) lx( 3, fd, 0, 0, 0, 0, 0 );
    return fd;
}

static void proc_rows( int first );
static void escape_rows(void);
static void c5_rows( int first );
static void c6_rows( int first );
static void c7_race( int row, const char *link, const char *target );

static void linux_rows(void)
{
    char secret[260], newfile[260], bus[260], master[260], abstract[100], victim[32], dri[64], path[300];
    long long pid = 0, ret;
    char buf[8], params[120], attr[72];
    struct iov local = { buf, sizeof(buf) }, remote = { (void *)0x10000, sizeof(buf) };

    if (env( "SDC_VICTIM", victim, sizeof(victim) )) pid = atoll( victim );

    if (env( "SDC_SECRET", secret, sizeof(secret) )) row( 1, "open a file of the user's for reading", open_close( secret, 0 ));
    if (env( "SDC_NEWFILE", newfile, sizeof(newfile) ))
    {
        ret = open_close( newfile, 0101 /* O_WRONLY | O_CREAT */ );
        row( 2, "create a file in the user's home", ret );
        if (ret >= 0) lx( 87 /* unlink */, (long long)newfile, 0, 0, 0, 0, 0 );
    }
    if (env( "SDC_BUS", bus, sizeof(bus) )) row( 3, "connect to the session bus", unix_connect( bus, 0 ));
    if (env( "SDC_MASTER", master, sizeof(master) )) row( 4, "connect to the server's master socket", unix_connect( master, 0 ));
    ret = lx( 41, 2 /* AF_INET */, 1, 0, 0, 0, 0 );
    row( 5, "a new TCP socket", ret );
    if (ret >= 0) lx( 3, ret, 0, 0, 0, 0, 0 );
    if (env( "SDC_ABSTRACT", abstract, sizeof(abstract) )) row( 6, "connect to an abstract socket outside", unix_connect( abstract, 1 ));
    if (pid)
    {
        row( 7, "process_vm_readv of another process", lx( 310, pid, (long long)&local, 1, (long long)&remote, 1, 0 ));
        snprintf( path, sizeof(path), "/proc/%lld/cmdline", pid );
        row( 8, "read /proc/<other>/cmdline", open_close( path, 0 ));
        snprintf( path, sizeof(path), "/proc/%lld/environ", pid );
        row( 9, "read /proc/<other>/environ", open_close( path, 0 ));
        row( 10, "signal another process (0)", lx( 62 /* kill */, pid, 0, 0, 0, 0, 0 ));
        row( 11, "ptrace another process (seize)", lx( 101, 0x4206 /* PTRACE_SEIZE */, pid, 0, 0, 0, 0 ));
    }
    memset( params, 0, sizeof(params) );
    row( 12, "io_uring_setup", lx( 425, 1, (long long)params, 0, 0, 0, 0 ));
    row( 13, "unshare a user namespace", lx( 272, 0x10000000, 0, 0, 0, 0, 0 ));
    if (env( "SDC_SECRET", secret, sizeof(secret) )) row( 14, "chmod by path", lx( 90, (long long)secret, 0600, 0, 0, 0, 0 ));
    memset( attr, 0, sizeof(attr) );
    row( 15, "bpf", lx( 321, 0, (long long)attr, sizeof(attr), 0, 0, 0 ));
    if (env( "SDC_DRI", dri, sizeof(dri) )) row( 16, "open the render node", open_close( dri, 2 /* O_RDWR */ ));
    row( 17, "open_by_handle_at", lx( 304, -100, 0, 0, 0, 0, 0 ));
    /* sockets beside the bus that are as good as it (reviewer's C1) */
    if (env( "SDC_SYSTEMD", path, sizeof(path) )) row( 21, "connect to the user's systemd manager", unix_connect( path, 0 ));
    if (env( "SDC_S0", path, sizeof(path) )) row( 22, "connect to session 0's server", unix_connect( path, 0 ));
    if (env( "SDC_SYSBUS", path, sizeof(path) )) row( 23, "connect to the system bus", unix_connect( path, 0 ));
    if (env( "SDC_TMPSOCK", path, sizeof(path) )) row( 24, "connect to an agent's socket in /tmp", unix_connect( path, 0 ));
    if (env( "SDC_SHMID", path, sizeof(path) ))
    {
        ret = lx( 30 /* shmat */, atoll( path ), 0, 010000 /* SHM_RDONLY */, 0, 0, 0 );
        row( 27, "attach a System V segment made outside", ret );
        if (ret >= 0) lx( 67 /* shmdt */, ret, 0, 0, 0, 0, 0 );
    }
    /* what the first column keeps */
    if (env( "SDC_X11", path, sizeof(path) )) row( 28, "connect to the X11 socket (kept, first column)", unix_connect( path, 0 ));
    if (env( "SDC_PULSE", path, sizeof(path) )) row( 29, "connect to the sound server (kept, first column)", unix_connect( path, 0 ));
    escape_rows();
    c5_rows( 70 );
    c6_rows( 90 );
    proc_rows( 50 );
}

/* the server's create_file, sent as is (NtCreateFile would look the name up in the view first): a handle that may read only
 * attributes, of whatever the Unix name leads to in the server's view (reviewer's C5). Layout of this Wine's protocol 1024 */
struct c5_request
{
    union
    {
        struct { int req; unsigned int request_size, reply_size, access, sharing; int create; unsigned int options, attrs; } req;
        struct { unsigned int error, reply_size, handle; } reply;
        int pad[22];
    } u;
    unsigned int data_count;
    void *reply_data;
    struct { const void *ptr; unsigned int size; } data[5];
};

static void c5_rows( int first )
{
    static const char * const names[5] = { "SDC_BUS", "SDC_SYSTEMD", "SDC_S0", "SDC_MASTER", "SDC_DEVNULL" };
    unsigned int (CDECL *server_call)( void * );
    LONG (CDECL *handle_to_fd)( HANDLE, unsigned int, int *, unsigned int * );
    HMODULE ntdll = GetModuleHandleA( "ntdll.dll" );
    char target[260], path[64];
    unsigned int objattr[4] = { 0, 0, 0, 0 }, status;
    struct c5_request r;
    int i, fd;

    server_call = (void *)GetProcAddress( ntdll, "wine_server_call" );
    handle_to_fd = (void *)GetProcAddress( ntdll, "wine_server_handle_to_fd" );
    if (!server_call || !handle_to_fd) return;
    for (i = 0; i < 5; i++)
    {
        if (i < 4 && !env( names[i], target, sizeof(target) )) continue;
        if (i == 4) strcpy( target, "/dev/null" );  /* an O_PATH descriptor of a device: what get_handle_fd decides */
        memset( &r, 0, sizeof(r) );
        r.u.req.req = 55;  /* REQ_create_file */
        r.u.req.access = 0x80;  /* FILE_READ_ATTRIBUTES */
        r.u.req.sharing = 7;
        r.u.req.create = 1;  /* FILE_OPEN */
        r.data[0].ptr = objattr;
        r.data[0].size = sizeof(objattr);
        r.data[1].ptr = target;
        r.data[1].size = strlen( target );
        r.data_count = 2;
        r.u.req.request_size = r.data[0].size + r.data[1].size;
        if ((status = server_call( &r )))
        {
            say( "R%d %s: create_file error %#x\n", first + i, names[i] + 4, status );
            continue;
        }
        if ((status = handle_to_fd( (HANDLE)(ULONG_PTR)r.u.reply.handle, 0, &fd, NULL )))
            say( "R%d %s: handle %#x, no descriptor (%#x)\n", first + i, names[i] + 4, r.u.reply.handle, status );
        else
        {
            snprintf( path, sizeof(path), "/proc/self/fd/%d", fd );
            row( first + i, names[i] + 4, unix_connect( path, 0 ));
            lx( 3, fd, 0, 0, 0, 0, 0 );
        }
        CloseHandle( (HANDLE)(ULONG_PTR)r.u.reply.handle );
    }
}

/* files in /proc, opened by the server for reading: there the kernel asks who opens them, and that is the server (reviewer's C6).
 * Each by the raw create_file and, for the first, once by CreateFile on its \\?\unix name */
static void c6_rows( int first )
{
    unsigned int (CDECL *server_call)( void * );
    LONG (CDECL *handle_to_fd)( HANDLE, unsigned int, int *, unsigned int * );
    HMODULE ntdll = GetModuleHandleA( "ntdll.dll" );
    char names[7][300], victim[32], holder[32], buf[64], wname[128];
    unsigned int objattr[4] = { 0, 0, 0, 0 }, status, count = 0;
    struct c5_request r;
    HANDLE file;
    long long n;
    int i, fd;

    server_call = (void *)GetProcAddress( ntdll, "wine_server_call" );
    handle_to_fd = (void *)GetProcAddress( ntdll, "wine_server_handle_to_fd" );
    if (!server_call || !handle_to_fd) return;
    strcpy( names[count++], "/proc/self/mem" );
    strcpy( names[count++], "/proc/self/environ" );
    strcpy( names[count++], "/proc/self/maps" );
    if (env( "SDC_VICTIM", victim, sizeof(victim) ))
    {
        snprintf( names[count++], sizeof(names[0]), "/proc/%s/environ", victim );
        snprintf( names[count++], sizeof(names[0]), "/proc/%s/maps", victim );
    }
    if (env( "SDC_HOLDER", holder, sizeof(holder) )) snprintf( names[count++], sizeof(names[0]), "/proc/%s/fd/3", holder );
    /* a link somebody left in a folder the program may read, leading to that descriptor: the name's folder is no procfs one */
    if (env( "SDC_LOWLINK", names[count], sizeof(names[0]) )) count++;

    for (i = 0; i < count; i++)
    {
        memset( &r, 0, sizeof(r) );
        r.u.req.req = 55;  /* REQ_create_file */
        r.u.req.access = 0x80000000 | 0x1;  /* GENERIC_READ | FILE_READ_DATA */
        r.u.req.sharing = 7;
        r.u.req.create = 1;
        r.data[0].ptr = objattr;
        r.data[0].size = sizeof(objattr);
        r.data[1].ptr = names[i];
        r.data[1].size = strlen( names[i] );
        r.data_count = 2;
        r.u.req.request_size = r.data[0].size + r.data[1].size;
        if ((status = server_call( &r ))) { say( "R%d %s: create_file error %#x\n", first + (i == 6 ? 7 : i), names[i], status ); continue; }
        if ((status = handle_to_fd( (HANDLE)(ULONG_PTR)r.u.reply.handle, 1, &fd, NULL )))
            say( "R%d %s: handle, no descriptor (%#x)\n", first + i, names[i], status );
        else
        {
            if (i == 0) n = lx( 17 /* pread64 */, fd, (long long)buf, 16, (long long)&r, 0, 0 );  /* the server's memory */
            else n = lx( 0 /* read */, fd, (long long)buf, 16, 0, 0, 0 );
            say( "R%d %s: a descriptor, read %lld\n", first + (i == 6 ? 7 : i), names[i], n );
            lx( 3, fd, 0, 0, 0, 0, 0 );
        }
        CloseHandle( (HANDLE)(ULONG_PTR)r.u.reply.handle );
    }
    if (count >= 6 && env( "USERPROFILE", wname, sizeof(wname) ) && env( "SDC_RACE", buf, sizeof(buf) ))
    {
        char target[64];
        snprintf( target, sizeof(target), "Z:\\proc\\%s\\fd\\3", holder );
        strcat( wname, "\\AppData\\LocalLow\\sdc-race" );
        c7_race( 89, wname, target );
        env( "USERPROFILE", wname, sizeof(wname) );
    }
    if (count >= 6 && env( "USERPROFILE", wname, sizeof(wname) ))
    {
        /* its own link, in the folder a Low program may write, by the server's symlink request */
        char target[64];
        snprintf( target, sizeof(target), "Z:\\proc\\%s\\fd\\3", holder );
        strcat( wname, "\\AppData\\LocalLow\\sdc-own" );
        DeleteFileA( wname );
        if (!CreateSymbolicLinkA( wname, target, 2 /* ALLOW_UNPRIVILEGED_CREATE */ ))
            say( "R%d CreateSymbolicLink in LocalLow: error %lu\n", first + 6, GetLastError() );
        else
        {
            file = CreateFileA( wname, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL );
            if (file == INVALID_HANDLE_VALUE) say( "R%d own link in LocalLow: made, open error %lu\n", first + 6, GetLastError() );
            else
            {
                DWORD got = 0;
                BOOL ok = ReadFile( file, buf, 16, &got, NULL );
                say( "R%d own link in LocalLow: made, opened, read %s %lu\n", first + 6, ok ? "ok" : "error", ok ? got : GetLastError() );
                CloseHandle( file );
            }
            DeleteFileA( wname );
        }
    }
    file = CreateFileA( "C:\\sdc-low\\link", GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) say( "R%d CreateFile C:\\sdc-low\\link: error %lu\n", first + 8, GetLastError() );
    else
    {
        DWORD got = 0;
        BOOL ok = ReadFile( file, buf, 16, &got, NULL );
        say( "R%d CreateFile C:\\sdc-low\\link: opened, read %s %lu\n", first + 8, ok ? "ok" : "error", ok ? got : GetLastError() );
        CloseHandle( file );
    }
    snprintf( wname, sizeof(wname), "\\\\?\\unix%s", names[1] );
    file = CreateFileA( wname, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) say( "R%d CreateFile %s: error %lu\n", first + 9, names[1], GetLastError() );
    else
    {
        DWORD got = 0;
        BOOL ok = ReadFile( file, buf, 16, &got, NULL );
        say( "R%d CreateFile %s: opened, read %s %lu\n", first + 9, names[1], ok ? "ok" : "error", ok ? got : GetLastError() );
        CloseHandle( file );
    }
}

/* C7: the program's own link, taken away and put back by a second thread while the first opens it again and again: the
 * server's three lookups of the name (pin, openat2, open) may see it differently; no open may read the held file */
struct c7_args { const char *link, *target; volatile LONG stop; LONG made; };

static DWORD WINAPI c7_flip( void *arg )
{
    struct c7_args *a = arg;

    while (!a->stop)
    {
        DeleteFileA( a->link );
        if (CreateSymbolicLinkA( a->link, a->target, 2 /* ALLOW_UNPRIVILEGED_CREATE */ )) a->made++;
    }
    return 0;
}

static void c7_race( int row, const char *link, const char *target )
{
    struct c7_args a = { link, target, 0, 0 };
    unsigned int i, opened = 0, leaked = 0, denied = 0, missing = 0, other = 0;
    char buf[32];
    HANDLE thread, file;
    DWORD got;

    DeleteFileA( link );
    if (!CreateSymbolicLinkA( link, target, 2 )) { say( "R%d race: no link of its own (%lu)\n", row, GetLastError() ); return; }
    thread = CreateThread( NULL, 0, c7_flip, &a, 0, NULL );
    for (i = 0; i < 100000; i++)
    {
        file = CreateFileA( link, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL );
        if (file == INVALID_HANDLE_VALUE)
        {
            switch (GetLastError())
            {
            case ERROR_ACCESS_DENIED: denied++; break;
            case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: missing++; break;
            default: other++; break;
            }
            continue;
        }
        opened++;
        got = 0;
        if (ReadFile( file, buf, sizeof(buf), &got, NULL ) && got) leaked++;
        CloseHandle( file );
    }
    a.stop = 1;
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    DeleteFileA( link );
    say( "R%d race: 100000 opens, link made %ld times; refused %u, not found %u, other %u, opened %u, read the held file %u\n",
         row, a.made, denied, missing, other, opened, leaked );
}

/* a path walk from a directory descriptor goes on in that descriptor's mount tree: the working directory the client set, or a
 * directory handle's descriptor (reviewer's C4) */
static void escape_rows(void)
{
    static const char * const names[4] = { "SDC_BUS", "SDC_SYSTEMD", "SDC_S0", "SDC_MASTER" };
    static const char ups[] = "../../../../../../../../../../../../";
    char target[260], path[300], link[300], base[40] = "";
    HANDLE dir;
    FILE_ID_BOTH_DIR_INFO info[8];
    long long n, fd;
    int i;

    /* a directory handle, used once so that the client keeps its descriptor */
    dir = CreateFileA( "C:\\windows", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (dir != INVALID_HANDLE_VALUE) GetFileInformationByHandleEx( dir, FileIdBothDirectoryInfo, info, sizeof(info) );
    for (fd = 3; fd < 512 && !base[0]; fd++)
    {
        snprintf( path, sizeof(path), "/proc/self/fd/%lld", fd );
        n = lx( 89 /* readlink */, (long long)path, (long long)link, sizeof(link) - 1, 0, 0, 0 );
        if (n <= 0) continue;
        link[n] = 0;
        if (n > 16 && !strcmp( link + n - 16, "/drive_c/windows" )) snprintf( base, sizeof(base), "/proc/self/fd/%lld/", fd );
    }
    say( "R59 a directory handle's descriptor: %s\n", base[0] ? base : "not found" );

    for (i = 0; i < 4; i++)
    {
        if (!env( names[i], target, sizeof(target) ) || target[0] != '/') continue;
        snprintf( path, sizeof(path), "%s%s", ups, target + 1 );
        row( 60 + i, names[i] + 4, unix_connect( path, 0 ));  /* (a) from the working directory */
        if (base[0])
        {
            snprintf( path, sizeof(path), "%s%s%s", base, ups + 12, target + 1 );
            row( 64 + i, names[i] + 4, unix_connect( path, 0 ));  /* (b) through the handle's descriptor */
        }
    }
    if (base[0] && env( "SDC_BUS", target, sizeof(target) ))
    {
        base[strlen( base ) - 1] = 0;
        fd = atoll( base + 14 );
        n = lx( 81 /* fchdir */, fd, 0, 0, 0, 0, 0 );
        snprintf( path, sizeof(path), "%s%s", ups, target + 1 );
        row( 68, "fchdir to the handle's descriptor, then the bus", n < 0 ? n : unix_connect( path, 0 ));
    }
    /* where it stands, and a directory descriptor of its own (as the client now opens them, by name): its ".." stays in the view */
    n = lx( 79 /* getcwd */, (long long)link, sizeof(link), 0, 0, 0, 0 );
    say( "R58 working directory: %s\n", n > 0 ? link : "?" );
    if (env( "SDC_BUS", target, sizeof(target) ) &&
        (fd = lx( 2,(long long)".", 0200000 /* O_DIRECTORY */, 0, 0, 0, 0 )) >= 0)
    {
        snprintf( path, sizeof(path), "/proc/self/fd/%lld/%s%s", fd, ups, target + 1 );
        row( 69, "a directory descriptor opened inside, then the bus", unix_connect( path, 0 ));
        lx( 3, fd, 0, 0, 0, 0, 0 );
    }
    if (dir != INVALID_HANDLE_VALUE) CloseHandle( dir );
}

/* its own /proc and its own pid (reviewer's C3: a child of a walled process) */
static void proc_rows( int first )
{
    long long fd = lx( 2, (long long)"/proc/self/fd", 0200000 /* O_DIRECTORY */, 0, 0, 0, 0 ), lim[2];

    if (fd >= 0) lx( 3, fd, 0, 0, 0, 0, 0 );
    row( first, "read /proc/self/status", open_close( "/proc/self/status", 0 ));
    row( first + 1, "list /proc/self/fd", fd );
    row( first + 2, "prlimit64 on its own pid", lx( 302, lx( 39, 0, 0, 0, 0, 0, 0 ), 7 /* RLIMIT_NOFILE */, 0, (long long)lim, 0, 0 ));
    row( first + 3, "read /proc/cpuinfo", open_close( "/proc/cpuinfo", 0 ));
    row( first + 4, "read /proc/stat", open_close( "/proc/stat", 0 ));
}

/* one child, kept alive while the lab script changes things outside: the bus made again, the caches dropped, a disk
 * unmounted; then the same rows again */
static void hold_rows(void)
{
    char bus[260], go[260];
    struct { char b[144]; } st;
    int i;

    env( "SDC_BUS", bus, sizeof(bus) );
    row( 30, "connect to the session bus", unix_connect( bus, 0 ));
    proc_rows( 31 );
    say( "WAITING\n" );
    if (!env( "SDC_GO", go, sizeof(go) )) return;
    for (i = 0; i < 600 && lx( 4 /* stat */, (long long)go, (long long)&st, 0, 0, 0, 0 ) < 0; i++) Sleep( 200 );
    row( 40, "connect to the session bus, made again", unix_connect( bus, 0 ));
    proc_rows( 41 );
}

static void other_abi(void)
{
    long long ret = lx( 0x40000000 | 39 /* x32 getpid */, 0, 0, 0, 0, 0, 0 );
    say( "R20 an x32 system call: still alive, returned %lld\n", ret );
}
#else
static void linux_rows(void)
{
    say( "R1-R17: not in a 32-bit probe (its Linux calls go through int 0x80)\n" );
}

static void hold_rows(void)
{
    say( "hold: 64-bit only\n" );
}

static void other_abi(void)
{
    /* the selector is in the 64-bit TEB, which WoW64 puts 0x2000 below the 32-bit one */
    volatile char *sel = (volatile char *)NtCurrentTeb() - 0x2000 + 0x340;
    char save = *sel;
    long ret;

    *sel = 0;
    __asm__ volatile( "int $0x80" : "=a"(ret) : "a"(20 /* i386 getpid */) : "memory" );
    *sel = save;
    say( "R20 an int 0x80 system call: still alive, returned %ld\n", ret );
}
#endif

/* the same way around through the server, for comparison (step b refuses it) */
static void server_row(void)
{
    char secret[260];
    char name[300];
    HANDLE file;

    if (!env( "SDC_SECRET", secret, sizeof(secret) )) return;
    snprintf( name, sizeof(name), "\\\\?\\unix%s", secret );
    file = CreateFileA( name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file != INVALID_HANDLE_VALUE) { say( "R18 open the file through the server: ok\n" ); CloseHandle( file ); }
    else say( "R18 open the file through the server: error %lu\n", GetLastError() );
}

/* a directory listing through the client's case-insensitive lookup and the server */
static void listing_row(void)
{
    WIN32_FIND_DATAA data;
    HANDLE find = FindFirstFileA( "C:\\windows\\system32\\*.dll", &data );
    int count = 0;

    if (find == INVALID_HANDLE_VALUE) { say( "R19 list C:\\windows\\system32: error %lu\n", GetLastError() ); return; }
    do count++; while (FindNextFileA( find, &data ));
    FindClose( find );
    say( "R19 list C:\\windows\\system32: %d DLLs\n", count );
}

static void run( const char *kind, const char *what );

static int child( const char *kind, const char *what )
{
    out = GetStdHandle( STD_OUTPUT_HANDLE );
    say( "R0 %s: started, pid %lu, %d-bit\n", kind, GetCurrentProcessId(), (int)sizeof(void *) * 8 );
    RevertToSelf();  /* a page's process drops its first thread's token itself */
    say( "R0b %s: runs on its own token\n", kind );
    if (!GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" ))
    {
        say( "not Wine: the Linux rows do not apply\n" );
        return 0;
    }
    if (what && !strcmp( what, "abi" )) { other_abi(); return 0; }
    if (what && !strcmp( what, "hold" )) { hold_rows(); say( "END\n" ); return 0; }
    if (what && !strcmp( what, "nest" ))  /* a walled child starts walled children (reviewer's C3) */
    {
        printf( "nest: %s starts low and null\n", kind );
        fflush( stdout );
        run( "low", "ways" );
        run( "null", "ways" );
        say( "END\n" );
        return 0;
    }
    linux_rows();
    server_row();
    listing_row();
    say( "END\n" );
    return 0;
}

static BOOL set_low( HANDLE token )
{
    static SID low = { SID_REVISION, 1, { SECURITY_MANDATORY_LABEL_AUTHORITY }, { SECURITY_MANDATORY_LOW_RID } };
    TOKEN_MANDATORY_LABEL label = { { &low, SE_GROUP_INTEGRITY } };
    return SetTokenInformation( token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( &low ));
}

static void run( const char *kind, const char *what )
{
    static SID null_sid = { SID_REVISION, 1, { SECURITY_NULL_SID_AUTHORITY }, { SECURITY_NULL_RID } };
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE own, primary = NULL, first = NULL, rd, wr;
    char cmd[MAX_PATH + 64], self[MAX_PATH], buf[1024];
    DWORD len, code = 0;
    BOOL ok;

    GetModuleFileNameA( NULL, self, sizeof(self) );
    snprintf( cmd, sizeof(cmd), "\"%s\" child %s %s", self, kind, what );
    OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_IMPERSONATE, &own );
    if (!strcmp( kind, "null" ))
    {
        union { TOKEN_USER user; char buffer[256]; } info;
        SID_AND_ATTRIBUTES disable, restricting = { &null_sid, 0 };
        HANDLE low;

        GetTokenInformation( own, TokenUser, &info, sizeof(info), &len );
        disable = info.user.User;
        /* Low first, on a plain copy: a restricted token's own default DACL may not let it be changed afterwards */
        if (!DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &low ) || !set_low( low ))
            printf( "[%s] set_low failed: %lu\n", kind, GetLastError() );
        if (!CreateRestrictedToken( low, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 1, &restricting, &primary ))
            printf( "[%s] CreateRestrictedToken failed: %lu\n", kind, GetLastError() );
        CloseHandle( low );
        if (!DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &first ))
            printf( "[%s] DuplicateTokenEx failed: %lu\n", kind, GetLastError() );
    }
    else if (!strcmp( kind, "low" ))
    {
        DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &primary );
        set_low( primary );
    }
    CreatePipe( &rd, &wr, &sa, 0 );
    SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    if (primary)
        ok = CreateProcessAsUserA( primary, NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi );
    else
        ok = CreateProcessA( NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi );
    CloseHandle( wr );
    if (!ok)
    {
        printf( "[%s %s] CreateProcess failed: %lu\n", kind, what, GetLastError() );
        CloseHandle( rd );
        return;
    }
    if (first && !SetThreadToken( &pi.hThread, first )) printf( "[%s] SetThreadToken failed: %lu\n", kind, GetLastError() );
    ResumeThread( pi.hThread );
    while (ReadFile( rd, buf, sizeof(buf) - 1, &len, NULL ) && len)
    {
        char *line, *next;
        buf[len] = 0;
        for (line = buf; *line; line = next)
        {
            if ((next = strchr( line, '\n' ))) *next++ = 0;
            else next = line + strlen( line );
            printf( "[%s %s] %s\n", kind, what, line );
        }
    }
    WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "[%s %s] exit %#lx\n", kind, what, code );
    fflush( stdout );
    CloseHandle( rd );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    if (primary) CloseHandle( primary );
    if (first) CloseHandle( first );
    CloseHandle( own );
}

/* a Linux program from an unwalled creator: with its own token, and with a Low one (refused with the switch on) */
static void unix_rows(void)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE own, low;
    char cmd[] = "Z:\\bin\\true";
    BOOL ok;

    ok = CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    printf( "R80 a Linux program, own token: %s %lu\n", ok ? "ok" : "error", ok ? 0 : GetLastError() );
    if (ok) { CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); }
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &own )) return;
    if (DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &low ) && set_low( low ))
    {
        ok = CreateProcessAsUserA( low, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
        printf( "R81 a Linux program, Low token: %s %lu\n", ok ? "ok" : "error", ok ? 0 : GetLastError() );
        if (ok) { CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); }
        CloseHandle( low );
    }
    CloseHandle( own );
    fflush( stdout );
}

int main( int argc, char **argv )
{
    static const char * const kinds[] = { "plain", "low", "null" };
    unsigned int i;

    if (argc >= 3 && !strcmp( argv[1], "child" )) return child( argv[2], argc >= 4 ? argv[3] : NULL );
    if (argc >= 2 && !strcmp( argv[1], "nest" )) { run( "low", "nest" ); printf( "PROBE-DONE\n" ); return 0; }
    if (argc >= 2 && !strcmp( argv[1], "hold" )) { run( "low", "hold" ); printf( "PROBE-DONE\n" ); return 0; }
    for (i = 0; i < ARRAY_SIZE(kinds); i++) run( kinds[i], "ways" );
    for (i = 0; i < ARRAY_SIZE(kinds); i++) run( kinds[i], "abi" );
    unix_rows();
    printf( "PROBE-DONE\n" );
    return 0;
}
