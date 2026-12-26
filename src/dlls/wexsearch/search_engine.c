/*
 * WineExplorer Desktop Environment - file search engine (Search Companion, instant search)
 *
 * Walks the folders to look in on a worker thread, like Windows XP's search when the Indexing Service does not cover
 * the location, and posts every match to the window that asked.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <shlwapi.h>

#include "search_engine.h"
#include "textmatch.h"

#define TEXT_CHUNK (1024 * 1024)

/* Threads of searches, stopped ones included.  A stopped search whose thread hangs in a call to a share that does not
 * answer keeps that thread until the call returns; it posts nothing more and frees itself then.  So that searches
 * started again and again on a dead share do not pile up threads without end, search_start starts no more than
 * MAX_THREADS: beyond that it fails (returns NULL, as when no thread can be made) until hung calls return. */
#define MAX_THREADS 64
static LONG thread_count;

struct search_job
{
    SEARCH_CRITERIA c;
    HWND notify;
    UINT id;
    volatile LONG stop;
    HWND relay;            /* the thread posts here; see relay_proc */
    LONG refs;             /* the caller's, the thread's and one per message on its way: the last frees the job */
    HMODULE module;        /* keeps the DLL loaded while the thread runs */
    LONG count;
    DWORD last_folder_tick;
    WCHAR windir[MAX_PATH];
    /* compiled phrase matcher and reusable chunk buffer */
    TEXTMATCH *tm;
    BYTE *read_buf;
};

void search_criteria_init(SEARCH_CRITERIA *c)
{
    memset(c, 0, sizeof(*c));
    c->subfolders = TRUE;
    c->system_folders = TRUE;
}

int search_local_drives(WCHAR roots[][MAX_PATH], int max)
{
    char *(CDECL *get_unix_name)(const WCHAR *) =
        (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name");
    DWORD drives = GetLogicalDrives();
    int i, n = 0;

    for (i = 0; i < 26 && n < max; i++)
    {
        WCHAR root[4] = { 'A' + i, ':', '\\', 0 };
        char *unix_name;
        BOOL whole_system = FALSE;

        if (!(drives & (1 << i)) || GetDriveTypeW(root) != DRIVE_FIXED) continue;
        /* Z: shows the whole Linux file system: it is no Windows hard drive */
        if (get_unix_name && (unix_name = get_unix_name(root)))
        {
            whole_system = !strcmp(unix_name, "/");
            HeapFree(GetProcessHeap(), 0, unix_name);
        }
        if (whole_system) continue;
        lstrcpyW(roots[n++], root);
    }
    return n;
}

/* one pattern of the name field: with wildcards it is a file specification, otherwise a part of the name */
static BOOL name_matches(const SEARCH_CRITERIA *c, const WCHAR *name)
{
    const WCHAR *p = c->names;
    WCHAR token[MAX_PATH];

    if (!c->names[0]) return TRUE;
    while (*p)
    {
        int n = 0;
        while (*p == ';' || *p == ',' || *p == ' ') p++;
        while (*p && *p != ';' && *p != ',' && n < MAX_PATH - 1) token[n++] = *p++;
        while (n && token[n - 1] == ' ') n--;
        token[n] = 0;
        if (!n) continue;
        if (wcspbrk(token, L"*?") ? PathMatchSpecW(name, token) : StrStrIW(name, token) != NULL) return TRUE;
    }
    return FALSE;
}

static BOOL type_matches(const SEARCH_CRITERIA *c, const WCHAR *name, BOOL folder)
{
    const WCHAR *ext;
    WCHAR key[MAX_PATH + 2];

    if (!c->extensions[0]) return TRUE;
    if (folder) return FALSE;
    ext = PathFindExtensionW(name);
    if (!*ext) return FALSE;
    swprintf(key, ARRAY_SIZE(key), L"%s;", ext);
    return StrStrIW(c->extensions, key) != NULL;
}

static BOOL date_matches(const SEARCH_CRITERIA *c, const WIN32_FIND_DATAW *fd)
{
    const FILETIME *t;

    switch (c->date_kind)
    {
    case SEARCH_DATE_MODIFIED: t = &fd->ftLastWriteTime; break;
    case SEARCH_DATE_CREATED: t = &fd->ftCreationTime; break;
    case SEARCH_DATE_ACCESSED: t = &fd->ftLastAccessTime; break;
    default: return TRUE;
    }
    return CompareFileTime(t, &c->date_from) >= 0 && CompareFileTime(t, &c->date_to) <= 0;
}

static BOOL size_matches(const SEARCH_CRITERIA *c, ULONGLONG size, BOOL folder)
{
    if (!c->size_min && !c->size_max) return TRUE;
    if (folder) return FALSE;
    return size >= c->size_min && (!c->size_max || size <= c->size_max);
}

/* ---- "A word or phrase in the file" ---- */

static BOOL file_contains(struct search_job *job, const WCHAR *path)
{
    HANDLE file;
    DWORD got;
    BOOL found = FALSE;

    if (!job->tm || !job->read_buf) return FALSE;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    textmatch_reset(job->tm);
    /* read in chunks; textmatch keeps the tail across chunk borders so multi-byte letters and phrases are intact */
    while (!found && !job->stop && ReadFile(file, job->read_buf, TEXT_CHUNK, &got, NULL) && got)
        found = textmatch_feed(job->tm, job->read_buf, got);
    if (!found && !job->stop) found = textmatch_finish(job->tm);
    CloseHandle(file);
    return found;
}

/* ---- the walk ---- */

/* posts to the relay window, which holds a reference of the job until it has handled the message */
static BOOL post(struct search_job *job, UINT msg, LPARAM lparam)
{
    if (job->stop) return FALSE;
    InterlockedIncrement(&job->refs);
    if (PostMessageW(job->relay, msg, (WPARAM)job, lparam)) return TRUE;
    InterlockedDecrement(&job->refs);   /* never the last: the thread holds one */
    return FALSE;
}

static void post_folder(struct search_job *job, const WCHAR *folder)
{
    DWORD now = GetTickCount();
    WCHAR *copy;

    if (now - job->last_folder_tick < 150) return;
    job->last_folder_tick = now;
    if ((copy = _wcsdup(folder)) && !post(job, WM_SEARCH_FOLDER, (LPARAM)copy)) free(copy);
}

static void found(struct search_job *job, const WCHAR *path, const WIN32_FIND_DATAW *fd)
{
    size_t bytes = (wcslen(path) + 1) * sizeof(*path);
    SEARCH_RESULT *r = malloc(sizeof(*r) + bytes);

    if (!r) return;
    memcpy(r->path, path, bytes);
    r->attributes = fd->dwFileAttributes;
    r->size = ((ULONGLONG)fd->nFileSizeHigh << 32) | fd->nFileSizeLow;
    r->modified = fd->ftLastWriteTime;
    if (post(job, WM_SEARCH_RESULT, (LPARAM)r)) InterlockedIncrement(&job->count);
    else free(r);
}

static BOOL skip_folder(struct search_job *job, const WCHAR *path, DWORD attributes)
{
    if (!job->c.hidden && (attributes & FILE_ATTRIBUTE_HIDDEN)) return TRUE;
    if (!job->c.system_folders && ((attributes & FILE_ATTRIBUTE_SYSTEM) || !wcsicmp(path, job->windir))) return TRUE;
    return attributes & FILE_ATTRIBUTE_REPARSE_POINT;   /* links to elsewhere: searched once, where they point */
}

/* Keep ordinary DOS paths short when possible for shell consumers. For long
 * absolute paths use the NT namespace spelling understood by Win32 file I/O. */
static WCHAR *join_path(const WCHAR *folder, const WCHAR *name)
{
    size_t len = wcslen(folder), name_len = wcslen(name);
    BOOL sep = len && folder[len - 1] != '\\';
    const WCHAR *prefix = L"";
    size_t count = len + sep + name_len + 1, extra;
    WCHAR *path, *end;

    if (count > MAX_PATH && wcsncmp(folder, L"\\\\?\\", 4) && wcsncmp(folder, L"\\\\.\\", 4))
    {
        if (len >= 3 && folder[1] == ':' && folder[2] == '\\') prefix = L"\\\\?\\";
        else if (len >= 3 && folder[0] == '\\' && folder[1] == '\\')
        {
            prefix = L"\\\\?\\UNC\\";
            folder += 2;
            len -= 2;
            count -= 2;
        }
    }
    extra = wcslen(prefix);
    if (count + extra > 32767 || !(path = malloc((count + extra) * sizeof(*path)))) return NULL;
    memcpy(path, prefix, extra * sizeof(*path));
    end = path + extra;
    memcpy(end, folder, len * sizeof(*path));
    end += len;
    if (sep) *end++ = '\\';
    memcpy(end, name, (name_len + 1) * sizeof(*path));
    return path;
}

static void walk(struct search_job *job, const WCHAR *folder, int depth)
{
    WCHAR *pattern, *path;
    WIN32_FIND_DATAW fd;
    HANDLE find;

    if (job->stop || depth > 64) return;
    post_folder(job, folder);
    if (!(pattern = join_path(folder, L"*"))) return;
    find = FindFirstFileW(pattern, &fd);
    free(pattern);
    if (find == INVALID_HANDLE_VALUE) return;
    do
    {
        BOOL dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        ULONGLONG size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;

        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!job->c.hidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
        if (!(path = join_path(folder, fd.cFileName))) continue;

        if (name_matches(&job->c, fd.cFileName) && type_matches(&job->c, fd.cFileName, dir) &&
            date_matches(&job->c, &fd) && size_matches(&job->c, size, dir) &&
            (!job->c.text[0] || (!dir && file_contains(job, path))))
            found(job, path, &fd);

        if (dir && job->c.subfolders && !skip_folder(job, path, fd.dwFileAttributes)) walk(job, path, depth + 1);
        free(path);
    } while (!job->stop && FindNextFileW(find, &fd));
    FindClose(find);
}

static void job_release(struct search_job *job)
{
    if (InterlockedDecrement(&job->refs)) return;
    textmatch_destroy(job->tm);
    free(job->read_buf);
    free(job);
}

/* The thread posts to a message-only window of the thread that started the search, not to the window itself.  It runs
 * on the same thread as search_stop, so it passes a message on to the window only while the job is not stopped, and
 * frees the payload otherwise.  So nothing of a stopped job reaches a window, also not one that took a reused handle,
 * and no payload is lost when the window goes: search_stop need not look into the queue, which would also run the
 * messages other threads send to the window. */
static LRESULT CALLBACK relay_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct search_job *job = (struct search_job *)wparam;

    if (msg < WM_SEARCH_RESULT || msg > WM_SEARCH_DONE) return DefWindowProcW(hwnd, msg, wparam, lparam);
    if (!job->stop && IsWindow(job->notify)) SendMessageW(job->notify, msg, job->id, lparam);
    else if (msg != WM_SEARCH_DONE) free((void *)lparam);
    job_release(job);
    return 0;
}

/* one relay window per thread; it lives as long as the thread and keeps the DLL loaded for it */
static HWND relay_window(void)
{
    static const WCHAR class[] = L"WexSearchRelay";
    WNDCLASSW wc = {0};
    HMODULE module;
    HWND hwnd = NULL;

    while ((hwnd = FindWindowExW(HWND_MESSAGE, hwnd, class, NULL)))
        if (GetWindowThreadProcessId(hwnd, NULL) == GetCurrentThreadId()) return hwnd;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)relay_proc, &module)) return NULL;
    wc.lpfnWndProc = relay_proc;
    wc.hInstance = module;
    wc.lpszClassName = class;
    RegisterClassW(&wc);
    if (!(hwnd = CreateWindowExW(0, class, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL))) FreeLibrary(module);
    return hwnd;
}

static DWORD WINAPI search_thread(void *arg)
{
    struct search_job *job = arg;
    HMODULE module = job->module;
    int i;

    for (i = 0; i < job->c.root_count && !job->stop; i++) walk(job, job->c.roots[i], 0);
    post(job, WM_SEARCH_DONE, job->count);
    job_release(job);
    InterlockedDecrement(&thread_count);
    FreeLibraryAndExitThread(module, 0);
    return 0;
}

SEARCH_JOB *search_start(const SEARCH_CRITERIA *c, HWND notify, UINT id)
{
    struct search_job *job = calloc(1, sizeof(*job));

    if (!job) return NULL;
    job->c = *c;
    job->notify = notify;
    job->id = id;
    GetWindowsDirectoryW(job->windir, MAX_PATH);
    if (c->text[0])
    {
        job->c.text[ARRAY_SIZE(job->c.text) - 1] = 0;
        job->tm = textmatch_create(job->c.text, job->c.case_sensitive, CP_ACP);
        job->read_buf = malloc(TEXT_CHUNK);
        if (!job->tm || !job->read_buf)
        {
            textmatch_destroy(job->tm);
            free(job->read_buf);
            free(job);
            return NULL;
        }
    }
    job->refs = 2;
    job->relay = relay_window();
    if (InterlockedIncrement(&thread_count) <= MAX_THREADS && job->relay &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)search_thread, &job->module))
    {
        HANDLE thread = CreateThread(NULL, 0, search_thread, job, 0, NULL);

        if (thread)
        {
            CloseHandle(thread);
            return job;
        }
        FreeLibrary(job->module);
    }
    InterlockedDecrement(&thread_count);
    textmatch_destroy(job->tm);
    free(job->read_buf);
    free(job);
    return NULL;
}

/* relay_proc runs on this thread, so after this nothing of the job reaches the window; its queued messages free their
 * payload when the relay handles them */
void search_stop(SEARCH_JOB *job)
{
    if (!job) return;
    job->stop = 1;
    job_release(job);
}
