/*
 * Copy or move with SHFileOperation, change something in between, undo, and say what is where then (BINT-184). A thread of its
 * own answers the questions. Reads the cases from the standard input, one in a line (scripts/wexbuild-root/undo-files.sh):
 *
 *   NAME | FILES | copy or move | SOURCES | TARGET | ANSWERS | CHANGES | ANSWERS to undo's questions
 *
 * A file is PATH=TEXT, a folder ends with a slash; the paths are below a folder of the test, those that begin with y: on
 * drive Y:. PATH#N=TEXT makes N files. Answers are y(es), n(o), a(ll), c(ancel). A change is a file or folder to make, or -PATH to delete one; ! stands
 * for no undo at all, -bin removes the Recycle Bin's folders. The argument is the folder of the Recycle Bin.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *answers = "";
static char asked[256];        /* for each question its buttons */
static char base[MAX_PATH], trash[MAX_PATH];
static DWORD worker;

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
    UINT i;

    for (;;)
    {
        HWND dialog = 0;
        char answer;

        Sleep( 30 );
        EnumThreadWindows( worker, find_dialog, (LPARAM)&dialog );
        if (!dialog) continue;
        Sleep( 100 );
        for (i = 0; i < 4; i++)
            if (IsWindowVisible( GetDlgItem( dialog, buttons[i].id ) )) strncat( asked, &buttons[i].letter, 1 );
        answer = *answers ? *answers++ : 0;
        strcat( asked, answer ? "/" : "UNEXPECTED/" );
        for (i = 0; i < 4; i++) if (buttons[i].letter == answer) break;
        if (i < 4) PostMessageA( dialog, WM_COMMAND, buttons[i].id, 0 );
        else PostMessageA( dialog, WM_CLOSE, 0, 0 );
        while (IsWindow( dialog )) Sleep( 10 );
    }
}

static const char *path( const char *name )
{
    static char buffer[4][MAX_PATH];
    static int n;
    char *p;

    n = (n + 1) % 4;
    if (!strncmp( name, "y:", 2 )) sprintf( buffer[n], "y:\\%s", name + 2 );
    else sprintf( buffer[n], "%s\\%s", base, name );
    for (p = buffer[n]; *p; p++) if (*p == '/') *p = '\\';
    if (p[-1] == '\\') p[-1] = 0;
    return buffer[n];
}

static void remove_tree( const char *dir, BOOL itself )
{
    char name[MAX_PATH];
    WIN32_FIND_DATAA data;
    HANDLE find;

    sprintf( name, "%s\\*", dir );
    if ((find = FindFirstFileA( name, &data )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!strcmp( data.cFileName, "." ) || !strcmp( data.cFileName, ".." )) continue;
            sprintf( name, "%s\\%s", dir, data.cFileName );
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree( name, TRUE );
            else DeleteFileA( name );
        } while (FindNextFileA( find, &data ));
        FindClose( find );
    }
    if (itself) RemoveDirectoryA( dir );
}

/* PATH=TEXT, PATH/ or -PATH */
static void make( const char *item )
{
    char name[MAX_PATH], *p, *text;
    FILE *file;

    if (!strcmp( item, "-bin" )) { remove_tree( trash, FALSE ); return; }
    if (*item == '-')
    {
        p = strcpy( name, path( item + 1 ) );
        if (!DeleteFileA( name )) remove_tree( name, TRUE );
        return;
    }
    strcpy( name, item );
    if ((text = strchr( name, '=' ))) *text++ = 0;
    strcpy( name, path( name ) );
    for (p = name + 3; (p = strchr( p, '\\' )); p++) { *p = 0; CreateDirectoryA( name, NULL ); *p = '\\'; }
    if (!(text = strchr( item, '=' ))) { CreateDirectoryA( name, NULL ); return; }
    if ((file = fopen( name, "w" ))) { fputs( text + 1, file ); fclose( file ); }
}

static void make_all( char *items )
{
    char *item, *many, name[MAX_PATH];
    int i;

    for (item = strtok( items, " " ); item; item = strtok( NULL, " " ))
    {
        if (!(many = strchr( item, '#' ))) { make( item ); continue; }
        for (i = 0; i < atoi( many + 1 ); i++)
        {
            sprintf( name, "%.*s%d%s", (int)(many - item), item, i, strchr( many, '=' ) );
            make( name );
        }
    }
}

static char lines[8192][MAX_PATH];
static UINT line_count;

static int compare_lines( const void *a, const void *b ) { return strcmp( a, b ); }

static void list( const char *dir, const char *prefix )
{
    char name[MAX_PATH], shown[MAX_PATH], text[32];
    WIN32_FIND_DATAA data;
    HANDLE find;
    FILE *file;

    sprintf( name, "%s\\*", dir );
    if ((find = FindFirstFileA( name, &data )) == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp( data.cFileName, "." ) || !strcmp( data.cFileName, ".." ) || line_count == ARRAYSIZE(lines)) continue;
        sprintf( name, "%s\\%s", dir, data.cFileName );
        sprintf( shown, "%s%s", prefix, data.cFileName );
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            strcat( shown, "/" );
            strcpy( lines[line_count++], shown );
            list( name, shown );
            continue;
        }
        text[0] = 0;
        if ((file = fopen( name, "r" ))) { fgets( text, sizeof(text), file ); fclose( file ); }
        sprintf( lines[line_count++], "%s=%s", shown, text );
    } while (FindNextFileA( find, &data ));
    FindClose( find );
}

/* the names, or only how many when they are many */
static void show( const char *what, const char *dir, const char *prefix, const char *dir2, const char *prefix2 )
{
    UINT i;

    line_count = 0;
    list( dir, prefix );
    if (dir2) list( dir2, prefix2 );
    if (line_count > 100)
    {
        printf( " | %s %u", what, line_count );
        return;
    }
    qsort( lines, line_count, sizeof(lines[0]), compare_lines );
    printf( " | %s", what );
    for (i = 0; i < line_count; i++) printf( " %s", lines[i] );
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

static char *next_field( char **line )
{
    char *start = *line, *end;

    if (!start) return (char *)"";
    if ((end = strchr( start, '|' ))) { *line = end + 1; *end = 0; }
    else { *line = NULL; end = start + strlen( start ); }
    while (*start == ' ') start++;
    while (end > start && end[-1] == ' ') *--end = 0;
    return start;
}

int wmain( int argc, WCHAR **argv )
{
    char line[2048], trash_files[MAX_PATH + 8], trash_info[MAX_PATH + 8];

    if (argc > 1) WideCharToMultiByte( CP_ACP, 0, argv[1], -1, trash, sizeof(trash), NULL, NULL );
    sprintf( trash_files, "%s\\files", trash );
    sprintf( trash_info, "%s\\info", trash );
    CoInitialize( NULL );
    GetTempPathA( MAX_PATH, base );
    strcat( base, "undofiles" );
    worker = GetCurrentThreadId();
    CloseHandle( CreateThread( NULL, 0, answer_thread, NULL, 0, NULL ) );
    while (fgets( line, sizeof(line), stdin ))
    {
        SHFILEOPSTRUCTA op = { 0 };
        char *rest = line, *name, *files, *func, *sources, *target, *reply, *changes, *undo_reply, *item, *p;
        char from[8 * MAX_PATH] = { 0 }, to[MAX_PATH + 1] = { 0 };
        DWORD time;
        int ret;

        line[strcspn( line, "\r\n" )] = 0;
        name = next_field( &rest ); files = next_field( &rest ); func = next_field( &rest ); sources = next_field( &rest );
        target = next_field( &rest ); reply = next_field( &rest ); changes = next_field( &rest ); undo_reply = next_field( &rest );
        if (!*name) continue;
        remove_tree( base, FALSE );
        remove_tree( "y:", FALSE );
        remove_tree( trash, FALSE );
        CreateDirectoryA( trash_files, NULL );
        CreateDirectoryA( trash_info, NULL );
        CreateDirectoryA( base, NULL );
        make_all( files );
        for (p = from, item = strtok( sources, " " ); item; item = strtok( NULL, " " )) p += sprintf( p, "%s", path( item ) ) + 1;
        strcpy( to, path( target ) );
        op.wFunc = !strcmp( func, "move" ) ? FO_MOVE : FO_COPY;
        op.pFrom = from;
        op.pTo = to;
        op.fFlags = FOF_ALLOWUNDO;
        asked[0] = 0;
        answers = reply;
        time = GetTickCount();
        ret = SHFileOperationA( &op );
        fprintf( stderr, "%s: ret %#x, %lu ms", name, ret, GetTickCount() - time );
        make_all( changes );
        strcat( asked, "undo:" );
        answers = undo_reply;
        time = GetTickCount();
        if (*undo_reply != '!') undo();
        fprintf( stderr, ", undo %lu ms\n", GetTickCount() - time );
        printf( "%s | %s", name, asked );
        show( "files", base, "", "y:", "y:" );
        show( "bin", trash_files, "", NULL, NULL );
        printf( "\n" );
        fflush( stdout );
    }
    return 0;
}
