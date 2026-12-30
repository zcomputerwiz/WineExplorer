/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * frame-cost-probe MODE FRAMES LOG: what one frame costs (docs/COMPOSITION_STRUCTURE.md). A window of 900x600, FRAMES frames at 60 a second; writes
 * the frames a second and the program's processor time for a frame to LOG.
 *   gdi     the window paints itself with GDI
 *   flip    an opaque DirectComposition child, Present only
 *   commit  the same with a Commit after each Present, which changes nothing
 *   blend   a translucent child over the window's own pixels, Present and Commit
 *   glass   a translucent top-level window without a redirection bitmap (a sheet of glass), Present and Commit
 * The named events frame-start and frame-end mark the measured frames in the wineserver's log.
 *
 * Build: x86_64-w64-mingw32-g++ -O2 -municode -mwindows -static -o frame-cost-probe.exe frame-cost-probe.cpp \
 *            -ld3d11 -ldxgi -ldcomp -ldwmapi -luser32 -lgdi32 */
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <stdio.h>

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
    swscanf( cmd, L"%15ls %d %259ls", mode, &frames, log );
    bool gdi = !wcscmp( mode, L"gdi" ), glass = !wcscmp( mode, L"glass" ), blend = !wcscmp( mode, L"blend" ), flip = !wcscmp( mode, L"flip" );
    WNDCLASSW wc = {};
    MSG msg;
    HWND top, target;
    IDXGISwapChain1 *sc = NULL; ID3D11RenderTargetView *view = NULL; ID3D11DeviceContext *context = NULL; IDCompositionDevice *dcomp = NULL;
    wc.lpfnWndProc = DefWindowProcW; wc.lpszClassName = L"FrameCostProbe"; wc.hbrBackground = glass ? NULL : (HBRUSH)GetStockObject( WHITE_BRUSH );
    RegisterClassW( &wc );
    top = target = CreateWindowExW( glass ? WS_EX_NOREDIRECTIONBITMAP : 0, L"FrameCostProbe", L"FrameCostProbe", glass ? WS_POPUP : WS_POPUP | WS_CLIPCHILDREN,
                                    100, 60, 900, 600, 0, 0, inst, 0 );
    if (glass) { MARGINS m = { -1, -1, -1, -1 }; DwmExtendFrameIntoClientArea( top, &m ); }
    ShowWindow( top, SW_SHOW ); UpdateWindow( top );
    if (!gdi)
    {
        ID3D11Device *device; IDXGIDevice *dxgi; IDXGIAdapter *adapter; IDXGIFactory2 *factory; ID3D11Texture2D *buf;
        IDCompositionTarget *t; IDCompositionVisual *v;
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
    for (int i = -30; i < frames; i++)
    {
        if (!i) { CloseHandle( CreateEventW( 0, 0, 0, L"frame-start" ) ); QueryPerformanceCounter( &t0 ); c0 = cpu_ms(); }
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
            if (!flip) dcomp->Commit();
        }
        DWORD end = GetTickCount() + 16;
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        int left = end - GetTickCount();
        if (left > 0) Sleep( left );
    }
    QueryPerformanceCounter( &t1 );
    double c1 = cpu_ms();
    CloseHandle( CreateEventW( 0, 0, 0, L"frame-end" ) );
    FILE *out = _wfopen( log, L"w" );
    if (out) { fprintf( out, "%.1f fps, %.2f ms processor per frame\n", frames * (double)f.QuadPart / (t1.QuadPart - t0.QuadPart), (c1 - c0) / frames ); fclose( out ); }
    TerminateProcess( GetCurrentProcess(), 0 );
    return 0;
}
