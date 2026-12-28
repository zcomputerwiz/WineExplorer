/*
 * SHFileOperation with files and folders that are there already: what each answer to "replace it?" does, and what undo takes
 * back (BINT-177, BINT-184). A thread of its own answers the questions. One line for each case (scripts/wexbuild-root/copy-skip.sh).
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

static const char *answers;    /* one letter for each question: y(es), n(o), a(ll), c(ancel), x (the window's close button) */
static char asked[256];        /* the buttons of each question */
static char base[MAX_PATH];
static DWORD worker;
static BOOL ready;

static BOOL CALLBACK find_dialog( HWND hwnd, LPARAM lparam )
{
    char name[32];

    GetClassNameA( hwnd, name, sizeof(name) );
    if (strcmp( name, "#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    *(HWND *)lparam = hwnd;
    return FALSE;
}

static DWORD CALLBACK answer_thread( void *arg )
{
    static const struct { char letter; int id; } buttons[] = { { 'y', IDYES }, { 'a', 0x3207 /* IDD_YESTOALL */ }, { 'n', IDNO }, { 'c', IDCANCEL } };
    HWND last = 0;
    UINT i;

    for (;;)
    {
        HWND dialog = 0;

        Sleep( 50 );
        EnumThreadWindows( worker, find_dialog, (LPARAM)&dialog );
        if (!dialog || dialog == last || !ready) continue;
        Sleep( 200 );
        for (i = 0; i < 4; i++)
            if (IsWindowVisible( GetDlgItem( dialog, buttons[i].id ) )) strncat( asked, &buttons[i].letter, 1 );
        strcat( asked, "/" );
        last = dialog;
        if (!*answers) { strcat( asked, "UNEXPECTED" ); PostMessageA( dialog, WM_CLOSE, 0, 0 ); continue; }
        if (*answers == 'x') PostMessageA( dialog, WM_CLOSE, 0, 0 );
        for (i = 0; i < 4; i++) if (buttons[i].letter == *answers) PostMessageA( dialog, WM_COMMAND, buttons[i].id, 0 );
        answers++;
        while (IsWindow( dialog )) Sleep( 20 );
        last = 0;
    }
}

static const char *path( const char *name )
{
    static char buffer[8][MAX_PATH];
    static int n;

    n = (n + 1) % 8;
    memset( buffer[n], 0, MAX_PATH );      /* a list ends with two zeros */
    sprintf( buffer[n], "%s\\%s", base, name );
    return buffer[n];
}

static void put( const char *name, const char *text )
{
    FILE *file = fopen( path( name ), "w" );

    if (!file) return;
    fputs( text, file );
    fclose( file );
}

static void remove_all( const char *name )
{
    char list[MAX_PATH] = { 0 };
    SHFILEOPSTRUCTA op = { 0, FO_DELETE, list, NULL, FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI };

    strcpy( list, path( name ) );
    SHFileOperationA( &op );
}

/* the new, old and missing files of the source and the target: "s:nnn d:non" and the folder's own file z */
static void show_files( const char *source, const char *target )
{
    static const char *names[] = { "a", "b", "c", "z" };
    char name[MAX_PATH], text[16];
    FILE *file;
    int i, k;

    for (k = 0; k < 2; k++)
    {
        sprintf( name, "%s", k ? target : source );
        printf( " %s:", GetFileAttributesA( path( name ) ) == INVALID_FILE_ATTRIBUTES ? "gone" : k ? "d" : "s" );
        for (i = 0; i < 4; i++)
        {
            sprintf( name, "%s\\%s.txt", k ? target : source, names[i] );
            if ((file = fopen( path( name ), "r" )))
            {
                text[0] = '?';
                fgets( text, sizeof(text), file );
                fclose( file );
                printf( "%c", text[0] );
            }
            else printf( "-" );
        }
    }
}

static void undo(void)
{
    CMINVOKECOMMANDINFO info = { sizeof(info), 0, 0, "undo" };
    IShellFolder *desktop;
    IContextMenu *menu;
    HRESULT hr;

    if (FAILED(SHGetDesktopFolder( &desktop ))) return;
    hr = IShellFolder_CreateViewObject( desktop, 0, &IID_IContextMenu, (void **)&menu );
    if (SUCCEEDED(hr))
    {
        HMENU popup = CreatePopupMenu();
        IContextMenu_QueryContextMenu( menu, popup, 0, 1, 0x7fff, CMF_NORMAL );
        hr = IContextMenu_InvokeCommand( menu, &info );
        DestroyMenu( popup );
        IContextMenu_Release( menu );
    }
    if (FAILED(hr)) printf( " (no undo: %#lx)", hr );
    IShellFolder_Release( desktop );
}

/* files: a.txt, b.txt and c.txt, b is there already; one: b.txt alone; dir: the folder x, with b and z in the target's x;
 * newdir: the folder x, nothing in the target */
static void run( const char *name, const char *kind, BOOL move, const char *reply, const char *undo_reply )
{
    BOOL dir = strstr( kind, "dir" ) != NULL;
    SHFILEOPSTRUCTA op = { 0 };
    char list[4 * MAX_PATH] = { 0 }, *p = list;
    const char *target = dir ? "d" : "d\\x";
    int ret, i;

    remove_all( "s" );
    remove_all( "d" );
    CreateDirectoryA( path( "s" ), NULL );
    CreateDirectoryA( path( "d" ), NULL );
    CreateDirectoryA( path( "s\\x" ), NULL );
    put( "s\\x\\a.txt", "new" );
    put( "s\\x\\b.txt", "new" );
    put( "s\\x\\c.txt", "new" );
    if (strcmp( kind, "newdir" ))
    {
        CreateDirectoryA( path( "d\\x" ), NULL );
        put( "d\\x\\b.txt", "old" );
        put( "d\\x\\z.txt", "old" );
    }
    if (dir) strcpy( list, path( "s\\x" ) );
    else for (i = 0; i < 3; i++)
    {
        static const char *files[] = { "s\\x\\a.txt", "s\\x\\b.txt", "s\\x\\c.txt" };
        if (!strcmp( kind, "one" ) && i != 1) continue;
        strcpy( p, path( files[i] ) );
        p += strlen( p ) + 1;
    }
    op.wFunc = move ? FO_MOVE : FO_COPY;
    op.pFrom = list;
    op.pTo = path( target );
    op.fFlags = FOF_ALLOWUNDO;
    asked[0] = 0;
    answers = reply;
    ready = TRUE;
    ret = SHFileOperationA( &op );
    printf( "%s: ret %#x aborted %d asked %s", name, ret, op.fAnyOperationsAborted, asked );
    show_files( "s\\x", "d\\x" );
    if (undo_reply)
    {
        asked[0] = 0;
        answers = undo_reply;
        undo();
        printf( " undo asked %s", asked );
        show_files( "s\\x", "d\\x" );
    }
    ready = FALSE;
    printf( "\n" );
    fflush( stdout );
}

int wmain(void)
{
    CoInitialize( NULL );
    GetTempPathA( MAX_PATH, base );
    strcat( base, "copyskip" );
    CreateDirectoryA( base, NULL );
    worker = GetCurrentThreadId();
    CloseHandle( CreateThread( NULL, 0, answer_thread, NULL, 0, NULL ) );
    run( "copy no", "files", FALSE, "n", "y" );
    run( "move no", "files", TRUE, "n", "" );
    run( "copy cancel", "files", FALSE, "c", NULL );
    run( "copy closed", "files", FALSE, "x", NULL );
    run( "copy yes", "files", FALSE, "y", NULL );
    run( "one no", "one", FALSE, "n", NULL );
    run( "one move no", "one", TRUE, "n", NULL );
    run( "one closed", "one", FALSE, "x", NULL );
    run( "folder no", "dir", FALSE, "n", NULL );
    run( "folder yes no", "dir", FALSE, "yn", "y" );
    run( "folder yes yes", "dir", FALSE, "yy", "y" );
    run( "folder yes cancel", "dir", FALSE, "yc", NULL );
    run( "folder move yes no", "dir", TRUE, "yn", "" );
    run( "new folder", "newdir", FALSE, "", "y" );
    run( "new folder move", "newdir", TRUE, "", "" );
    return 0;
}
