/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef WEX_COPYDIRS_H
#define WEX_COPYDIRS_H
#include <stdbool.h>
#include <stdio.h>

/* Create even empty directories and retain numeric ownership/permissions.
 * source_root is empty when copying from the running live filesystem. */
bool copy_layout_directories(FILE *layout, const char *source_root, const char *target_root);

/* "Leave the current file system intact" over an old WineExplorer (OS-146): what belongs to the old installation, and which the new one
 * would take for its own, goes to var/lib/wineexplorer.old (.old.2, ...): the machine root with the programs for all users, its
 * settings, and the template of new accounts, whose files are links into that machine root. The links that start its services go too.
 * Everything else stays, the users' folders above all. False: something could not be moved (errno). */
bool set_aside_old_system(const char *target_root);
#endif
