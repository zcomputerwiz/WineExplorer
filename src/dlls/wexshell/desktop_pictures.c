/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <commoncontrols.h>

#include "desktop_pictures.h"
#include "path_job.h"
#include "shellres.h"

/* The pictures to be read are in a queue, and up to MAX_DESKTOP_ICON_JOBS readers take them one by one. A target that does not answer
 * holds its reader for as long as it takes, so there are never more waiting threads than that. For the others to get their pictures
 * nevertheless, the files and the shortcuts themselves, which are in the desktop's folder, come first, then the shortcuts to the system
 * drive, and of those whose targets are in the same place (a server, a mounted drive) only one is read at a time: a share that is gone
 * holds one reader, however many shortcuts lead to it. Four places that are gone hold all, until one of them answers. */
struct desktop_picture
{
    LONG refs, done, dropped;
    struct desktop_picture *next;   /* in the queue, or among those that are being read */
    BOOL shortcut, target_known, near_target;
    int size;
    HICON icon;
    WCHAR path[MAX_PATH];
    WCHAR source[MAX_PATH];         /* the file or folder outside the desktop that a shortcut's picture is in */
    WCHAR place[MAX_PATH];
};

static SRWLOCK pictures_lock = SRWLOCK_INIT;
static struct desktop_picture *queue, *reading;
static struct path_job *readers[MAX_DESKTOP_ICON_JOBS];

static void release_picture(struct desktop_picture *picture)
{
    if (InterlockedDecrement(&picture->refs)) return;
    if (picture->icon) DestroyIcon(picture->icon);
    free(picture);
}

/* the next three with the lock held */
static void append_picture(struct desktop_picture *picture)
{
    struct desktop_picture **end = &queue;

    while (*end) end = &(*end)->next;
    picture->next = NULL;
    *end = picture;
}

static BOOL place_is_held(const WCHAR *place)
{
    const struct desktop_picture *other;

    if (!place[0]) return FALSE;
    for (other = reading; other; other = other->next)
        if (CompareStringOrdinal(other->place, -1, place, -1, TRUE) == CSTR_EQUAL) return TRUE;
    return FALSE;
}

/* where the next one to be read is in the queue, NULL when there is none or its place is held */
static struct desktop_picture **find_next_picture(void)
{
    struct desktop_picture **link = &queue, **near_one = NULL, **far_one = NULL, *picture;

    while ((picture = *link))
    {
        if (InterlockedCompareExchange(&picture->dropped, 0, 0))
        {
            *link = picture->next;
            release_picture(picture);
            continue;
        }
        if (!picture->target_known) return link;
        if (!place_is_held(picture->place))
        {
            if (!near_one && picture->near_target) near_one = link;
            else if (!far_one) far_one = link;
        }
        link = &picture->next;
    }
    return near_one ? near_one : far_one;
}

static struct desktop_picture *begin_picture(void)
{
    struct desktop_picture **link, *picture = NULL;

    AcquireSRWLockExclusive(&pictures_lock);
    if ((link = find_next_picture()))
    {
        picture = *link;
        *link = picture->next;
        picture->next = reading;
        reading = picture;
    }
    ReleaseSRWLockExclusive(&pictures_lock);
    return picture;
}

static void end_picture(struct desktop_picture *picture, BOOL again)
{
    struct desktop_picture **link = &reading;

    AcquireSRWLockExclusive(&pictures_lock);
    while (*link != picture) link = &(*link)->next;
    *link = picture->next;
    if (again) append_picture(picture);
    ReleaseSRWLockExclusive(&pictures_lock);
    if (again) return;
    InterlockedExchange(&picture->done, TRUE);
    release_picture(picture);
}

/* What probably answers or hangs as a whole: \\server, a drive, or the first two folders of C: and Z:, since Linux mounts its disks and
 * shares in places like Z:\mnt\disk. */
static void get_place(const WCHAR *path, WCHAR *place)
{
    const WCHAR *end = path;
    int i, count = 1;

    if (path[0] == '\\' && path[1] == '\\') end = path + 2;
    else
    {
        if (path[0] && path[1] == ':') end = path + 2;
        if (wcschr(L"CcZz", path[0])) count = 3;
    }
    for (i = 0; end && i < count; i++) if ((end = wcschr(end, '\\')) && i < count - 1) end++;
    lstrcpynW(place, path, end ? (int)(end - path) + 1 : MAX_PATH);
}

/* The file or folder that a shortcut's picture is in. Only the shortcut itself is read here, not what it leads to. */
static BOOL get_shortcut_source(const WCHAR *path, WCHAR *expanded)
{
    WCHAR source[MAX_PATH] = L"";
    DWORD len;
    IPersistFile *file;
    IShellLinkW *link;
    ITEMIDLIST *pidl;
    int index;

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)))
        return FALSE;
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
    {
        if (SUCCEEDED(IPersistFile_Load(file, path, STGM_READ)))
        {
            if (FAILED(IShellLinkW_GetIconLocation(link, source, ARRAY_SIZE(source), &index))) source[0] = 0;
            if (!source[0] && IShellLinkW_GetPath(link, source, ARRAY_SIZE(source), NULL, SLGP_RAWPATH) != S_OK)
            {
                source[0] = 0;
                if (IShellLinkW_GetIDList(link, &pidl) == S_OK && pidl)
                {
                    if (!SHGetPathFromIDListW(pidl, source)) source[0] = 0;
                    ILFree(pidl);
                }
            }
        }
        IPersistFile_Release(file);
    }
    IShellLinkW_Release(link);
    if (!source[0]) return FALSE;
    len = ExpandEnvironmentStringsW(source, expanded, MAX_PATH);
    return len && len <= MAX_PATH;    /* more: it did not fit, and may have no end */
}

static void read_target(struct desktop_picture *picture)
{
    WCHAR system[MAX_PATH];

    if (!get_shortcut_source(picture->path, picture->source)) picture->source[0] = 0;
    else get_place(picture->source, picture->place);
    picture->near_target = !picture->source[0] || (GetSystemDirectoryW(system, ARRAY_SIZE(system)) && !wcsnicmp(picture->source, system, 3));
}

static void wait_for_source(const WCHAR *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD read;
    char byte;

    if (file == INVALID_HANDLE_VALUE) return;
    ReadFile(file, &byte, 1, &read, NULL);
    CloseHandle(file);
}

/* shell32 opens the file under the lock of its picture cache, and every other picture in this process, those of the window's thread
 * included, would wait with it. */
void desktop_picture_wait_for_target(const WCHAR *path)
{
    WCHAR source[MAX_PATH];

    if (PathMatchSpecW(path, L"*.lnk") && get_shortcut_source(path, source)) wait_for_source(source);
}

/* the picture of 48 pixels, in place of the large icon drawn larger */
static void use_extra_large_icon(SHFILEINFOW *info)
{
    IImageList *list;
    HICON icon = NULL;

    if (FAILED(SHGetImageList(SHIL_EXTRALARGE, &IID_IImageList, (void **)&list))) return;
    if (SUCCEEDED(IImageList_GetIcon(list, info->iIcon, ILD_NORMAL, &icon)) && icon)
    {
        DestroyIcon(info->hIcon);
        info->hIcon = icon;
    }
    IImageList_Release(list);
}

static HICON get_large_icon(const WCHAR *path, DWORD attributes, UINT flags, int size)
{
    SHFILEINFOW info = {0};

    SHGetFileInfoW(path, attributes, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | flags);
    if (info.hIcon && size > GetSystemMetrics(SM_CXICON)) use_extra_large_icon(&info);
    return info.hIcon;
}

static void read_pictures(void *arg)
{
    struct desktop_picture *picture;

    while ((picture = begin_picture()))
    {
        BOOL again = picture->shortcut && !picture->target_known;

        if (again)
        {
            read_target(picture);
            picture->target_known = TRUE;
        }
        else
        {
            if (picture->source[0]) wait_for_source(picture->source);
            if (!InterlockedCompareExchange(&picture->dropped, 0, 0)) picture->icon = get_large_icon(picture->path, 0, 0, picture->size);
        }
        end_picture(picture, again);
    }
}

struct desktop_picture *desktop_picture_ask(const WCHAR *path, BOOL shortcut, int size)
{
    struct desktop_picture *picture = calloc(1, sizeof(*picture));

    if (!picture) return NULL;
    picture->refs = 2;   /* the caller's, and that of the queue or the reader */
    picture->shortcut = shortcut;
    picture->size = size;
    lstrcpynW(picture->path, path, ARRAY_SIZE(picture->path));
    AcquireSRWLockExclusive(&pictures_lock);
    append_picture(picture);
    ReleaseSRWLockExclusive(&pictures_lock);
    return picture;
}

int desktop_picture_size(const struct desktop_picture *picture)
{
    return picture->size;
}

BOOL desktop_picture_take(struct desktop_picture *picture, HICON *icon)
{
    if (!InterlockedCompareExchange(&picture->done, 0, 0)) return FALSE;
    *icon = picture->icon;
    picture->icon = NULL;
    return TRUE;
}

void desktop_picture_release(struct desktop_picture *picture)
{
    if (!picture) return;
    InterlockedExchange(&picture->dropped, TRUE);
    release_picture(picture);
}

/* a reader that ends while something is put into the queue is replaced at the next call */
void desktop_pictures_start(void)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(readers); ++i)
    {
        WCHAR name[32];
        void *context;
        BOOL work;

        if (path_job_wait(readers[i], 0))
        {
            path_job_release(readers[i]);
            readers[i] = NULL;
        }
        if (readers[i]) continue;
        AcquireSRWLockExclusive(&pictures_lock);
        work = !!find_next_picture();
        ReleaseSRWLockExclusive(&pictures_lock);
        if (!work || !(context = malloc(1))) continue;
        swprintf(name, ARRAY_SIZE(name), L"<desktop pictures %u>", i);
        if (!(readers[i] = path_job_start_kind(PATH_JOB_DESKTOP_ICON, name, context, read_pictures, free))) free(context);
    }
}

/* what was asked for has been released; a reader that hangs goes without us */
void desktop_pictures_stop(void)
{
    unsigned int i;

    AcquireSRWLockExclusive(&pictures_lock);
    find_next_picture();
    ReleaseSRWLockExclusive(&pictures_lock);
    for (i = 0; i < ARRAY_SIZE(readers); ++i)
    {
        path_job_release(readers[i]);
        readers[i] = NULL;
    }
}

HICON desktop_kind_picture(const WCHAR *name, DWORD attributes, int size)
{
    const WCHAR *extension = PathFindExtensionW(name);
    WCHAR path[MAX_PATH];
    ITEMIDLIST *pidl;
    HICON icon;

    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return get_large_icon(L"folder", FILE_ATTRIBUTE_DIRECTORY, SHGFI_USEFILEATTRIBUTES, size);
    if (!wcsicmp(extension, L".exe")) return shellres_icon(3, size);
    if (wcsicmp(extension, L".lnk"))
    {
        lstrcpyW(path, L"file");
        lstrcpynW(path + 4, extension, MAX_PATH - 4);
        return get_large_icon(path, FILE_ATTRIBUTE_NORMAL, SHGFI_USEFILEATTRIBUTES, size);
    }
    /* only by an item list does shell32 draw the arrow; the file is not there, so it is that of a general shortcut */
    GetSystemDirectoryW(path, MAX_PATH - 16);
    lstrcatW(path, L"\\no such file.lnk");
    if (!(pidl = SHSimpleIDListFromPath(path))) return NULL;
    icon = get_large_icon((const WCHAR *)pidl, 0, SHGFI_PIDL, size);
    ILFree(pidl);
    return icon;
}
