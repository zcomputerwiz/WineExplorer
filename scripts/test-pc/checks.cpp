/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * checks.exe: what was fixed after the first installations on a real computer, checked there; from a USB stick by a double click. First by itself, about
 * four minutes: pictures on the real graphics card (the probes beside it), Edge minimized and brought back, Edge's menus filmed while they fade in,
 * PDFgear started again and again. Then it watches while the user tests by hand: when a program stops answering, it writes down what its threads wait
 * for. The report goes to "results" like measure.exe's; README.txt has the words for the user.
 *
 *   /quiet       no questions, no watching (the lab)
 *   /only:LIST   some parts: d drawing, e Edge, m menus, p PDFgear
 *   /watch:N     with /quiet: watches for N seconds
 *
 * No window titles and no names of files or users are written; programs by their file name. Edge runs with an empty profile of its own, and only its
 * menus are in the pictures.
 *
 * Build: scripts/test-pc/build.sh */
#define WEX_NO_MAIN
#include "measure.cpp"
#include <gdiplus.h>

static int failures;
static WCHAR results[MAX_PATH];

static void verdict( bool ok, const char *format, ... )
{
    char text[400];
    va_list args;
    va_start( args, format );
    vsnprintf( text, sizeof(text), format, args );
    va_end( args );
    say( "%s %s\n", ok ? "PASS" : "FAIL", text );
    if (!ok) failures++;
}

/* ---- the screen ---- */

struct picture
{
    int width = 0, height = 0;
    double at = 0;
    std::vector<DWORD> pixels;
};

static picture screen_part( const RECT &r )
{
    picture p;
    p.width = r.right - r.left;
    p.height = r.bottom - r.top;
    p.at = now_ms();
    BITMAPINFO info = { { sizeof(info.bmiHeader), p.width, -p.height, 1, 32, BI_RGB } };
    HDC screen = GetDC( NULL ), dc = CreateCompatibleDC( screen );
    DWORD *bits = NULL;
    HBITMAP bitmap = CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    HGDIOBJ old = SelectObject( dc, bitmap );
    BitBlt( dc, 0, 0, p.width, p.height, screen, r.left, r.top, SRCCOPY );
    GdiFlush();
    if (bits) p.pixels.assign( bits, bits + p.width * p.height );
    for (DWORD &c : p.pixels) c &= 0xffffff;
    SelectObject( dc, old );
    DeleteObject( bitmap );
    DeleteDC( dc );
    ReleaseDC( NULL, screen );
    return p;
}

static DWORD screen_pixel( int x, int y )
{
    RECT r = { x, y, x + 1, y + 1 };
    picture p = screen_part( r );
    return p.pixels.empty() ? 0 : p.pixels[0];
}

/* the pictures beside each other, five in a row */
static bool save_sheet( const std::vector<picture> &list, const std::wstring &path )
{
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token;
    bool ok;

    if (list.empty() || Gdiplus::GdiplusStartup( &token, &input, NULL )) return false;
    {
        int w = list[0].width + 6, h = list[0].height + 6, columns = min( 5, (int)list.size() ), rows = ((int)list.size() + 4) / 5;
        Gdiplus::Bitmap sheet( columns * w, rows * h, PixelFormat32bppRGB );
        Gdiplus::Graphics graphics( &sheet );
        graphics.Clear( Gdiplus::Color( 255, 255, 0, 0 ) );
        for (int i = 0; i < (int)list.size(); i++)
        {
            Gdiplus::Bitmap one( list[i].width, list[i].height, list[i].width * 4, PixelFormat32bppRGB, (BYTE *)list[i].pixels.data() );
            graphics.DrawImage( &one, i % 5 * w + 3, i / 5 * h + 3, list[i].width, list[i].height );
        }
        ok = sheet.Save( path.c_str(), &png, NULL ) == Gdiplus::Ok;
    }
    Gdiplus::GdiplusShutdown( token );
    return ok;
}

/* ---- drawing: the probes beside this program ---- */

struct pixel_check { const char *stage, *what; int x, y; DWORD want; };

/* runs a probe; its PASS and FAIL lines go into the report, and at the lines that name a stage the screen is looked at */
static void run_probe( const WCHAR *name, const WCHAR *args, const pixel_check *checks, int count )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE in, out;
    WCHAR command[MAX_PATH + 64];
    std::string text;
    int seen = 0;

    swprintf( command, ARRAYSIZE(command), L"\"%ls\\%ls\" %ls", here, name, args );
    CreatePipe( &in, &out, &sa, 0 );
    SetHandleInformation( in, HANDLE_FLAG_INHERIT, 0 );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    if (!CreateProcessW( NULL, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, temp_dir, &si, &pi ))
    {
        verdict( false, "%ls cannot be started (error %d)", name, (int)GetLastError() );
        CloseHandle( in );
        CloseHandle( out );
        return;
    }
    CloseHandle( out );
    for (double end = now_ms() + 45000; now_ms() < end; )
    {
        DWORD size = 0, got;
        char buffer[512];
        size_t line;
        if (!PeekNamedPipe( in, NULL, 0, NULL, &size, NULL )) break;
        if (!size) { wait_ms( 20 ); continue; }
        if (!ReadFile( in, buffer, min( size, (DWORD)sizeof(buffer) ), &got, NULL )) break;
        text.append( buffer, got );
        while ((line = text.find( '\n' )) != std::string::npos)
        {
            std::string one = text.substr( 0, line );
            text.erase( 0, line + 1 );
            if (!one.empty() && one.back() == '\r') one.pop_back();
            if (!one.compare( 0, 5, "PASS " ) || !one.compare( 0, 5, "FAIL " )) { verdict( one[0] == 'P', "%s", one.c_str() + 5 ); seen++; }
            if (!one.compare( 0, 4, "SKIP" )) { say( "%s\n", one.c_str() ); seen++; }
            for (int i = 0; i < count; i++)
            {
                if (one != checks[i].stage) continue;
                wait_ms( 300 );
                DWORD colour = screen_pixel( checks[i].x, checks[i].y );
                verdict( colour == checks[i].want, "%s: %06x%s", checks[i].what, (UINT)colour, colour == checks[i].want ? "" : " (another colour is right)" );
                seen++;
            }
        }
    }
    if (WaitForSingleObject( pi.hProcess, 3000 )) TerminateProcess( pi.hProcess, 1 );
    if (!seen) verdict( false, "%ls said nothing", name );
    CloseHandle( in );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
}

static void part_drawing(void)
{
    static const pixel_check views[] = { { "hidden", "a hidden view of another program is gone", 450, 450, 0x00ff00 } };
    static const pixel_check threads[] = { { "moved", "a window with two pictures shows the newer one", 350, 350, 0x00ff00 } };
    SetCursorPos( 20, 20 );
    run_probe( L"partial-present.exe", L"", NULL, 0 );
    run_probe( L"foreign-view.exe", L"", views, 1 );
    run_probe( L"foreign-view.exe", L"threads", threads, 1 );
}

/* ---- Edge ---- */

static HWND start_edge(void)
{
    std::wstring edge = in_folder( CSIDL_PROGRAM_FILESX86, L"Microsoft\\Edge\\Application\\msedge.exe" );
    std::vector<HWND> before = windows_now();
    HWND hwnd;

    if (!any_file( edge )) { say( "Edge is not installed\n" ); return NULL; }
    start( L"\"" + edge + L"\" --no-first-run --no-default-browser-check --disable-sync --user-data-dir=\"" + temp_dir + L"\\edge\" about:blank" );
    if (!(hwnd = wait_for_window( before, L"Chrome_WidgetWin_1", 60000 ))) { verdict( false, "Edge: no window after 60 s" ); return NULL; }
    wait_ms( 4000 );
    SetWindowPos( hwnd, 0, 40, 40, 900, 620, SWP_NOZORDER );
    SetForegroundWindow( hwnd );
    wait_ms( 1500 );
    return hwnd;
}

static void part_edge(void)
{
    std::vector<DWORD> before, after;
    double slowest = 0, total = 0;
    int good = 0, rounds = 20;
    HWND hwnd = start_edge();

    if (!hwnd) return;
    bool can_see = picture_of( hwnd, before );
    for (int i = 0; i < rounds; i++)
    {
        double started, end;
        ShowWindowAsync( hwnd, SW_MINIMIZE );
        for (end = now_ms() + 5000; !IsIconic( hwnd ) && now_ms() < end; ) wait_ms( 5 );
        wait_ms( i % 4 == 3 ? 3000 : 400 );
        started = now_ms();
        ShowWindowAsync( hwnd, SW_RESTORE );
        for (end = started + 20000; now_ms() < end; wait_ms( 10 ))
            if (!IsIconic( hwnd ) && SendMessageTimeoutW( hwnd, WM_NULL, 0, 0, SMTO_NORMAL, 1000, NULL )
                && (!can_see || (picture_of( hwnd, after ) && differing( before, after ) <= 5))) break;
        if (now_ms() >= end) { say( "round %d: not back as it was after 20 s\n", i + 1 ); continue; }
        good++;
        total += now_ms() - started;
        slowest = max( slowest, now_ms() - started );
        wait_ms( 300 );
    }
    verdict( good == rounds, "Edge came back %d of %d times%s", good, rounds, can_see ? "" : " (the screen cannot be read)" );
    if (good) say( "  %.0f ms on average, the slowest %.0f ms\n", total / good, slowest );
    verdict( slowest < 2000, "no restore took longer than 2 s" );
    close_window( hwnd );
}

static bool is_dark( DWORD c ) { return (c & 255) < 40 && (c >> 8 & 255) < 40 && (c >> 16 & 255) < 40; }

/* points that are dark in this picture, and neither in the first nor in the last one: a rectangle or an outline that only comes with the fade */
static int dark_between( const std::vector<picture> &film, size_t i )
{
    int n = 0;
    for (size_t k = 0; k < film[i].pixels.size(); k++)
        if (is_dark( film[i].pixels[k] ) && !is_dark( film.front().pixels[k] ) && !is_dark( film.back().pixels[k] )) n++;
    return n;
}

/* the part of the window that changes, in each of the pictures */
static void crop( std::vector<picture> &film )
{
    int left = film[0].width, top = film[0].height, right = 0, bottom = 0;
    for (size_t i = 1; i < film.size(); i++)
        for (int y = 0, n = 0; y < film[0].height; y++)
            for (int x = 0; x < film[0].width; x++, n++)
                if (film[i].pixels[n] != film[0].pixels[n]) { left = min( left, x ); right = max( right, x + 1 ); top = min( top, y ); bottom = max( bottom, y + 1 ); }
    if (right <= left) return;
    left = max( 0, left - 10 ); top = max( 0, top - 10 ); right = min( film[0].width, right + 10 ); bottom = min( film[0].height, bottom + 10 );
    for (picture &p : film)
    {
        std::vector<DWORD> part;
        for (int y = top; y < bottom; y++) part.insert( part.end(), p.pixels.begin() + y * p.width + left, p.pixels.begin() + y * p.width + right );
        p.pixels.swap( part );
        p.width = right - left;
        p.height = bottom - top;
    }
}

static void press( BYTE modifier, BYTE key )
{
    if (modifier) keybd_event( modifier, 0, 0, 0 );
    keybd_event( key, 0, 0, 0 );
    keybd_event( key, 0, KEYEVENTF_KEYUP, 0 );
    if (modifier) keybd_event( modifier, 0, KEYEVENTF_KEYUP, 0 );
}

static void part_menus(void)
{
    static const struct { const char *name; BYTE modifier, key; } menus[] = { { "settings menu", VK_MENU, 'F' }, { "page menu", VK_SHIFT, VK_F10 }, { "settings menu again", VK_MENU, 'F' } };
    HWND hwnd = start_edge();

    if (!hwnd) return;
    for (int m = 0; m < (int)ARRAYSIZE(menus); m++)
    {
        std::vector<picture> film;
        int taken = 0, most = 0, at = 0;
        RECT r, screen = { 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) };

        SetForegroundWindow( hwnd );
        wait_ms( 700 );
        GetWindowRect( hwnd, &r );
        r.bottom += 150;    /* a long menu goes beyond the window */
        IntersectRect( &r, &r, &screen );
        film.push_back( screen_part( r ) );
        press( menus[m].modifier, menus[m].key );
        double pressed = now_ms(), first = 0;   /* a slow start of the menu is none of the faults looked for here: 900 ms from its first picture */
        for (double end = pressed + 5000; now_ms() < end; wait_ms( 1 ), taken++)
        {
            picture p = screen_part( r );
            if (p.pixels == film.back().pixels) continue;
            if (!first) { first = now_ms(); end = first + 900; }
            if (film.size() < 25) film.push_back( p );
        }
        press( 0, VK_ESCAPE );
        wait_ms( 300 );
        press( 0, VK_ESCAPE );
        if (film.size() < 2) { verdict( false, "%s: nothing came on the screen", menus[m].name ); continue; }
        crop( film );
        for (size_t i = 1; i + 1 < film.size(); i++) if (dark_between( film, i ) > most) { most = dark_between( film, i ); at = i; }
        verdict( most <= 200, "%s: at most %d points that are dark only while it fades in", menus[m].name, most );
        if (most) say( "  in picture %d, %.0f ms after the first change\n", at + 1, film[at].at - film[1].at );
        say( "  came after %.0f ms; %d looks, %d different pictures, %dx%d\n", first - pressed, taken, (int)film.size(), film[0].width, film[0].height );
        WCHAR name[32];
        swprintf( name, ARRAYSIZE(name), L" menu%d.png", m + 1 );
        if (!save_sheet( film, std::wstring( results ) + name )) say( "  the picture could not be written\n" );
        wait_ms( 700 );
    }
    close_window( hwnd );
}

/* ---- PDFgear ---- */

static void part_pdfgear(void)
{
    static const char pdf[] = "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
        "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 400 300]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>endobj\n"
        "4 0 obj<</Length 76>>stream\n1 0 0 rg 40 40 100 60 re f 0 0 1 rg BT /F1 24 Tf 40 200 Td (A test page) Tj ET  \nendstream endobj\n"
        "5 0 obj<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>endobj\ntrailer<</Root 1 0 R/Size 6>>\n%%EOF\n";
    std::wstring program = in_folder( CSIDL_PROGRAM_FILES, L"PDFgear\\PDFgear.exe" ), document = std::wstring( temp_dir ) + L"\\page.pdf";
    std::vector<char> data( pdf, pdf + strlen( pdf ) );
    int good = 0, blank = 0, rounds = 8;

    if (!any_file( program )) { say( "PDFgear is not installed\n" ); return; }
    if (!write_file( document, data, false )) return;
    for (int i = 0; i < rounds; i++)
    {
        std::wstring command = L"\"" + program + L"\" \"" + document + L"\"";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        int colours = 0;

        if (!CreateProcessW( NULL, &command[0], NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi )) { verdict( false, "PDFgear cannot be started" ); return; }
        double started = now_ms();
        for (double end = started + 60000; now_ms() < end && WaitForSingleObject( pi.hProcess, 0 ); wait_ms( 500 ))
        {
            HWND hwnd = NULL;
            WCHAR title[64];
            DWORD pid;
            RECT r;
            for (HWND one : windows_now())
                if (GetWindowThreadProcessId( one, &pid ) && pid == pi.dwProcessId && GetWindowTextW( one, title, ARRAYSIZE(title) ) && !wcsncmp( title, L"page.pdf", 8 )) hwnd = one;
            if (!hwnd) continue;    /* the document is loaded when the title has its name */
            SetForegroundWindow( hwnd );
            wait_ms( 5000 );
            GetWindowRect( hwnd, &r );
            r.top += 40;            /* below the title bar: toolbar */
            r.bottom = r.top + 60;
            std::vector<DWORD> all = screen_part( r ).pixels;
            std::sort( all.begin(), all.end() );
            colours = (int)(std::unique( all.begin(), all.end() ) - all.begin());
            break;
        }
        if (colours > 30) good++; else if (colours) blank++;
        say( "start %d: %s, %.0f s\n", i + 1, colours > 30 ? "right" : colours ? "BLANK" : "no document window", (now_ms() - started) / 1000 );
        TerminateProcess( pi.hProcess, 0 );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
        wait_ms( 1000 );
    }
    verdict( good == rounds, "PDFgear showed its toolbar %d of %d times, %d times a blank window", good, rounds, blank );
}

/* ---- watching ---- */

static std::string program_of( DWORD pid )
{
    WCHAR path[MAX_PATH] = L"?";
    char name[64];
    DWORD size = ARRAYSIZE(path);
    HANDLE process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid );
    if (process) QueryFullProcessImageNameW( process, 0, path, &size );
    if (process) CloseHandle( process );
    snprintf( name, sizeof(name), "%ls", PathFindFileNameW( path ) );
    return name;
}

/* what the threads of this user's programs wait for, and the backtraces of the one that does not answer */
static void write_evidence( DWORD pid, const std::string &program )
{
    static const char threads[] = "for i in 1 2; do date +%T; for t in /proc/[0-9]*/task/[0-9]*; do [ -O $t ] && [ -r $t/syscall ] || continue; "
        "echo ${t#/proc/} $(cat $t/comm) $(grep State $t/status | cut -c8) $(cat $t/wchan) $(cut -c1-60 $t/syscall); done 2>/dev/null; sleep 2; done; cat /proc/pressure/cpu /proc/pressure/io /proc/pressure/memory; free -m | head -3";
    SYSTEMTIME t;
    WCHAR suffix[48], command[MAX_PATH * 2], script[MAX_PATH];
    FILE *file;

    GetLocalTime( &t );
    swprintf( suffix, ARRAYSIZE(suffix), L" stopped %02d.%02d.%02d.txt", t.wHour, t.wMinute, t.wSecond );
    std::wstring path = std::wstring( results ) + suffix;
    if (!(file = _wfopen( path.c_str(), L"w" ))) return;
    fprintf( file, "%s (%04x) does not answer\n%s\n", program.c_str(), (UINT)pid, linux_says( threads ).c_str() );
    fclose( file );

    swprintf( script, ARRAYSIZE(script), L"%ls\\debug.txt", temp_dir );
    if (!(file = _wfopen( script, L"w" ))) return;
    fprintf( file, "attach 0x%x\nbacktrace all\ndetach\nquit\n", (UINT)pid );
    fclose( file );
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE out = CreateFileW( path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, 0, NULL );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    swprintf( command, ARRAYSIZE(command), L"winedbg.exe --file \"%ls\"", script );
    if (CreateProcessW( NULL, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi ))
    {
        for (double end = now_ms() + 90000; WaitForSingleObject( pi.hProcess, 0 ) && now_ms() < end; ) wait_ms( 50 );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    CloseHandle( out );
}

static bool finished;

static LRESULT CALLBACK watch_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_COMMAND || msg == WM_CLOSE) { finished = true; return 0; }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void watch( HINSTANCE inst, DWORD limit )
{
    WNDCLASSW wc = { 0, watch_proc, 0, 0, inst, 0, LoadCursorW( NULL, (WCHAR *)IDC_ARROW ), (HBRUSH)(COLOR_BTNFACE + 1), NULL, L"WexChecks" };
    struct stop { double since; bool written; };
    std::map<HWND, stop> stopped;
    HFONT font = (HFONT)GetStockObject( DEFAULT_GUI_FONT );
    double begin = now_ms(), last = begin;
    int written = 0, incidents = 0;
    HWND window, text, button;
    RECT work;

    RegisterClassW( &wc );
    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    window = CreateWindowExW( WS_EX_NOACTIVATE, wc.lpszClassName, L"WineExplorer checks", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, work.right - 330, work.bottom - 130, 320, 120, NULL, NULL, inst, NULL );
    text = CreateWindowExW( 0, L"Static", L"Now test by hand (README.txt). This window watches for programs that stop answering. Leave it open; you can minimize it.",
                            WS_CHILD | WS_VISIBLE, 8, 6, 296, 44, window, NULL, inst, NULL );
    button = CreateWindowExW( 0, L"Button", L"I have finished", WS_CHILD | WS_VISIBLE, 100, 56, 110, 24, window, NULL, inst, NULL );
    SendMessageW( text, WM_SETFONT, (WPARAM)font, 0 );
    SendMessageW( button, WM_SETFONT, (WPARAM)font, 0 );
    ShowWindow( window, SW_SHOWNOACTIVATE );

    while (!finished && (!limit || now_ms() - begin < limit * 1000.0))
    {
        wait_ms( 1000 );
        /* the computer itself stood still, or slept: a check is never further apart than its time limits */
        if (now_ms() - last > 15000) say( "after %.0f s: this program was not run for %.0f s\n", (last - begin) / 1000, (now_ms() - last) / 1000 );
        for (HWND hwnd : windows_now())
        {
            DWORD pid = 0;
            GetWindowThreadProcessId( hwnd, &pid );
            if (!pid || pid == GetCurrentProcessId()) continue;
            if (SendMessageTimeoutW( hwnd, WM_NULL, 0, 0, SMTO_NORMAL, 1000, NULL ) || GetLastError() != ERROR_TIMEOUT)
            {
                auto it = stopped.find( hwnd );
                if (it == stopped.end()) continue;
                if (it->second.written) say( "after %.0f s: %s answers again, after %.0f s\n", (now_ms() - begin) / 1000, program_of( pid ).c_str(), (now_ms() - it->second.since) / 1000 );
                stopped.erase( it );
                continue;
            }
            auto &s = stopped.insert( { hwnd, { now_ms() - 1000, false } } ).first->second;
            if (s.written || now_ms() - s.since < 4000) continue;
            s.written = true;
            incidents++;
            SYSTEMTIME t;
            GetLocalTime( &t );
            say( "%02d:%02d:%02d: %s does not answer\n", t.wHour, t.wMinute, t.wSecond, program_of( pid ).c_str() );
            if (written++ < 6) write_evidence( pid, program_of( pid ) );
        }
        for (auto it = stopped.begin(); it != stopped.end(); ) { if (IsWindow( it->first )) ++it; else it = stopped.erase( it ); }
        last = now_ms();
    }
    say( "watched for %.0f minutes, %d times a program did not answer for more than 4 s\n", (now_ms() - begin) / 60000, incidents );
    DestroyWindow( window );
}

static const struct { char letter; const WCHAR *title; void (*run)(void); } check_parts[] =
{
    { 'd', L"Drawing", part_drawing },
    { 'e', L"Edge, minimized and back", part_edge },
    { 'm', L"Edge's menus", part_menus },
    { 'p', L"PDFgear", part_pdfgear },
};

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, WCHAR *cmd, int )
{
    static const WCHAR title[] = L"WineExplorer checks";
    bool quiet = wcsstr( cmd, L"/quiet" ) != NULL;
    const WCHAR *only = wcsstr( cmd, L"/only:" ), *seconds = wcsstr( cmd, L"/watch:" );
    WCHAR path[MAX_PATH + 64];

    if (!quiet && MessageBoxW( NULL, L"First the computer checks itself for about four minutes. Windows open and close by themselves: leave the mouse and the keyboard alone.\n\n"
                                     L"Then a small window tells you to test by hand.\n\nClose other programs first.", title, MB_OKCANCEL | MB_ICONINFORMATION ) != IDOK) return 1;
    if (!open_report( L"checks", path )) return 1;
    wcscpy( results, path );
    PathRemoveExtensionW( results );
    make_status( inst );
    say( "WineExplorer checks 1, session %s, screen %dx%d\n", wayland ? "wayland" : "x11", GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) );
    CoInitialize( NULL );
    for (int i = 0; i < (int)ARRAYSIZE(check_parts); i++)
    {
        WCHAR text[128];
        if (only && !wcschr( only + 6, check_parts[i].letter )) continue;
        swprintf( text, ARRAYSIZE(text), L"%d of %d: %ls. Please wait.", i + 1, (int)ARRAYSIZE(check_parts), check_parts[i].title );
        SetWindowTextW( status_window, text );
        wait_ms( 200 );
        say( "\n== %ls\n", check_parts[i].title );
        check_parts[i].run();
    }
    say( "\n%d of these checks failed\n", failures );
    DestroyWindow( status_window );
    if (!quiet || seconds)
    {
        say( "\n== While testing by hand\n" );
        watch( inst, seconds ? _wtoi( seconds + 7 ) : 0 );
    }
    say( "\nEND\n" );
    fclose( report );
    shell_operation( FO_DELETE, temp_dir, L"" );
    if (!quiet) MessageBoxW( NULL, path, L"Done. The report is here:", MB_OK | MB_ICONINFORMATION );
    return 0;
}
