/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * wex-protect-revoke: takes an account's opened CryptProtectData secrets out of its keyring at the last logoff
 * (docs/DPAPI_SECRETS.md 4.10.3).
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

/* ExecStopPost of user@.service, as the user: the user manager stops when the last session has ended. A new logon may
 * have come in meanwhile, and its keys are the same ones: while logind has a session of a person for this uid, nothing
 * is taken out. The user manager's own session (class manager, systemd 256 and later) is none of a person's (S3). */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include "keyring.h"

/* the session files of logind, which sd_uid_get_sessions reads too; the documented way is the library, but one word of
 * each file is all that is needed here. An unreadable folder counts as no session: the keys go */
static int has_user_session( uid_t uid )
{
    char path[64], line[256], *list = NULL, *name, *save;
    size_t size = 0;
    FILE *f;
    int found = 0;

    snprintf( path, sizeof(path), "/run/systemd/users/%u", (unsigned int)uid );
    if (!(f = fopen( path, "re" ))) return 0;
    while (getline( &list, &size, f ) > 0)
    {
        if (strncmp( list, "SESSIONS=", 9 )) continue;
        for (name = strtok_r( list + 9, " \n", &save ); name && !found; name = strtok_r( NULL, " \n", &save ))
        {
            char file[256];
            int user_class = 0, closing = 0;
            FILE *s;

            if (strchr( name, '/' )) continue;
            snprintf( file, sizeof(file), "/run/systemd/sessions/%s", name );
            if (!(s = fopen( file, "re" ))) continue;
            while (fgets( line, sizeof(line), s ))
            {
                if (!strcmp( line, "CLASS=user\n" ) || !strcmp( line, "CLASS=user-early\n" )) user_class = 1;
                if (!strcmp( line, "STATE=closing\n" )) closing = 1;
            }
            fclose( s );
            if (user_class && !closing) found = 1;
        }
    }
    free( list );
    fclose( f );
    return found;
}

int main(void)
{
    int count;

    openlog( "wex-protect-revoke", 0, LOG_AUTHPRIV );
    if (has_user_session( getuid() ))
    {
        syslog( LOG_INFO, "uid %u has a session again: its keys stay", (unsigned int)getuid() );
        return 0;
    }
    if ((count = keyring_remove_all()) < 0)
    {
        syslog( LOG_WARNING, "the user keyring of uid %u cannot be read (error %d)", (unsigned int)getuid(), errno );
        return 1;
    }
    if (count) syslog( LOG_INFO, "%d keys of uid %u taken out of its keyring", count, (unsigned int)getuid() );
    return 0;
}
