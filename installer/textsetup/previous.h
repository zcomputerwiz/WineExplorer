/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* "Leave the current file system intact" on a partition with an old system, an old WineExplorer or any other Linux (OS-146) */
#ifndef WEX_PREVIOUS_H
#define WEX_PREVIOUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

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

/* The new system is copied into this folder, which is root's, 0700, and moves to the top when all of it is there and on the disk: one
 * rename for each name, usr last. Of its home folders only those move that /home does not have; the rest of the folder is removed.
 * So an interrupted copy is never taken for a system, nor its half home for somebody's. */
#define NEW_SYSTEM_PART "new-system.part"
bool start_new_system(const char *root);
bool publish_new_system(const char *root);
/* What an interrupted copy has left, whatever is in it: the only thing that Setup deletes without a question. Links are not followed and
 * no other file system is entered; when one is mounted in there, the folder stays (false). */
bool remove_new_system_part(const char *root);

/* everything is on the disk */
bool finish_copy(const char *root);

/* the folders of systems that earlier runs have put aside, and the removal of one, for which Setup asks: they can
 * hold somebody's own files (/srv, folders of their own). previous-system.part, an old system on its way, is none of them. */
typedef struct {
    char name[32];
    uint64_t mb;
    time_t made;
    uint64_t inode;
} PreviousSystem;
/* The first of systems, so many as known, are from a list before this one: their sizes are not added up again. */
size_t list_previous_systems(const char *root, PreviousSystem *systems, size_t known, size_t max);
typedef enum {
    DELETE_DONE,
    DELETE_INCOMPLETE,     /* something in it could not be removed */
    DELETE_OTHER_FOLDER    /* it is not the one of the list any more: nothing was removed */
} DeleteResult;
DeleteResult delete_previous_system(const char *root, const PreviousSystem *system);

/* Free room on the partition, and how much Setup needs beside the old system: the files of the layout, and what a new system fills in
 * its first days. Counted as free: a swap file of the old system, since Setup makes its own in its place, and what an interrupted copy
 * has left. False: it cannot be read. */
bool room_beside_previous_system(const char *root, const char *layout_path, uint64_t *free_mb, uint64_t *need_mb);

/* a swap file by its own mark, and no other file of that name */
bool remove_old_swapfile(const char *root);

/* for the tests: called before each step */
extern void (*previous_system_step)(const char *what);

#endif
