/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): DelegateInput's results for the cases of Wine's user32 test (test_delegated_input): a NULL
 * delegate, the desktop window, a sink value that is no sink, a delegate of another thread, and a message-only window of the
 * calling thread with its own composition input sink (with a NULL callback and data, unlike the Windows App SDK). Prints the result
 * and the last error of each. No input is sent. 64-bit only (the 32-bit sink block layout is not known).
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o delegateinput-probe.exe delegateinput-probe.c
 */
#include <windows.h>
#include <stdio.h>

typedef UINT_PTR (WINAPI *delegate_fn)(void *, void *, void *, HWND, UINT_PTR, UINT_PTR, HANDLE);
typedef LONG (WINAPI *create_sink_fn)(const void *, HANDLE *);
typedef LONG (WINAPI *close_sink_fn)(HANDLE);

static create_sink_fn create_sink;
static HWND other_thread_window;

static HANDLE make_sink(HWND hwnd)
{
    ULONG_PTR block[0xe8 / sizeof(ULONG_PTR)] = {0xe8};
    HANDLE sink = NULL;
    unsigned int i;
    LONG status;

    for (i = 0; i < 4; i++) { block[1 + i * 7] = 2; block[2 + i * 7] = (ULONG_PTR)hwnd; }
    status = create_sink(block, &sink);
    printf("NtCreateCompositionInputSink(%p) %#lx sink %p\n", hwnd, status, sink);
    return sink;
}

static DWORD WINAPI other_thread(void *arg)
{
    MSG msg;
    other_thread_window = CreateWindowW(L"static", L"other", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0);
    SetEvent(arg);
    while (GetMessageW(&msg, 0, 0, 0)) DispatchMessageW(&msg);
    return 0;
}

static void try_p1(delegate_fn fn, const char *what, void *p1, HWND delegate, HANDLE sink)
{
    UINT_PTR ret;
    SetLastError(0xdeadbeef);
    ret = fn(p1, 0, 0, delegate, 0x1000, 0, sink);
    printf("%-46s -> %Iu, last error %lu\n", what, ret, GetLastError());
}

static void try(delegate_fn fn, const char *what, HWND delegate, HANDLE sink)
{
    try_p1(fn, what, NULL, delegate, sink);
}

int main(void)
{
    HMODULE user32 = LoadLibraryW(L"user32.dll"), win32u = LoadLibraryW(L"win32u.dll");
    delegate_fn fn = (delegate_fn)GetProcAddress(user32, "DelegateInput");
    close_sink_fn close_sink = (close_sink_fn)GetProcAddress(win32u, "NtCloseCompositionInputSink");
    HANDLE sink, other_sink, ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    DWORD tid;
    HWND own;

    setvbuf(stdout, NULL, _IONBF, 0);
    create_sink = (create_sink_fn)GetProcAddress(win32u, "NtCreateCompositionInputSink");
    printf("DelegateInput %p, NtCreateCompositionInputSink %p\n", fn, create_sink);
    if (!fn || !create_sink || !close_sink) return 1;

    own = CreateWindowW(L"static", L"own", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0);
    CreateThread(NULL, 0, other_thread, ready, 0, &tid);
    WaitForSingleObject(ready, 5000);
    sink = make_sink(own);
    other_sink = make_sink(own);

    try(fn, "NULL delegate", NULL, sink);
    try(fn, "desktop window", GetDesktopWindow(), sink);
    try(fn, "bogus sink", own, (HANDLE)0xdeadbeef);
    try(fn, "delegate of another thread", other_thread_window, other_sink);
    try(fn, "own message-only window, own sink", own, sink);
    try(fn, "the same again", own, sink);

    /* the first argument: Notepad passes a handle there (the source thread?) */
    {
        HANDLE other_thread_handle = OpenThread(THREAD_ALL_ACCESS, FALSE, tid), self = NULL, s3, s4, s5;

        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE, DUPLICATE_SAME_ACCESS);
        s3 = make_sink(own);
        s4 = make_sink(own);
        s5 = make_sink(own);
        try_p1(fn, "p1 other thread's handle, own window", other_thread_handle, own, s3);
        try_p1(fn, "p1 own thread handle, own window", self, own, s4);
        try_p1(fn, "p1 own thread handle, other thread's window", self, other_thread_window, s5);
        try_p1(fn, "p1 other thread id, own window", (void *)(ULONG_PTR)tid, own, make_sink(own));
        try_p1(fn, "p1 an event handle, own window", CreateEventW(NULL, FALSE, FALSE, NULL), own, make_sink(own));
    }

    close_sink(sink);
    close_sink(other_sink);
    DestroyWindow(own);
    PostThreadMessageW(tid, WM_QUIT, 0, 0);
    return 0;
}
