/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef WEX_COPYDIRS_H
#define WEX_COPYDIRS_H
#include <stdbool.h>
#include <stdio.h>

/* path (home/NAME or something in it) belongs to a folder that a system before this one left. put_previous_system_aside has made it
 * root's, 0700, which no home of the new system is. It is not opened again for the layout's account of that name, nor is anything in
 * it overwritten: wex-home-handover gives it to the account. copy_layout_directories leaves it out. */
/* Create even empty directories and retain numeric ownership/permissions.
 * source_root is empty when copying from the running live filesystem. */
bool is_old_home(const char *target_root, const char *path);
bool copy_layout_directories(FILE *layout, const char *source_root, const char *target_root);
#endif
