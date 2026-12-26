/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEX_PATH_JOB_H
#define WEX_PATH_JOB_H

#include <windows.h>

struct path_job;

/* Each kind of icon has its own limit, so that dead links in one place do not take the pictures from another, and four of the
 * slots always stay for listings, wallpaper and the checks before an action */
enum path_job_kind { PATH_JOB_OTHER, PATH_JOB_PROGRAM_ICON, PATH_JOB_RECENT_ICON, PATH_JOB_TASK_ICON,
                     PATH_JOB_DESKTOP_ICON, PATH_JOB_ACTION, PATH_JOB_KINDS };
#define MAX_PROGRAM_ICON_JOBS 4
#define MAX_RECENT_ICON_JOBS 3
#define MAX_TASK_ICON_JOBS 2
#define MAX_DESKTOP_ICON_JOBS 4
#define MAX_DESKTOP_ACTION_JOBS 8

/* The submitter owns context on failure. On success the job owns it, and
 * destroy may run on either thread (so no apartment-bound interfaces).
 * A job never owns a window. The caller may release it without waiting. */
struct path_job *path_job_start(const WCHAR *key, void *context, void (*run)(void *),
                                void (*destroy)(void *));
struct path_job *path_job_start_kind(enum path_job_kind kind, const WCHAR *key, void *context, void (*run)(void *),
                                    void (*destroy)(void *));
BOOL path_job_wait(struct path_job *job, DWORD timeout);
/* Only the submitter may take the context, after a successful wait. */
void path_job_take_context(struct path_job *job);
void path_job_release(struct path_job *job);
/* How long a timer waits before it looks again: a quick answer is shown at once, a share that hangs is asked once a second.
 * since: when the waiting began or something last came, 0 when nothing is waited for; fresh: something new was asked for just now */
UINT path_job_poll_delay(ULONGLONG *since, BOOL fresh);

#endif
