/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Tests account_lookup: which maps count, and whose record is found. Run as root (the map has to be root's own file); the map
 * is the file ACCOUNTS_MAP of this build, which the test writes and removes.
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "account.h"

#define KEY1 "00000000000000000000000000000001"
#define KEY2 "00000000000000000000000000000002"
#define KEY3 "00000000000000000000000000000003"
#define V1   "WEXACCOUNTS 1 1 1003 11 22 33\n"
#define V2   "WEXACCOUNTS 2 1 1003 11 22 33 44 55 66 DOM\n"
#define AL   "alice 1000 " KEY1 " active 21 11 22 33 1001\n"

static const struct
{
    const char *what, *map, *name;
    uid_t uid;
    const char *sid;    /* NULL: not found */
    int domain;
    enum wex_account_status status;     /* then: why */
}
tests[] =
{
    { "a local account",              V1 AL, "alice", 1000, "S-1-5-21-11-22-33-1001", 0, WEX_ACCOUNT_OK },
    { "another uid",                  V1 AL, "alice", 1001, NULL, 0, WEX_ACCOUNT_UNKNOWN },
    { "another name",                 V1 AL, "bob", 1000, NULL, 0, WEX_ACCOUNT_UNKNOWN },
    { "a removed account",            V1 "alice 1000 " KEY1 " tombstone 21 11 22 33 1001\n", "alice", 1000, NULL, 0, WEX_ACCOUNT_UNKNOWN },
    { "removed and made again",       V1 "alice 1000 " KEY1 " tombstone 21 11 22 33 1001\nalice 1000 " KEY2 " active 21 11 22 33 1002\n",
                                      "alice", 1000, "S-1-5-21-11-22-33-1002", 0, WEX_ACCOUNT_OK },
    { "a local account, version 2",   V2 "alice 1000 " KEY1 " active local 21 11 22 33 1001\n", "alice", 1000, "S-1-5-21-11-22-33-1001", 0, WEX_ACCOUNT_OK },
    { "a domain account",             V2 "DOM\\carol 5000 " KEY1 " active domain 21 44 55 66 1104\n", "DOM\\carol", 5000, "S-1-5-21-44-55-66-1104", 1, WEX_ACCOUNT_OK },
    /* the server refuses these maps whole, so nobody is found in them */
    { "a bad line after the record",  V1 AL "bob\n", "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "a SID twice",                  V1 AL "bob 1001 " KEY2 " active 21 11 22 33 1001\n", "alice", 1000, NULL, 0, WEX_ACCOUNT_SID_COLLISION },
    { "a uid twice",                  V1 AL "bob 1000 " KEY2 " active 21 11 22 33 1002\n", "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "another machine's SID",        V1 "alice 1000 " KEY1 " active 21 77 22 33 1001\n", "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "another domain's SID",         V2 "DOM\\carol 5000 " KEY1 " active domain 21 45 55 66 1104\n", "DOM\\carol", 5000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "no line end",                  V1 "alice 1000 " KEY1 " active 21 11 22 33 1001", "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "another version",              "WEXACCOUNTS 3 1 1003 11 22 33\n" AL, "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
    { "an empty file",                "", "alice", 1000, NULL, 0, WEX_ACCOUNT_MAP_INVALID },
};

static int failures;

static void check( int ok, const char *what )
{
    printf( "%s %s\n", ok ? "ok" : "FAIL", what );
    failures += !ok;
}

static void write_map( const char *text )
{
    FILE *f;

    unlink( ACCOUNTS_MAP );
    if (!(f = fopen( ACCOUNTS_MAP, "w" ))) return;
    fputs( text, f );
    fclose( f );
    chmod( ACCOUNTS_MAP, 0640 );
}

int main(void)
{
    struct account account;
    unsigned int i, missed;
    pid_t pid;
    enum wex_account_status status;

    if (getuid())
    {
        printf( "SKIP: not root\n" );
        return 0;
    }
    for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    {
        write_map( tests[i].map );
        memset( &account, 0, sizeof(account) );
        status = account_lookup( tests[i].name, tests[i].uid, &account );
        if (!tests[i].sid) check( status == tests[i].status, tests[i].what );
        else check( !status && !strcmp( account.sid_name, tests[i].sid ) && !account.domain == !tests[i].domain, tests[i].what );
    }
    write_map( V1 AL );
    chmod( ACCOUNTS_MAP, 0660 );
    check( account_lookup( "alice", 1000, &account ) == WEX_ACCOUNT_MAP_UNPROTECTED, "a map that its group may write" );
    write_map( V1 AL );
    link( ACCOUNTS_MAP, ACCOUNTS_MAP ".2" );
    check( account_lookup( "alice", 1000, &account ) == WEX_ACCOUNT_MAP_UNPROTECTED, "a map with a second name" );
    unlink( ACCOUNTS_MAP ".2" );
    check( !account_lookup( "alice", 1000, &account ), "the same map with one name" );
    unlink( ACCOUNTS_MAP );
    symlink( "/dev/null", ACCOUNTS_MAP );
    check( account_lookup( "alice", 1000, &account ) == WEX_ACCOUNT_MAP_UNPROTECTED, "a link" );
    unlink( ACCOUNTS_MAP );
    check( account_lookup( "alice", 1000, &account ) == WEX_ACCOUNT_UNKNOWN, "no map" );
    /* The map is replaced all the time, as wex-accounts does it at each change of an account, thousands of times a second: none is missed. (Without the pause a
     * loaded machine finds it replaced three times in a row now and then, and a lookup tries no more often) */
    write_map( V1 AL );
    if (!(pid = fork()))
    {
        for (;;)
        {
            FILE *f = fopen( ACCOUNTS_MAP ".new", "w" );

            if (!f) _exit( 1 );
            fputs( V1 AL, f );
            fclose( f );
            rename( ACCOUNTS_MAP ".new", ACCOUNTS_MAP );
            usleep( 200 );
        }
    }
    for (i = missed = 0; i < 5000; i++) if (account_lookup( "alice", 1000, &account )) missed++;
    check( waitpid( pid, NULL, WNOHANG ) == 0, "the map was being replaced until the end" );
    kill( pid, SIGKILL );
    waitpid( pid, NULL, 0 );
    printf( "%u of 5000 lookups missed\n", missed );
    check( !missed, "a map that is replaced all the time" );
    unlink( ACCOUNTS_MAP ".new" );
    unlink( ACCOUNTS_MAP );
    printf( "account=%s\n", failures ? "FAIL" : "PASS" );
    return !!failures;
}
