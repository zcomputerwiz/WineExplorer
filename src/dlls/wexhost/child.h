/*
 * WineExplorer host integration: a Linux program that wexhost runs and talks to (child.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WEXHOST_CHILD_H
#define __WEXHOST_CHILD_H

#include <stddef.h>
#include <sys/types.h>

struct child
{
    pid_t pid;
    int   in;    /* what we write is its standard input, -1: none */
    int   out;   /* what it writes, -1: none */
};

#define CHILD_IN  1
#define CHILD_OUT 2
#define CHILD_ERR 4   /* its messages come with its output */

extern int child_start( struct child *child, const char *path, const char *const argv[], const char *const env[],
                        unsigned int pipes );
extern int child_write_line( struct child *child, const char *text );
extern int child_read( struct child *child, char *buffer, size_t size, int timeout );
extern int child_finish( struct child *child, int timeout, int *status );

#endif /* __WEXHOST_CHILD_H */
