/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * BITS on an installed machine (docs/BITS.md, "On an installed machine"): a job over a power cut, and one download with HTTPS.
 *
 *   bits_image_probe start URL FOLDER   makes a job for URL?1 to ?3, waits until the store must know a part of it, and says when to cut
 *   bits_image_probe after              finds that job again, waits for its end, completes it and checks the content
 *   bits_image_probe get URL FILE       one download, any address; says how it ended
 *   bits_image_probe cancel             removes the jobs of this program
 *
 * The content for "start" comes from scripts/bits-image-server.py. Exit code 0: as expected.
 *
 * Build: x86_64-w64-mingw32-gcc -municode -O2 -Wall -o bits_image_probe.exe bits_image_probe.c -lole32
 *        (i686-w64-mingw32-gcc for the 32-bit one)
 */

#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <stdio.h>
#include <bits.h>

#define FILES 3
static const WCHAR job_name[] = L"bits_image_probe";
static IBackgroundCopyManager *manager;

static const WCHAR *state_name(BG_JOB_STATE state)
{
    static const WCHAR *names[] = { L"QUEUED", L"CONNECTING", L"TRANSFERRING", L"SUSPENDED", L"ERROR", L"TRANSIENT_ERROR", L"TRANSFERRED",
                                    L"ACKNOWLEDGED", L"CANCELLED" };
    return (unsigned int)state < ARRAYSIZE(names) ? names[state] : L"?";
}

static BG_JOB_STATE show(IBackgroundCopyJob *job, UINT64 *bytes)
{
    BG_JOB_PROGRESS progress = {0};
    BG_JOB_STATE state = -1;
    IBackgroundCopyError *error;
    BG_ERROR_CONTEXT context;
    HRESULT code;
    SYSTEMTIME now;

    IBackgroundCopyJob_GetState(job, &state);
    IBackgroundCopyJob_GetProgress(job, &progress);
    GetLocalTime(&now);
    wprintf(L"%02u:%02u:%02u  %ls, %lu of %lu files, %I64u of %I64d bytes", now.wHour, now.wMinute, now.wSecond, state_name(state),
            progress.FilesTransferred, progress.FilesTotal, progress.BytesTransferred, progress.BytesTotal);
    if (IBackgroundCopyJob_GetError(job, &error) == S_OK)
    {
        IBackgroundCopyError_GetError(error, &context, &code);
        IBackgroundCopyError_Release(error);
        wprintf(L", error %#lx (context %d)", code, context);
    }
    wprintf(L"\n");
    fflush(stdout);
    if (bytes) *bytes = progress.BytesTransferred;
    return state;
}

/* Is the job's file there? Only the service and the system may look into the folder; for others it says so. */
static BOOL is_job_kept(IBackgroundCopyJob *job)
{
    WCHAR path[MAX_PATH], name[40];
    DWORD error = 0;
    GUID id;

    IBackgroundCopyJob_GetId(job, &id);
    StringFromGUID2(&id, name, ARRAYSIZE(name));
    ExpandEnvironmentStringsW(L"%ALLUSERSPROFILE%\\Microsoft\\Network\\Downloader\\wine-jobs\\", path, ARRAYSIZE(path) - 50);
    wcscat(path, name);
    wcscat(path, L".job");
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) error = GetLastError();
    if (error == ERROR_ACCESS_DENIED) wprintf(L"(this user may not look into the store, so whether the job is in it is not known)\n");
    else if (error) wprintf(L"FAIL: %ls is not there, error %lu. The service has no store, so the job will not survive. Its log says why "
                            L"(WINEDEBUG=err+qmgr).\n", path, error);
    return !error || error == ERROR_ACCESS_DENIED;
}

static IBackgroundCopyJob *find_job(void)
{
    IBackgroundCopyJob *job, *found = NULL;
    IEnumBackgroundCopyJobs *jobs;
    WCHAR *name;
    ULONG count;

    if (FAILED(IBackgroundCopyManager_EnumJobs(manager, 0, &jobs))) return NULL;
    while (!found && IEnumBackgroundCopyJobs_Next(jobs, 1, &job, &count) == S_OK && count)
    {
        if (SUCCEEDED(IBackgroundCopyJob_GetDisplayName(job, &name)))
        {
            if (!wcscmp(name, job_name))
            {
                found = job;
                IBackgroundCopyJob_AddRef(found);
            }
            CoTaskMemFree(name);
        }
        IBackgroundCopyJob_Release(job);
    }
    IEnumBackgroundCopyJobs_Release(jobs);
    return found;
}

static int start(const WCHAR *url, const WCHAR *folder)
{
    WCHAR remote[1024], local[MAX_PATH];
    IBackgroundCopyJob *job;
    UINT64 bytes = 0;
    unsigned int i;
    HRESULT hr;
    GUID id;

    if ((job = find_job()))
    {
        wprintf(L"there is a job of this program already; \"after\" or \"cancel\" first\n");
        return 1;
    }
    hr = IBackgroundCopyManager_CreateJob(manager, job_name, BG_JOB_TYPE_DOWNLOAD, &id, &job);
    if (FAILED(hr))
    {
        wprintf(L"CreateJob: %#lx\n", hr);
        return 1;
    }
    for (i = 1; i <= FILES; i++)
    {
        swprintf(remote, ARRAYSIZE(remote), L"%ls?%u", url, i);
        swprintf(local, ARRAYSIZE(local), L"%ls\\bits-image-%u.bin", folder, i);
        DeleteFileW(local);
        hr = IBackgroundCopyJob_AddFile(job, remote, local);
        if (FAILED(hr))
        {
            wprintf(L"AddFile %ls -> %ls: %#lx\n", remote, local, hr);
            IBackgroundCopyJob_Cancel(job);
            return 1;
        }
    }
    IBackgroundCopyJob_SetMinimumRetryDelay(job, 5);
    IBackgroundCopyJob_Resume(job);
    for (i = 0; i < 25; i++)    /* the store is written every 10 seconds */
    {
        Sleep(1000);
        if (i % 5 == 4 && show(job, &bytes) == BG_JOB_STATE_TRANSFERRED) break;
    }
    if (!is_job_kept(job))
    {
        IBackgroundCopyJob_Cancel(job);
        return 1;
    }
    if (!bytes || show(job, &bytes) != BG_JOB_STATE_TRANSFERRING)
    {
        wprintf(L"FAIL: the transfer does not run. A slower server or larger files (bits-image-server.py --help)?\n");
        return 1;
    }
    wprintf(L"CUT THE POWER NOW. The job goes on meanwhile.\n");
    fflush(stdout);
    while (show(job, NULL) == BG_JOB_STATE_TRANSFERRING) Sleep(5000);
    wprintf(L"FAIL: the power was not cut before the end\n");
    return 1;
}

/* what bits-image-server.py sends: byte n of file f */
static BYTE content(UINT64 n, unsigned int f)
{
    return n * 7 + n / 251 + f * 13;
}

static BOOL check_file(IBackgroundCopyFile *file)
{
    static BYTE buffer[65536];
    BG_FILE_PROGRESS progress = {0};
    WCHAR *remote, *local, *query;
    BOOL ret = FALSE;
    UINT64 pos = 0;
    HANDLE handle;
    DWORD i, size;

    IBackgroundCopyFile_GetProgress(file, &progress);
    if (FAILED(IBackgroundCopyFile_GetRemoteName(file, &remote)) || FAILED(IBackgroundCopyFile_GetLocalName(file, &local))) return FALSE;
    query = wcsrchr(remote, '?');
    handle = CreateFileW(local, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (handle != INVALID_HANDLE_VALUE && query)
    {
        ret = TRUE;
        while (ret && ReadFile(handle, buffer, sizeof(buffer), &size, NULL) && size)
        {
            for (i = 0; ret && i < size; i++) ret = buffer[i] == content(pos + i, _wtoi(query + 1));
            pos += i;
        }
        if (ret) ret = pos == progress.BytesTotal;
        CloseHandle(handle);
    }
    wprintf(L"%ls: %ls", local, ret ? L"right" : L"WRONG");
    if (!ret) wprintf(L" near byte %I64u of %I64d", pos, progress.BytesTotal);
    wprintf(L"\n");
    CoTaskMemFree(remote);
    CoTaskMemFree(local);
    return ret;
}

static BG_JOB_STATE wait_end(IBackgroundCopyJob *job, unsigned int seconds)
{
    BG_JOB_STATE state = show(job, NULL);
    unsigned int i;

    for (i = 1; i <= seconds && state != BG_JOB_STATE_TRANSFERRED && state != BG_JOB_STATE_ERROR; i++)
    {
        Sleep(1000);
        if (i % 5) IBackgroundCopyJob_GetState(job, &state);
        else state = show(job, NULL);
    }
    return state;
}

static int after(void)
{
    IEnumBackgroundCopyFiles *files;
    IBackgroundCopyFile *file;
    IBackgroundCopyJob *job;
    unsigned int right = 0;
    UINT64 bytes;
    ULONG count;
    HRESULT hr;

    if (!(job = find_job()))
    {
        wprintf(L"FAIL: the job is gone\n");
        return 1;
    }
    show(job, &bytes);
    wprintf(L"The job is there. At most the last 10 seconds of a file come again: the server must show a request \"Range: bytes=N-\" for a "
            L"file that had run for longer.\n");
    if (wait_end(job, 1800) != BG_JOB_STATE_TRANSFERRED)
    {
        show(job, NULL);
        wprintf(L"FAIL: the job does not end\n");
        return 1;
    }
    show(job, NULL);
    IBackgroundCopyJob_EnumFiles(job, &files);
    hr = IBackgroundCopyJob_Complete(job);
    wprintf(L"Complete: %#lx\n", hr);
    while (IEnumBackgroundCopyFiles_Next(files, 1, &file, &count) == S_OK && count)
    {
        right += check_file(file);
        IBackgroundCopyFile_Release(file);
    }
    IEnumBackgroundCopyFiles_Release(files);
    wprintf(hr == S_OK && right == FILES ? L"PASS\n" : L"FAIL\n");
    return hr != S_OK || right != FILES;
}

static int get(const WCHAR *url, const WCHAR *path)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;
    GUID id;

    hr = IBackgroundCopyManager_CreateJob(manager, job_name, BG_JOB_TYPE_DOWNLOAD, &id, &job);
    if (SUCCEEDED(hr) && FAILED(hr = IBackgroundCopyJob_AddFile(job, url, path))) IBackgroundCopyJob_Cancel(job);
    if (FAILED(hr))
    {
        wprintf(L"FAIL: %#lx\n", hr);
        return 1;
    }
    IBackgroundCopyJob_Resume(job);
    state = wait_end(job, 120);
    show(job, NULL);
    if (state != BG_JOB_STATE_TRANSFERRED)
    {
        IBackgroundCopyJob_Cancel(job);
        wprintf(L"FAIL: not transferred\n");
        return 1;
    }
    hr = IBackgroundCopyJob_Complete(job);
    wprintf(hr == S_OK ? L"PASS: compare the file with another download of it\n" : L"FAIL: Complete %#lx\n", hr);
    return hr != S_OK;
}

int wmain(int argc, WCHAR **argv)
{
    IBackgroundCopyJob *job;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER, &IID_IBackgroundCopyManager, (void **)&manager);
    if (FAILED(hr))
    {
        wprintf(L"FAIL: no BITS service, %#lx\n", hr);
        return 1;
    }
    if (argc == 4 && !wcscmp(argv[1], L"start")) return start(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"after")) return after();
    if (argc == 4 && !wcscmp(argv[1], L"get")) return get(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"cancel"))
    {
        while ((job = find_job()) && IBackgroundCopyJob_Cancel(job) >= 0)
        {
            IBackgroundCopyJob_Release(job);
            Sleep(500);     /* the service takes it from the list a moment later */
        }
        return job != NULL;
    }
    wprintf(L"bits_image_probe start URL FOLDER | after | get URL FILE | cancel\n");
    return 2;
}
