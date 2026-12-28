/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The Task Scheduler from a client's side, for the suite's section c7_sched.
 *
 * Usage: sched_probe.exe MODE [ARG...]
 *   at MINUTES COMMAND          NetScheduleJobAdd, a one-time AT job MINUTES from now      "at=STATUS"
 *   job NAME MINUTES DIR        a one-time job by the Task Scheduler 1.0 API (mstask) that starts this program with
 *                               "rec DIR" in DIR, MINUTES from now                          "job=HRESULT"
 *   rec DIR                     what the scheduler starts: writes DIR\run-<pid>.txt with "user=U session=S"
 * The scheduler passes a job's parameters as the whole command line, so "rec" is also looked for as the first
 * argument (argv[0]).
 */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <lmcons.h>
#include <lmat.h>
#include <lmapibuf.h>
#include <mstask.h>
#include <stdio.h>
#include <stdlib.h>

static int record(const WCHAR *dir)
{
    WCHAR user[256] = L"?", path[MAX_PATH];
    DWORD n = ARRAYSIZE(user), session = ~0u;
    FILE *f;

    GetUserNameW(user, &n);
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    swprintf(path, ARRAYSIZE(path), L"%ls\\run-%lu.txt", dir, GetCurrentProcessId());
    if (!(f = _wfopen(path, L"w"))) return 1;
    fprintf(f, "user=%ls session=%lu\n", user, session);
    fclose(f);
    return 0;
}

static void minutes_from_now(int minutes, SYSTEMTIME *st)
{
    FILETIME ft;
    ULARGE_INTEGER u;

    GetLocalTime(st);
    SystemTimeToFileTime(st, &ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += minutes * 600000000ull;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, st);
}

static int at_job(int minutes, WCHAR *command)
{
    AT_INFO info = { 0 };
    SYSTEMTIME st;
    DWORD id = 0;

    minutes_from_now(minutes, &st);
    info.JobTime = (st.wHour * 60 + st.wMinute) * 60000;
    info.Command = command;
    printf("at=%lu\n", NetScheduleJobAdd(NULL, (BYTE *)&info, &id));
    return 0;
}

static int task_job(const WCHAR *name, int minutes, const WCHAR *dir)
{
    TASK_TRIGGER trigger = { sizeof(trigger) };
    WCHAR self[MAX_PATH], params[MAX_PATH + 8];
    ITaskScheduler *scheduler;
    ITaskTrigger *itrigger;
    IPersistFile *file;
    SYSTEMTIME st;
    ITask *task;
    HRESULT hr;
    WORD index;

    GetModuleFileNameW(NULL, self, ARRAYSIZE(self));
    swprintf(params, ARRAYSIZE(params), L"rec %ls", dir);
    CoInitialize(NULL);
    hr = CoCreateInstance(&CLSID_CTaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskScheduler, (void **)&scheduler);
    if (SUCCEEDED(hr)) hr = ITaskScheduler_NewWorkItem(scheduler, name, &CLSID_CTask, &IID_ITask, (IUnknown **)&task);
    if (SUCCEEDED(hr)) hr = ITask_SetApplicationName(task, self);
    if (SUCCEEDED(hr)) hr = ITask_SetParameters(task, params);
    if (SUCCEEDED(hr)) hr = ITask_SetWorkingDirectory(task, dir);
    if (SUCCEEDED(hr)) hr = ITask_SetAccountInformation(task, L"", NULL);
    if (SUCCEEDED(hr)) hr = ITask_CreateTrigger(task, &index, &itrigger);
    if (SUCCEEDED(hr))
    {
        minutes_from_now(minutes, &st);
        trigger.wBeginYear = st.wYear;
        trigger.wBeginMonth = st.wMonth;
        trigger.wBeginDay = st.wDay;
        trigger.wStartHour = st.wHour;
        trigger.wStartMinute = st.wMinute;
        trigger.TriggerType = TASK_TIME_TRIGGER_ONCE;
        hr = ITaskTrigger_SetTrigger(itrigger, &trigger);
    }
    if (SUCCEEDED(hr)) hr = ITask_QueryInterface(task, &IID_IPersistFile, (void **)&file);
    if (SUCCEEDED(hr)) hr = IPersistFile_Save(file, NULL, TRUE);
    printf("job=%#lx\n", hr);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    if (argc >= 2 && !wcscmp(argv[0], L"rec")) return record(argv[1]);
    if (argc >= 3 && !wcscmp(argv[1], L"rec")) return record(argv[2]);
    if (argc >= 4 && !wcscmp(argv[1], L"at")) return at_job(_wtoi(argv[2]), argv[3]);
    if (argc >= 5 && !wcscmp(argv[1], L"job")) return task_job(argv[2], _wtoi(argv[3]), argv[4]);
    fprintf(stderr, "usage: sched_probe.exe at MINUTES COMMAND | job NAME MINUTES DIR | rec DIR\n");
    return 2;
}
