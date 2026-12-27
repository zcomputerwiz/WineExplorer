/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <stdlib.h>
#include <wchar.h>
#include "path_job.h"
#include <objbase.h>

#define MAX_ORDINARY_JOBS (MAX_PROGRAM_ICON_JOBS + MAX_RECENT_ICON_JOBS + MAX_TASK_ICON_JOBS + \
                           MAX_DESKTOP_ICON_JOBS + 4)
#define MAX_PATH_JOBS (MAX_ORDINARY_JOBS + MAX_DESKTOP_ACTION_JOBS)

struct path_job
{
    LONG refs;
    HANDLE done;
    HMODULE module;
    unsigned int slot;
    enum path_job_kind kind;
    WCHAR *key;
    void *context;
    void (*run)(void *);
    void (*destroy)(void *);
};

static SRWLOCK slots_lock = SRWLOCK_INIT;
static struct path_job *slots[MAX_PATH_JOBS];

void path_job_release(struct path_job *job)
{
    if (!job || InterlockedDecrement(&job->refs)) return;
    if (job->context) job->destroy(job->context);
    CloseHandle(job->done);
    free(job->key);
    free(job);
}

static void release_slot(struct path_job *job)
{
    AcquireSRWLockExclusive(&slots_lock);
    slots[job->slot] = NULL;
    ReleaseSRWLockExclusive(&slots_lock);
}

static DWORD WINAPI run_job(void *arg)
{
    struct path_job *job = arg;
    HMODULE module = job->module;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (SUCCEEDED(hr))
    {
        job->run(job->context);
        CoUninitialize();
    }
    release_slot(job);
    SetEvent(job->done);
    path_job_release(job);
    FreeLibraryAndExitThread(module, 0);
}

static struct path_job *start_job(const WCHAR *key, void *context, void (*run)(void *),
                                  void (*destroy)(void *), enum path_job_kind kind)
{
    static const unsigned int limits[PATH_JOB_KINDS] =
        { MAX_ORDINARY_JOBS, MAX_PROGRAM_ICON_JOBS, MAX_RECENT_ICON_JOBS, MAX_TASK_ICON_JOBS, MAX_DESKTOP_ICON_JOBS,
          MAX_DESKTOP_ACTION_JOBS };
    struct path_job *job;
    HANDLE thread;
    unsigned int i, same = 0, slot = MAX_PATH_JOBS;
    unsigned int first = kind == PATH_JOB_ACTION ? MAX_ORDINARY_JOBS : 0;
    unsigned int limit = kind == PATH_JOB_ACTION ? MAX_PATH_JOBS : MAX_ORDINARY_JOBS;

    if (!(job = calloc(1, sizeof(*job)))) return NULL;
    if (!(job->key = wcsdup(key)) || !(job->done = CreateEventW(NULL, TRUE, FALSE, NULL))) goto failed;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)run_job, &job->module))
        goto failed;
    job->refs = 2;
    job->context = context;
    job->run = run;
    job->destroy = destroy;
    job->kind = kind;
    AcquireSRWLockExclusive(&slots_lock);
    for (i = first; i < limit; ++i)
    {
        if (slots[i])
        {
            if (CompareStringOrdinal(slots[i]->key, -1, key, -1, TRUE) == CSTR_EQUAL) break;
            if (slots[i]->kind == kind) ++same;
        }
        else if (slot == MAX_PATH_JOBS) slot = i;
    }
    if (same >= limits[kind]) slot = MAX_PATH_JOBS;
    if (i == limit && slot < limit) slots[job->slot = slot] = job;
    ReleaseSRWLockExclusive(&slots_lock);
    if (i != limit || slot == MAX_PATH_JOBS) goto failed;
    if (!(thread = CreateThread(NULL, 0, run_job, job, 0, NULL)))
    {
        release_slot(job);
        goto failed;
    }
    CloseHandle(thread);
    return job;

failed:
    if (job->module) FreeLibrary(job->module);
    if (job->done) CloseHandle(job->done);
    free(job->key);
    free(job);
    return NULL;
}

struct path_job *path_job_start(const WCHAR *key, void *context, void (*run)(void *), void (*destroy)(void *))
{
    return start_job(key, context, run, destroy, PATH_JOB_OTHER);
}

struct path_job *path_job_start_kind(enum path_job_kind kind, const WCHAR *key, void *context, void (*run)(void *), void (*destroy)(void *))
{
    return start_job(key, context, run, destroy, kind);
}

BOOL path_job_wait(struct path_job *job, DWORD timeout)
{
    return job && WaitForSingleObject(job->done, timeout) == WAIT_OBJECT_0;
}

void path_job_take_context(struct path_job *job)
{
    job->context = NULL;
}

UINT path_job_poll_delay(ULONGLONG *since, BOOL fresh)
{
    ULONGLONG now = GetTickCount64();

    if (fresh || !*since) *since = now;
    return now - *since < 1000 ? 50 : 1000;
}
