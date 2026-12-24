/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Tests of lightdm.c: the forms of "lightdm --show-config" (as lightdm 1.32.0 prints them), and how the program is started.
 *
 * Copyright 2026 WineExplorer contributors
 */

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "lightdm.h"

static int checks, failures;
#define ok( cond, ... ) \
    do { checks++; if (!(cond)) { failures++; printf( "FAIL line %d: ", __LINE__ ); printf( __VA_ARGS__ ); puts( "" ); } } while (0)

#define U PROTECT_AUTOMATIC_UNKNOWN
#define N PROTECT_AUTOMATIC_NO
#define Y PROTECT_AUTOMATIC_YES

#define SOURCES "\nSources:\nA  /usr/share/lightdm/lightdm.conf.d/01_debian.conf\nD  /etc/lightdm/lightdm.conf\n"

static const struct { enum protect_automatic want; const char *what, *output; } cases[] =
{
    { Y, "the account", "   [Seat:*]\nB  user-session=wine-explorer\nD  autologin-user=alice\n" SOURCES },
    { N, "another account", "   [Seat:*]\nD  autologin-user=alic\nB  autologin-user-timeout=0\n" SOURCES },
    { N, "a longer name", "   [Seat:*]\nD  autologin-user=alice2\n" SOURCES },
    { N, "none", "   [Seat:*]\nC  autologin-user=\n" SOURCES },
    { N, "no such key", "   [Seat:*]\nB  allow-guest=false\n" SOURCES },
    { N, "a trailing space is part of the name", "   [Seat:*]\nD  autologin-user=alice \n" SOURCES },
    { Y, "a seat of its own", "   [Seat:*]\nD  autologin-user=\n   [Seat:seat0]\nH  autologin-user=alice\n" SOURCES },
    { Y, "a pattern", "   [Seat:seat*]\nH  autologin-user=alice\n" SOURCES },
    { Y, "emptied by a more specific section", "   [Seat:*]\nD  autologin-user=alice\n   [Seat:seat0]\nH  autologin-user=\n" SOURCES },
    { Y, "the old name of the section", "   [SeatDefaults]\nD  autologin-user=alice\n" SOURCES },
    { N, "a section that is no seat", "   [LightDM]\nD  autologin-user=alice\n   [Seat:*]\nD  allow-guest=false\n" SOURCES },
    { N, "a new key", "   [Seat:*]\nB  some-new-key=a=b, c\nB  empty=\n" SOURCES },
    { N, "more than 26 files", "   [Seat:*]\nAB  user-session=x\n\nSources:\nAB  /etc/lightdm/lightdm.conf.d/x.conf\n" },
    { Y, "our own PAM service", "   [Seat:*]\nC  pam-autologin-service=lightdm-autologin\nD  autologin-user=alice\n" SOURCES },
    { U, "another PAM service", "   [Seat:*]\nC  pam-autologin-service=other\nD  autologin-user=alice\n" SOURCES },
    { U, "a file that cannot be read", "Failed to load configuration from 98-u.conf: Permission denied\n   [Seat:*]\nD  autologin-user=alice\n" SOURCES },
    { U, "a file with a bad line", "Failed to load configuration from 98-j.conf: Key file contains line \xe2\x80\x9cjunk\xe2\x80\x9d which is not a "
         "key-value pair, group, or comment\n   [Seat:*]\nD  autologin-user=\n" SOURCES },
    { U, "a folder that cannot be read", "Failed to open configuration directory /etc/lightdm/lightdm.conf.d: Error\n   [Seat:*]\n" SOURCES },
    { U, "a message with an equals sign", "warning=yes\n   [Seat:*]\n" SOURCES },
    { U, "a message in the settings", "   [Seat:*]\nB  allow-guest=false\n(process:1): GLib-WARNING: x=y\n" SOURCES },
    { U, "a key before any section", "D  autologin-user=alice\n   [Seat:*]\n" SOURCES },
    { U, "no list of sources", "   [Seat:*]\nD  autologin-user=alice\n" },
    { U, "cut off in a line", "   [Seat:*]\nD  autologin-user=alice\n\nSources:\nA  /usr/sha" },
    { U, "nothing", "" },
    { U, "a text behind the sources", "   [Seat:*]\nD  autologin-user=alice\n" SOURCES "done\n" },
};

static char dir[] = "/tmp/wex-lightdm-XXXXXX", program[64];

static void script( const char *body )
{
    FILE *f = fopen( program, "w" );

    fprintf( f, "#!/bin/sh\n%s\n", body );
    fclose( f );
    chmod( program, 0755 );
}

static unsigned int now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

static void test_program(void)
{
#define SETTINGS "printf '   [Seat:*]\\nD  autologin-user=alice\\n\\nSources:\\nD  /etc/lightdm/lightdm.conf\\n'"
    unsigned int start;
    const char *why;
    char cmd[512];
    int fd, p[2];

    if (geteuid())
    {
        printf( "lightdm: not root, so the program is not started\n" );
        return;
    }
    if (!mkdtemp( dir )) return;
    chmod( dir, 0755 );
    snprintf( program, sizeof(program), "%s/lightdm", dir );

    script( "[ \"$1\" = --show-config ] || exit 1\n" SETTINGS );
    ok( lightdm_ask( program, "alice", 2000, &why ) == Y, "yes (%s)", why );
    ok( lightdm_ask( program, "bob", 2000, &why ) == N, "no (%s)", why );
    script( SETTINGS "\nexit 3" );
    ok( lightdm_ask( program, "alice", 2000, &why ) == U && why, "a failure" );
    script( SETTINGS "\nkill -9 $$" );
    ok( lightdm_ask( program, "alice", 2000, &why ) == U && why, "a signal" );
    ok( lightdm_ask( "/nonexistent/lightdm", "alice", 2000, &why ) == U && why == lightdm_missing, "no program" );
    ok( lightdm_ask( "/etc/passwd", "alice", 2000, &why ) == U && why && why != lightdm_missing, "no program that can run" );

    /* what it has: nobody, no groups, no new privileges, no descriptor of ours, no environment, the folder /, our stdin not.
     * What is wrong goes into the file "found" (the shell's own descriptor of the listed folder is gone by then) */
    fd = open( "/etc/shadow", O_RDONLY );
    if (pipe( p )) return;
    ok( fd > 2 && p[1] > 2, "descriptors to leak" );
    setenv( "WEXSECRET", "x", 1 );
    snprintf( cmd, sizeof(cmd), "%s/found", dir );
    close( open( cmd, O_CREAT | O_WRONLY, 0600 ) );
    chmod( cmd, 0666 );
    script( "o=${0%/*}/found\n"
            "[ \"$(id -u):$(id -g):$(id -G)\" = 65534:65534:65534 ] || id >> $o\n"
            "grep -q '^NoNewPrivs:.*1' /proc/self/status || echo privileges >> $o\n"
            "for f in /proc/$$/fd/*; do\n"
            "    [ -L $f ] || continue\n"
            "    case \"${f##*/} $(readlink $f)\" in '0 /dev/null'|'1 pipe:'*|'2 pipe:'*|*' '$0) ;; *) echo \"${f##*/} $(readlink $f)\" >> $o ;; esac\n"
            "done\n"
            "[ -z \"$WEXSECRET$HOME$PAM_USER\" ] && [ \"$(readlink /proc/$$/cwd)\" = / ] || echo environment >> $o\n" SETTINGS );
    ok( lightdm_ask( program, "alice", 4000, &why ) == Y, "looking at itself (%s)", why );
    snprintf( cmd, sizeof(cmd), "! grep . %s/found", dir );
    ok( !system( cmd ), "it has more than it should" );
    close( fd ); close( p[0] ); close( p[1] );

    /* the deadline, also for a child of its own that keeps the output open, and one that has closed it */
    script( "sleep 30" );
    start = now_ms();
    ok( lightdm_ask( program, "alice", 300, &why ) == U && now_ms() - start < 1500, "a late one took %u ms", now_ms() - start );
    script( SETTINGS "\nsleep 30 &" );
    start = now_ms();
    ok( lightdm_ask( program, "alice", 300, &why ) == U && now_ms() - start < 1500, "its child took %u ms", now_ms() - start );
    script( SETTINGS "\nexec >&- 2>&-\nsleep 30" );
    start = now_ms();
    ok( lightdm_ask( program, "alice", 300, &why ) == U && now_ms() - start < 1500, "closed output, took %u ms", now_ms() - start );
    snprintf( cmd, sizeof(cmd), "sleep 0.2; ! pgrep -u 65534 -x sleep > /dev/null" );
    ok( !system( cmd ), "a program is left running" );
    script( "yes | head -c 200000" );
    ok( lightdm_ask( program, "alice", 3000, &why ) == U && strstr( why, "too long" ), "too much output (%s)", why );
    /* a caller that ignores its children gets the answer all the same, and nothing of ours is left */
    signal( SIGCHLD, SIG_IGN );
    script( SETTINGS );
    ok( lightdm_ask( program, "alice", 2000, &why ) == Y && waitpid( -1, NULL, WNOHANG ) == -1, "SIGCHLD ignored (%s)", why );
    signal( SIGCHLD, SIG_DFL );

    snprintf( cmd, sizeof(cmd), "rm -rf %s", dir );
    if (system( cmd )) printf( "cannot remove %s\n", dir );
}

int main(void)
{
    const char *why;
    unsigned int i;
    enum protect_automatic got;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        got = lightdm_parse( cases[i].output, strlen( cases[i].output ), "alice", &why );
        ok( got == cases[i].want, "%s: %d", cases[i].what, got );
        ok( !why == (got != U), "%s: the reason", cases[i].what );
    }
    ok( lightdm_parse( "   [Seat:*]\nD  a=\0b\n" SOURCES, 60, "alice", &why ) == U, "a zero byte" );
    test_program();
    printf( "lightdm: %d checks, %d failures\n", checks, failures );
    return failures != 0;
}
