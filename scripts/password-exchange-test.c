/*
 * The exchange with passwd(1) of src/dlls/wexhost/password.c without Wine, for test_password_exchange.sh
 *
 * Reads the old and the new password as two lines of its standard input (one line: only the check of the old one) and
 * prints "done", "wrong", "refused: REASON", "no service" or "uncertain". The build names the program it runs (PASSWD_PROGRAM).
 * With the arguments blank SID or undo SID it is protect_blank() with the password of the first line (BLANK_PROGRAM), and prints
 * "done", "no", "nothing" or "failed".
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _GNU_SOURCE
#define WEX_PASSWORD_TEST
#include "../src/dlls/wexhost/password.c"

int main( int argc, char **argv )
{
    static const char *const blank_names[] = { "done", "no", "nothing", "failed" };
    static const char *const names[] = { "done", "wrong", "refused", "no service", "uncertain" };
    char old_password[512] = "", new_password[512], message[256];
    enum password_result result;
    int change;

    signal( SIGPIPE, SIG_IGN );   /* as in a Wine process */
    if (!fgets( old_password, sizeof(old_password), stdin )) return 2;
    old_password[strcspn( old_password, "\n" )] = 0;
    if (argc == 3)
    {
        printf( "%s\n", blank_names[protect_blank( argv[2], old_password, !strcmp( argv[1], "undo" ) )] );
        return 0;
    }
    change = fgets( new_password, sizeof(new_password), stdin ) != NULL;
    if (change) new_password[strcspn( new_password, "\n" )] = 0;
    result = exchange_password( old_password, change ? new_password : NULL, message, sizeof(message) );
    if (message[0]) printf( "%s: %s\n", names[result], message );
    else printf( "%s\n", names[result] );
    return 0;
}
