/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * b239-session-backing PID SERVER_PID [MEMFD]: B239 and B244 native check of a sealed backing, the session mapping by
 * default or the memfd MEMFD (wine-user-shared-data for the user shared data) (Linux, run as root or
 * as the Wine processes' user with ptrace rights). A Wine client (PID) must hold the backing only read-only, and
 * neither its own descriptor nor a reopen through /proc may write, map writable shared, grow or shrink it; the
 * wineserver (SERVER_PID) must keep no writable descriptor to it. Prints one line per check and a last line
 * "b239 PASS" or "b239 FAIL n".
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef F_GET_SEALS
#define F_GET_SEALS 1034
#endif
static const char *NAME = "/memfd:wine-session";  /* or "/memfd:" ARGV[3] (B244: wine-user-shared-data) */

static int failures;

static void check( int good, const char *what, int err )
{
    printf( "%s %s (errno %d %s)\n", good ? "ok  " : "FAIL", what, err, err ? strerror( err ) : "" );
    if (!good) failures++;
}

/* every way of changing the backing through fd must fail */
static void try_writes( int fd, const char *how )
{
    char what[160], byte = 0x5a;
    struct stat st;
    void *p;
    int r;

    if (fstat( fd, &st ) == -1) { check( 0, "fstat", errno ); return; }
    errno = 0;
    r = pwrite( fd, &byte, 1, 0 );
    snprintf( what, sizeof(what), "%s: pwrite refused", how );
    check( r == -1, what, errno );
    errno = 0;
    p = mmap( NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
    snprintf( what, sizeof(what), "%s: mmap(PROT_WRITE, MAP_SHARED) refused", how );
    check( p == MAP_FAILED, what, errno );
    if (p != MAP_FAILED) munmap( p, 4096 );
    errno = 0;
    r = ftruncate( fd, st.st_size - 4096 );
    snprintf( what, sizeof(what), "%s: ftruncate shrink refused", how );
    check( r == -1, what, errno );
    errno = 0;
    r = ftruncate( fd, st.st_size + 4096 );
    snprintf( what, sizeof(what), "%s: ftruncate grow refused", how );
    check( r == -1, what, errno );
    if (fstat( fd, &st ) == 0) printf( "     size %lld\n", (long long)st.st_size );
}

/* the fds of pid that are the backing; returns how many, writable ones counted in *rw */
static int scan_fds( int pid, int *fds, int max, int *rw )
{
    char path[320], link[256], line[128];
    struct dirent *de;
    int n = 0;
    DIR *dir;

    *rw = 0;
    snprintf( path, sizeof(path), "/proc/%d/fd", pid );
    if (!(dir = opendir( path ))) return -1;
    while ((de = readdir( dir )))
    {
        ssize_t len;
        FILE *f;

        if (de->d_name[0] == '.') continue;
        snprintf( path, sizeof(path), "/proc/%d/fd/%s", pid, de->d_name );
        if ((len = readlink( path, link, sizeof(link) - 1 )) <= 0) continue;
        link[len] = 0;
        if (strncmp( link, NAME, strlen( NAME ) )) continue;
        snprintf( path, sizeof(path), "/proc/%d/fdinfo/%s", pid, de->d_name );
        if ((f = fopen( path, "r" )))
        {
            while (fgets( line, sizeof(line), f ))
            {
                unsigned int flags;
                if (sscanf( line, "flags: %o", &flags ) == 1)
                {
                    printf( "     pid %d fd %s %s flags %o\n", pid, de->d_name, link, flags );
                    if ((flags & O_ACCMODE) != O_RDONLY) (*rw)++;
                }
            }
            fclose( f );
        }
        if (n < max) fds[n++] = atoi( de->d_name );
    }
    closedir( dir );
    return n;
}

int main( int argc, char **argv )
{
    int pid, server, fds[16], n, rw, i, pidfd, fd, found_map = 0;
    char path[96], line[512];
    FILE *maps;

    static char name[80];

    if (argc < 3) { fprintf( stderr, "usage: %s PID SERVER_PID [MEMFD]\n", argv[0] ); return 2; }
    pid = atoi( argv[1] );
    server = atoi( argv[2] );
    if (argc > 3)
    {
        snprintf( name, sizeof(name), "/memfd:%s", argv[3] );
        NAME = name;
    }
    printf( "     backing %s\n", NAME );

    /* the client's view must be a read-only shared mapping */
    snprintf( path, sizeof(path), "/proc/%d/maps", pid );
    if ((maps = fopen( path, "r" )))
    {
        while (fgets( line, sizeof(line), maps ))
        {
            char range[64], perms[8];
            if (!strstr( line, NAME ) || sscanf( line, "%63s %7s", range, perms ) != 2) continue;
            found_map++;
            printf( "     client map %s %s\n", range, perms );
            check( perms[1] == '-', "client's view of the backing is not writable", 0 );
            if (found_map == 1)
            {
                snprintf( path, sizeof(path), "/proc/%d/map_files/%s", pid, range );
                errno = 0;
                fd = open( path, O_RDWR );
                if (fd == -1) check( 1, "map_files reopen O_RDWR refused", errno );
                else
                {
                    printf( "     map_files reopen O_RDWR opened; seals %#x\n", fcntl( fd, F_GET_SEALS ) );
                    try_writes( fd, "map_files reopen O_RDWR" );
                    close( fd );
                }
            }
        }
        fclose( maps );
    }
    check( found_map > 0, "client maps the session backing", 0 );

    /* the client's own descriptors: read-only, and unusable for writing; a /proc reopen too */
    n = scan_fds( pid, fds, 16, &rw );
    check( n >= 0 && rw == 0, "client holds no writable descriptor of the backing", 0 );
    pidfd = syscall( SYS_pidfd_open, pid, 0 );
    for (i = 0; i < n; i++)
    {
        char how[64];

        if (pidfd != -1 && (fd = syscall( SYS_pidfd_getfd, pidfd, fds[i], 0 )) != -1)
        {
            snprintf( how, sizeof(how), "client's fd %d", fds[i] );
            try_writes( fd, how );
            close( fd );
        }
        snprintf( path, sizeof(path), "/proc/%d/fd/%d", pid, fds[i] );
        errno = 0;
        fd = open( path, O_RDWR );
        snprintf( how, sizeof(how), "/proc/%d/fd/%d reopen O_RDWR", pid, fds[i] );
        if (fd == -1) check( 1, how, errno );
        else
        {
            try_writes( fd, how );
            close( fd );
        }
    }
    if (pidfd != -1) close( pidfd );
    if (!n) printf( "     client caches no descriptor of the backing (checked through map_files)\n" );

    /* the server writes through its own mapping only */
    n = scan_fds( server, fds, 16, &rw );
    check( n >= 0 && rw == 0, "server holds no writable descriptor of the backing", 0 );

    if (failures) printf( "b239 FAIL %d\n", failures );
    else printf( "b239 PASS\n" );
    return failures ? 1 : 0;
}
