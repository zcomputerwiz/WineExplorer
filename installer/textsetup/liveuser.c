/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors
 *
 * The live system's account has to go from the new system: it is in /etc/passwd, which the copy takes from the running live system. Its
 * home folder is not there: the layout leaves /home/wineuser out (installer/tools/mklayout.py), and the copy without a layout takes no
 * /home. So a /home/wineuser on the target was on the disk before, a user's of an old system whose file system was left intact, and
 * nothing here may remove it: no "rm" of it, and userdel without -r. */
#include "liveuser.h"
#include <stdio.h>
#include <stdlib.h>

#define IN_TARGET "chroot '%s' /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin "

static void run(const char *format, const char *root)
{
    char command[1024];

    if (snprintf(command, sizeof(command), format, root) >= (int)sizeof(command)) return;
    if (system(command)) { /* as before: what is not there cannot be removed */ }
}

void remove_live_files(const char *root)
{
    run("cd '%s' && rm -f etc/sudoers.d/live etc/sudoers.d/wineuser etc/sudoers.d/wexsetup", root);
    run("cd '%s' && rm -rf etc/live setup var/lib/AccountsService/users/wineuser", root);
    run("cd '%s' && rm -f usr/lib/systemd/system/wex-textsetup.service etc/systemd/system/multi-user.target.wants/wex-textsetup.service", root);
}

/* -f: the account of the running live system is logged on, and /proc is the same */
void remove_live_account(const char *root)
{
    run(IN_TARGET "/usr/sbin/userdel -f wineuser 2>/dev/null || true", root);
    run(IN_TARGET "/usr/sbin/groupdel wineuser 2>/dev/null || true", root);
}
