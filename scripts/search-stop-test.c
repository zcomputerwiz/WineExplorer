/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* search-stop-test: builds src/dlls/wexsearch/search_engine.c with file functions that block until the test lets
 * them go, and checks that search_stop returns at once, that nothing is posted after it, that nothing leaks, that
 * 1000 quick starts and stops leave no thread, and that a search that is not stopped finds what it should.
 * Last line: PASS or FAIL search-stop-test. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shlwapi.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static HANDLE gate;              /* manual reset: set = blocked calls go on */
static HANDLE entered;           /* auto reset: a blocked call was reached */
static volatile LONG block_read, block_find;
static volatile LONG allocs;     /* allocations of search_engine.c not yet freed */

static void wait_gate(volatile LONG *flag)
{
    if (!*flag) return;
    SetEvent(entered);
    WaitForSingleObject(gate, INFINITE);
}

static BOOL WINAPI test_ReadFile(HANDLE file, void *buf, DWORD size, DWORD *got, OVERLAPPED *ov)
{
    wait_gate(&block_read);
    return ReadFile(file, buf, size, got, ov);
}

static HANDLE WINAPI test_FindFirstFileW(const WCHAR *pattern, WIN32_FIND_DATAW *fd)
{
    wait_gate(&block_find);
    return FindFirstFileW(pattern, fd);
}

/* every search thread, to see that none is left */
static HANDLE threads[4096];
static LONG thread_total;

static HANDLE WINAPI test_CreateThread(SECURITY_ATTRIBUTES *sa, SIZE_T stack, LPTHREAD_START_ROUTINE proc,
                                       void *arg, DWORD flags, DWORD *id)
{
    HANDLE t = CreateThread(sa, stack, proc, arg, flags, id);
    LONG n;

    if (t && (n = InterlockedIncrement(&thread_total) - 1) < (LONG)ARRAY_SIZE(threads))
        DuplicateHandle(GetCurrentProcess(), t, GetCurrentProcess(), &threads[n], 0, FALSE, DUPLICATE_SAME_ACCESS);
    return t;
}

static void *test_malloc(size_t n) { void *p = malloc(n); if (p) InterlockedIncrement(&allocs); return p; }
static void *test_calloc(size_t n, size_t s) { void *p = calloc(n, s); if (p) InterlockedIncrement(&allocs); return p; }
static WCHAR *test_wcsdup(const WCHAR *s) { WCHAR *p = _wcsdup(s); if (p) InterlockedIncrement(&allocs); return p; }
static void test_free(void *p) { if (p) InterlockedDecrement(&allocs); free(p); }

#define ReadFile test_ReadFile
#define FindFirstFileW test_FindFirstFileW
#define CreateThread test_CreateThread
#define malloc test_malloc
#define calloc test_calloc
#define _wcsdup test_wcsdup
#define free test_free
#include "search_engine.c"

static int fails;
static HWND wnd;
static WCHAR base[MAX_PATH];

static void check(BOOL ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

static UINT pump_id;
static int pump_n, pump_results;
static BOOL pump_done;

/* a job that the window stops from inside its first message of one kind, and what comes after that */
static SEARCH_JOB *inside_job;
static UINT inside_msg;
static int inside_after;
static BOOL inside_stopped;
static const WCHAR *expected_result_path;
static BOOL found_expected_path;

/* the window of the test: counts the search messages that reach it */
static LRESULT CALLBACK test_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg < WM_SEARCH_RESULT || msg > WM_SEARCH_DONE) return DefWindowProcW(hwnd, msg, wparam, lparam);
    if (wparam == pump_id && msg == WM_SEARCH_RESULT)
    {
        SEARCH_RESULT *result = (SEARCH_RESULT *)lparam;

        pump_results++;
        if (expected_result_path && !wcscmp(result->path, expected_result_path)) found_expected_path = TRUE;
    }
    if (wparam == pump_id && msg == WM_SEARCH_DONE) pump_done = TRUE;
    if (inside_stopped) inside_after++;
    if (inside_job && msg == inside_msg)
    {
        search_stop(inside_job);
        inside_job = NULL;
        inside_stopped = TRUE;
    }
    if (msg != WM_SEARCH_DONE) free((void *)lparam);
    pump_n++;
    return 0;
}

/* handles the messages of this thread for ms; returns how many search messages reached the window */
static int pump(DWORD ms, UINT id, int *results, BOOL *done)
{
    DWORD start = GetTickCount();
    MSG msg;

    pump_id = id;
    pump_n = pump_results = 0;
    pump_done = FALSE;
    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (done && pump_done) break;
        Sleep(5);
    } while (GetTickCount() - start < ms);
    if (results) *results = pump_results;
    if (done) *done = pump_done;
    return pump_n;
}

static BOOL all_threads_ended(DWORD ms)
{
    DWORD start = GetTickCount();
    LONG i, n = min(thread_total, (LONG)ARRAY_SIZE(threads));

    for (i = 0; i < n; i++)
    {
        DWORD left = GetTickCount() - start < ms ? ms - (GetTickCount() - start) : 0;
        if (WaitForSingleObject(threads[i], left) != WAIT_OBJECT_0) return FALSE;
    }
    for (i = 0; i < n; i++) CloseHandle(threads[i]);
    thread_total = 0;
    return TRUE;
}

/* the old search_stop waits for the thread: let it go after a while so that the test ends and says FAIL */
static DWORD WINAPI watchdog(void *arg)
{
    if (WaitForSingleObject(arg, 2000) == WAIT_TIMEOUT) SetEvent(gate);
    return 0;
}

static void stop_while_blocked(const char *what, volatile LONG *flag, BOOL text)
{
    SEARCH_CRITERIA c;
    SEARCH_JOB *job;
    HANDLE back = CreateEventW(NULL, TRUE, FALSE, NULL), dog;
    LARGE_INTEGER f, t0, t1;
    char label[128];
    double ms;

    search_criteria_init(&c);
    lstrcpyW(c.roots[0], base);
    c.root_count = 1;
    if (text) lstrcpyW(c.text, L"needle");
    ResetEvent(gate);
    *flag = 1;
    job = search_start(&c, wnd, 1);
    check(job && WaitForSingleObject(entered, 5000) == WAIT_OBJECT_0, "the search reached the blocked call");
    dog = CreateThread(NULL, 0, watchdog, back, 0, NULL);
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    search_stop(job);
    QueryPerformanceCounter(&t1);
    SetEvent(back);
    ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    sprintf(label, "search_stop returns within 100 ms while %s is blocked (%.1f ms)", what, ms);
    check(ms < 100, label);
    *flag = 0;
    SetEvent(gate);
    check(all_threads_ended(5000), "the thread ends once the call returns");
    check(!pump(300, 1, NULL, NULL), "no message arrives after search_stop");
    check(!allocs, "nothing leaks");
    WaitForSingleObject(dog, INFINITE);
    CloseHandle(dog);
    CloseHandle(back);
}

static void many(BOOL dead)
{
    SEARCH_CRITERIA c;
    int i, refused = 0;
    char label[128];

    search_criteria_init(&c);
    lstrcpyW(c.roots[0], base);
    c.root_count = 1;
    if (dead) ResetEvent(gate);
    block_find = dead;
    for (i = 0; i < 1000; i++)
    {
        SEARCH_JOB *job = search_start(&c, wnd, 100 + i);
        if (!job) refused++;
        search_stop(job);
    }
    sprintf(label, "1000 quick starts and stops%s (%d not started)", dead ? " on a share that does not answer" : "",
            refused);
    check(TRUE, label);
    if (dead) Sleep(200);
    block_find = 0;
    SetEvent(gate);
    check(all_threads_ended(30000), "no thread is left");
    check(!pump(300, ~0u, NULL, NULL), "no message arrives after search_stop");
    check(!allocs, "nothing leaks");
}

static void write_file(const WCHAR *name, const char *text)
{
    WCHAR path[MAX_PATH];
    HANDLE h;
    DWORD w;

    PathCombineW(path, base, name);
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(h, text, (DWORD)strlen(text), &w, NULL);
    CloseHandle(h);
}

static void finds(const WCHAR *names, const WCHAR *text, int want, const char *what)
{
    SEARCH_CRITERIA c;
    SEARCH_JOB *job;
    BOOL done = FALSE;
    int results = 0;
    char label[160];

    search_criteria_init(&c);
    lstrcpyW(c.roots[0], base);
    c.root_count = 1;
    lstrcpyW(c.names, names);
    lstrcpyW(c.text, text);
    job = search_start(&c, wnd, 7);
    pump(10000, 7, &results, &done);
    search_stop(job);
    sprintf(label, "a search that is not stopped finds %s: %d of %d", what, results, want);
    check(done && results == want, label);
    check(all_threads_ended(5000), "its thread ends");
    check(!allocs, "nothing leaks");
}

/* as Search Companion does at the end of a search */
static void stop_inside(UINT msg, const char *what)
{
    SEARCH_CRITERIA c;
    char label[128];
    DWORD start;
    MSG m;
    int i, after = 0, never = 0;

    for (i = 0; i < 300 && never < 3; i++)
    {
        search_criteria_init(&c);
        lstrcpyW(c.roots[0], base);
        c.root_count = 1;
        inside_msg = msg;
        inside_after = 0;
        inside_stopped = FALSE;
        inside_job = search_start(&c, wnd, 9);
        start = GetTickCount();
        while (!inside_stopped && GetTickCount() - start < 3000)
        {
            while (!inside_stopped && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            Sleep(0);
        }
        if (!inside_stopped)
        {
            never++;
            if (inside_job) search_stop(inside_job);
            inside_job = NULL;
        }
        pump(i % 20 ? 2 : 40, ~0u, NULL, NULL);
        after += inside_after;
    }
    inside_stopped = FALSE;
    sprintf(label, "300 searches stopped from inside %s: %d messages after it, %d never came", what, after, never);
    check(!after && !never, label);
    check(all_threads_ended(10000), "no thread is left");
    pump(200, ~0u, NULL, NULL);
    check(!allocs, "nothing leaks");
}

static void finds_long_path(void)
{
    WCHAR dirs[4][1024], file[1024], name[81];
    static const char content[] = "long path contents";
    unsigned int i;
    DWORD written;
    HANDLE handle;

    wmemset(name, L'd', ARRAY_SIZE(name) - 1);
    name[ARRAY_SIZE(name) - 1] = 0;
    for (i = 0; i < ARRAY_SIZE(dirs); ++i)
    {
        if (i) swprintf(dirs[i], ARRAY_SIZE(dirs[i]), L"%ls\\%ls", dirs[i - 1], name);
        else swprintf(dirs[i], ARRAY_SIZE(dirs[i]), L"\\\\?\\%ls\\%ls", base, name);
        if (!CreateDirectoryW(dirs[i], NULL)) break;
    }
    check(i == ARRAY_SIZE(dirs), "created the deep test directory");
    if (i == ARRAY_SIZE(dirs))
    {
        swprintf(file, ARRAY_SIZE(file), L"%ls\\b349.txt", dirs[i - 1]);
        check(wcslen(file) > MAX_PATH, "fixture path exceeds MAX_PATH");
        handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        check(handle != INVALID_HANDLE_VALUE, "created a file below the long path");
        if (handle != INVALID_HANDLE_VALUE)
        {
            check(WriteFile(handle, content, sizeof(content) - 1, &written, NULL) &&
                  written == sizeof(content) - 1, "wrote the long-path fixture");
            CloseHandle(handle);
            expected_result_path = file;
            found_expected_path = FALSE;
            finds(L"b349.txt", L"long path contents", 1, "file contents beyond MAX_PATH");
            check(found_expected_path, "search returns the whole long path");
            expected_result_path = NULL;
            DeleteFileW(file);
        }
    }
    while (i) RemoveDirectoryW(dirs[--i]);
}

int main(void)
{
    WCHAR tmp[MAX_PATH], path[MAX_PATH];
    WNDCLASSW wc = {0};

    gate = CreateEventW(NULL, TRUE, TRUE, NULL);
    entered = CreateEventW(NULL, FALSE, FALSE, NULL);
    wc.lpfnWndProc = test_proc;
    wc.lpszClassName = L"SearchStopTest";
    RegisterClassW(&wc);
    wnd = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    GetTempPathW(MAX_PATH, tmp);
    wsprintfW(base, L"%ssearch-stop-%lu", tmp, GetCurrentProcessId());
    CreateDirectoryW(base, NULL);
    PathCombineW(path, base, L"sub");
    CreateDirectoryW(path, NULL);
    write_file(L"a.txt", "a needle in a haystack");
    write_file(L"b.txt", "only hay");
    write_file(L"c.log", "another needle");
    write_file(L"sub\\d.txt", "the needle again");
    write_file(L"sub\\e.dat", "nothing");

    stop_inside(WM_SEARCH_RESULT, "a result");
    stop_inside(WM_SEARCH_FOLDER, "a folder");
    stop_inside(WM_SEARCH_DONE, "the end");
    stop_while_blocked("a read", &block_read, TRUE);
    stop_while_blocked("a folder listing", &block_find, FALSE);
    many(FALSE);
    many(TRUE);
    finds(L"", L"", 6, "every file and folder");
    finds(L"*.txt", L"", 3, "the .txt files");
    finds(L"", L"needle", 3, "the files with the phrase");
    finds(L"*.txt", L"needle", 2, "the .txt files with the phrase");
    finds_long_path();

    {
        static const WCHAR *made[] = { L"a.txt", L"b.txt", L"c.log", L"sub\\d.txt", L"sub\\e.dat" };
        int i;
        for (i = 0; i < (int)ARRAY_SIZE(made); i++) { PathCombineW(path, base, made[i]); DeleteFileW(path); }
        PathCombineW(path, base, L"sub");
        RemoveDirectoryW(path);
        RemoveDirectoryW(base);
    }
    printf("%s search-stop-test: %d failed\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
