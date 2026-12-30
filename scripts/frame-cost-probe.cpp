/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * frame-cost-probe MODE FRAMES LOG: what one frame costs (docs/COMPOSITION_STRUCTURE.md). A window of 900x600, FRAMES frames at 60 a second; writes
 * the frames a second and the program's processor time for a frame to LOG.
 *   gdi     the window paints itself with GDI
 *   flip    an opaque DirectComposition child, Present only
 *   commit  the same with a Commit after each Present, which changes nothing
 *   blend   a translucent child over the window's own pixels, Present and Commit
 *   move    the same with a visual that moves at each Commit
 *   glass   a translucent top-level window without a redirection bitmap (a sheet of glass), Present and Commit
 * After "|" in the result: how many times the scene was composed for a frame, and by whom (dxgi's own counters).
 *
 * Without arguments it runs all of them, each as it is and with WINE_EXPERIMENTAL=dcomplayers (the compositor composes; Wayland), and writes
 * composition-x11.txt or composition-wayland.txt to the desktop: for the test PC, by a double click. About a minute.
 *
 * The named events frame-start and frame-end mark the measured frames in the wineserver's log.
 *
 * Build: x86_64-w64-mingw32-g++ -O2 -municode -mwindows -static -o frame-cost-probe.exe frame-cost-probe.cpp \
 *            -ld3d11 -ldxgi -ldcomp -ldwmapi -luser32 -lgdi32 -lshell32 -ladvapi32 */
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <stdio.h>
#include <shlobj.h>

/* the first bytes of dxgi's private counters (wined3d_dcomp_stats); a build without them gives nothing */
struct stats
{
    UINT64 gpu_captures, cpu_readbacks, gpu_compositions, cpu_compositions, rest[7];
    UINT32 reason, reserved;
    UINT64 layer_scenes, layers_shown, surface_layers_shown, swaps, held, forced;
};

static bool get_stats( IDXGISwapChain1 *swapchain, stats *out )
{
    static const GUID guid = { 0xa1042da3, 0x2ea1, 0x4d9a, { 0xa4, 0x03, 0x01, 0x1e, 0xd3, 0x61, 0x83, 0xfb } };
    UINT size = sizeof(*out);
    memset( out, 0, sizeof(*out) );
    return swapchain && SUCCEEDED(swapchain->GetPrivateData( guid, &size, out ));
}

static DWORD shell_value( const WCHAR *name )
{
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", name, RRF_RT_REG_DWORD, NULL, &value, &size )) return ~0u;
    return value;
}

static int run_all(void)
{
    static const WCHAR *const modes[] = { L"gdi", L"flip", L"commit", L"blend", L"move", L"glass" };
    WCHAR exe[MAX_PATH], temp[MAX_PATH], path[MAX_PATH], line[256];
    IDXGIFactory1 *factory;
    IDXGIAdapter *adapter;
    DXGI_ADAPTER_DESC desc = {};
    bool wayland;
    FILE *out;

    ReleaseDC( NULL, GetDC( NULL ) );   /* loads the display driver */
    wayland = GetModuleHandleW( L"winewayland.drv" ) != NULL;
    GetModuleFileNameW( NULL, exe, ARRAYSIZE(exe) );
    GetTempPathW( ARRAYSIZE(temp), temp );
    wcscat( temp, L"frame-cost.txt" );
    SHGetFolderPathW( NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, path );
    wcscat( path, wayland ? L"\\composition-wayland.txt" : L"\\composition-x11.txt" );
    if (!(out = _wfopen( path, L"w" ))) { MessageBoxW( NULL, path, L"Cannot write the result", MB_OK ); return 1; }
    if (SUCCEEDED(CreateDXGIFactory1( __uuidof(IDXGIFactory1), (void **)&factory )) && SUCCEEDED(factory->EnumAdapters( 0, &adapter ))) adapter->GetDesc( &desc );
    fprintf( out, "session %s, screen %dx%d, %d processors, graphics %ls, effects %d %d\n", wayland ? "wayland" : "x11", GetSystemMetrics( SM_CXSCREEN ),
             GetSystemMetrics( SM_CYSCREEN ), (int)GetActiveProcessorCount( ALL_PROCESSOR_GROUPS ), desc.Description, (int)shell_value( L"Composition" ),
             (int)shell_value( L"DwmService" ) );
    for (int layers = 0; layers < 2; layers++)
    {
        SetEnvironmentVariableW( L"WINE_EXPERIMENTAL", layers ? L"dcomplayers" : NULL );
        for (int i = 0; i < ARRAYSIZE(modes); i++)
        {
            WCHAR command[2 * MAX_PATH + 64];
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi;
            DWORD wait;
            FILE *in;

            DeleteFileW( temp );
            swprintf( command, ARRAYSIZE(command), L"\"%ls\" %ls 240 %ls", exe, modes[i], temp );
            if (!CreateProcessW( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) continue;
            if ((wait = WaitForSingleObject( pi.hProcess, 60000 ))) TerminateProcess( pi.hProcess, 1 );
            fprintf( out, "%-7ls %-11s ", modes[i], layers ? "layers" : "as shipped" );
            if ((in = _wfopen( temp, L"r" ))) { if (fgetws( line, ARRAYSIZE(line), in )) fputws( line, out ); fclose( in ); }
            else fprintf( out, wait ? "did not end\n" : "no result\n" );
            fflush( out );
        }
    }
    fclose( out );
    MessageBoxW( NULL, path, L"Done. The result is here:", MB_OK | MB_ICONINFORMATION );
    return 0;
}

static double cpu_ms(void)
{
    FILETIME c, e, k, u;
    GetProcessTimes( GetCurrentProcess(), &c, &e, &k, &u );
    return ((((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e4;
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE, WCHAR *cmd, int )
{
    WCHAR mode[16] = {}, log[MAX_PATH] = {};
    int frames = 120;
    if (!wcschr( cmd, ' ' )) return run_all();
    swscanf( cmd, L"%15ls %d %259ls", mode, &frames, log );
    bool gdi = !wcscmp( mode, L"gdi" ), glass = !wcscmp( mode, L"glass" ), move = !wcscmp( mode, L"move" ), blend = move || !wcscmp( mode, L"blend" ), flip = !wcscmp( mode, L"flip" );
    WNDCLASSW wc = {};
    MSG msg;
    HWND top, target;
    IDXGISwapChain1 *sc = NULL; ID3D11RenderTargetView *view = NULL; ID3D11DeviceContext *context = NULL; IDCompositionDevice *dcomp = NULL; IDCompositionVisual *v = NULL;
    wc.lpfnWndProc = DefWindowProcW; wc.lpszClassName = L"FrameCostProbe"; wc.hbrBackground = glass ? NULL : (HBRUSH)GetStockObject( WHITE_BRUSH );
    RegisterClassW( &wc );
    top = target = CreateWindowExW( glass ? WS_EX_NOREDIRECTIONBITMAP : 0, L"FrameCostProbe", L"FrameCostProbe", glass ? WS_POPUP : WS_POPUP | WS_CLIPCHILDREN,
                                    100, 60, 900, 600, 0, 0, inst, 0 );
    if (glass) { MARGINS m = { -1, -1, -1, -1 }; DwmExtendFrameIntoClientArea( top, &m ); }
    ShowWindow( top, SW_SHOW ); UpdateWindow( top );
    if (!gdi)
    {
        ID3D11Device *device; IDXGIDevice *dxgi; IDXGIAdapter *adapter; IDXGIFactory2 *factory; ID3D11Texture2D *buf;
        IDCompositionTarget *t;
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        if (!glass) target = CreateWindowExW( WS_EX_NOREDIRECTIONBITMAP, L"FrameCostProbe", NULL, WS_CHILD | WS_VISIBLE, 0, 0, 900, 600, top, 0, inst, 0 );
        D3D11CreateDevice( 0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &device, 0, &context );
        device->QueryInterface( __uuidof(IDXGIDevice), (void **)&dxgi ); dxgi->GetAdapter( &adapter );
        adapter->GetParent( __uuidof(IDXGIFactory2), (void **)&factory );
        desc.Width = 900; desc.Height = 600; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2; desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = blend || glass ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
        if (FAILED(factory->CreateSwapChainForComposition( device, &desc, 0, &sc ))) return 1;
        sc->GetBuffer( 0, __uuidof(ID3D11Texture2D), (void **)&buf ); device->CreateRenderTargetView( buf, 0, &view );
        DCompositionCreateDevice( dxgi, __uuidof(IDCompositionDevice), (void **)&dcomp );
        dcomp->CreateTargetForHwnd( target, TRUE, &t ); dcomp->CreateVisual( &v ); v->SetContent( sc ); t->SetRoot( v ); dcomp->Commit();
    }
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency( &f );
    double c0 = 0;
    stats s0, s1;
    for (int i = -30; i < frames; i++)
    {
        if (!i) { CloseHandle( CreateEventW( 0, 0, 0, L"frame-start" ) ); get_stats( sc, &s0 ); QueryPerformanceCounter( &t0 ); c0 = cpu_ms(); }
        float s = (i & 31) / 32.0f, a = blend || glass ? 0.5f : 1.0f, col[4] = { s * a, 0.2f * a, 0.6f * a, a };
        if (gdi)
        {
            HDC dc = GetDC( top ); RECT r = { 0, 0, 900, 600 }; HBRUSH b = CreateSolidBrush( RGB( s * 255, 50, 150 ) );
            FillRect( dc, &r, b ); DeleteObject( b ); ReleaseDC( top, dc );
        }
        else
        {
            context->OMSetRenderTargets( 1, &view, NULL );
            context->ClearRenderTargetView( view, col );
            sc->Present( 0, 0 );
            if (move) v->SetOffsetX( (float)(i & 15) );
            if (!flip) dcomp->Commit();
        }
        DWORD end = GetTickCount() + 16;
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        int left = end - GetTickCount();
        if (left > 0) Sleep( left );
    }
    QueryPerformanceCounter( &t1 );
    double c1 = cpu_ms();
    bool counted = get_stats( sc, &s1 );
    CloseHandle( CreateEventW( 0, 0, 0, L"frame-end" ) );
    FILE *out = _wfopen( log, L"w" );
    if (out) { fprintf( out, "%.1f fps, %.2f ms processor per frame", frames * (double)f.QuadPart / (t1.QuadPart - t0.QuadPart), (c1 - c0) / frames );
        if (counted) fprintf( out, " | composed: graphics card %.1f, processor %.1f, compositor %.1f; read back %.1f", (double)(s1.gpu_compositions - s0.gpu_compositions) / frames,
                              (double)(s1.cpu_compositions - s0.cpu_compositions) / frames, (double)(s1.layer_scenes - s0.layer_scenes) / frames,
                              (double)(s1.cpu_readbacks - s0.cpu_readbacks) / frames );
        fprintf( out, "\n" ); fclose( out ); }
    TerminateProcess( GetCurrentProcess(), 0 );
    return 0;
}
