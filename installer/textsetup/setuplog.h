/*
 * WineExplorer Desktop Environment - setuplog.h
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Setup's log. What a program writes that Setup runs goes there, never over the screen.
 */

#ifndef WEX_SETUPLOG_H
#define WEX_SETUPLOG_H

#include <stdio.h>

#ifndef SETUP_LOG_RUN   /* a test has its own */
#define SETUP_LOG_RUN    "/run/wineexplorer-setup.log"              /* until there is a new system */
#endif
#define SETUP_LOG_TARGET "/target/var/log/wineexplorer-setup.log"

/* Takes the terminal away from the standard descriptors: standard input has nothing to read from now on, standard output and
 * standard error go to the log at run_path. The terminal is in screen and keys, which no program that Setup starts has open. */
void setup_log_begin(const char *run_path, FILE **screen, FILE **keys);

/* The log goes on in the file path of the new system, after what it has so far. NULL: back to the first file, so that
 * the partition can be unmounted. */
void setup_log_continue_in(const char *path);

/* One line, with the time. */
void setup_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* What went wrong while Setup goes on begins with this, at the start of its line: people and programs look for it. */
#define SETUP_WARNING "Setup: warning: "

/* Runs a shell command as the step named what. An exit status other than 0 is returned, and a warning in the log. */
int setup_run(const char *what, const char *cmd);

#endif /* WEX_SETUPLOG_H */
