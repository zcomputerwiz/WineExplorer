/*
 * A magenta window for x11-fullscreen-shape.sh (BINT-73). After three seconds it changes, by its argument:
 *   full      drops its caption and covers the screen, as games do
 *   gl        the same, but it only draws with OpenGL: no class brush, nothing painted with GDI
 *   d3d       the same with Direct3D 11
 *   ulw       a round picture of UpdateLayeredWindow that grows in twenty steps
 *   region    has a region of 150x200 and is made larger; the region stays
 *   glregion  the same, drawn with OpenGL only
 *   colorkey  has a green, transparent right half and is made larger; the half stays transparent
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <GL/gl.h>
#define COBJMACROS
#include <initguid.h>
#include <d3d11.h>

static BOOL colorkey, gl, d3d, ulw;

static void draw_d3d( HWND hwnd )
{
    static const float magenta[4] = { 1, 0, 1, 1 };
    static ID3D11Device *device;
    static ID3D11DeviceContext *context;
    static IDXGISwapChain *swapchain;
    static RECT size;
    ID3D11RenderTargetView *view;
    ID3D11Texture2D *buffer;
    RECT rect;

    GetClientRect( hwnd, &rect );
    if (!swapchain)
    {
        DXGI_SWAP_CHAIN_DESC desc = { .BufferDesc = { rect.right, rect.bottom, { 0, 0 }, DXGI_FORMAT_R8G8B8A8_UNORM }, .SampleDesc = { 1, 0 },
                                      .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 1, .OutputWindow = hwnd, .Windowed = TRUE };

        if (FAILED( D3D11CreateDeviceAndSwapChain( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &desc,
                                                   &swapchain, &device, NULL, &context ))) ExitProcess( 4 );
    }
    else if (!EqualRect( &size, &rect ) && FAILED( IDXGISwapChain_ResizeBuffers( swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0 ))) ExitProcess( 5 );
    size = rect;
    if (FAILED( IDXGISwapChain_GetBuffer( swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer ))) ExitProcess( 6 );
    ID3D11Device_CreateRenderTargetView( device, (ID3D11Resource *)buffer, NULL, &view );
    ID3D11DeviceContext_ClearRenderTargetView( context, view, magenta );
    ID3D11RenderTargetView_Release( view );
    ID3D11Texture2D_Release( buffer );
    IDXGISwapChain_Present( swapchain, 0, 0 );
}

/* a magenta disc of this diameter, transparent around it */
static void draw_ulw( HWND hwnd, int size )
{
    BITMAPINFO info = { { sizeof(info.bmiHeader), size, -size, 1, 32, BI_RGB } };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT src = { 0, 0 };
    SIZE extent = { size, size };
    HDC hdc = CreateCompatibleDC( NULL );
    DWORD *bits;
    HBITMAP bitmap = CreateDIBSection( hdc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    int x, y;

    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++)
            bits[y * size + x] = (2 * x - size) * (2 * x - size) + (2 * y - size) * (2 * y - size) < size * size ? 0xffff00ff : 0;
    SelectObject( hdc, bitmap );
    UpdateLayeredWindow( hwnd, NULL, NULL, &extent, hdc, &src, 0, &blend, ULW_ALPHA );
    DeleteDC( hdc );
    DeleteObject( bitmap );
}

static void draw_gl( HWND hwnd )
{
    static HDC hdc;
    static HGLRC context;
    RECT rect;

    if (!context)
    {
        PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24 };

        hdc = GetDC( hwnd );
        if (!SetPixelFormat( hdc, ChoosePixelFormat( hdc, &pfd ), &pfd ) || !(context = wglCreateContext( hdc ))) ExitProcess( 3 );
        wglMakeCurrent( hdc, context );
    }
    GetClientRect( hwnd, &rect );
    glViewport( 0, 0, rect.right, rect.bottom );
    glClearColor( 1, 0, 1, 1 );
    glClear( GL_COLOR_BUFFER_BIT );
    SwapBuffers( hdc );
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT && gl)
    {
        ValidateRect( hwnd, NULL );
        return 0;
    }
    if (msg == WM_ERASEBKGND && gl) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rect;
        HBRUSH magenta = CreateSolidBrush( RGB( 255, 0, 255 )), green = CreateSolidBrush( RGB( 0, 255, 0 ));

        BeginPaint( hwnd, &ps );
        GetClientRect( hwnd, &rect );
        FillRect( ps.hdc, &rect, magenta );
        rect.left = rect.right / 2;
        if (colorkey) FillRect( ps.hdc, &rect, green );
        EndPaint( hwnd, &ps );
        DeleteObject( magenta );
        DeleteObject( green );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { .style = CS_HREDRAW | CS_VREDRAW, .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ),
                      .lpszClassName = L"fullscreen_shape", .hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW ) };
    BOOL full, region, glregion;
    HWND hwnd;
    MSG msg;

    if (argc != 2) return 2;
    glregion = !lstrcmpW( argv[1], L"glregion" );
    gl = glregion || !lstrcmpW( argv[1], L"gl" );
    ulw = !lstrcmpW( argv[1], L"ulw" );
    d3d = !lstrcmpW( argv[1], L"d3d" );
    gl |= d3d; /* nothing painted with GDI in either */
    full = (gl && !glregion) || !lstrcmpW( argv[1], L"full" );
    if (gl) cls.style |= CS_OWNDC;
    region = glregion || !lstrcmpW( argv[1], L"region" );
    colorkey = !lstrcmpW( argv[1], L"colorkey" );
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( colorkey || ulw ? WS_EX_LAYERED : 0, cls.lpszClassName, L"Fullscreen shape",
                            full ? WS_OVERLAPPEDWINDOW : WS_POPUP, 200, 200, 300, 200, NULL, NULL, cls.hInstance, NULL );
    if (colorkey) SetLayeredWindowAttributes( hwnd, RGB( 0, 255, 0 ), 0, LWA_COLORKEY );
    if (region) SetWindowRgn( hwnd, CreateRectRgn( 0, 0, 150, 200 ), TRUE );
    if (ulw) draw_ulw( hwnd, 200 );
    ShowWindow( hwnd, SW_SHOW );
    SetTimer( hwnd, 1, 3000, NULL );
    if (gl) SetTimer( hwnd, 3, 50, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 ))
    {
        if (msg.message == WM_TIMER && msg.hwnd == hwnd && msg.wParam == 1)
        {
            KillTimer( hwnd, 1 );
            if (ulw)
            {
                int i;
                for (i = 1; i <= 20; i++) { draw_ulw( hwnd, 200 + i * 10 ); Sleep( 50 ); }
            }
            else if (full)
            {
                SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
                SetWindowPos( hwnd, HWND_TOP, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
                              SWP_FRAMECHANGED );
            }
            else SetWindowPos( hwnd, HWND_TOP, 200, 200, 600, 400, 0 );
            SetTimer( hwnd, 2, 8000, NULL );
        }
        else if (msg.message == WM_TIMER && msg.hwnd == hwnd && msg.wParam == 2) return 0;
        else if (msg.message == WM_TIMER && msg.hwnd == hwnd && msg.wParam == 3)
        {
            if (d3d) draw_d3d( hwnd );
            else draw_gl( hwnd );
        }
        DispatchMessageW( &msg );
    }
    return 0;
}
