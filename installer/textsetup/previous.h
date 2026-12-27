/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* "Leave the current file system intact" on a partition with an old system, an old WineExplorer or any other Linux (OS-146) */
#ifndef WEX_PREVIOUS_H
#define WEX_PREVIOUS_H

#include <stdbool.h>
#include <stdint.h>

/* All of the partition goes, as it is, into the folder previous-system (previous-system.2, ...), which only root can enter: nothing of
 * it can start in the new system or be reached there, and nothing is deleted. Only /home and lost+found stay where they are.
 *
 * Numbers of accounts are given anew by the new system, so a folder in /home would belong to whoever gets its old number: each becomes
 * root's until an account of its name is made (scripts/wex-home-handover.py), and /home/.previous-owners has the numbers it had. Files
 * that lie in /home itself become root's, and links there go into previous-system/home: what they led to is not there any more.
 *
 * Interrupted anywhere, the next call goes on: the folder is called previous-system.part until all of it is there. False: something
 * could not be done (errno). Nothing may be mounted below root yet: it would move along. The old swap file goes before
 * (remove_old_swapfile), or it moves, too. */
bool put_previous_system_aside(const char *root);

/* From before the first file is copied until the installation of the files is complete: what is there then is an unfinished copy of
 * the new system and no old one. */
bool mark_unfinished_copy(const char *root);
bool finish_copy(const char *root);

/* Free room on the partition, and how much Setup needs beside the old system: the files of the layout, and what a new system fills in
 * its first days. A swap file of the old system counts as free, since Setup makes its own in its place. False: it cannot be read. */
bool room_beside_previous_system(const char *root, const char *layout_path, uint64_t *free_mb, uint64_t *need_mb);

/* a swap file by its own mark, and no other file of that name */
bool remove_old_swapfile(const char *root);

/* for the tests: called before each step */
extern void (*previous_system_step)(const char *what);

#endif
