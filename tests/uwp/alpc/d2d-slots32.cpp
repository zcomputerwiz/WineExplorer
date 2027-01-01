// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2027 WineExplorer contributors
// Black-box probe (32-bit Windows): how many bytes of arguments the private methods of Direct2D, Direct3D and DirectComposition pop
// that the compositor and XAML of the Windows App SDK call (dlls/d2d1, d3d11, dcomp of the Wine branch). One case for each process, since
// a wrong call may crash: d2d-slots32.exe CASE, without an argument all of them. visual:SLOT calls that method of the visual with zeros, and
// gradient:COUNT,A,B,C,D[,...] calls method 5 of the factory with that many gradient stops and the numbers, dpi: the export 2557 of user32 with a point and two DPI awareness contexts.
// Build: i686-w64-mingw32-g++ -O1 -static -o d2d-slots32.exe d2d-slots32.cpp -ld2d1 -ld3d11 -ldxguid -luuid
#include <windows.h>
#include <stdio.h>
#include <initguid.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dcomp.h>

static const GUID IID_factory = {0x6f72c0a2, 0x6db7, 0x46e9, {0x9b, 0x62, 0xb5, 0x8a, 0x23, 0xf4, 0x92, 0x8b}};
static const GUID IID_device = {0x46fdbfea, 0x53f8, 0x440c, {0xb9, 0xe2, 0x81, 0xdf, 0xec, 0x61, 0x2a, 0x72}};
static const GUID IID_context = {0x2ea67ed7, 0xd42e, 0x4c07, {0x9d, 0xd5, 0xa9, 0x1e, 0xa2, 0x3e, 0x01, 0xd2}};

static const GUID IID_d3d = {0x26c5dc23, 0xe49c, 0x4b0a, {0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32}};

static const GUID IID_commit = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};

static int __attribute__((noinline)) pops(void *self, int slot, const DWORD *args, DWORD *hr)
{
    DWORD stack[16] = {(DWORD)self}; void *fn = (*(void ***)self)[slot]; int left; const DWORD *src = stack;
    memcpy(stack + 1, args, 15 * sizeof(DWORD));
    asm volatile("movl %%esp, %%ebx\n\tsubl $64, %%esp\n\tmovl %%esp, %%edi\n\tmovl $16, %%ecx\n\tcld\n\trep movsl\n\tcall *%%eax\n\t"
                 "movl %%ebx, %%ecx\n\tsubl %%esp, %%ecx\n\tmovl %%ebx, %%esp"
                 : "=a"(*hr), "=c"(left), "+S"(src) : "0"(fn) : "ebx", "edi", "edx", "memory", "cc");
    return 64 - left;
}

/* a fault ends the process: its address tells which argument was taken for a pointer */
static LONG CALLBACK print_fault(EXCEPTION_POINTERS *p)
{
    if (p->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    printf("fault: %s %08lx\n", p->ExceptionRecord->ExceptionInformation[0] ? "writes" : "reads", p->ExceptionRecord->ExceptionInformation[1]); fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0xc0000005); return 0;
}

int main(int argc, char **argv)
{
    AddVectoredExceptionHandler(1, print_fault);
    static const char *names[] = {"factory 4 (mode, geometry, matrix, geometry, matrix, tolerance, out)", "factory 5 (zeros)", "factory 6 (0)", "factory 15 (4, device, out)",
        "device 5 (2000, 0x1e0000, out)", "context 7 (bitmap, 0)", "context 9 (bitmap, 0)", "context 10 (0, 1, 0)", "context 12 (bitmap, 0, out)", "context 15 (object, 0)",
        "factory 15 (4 as 64 bits, device, out)", "factory 15 (4, device, 0, out)", "device 5 (2000 as 64 bits, 0x1e0000, out)", "device 5 (2000, 0x1e0000 as 64 bits, out)", "factory 5 (geometry, out)", "factory 15 (device, 4, out)", "factory 15 (4, DXGI device, out)", "factory 15 (4, Direct2D device, out)",
        "d3d 3 (object)", "d3d 4 (object)", "d3d 6 (texture, rectangle, 0)", "d3d 7 (texture)", "d3d 8 (texture)", "d3d 12 (100, 100)",
        "dcomp device 45 (out)", "visual 35 (0)", "visual 36 (memory, memory)", "visual 37 (memory)", "dcomp {6b556968} 3 (36, 24)", "dcomp {6b556968} 3 (0, 0)", "dcomp {6b556968} 3 (memory, memory)"};
    if (argc < 2)
    {
        for (int i = 0; i < 31; i++)
        {
            char line[MAX_PATH + 8]; STARTUPINFOA si = {sizeof(si)}; PROCESS_INFORMATION pi; DWORD code = 0;
            GetModuleFileNameA(NULL, line + 1, MAX_PATH); line[0] = '"'; sprintf(line + strlen(line), "\" %d", i); fflush(stdout);
            if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 1;
            WaitForSingleObject(pi.hProcess, 20000); GetExitCodeProcess(pi.hProcess, &code); if (code) printf("%s: exit %08lx\n", names[i], code);
        }
        return 0;
    }
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    ID3D11Device *d3d = NULL; IDXGIDevice *dxgi = NULL; ID2D1Factory1 *factory = NULL; ID2D1Device *device = NULL; ID2D1DeviceContext *context = NULL; ID2D1Bitmap1 *bitmap = NULL;
    ID2D1RectangleGeometry *g1 = NULL, *g2 = NULL; IUnknown *pf = NULL, *pd = NULL, *pc = NULL, *out = NULL; DWORD value = 0xdead, hr = 0xdead, a[16] = {0};
    D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (!d3d || FAILED(d3d->QueryInterface(IID_IDXGIDevice, (void **)&dxgi))) return 2;
    D2D1_FACTORY_OPTIONS options = {}; D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, IID_ID2D1Factory1, &options, (void **)&factory);
    if (!factory || FAILED(factory->CreateDevice(dxgi, &device)) || FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) return 3;
    D2D1_BITMAP_PROPERTIES1 props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96, D2D1_BITMAP_OPTIONS_TARGET, NULL}; D2D1_SIZE_U size = {16, 16};
    if (FAILED(context->CreateBitmap(size, NULL, 0, &props, &bitmap))) return 4;
    factory->QueryInterface(IID_factory, (void **)&pf); device->QueryInterface(IID_device, (void **)&pd); context->QueryInterface(IID_context, (void **)&pc);
    if (!pf || !pd || !pc) { printf("interfaces: factory %d, device %d, context %d\n", !!pf, !!pd, !!pc); return 5; }
    D2D1_RECT_F r1 = {0, 0, 10, 10}, r2 = {5, 5, 20, 20}; D2D1_MATRIX_3X2_F identity = {1, 0, 0, 1, 0, 0}; float tolerance = 0.25f;
    factory->CreateRectangleGeometry(&r1, &g1); factory->CreateRectangleGeometry(&r2, &g2);
    int n = strchr(argv[1], ':') ? 99 : atoi(argv[1]), popped = 0; IUnknown *p3 = NULL; ID3D11Texture2D *texture = NULL; IDCompositionDesktopDevice *desktop = NULL; IDCompositionVisual2 *visual = NULL;
    if (n >= 18)
    {
        typedef HRESULT (WINAPI *create3_t)(IUnknown *, REFIID, void **); create3_t create3 = (create3_t)GetProcAddress(LoadLibraryW(L"dcomp.dll"), "DCompositionCreateDevice3");
        D3D11_TEXTURE2D_DESC desc = {16, 16, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
        d3d->QueryInterface(IID_d3d, (void **)&p3); d3d->CreateTexture2D(&desc, NULL, &texture); create3(dxgi, __uuidof(IDCompositionDesktopDevice), (void **)&desktop);
        if (desktop) desktop->CreateVisual(&visual);
        if (!p3 || !texture || !visual) { printf("interfaces: d3d %d, texture %d, visual %d\n", !!p3, !!texture, !!visual); return 6; }
    }
    if (!strncmp(argv[1], "gradient:", 9))
    {
        D2D1_GRADIENT_STOP stops[3] = {{0.33f, {0, 0, 0, 0.16f}}, {1.0f, {0, 0, 0, 0.06f}}, {0.5f, {1, 0, 0, 1}}}; char *p = argv[1] + 9;
        a[0] = (DWORD)stops; static DWORD block[256];
        for (int i = 1; i < 15 && *p; i++)
        {
            switch (*p) { case 'm': a[i] = (DWORD)(block + 16 * i); p++; break; case 'c': a[i] = (DWORD)context; p++; break; case 'f': a[i] = (DWORD)factory; p++; break; case 'd': a[i] = (DWORD)device; p++; break; default: a[i] = strtoul(p, &p, 0); }
            if (*p == ',') p++;
        }
        if (getenv("NOSTOPS")) a[0] = 0;
        if (getenv("SWAP")) { D2D1_GRADIENT_STOP t = stops[0]; stops[0] = stops[1]; stops[1] = t; }
        { DWORD first[16] = {0}, second[16] = {4, (DWORD)dxgi, (DWORD)&out}, r6, r15; pops(pf, 6, first, &r6); if (getenv("DEVICE")) { pops(pf, 15, second, &r15); printf("device %08lx; ", r15); } }
        printf("gradient (stops, %lu, %lu, %lu, %lu, %lu, %lu, %lu): ", a[1], a[2], a[3], a[4], a[5], a[6], a[7]); fflush(stdout);
        popped = pops(pf, 5, a, &hr); printf("%d bytes, %08lx", popped, hr);
        for (int i = 0; i < 256; i++) if (block[i]) printf(", memory %d+%d: %08lx", i / 16, i % 16, block[i]);
        for (int i = 0; i < 3; i++) printf(", %g (%g %g %g %g)", stops[i].position, stops[i].color.r, stops[i].color.g, stops[i].color.b, stops[i].color.a);
        printf("\n"); fflush(stdout); TerminateProcess(GetCurrentProcess(), 0);
    }
    if (!strncmp(argv[1], "visual:", 7))
    {
        int slot = atoi(argv[1] + 7); printf("visual %d: ", slot); fflush(stdout); popped = pops(visual, slot, a, &hr); printf("%d bytes, %08lx\n", popped, hr); fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    if (!strncmp(argv[1], "dpi:", 4))
    {
        typedef BOOL (WINAPI *convert_t)(POINT *, int, int); convert_t convert = (convert_t)GetProcAddress(GetModuleHandleW(L"user32.dll"), (const char *)2557);
        static const int contexts[] = {0x12, 0x22, -1, -2, -3, -4, -5, 0x6010, 0x6011};
        for (int i = 0; i < 9; i++) for (int k = 0; k < 9; k++)
        {
            POINT pt = {818, 32}; SetLastError(0); BOOL ret = convert(&pt, contexts[i], contexts[k]); printf("(818,32) %x -> %x: %d, (%ld,%ld), error %lu\n", contexts[i], contexts[k], ret, pt.x, pt.y, GetLastError());
        }
        printf("system dpi %u\n", GetDpiForSystem()); fflush(stdout); TerminateProcess(GetCurrentProcess(), 0);
    }
    static DWORD memory[2][64]; RECT rect = {0, 0, 8, 8};
    switch (n)
    {
    case 0: a[0] = 1; a[1] = (DWORD)g1; a[2] = (DWORD)&identity; a[3] = (DWORD)g2; a[4] = (DWORD)&identity; memcpy(&a[5], &tolerance, 4); a[6] = (DWORD)&out; popped = pops(pf, 4, a, &hr); break;
    case 1: popped = pops(pf, 5, a, &hr); break;
    case 2: popped = pops(pf, 6, a, &hr); break;
    case 3: a[0] = 4; a[1] = (DWORD)d3d; a[2] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 4: a[0] = 2000; a[1] = 0x1e0000; a[2] = (DWORD)&value; popped = pops(pd, 5, a, &hr); break;
    case 5: context->BeginDraw(); a[0] = (DWORD)bitmap; popped = pops(pc, 7, a, &hr); break;
    case 6: a[0] = (DWORD)bitmap; popped = pops(pc, 9, a, &hr); break;
    case 7: a[1] = 1; popped = pops(pc, 10, a, &hr); break;
    case 8: a[0] = (DWORD)bitmap; a[2] = (DWORD)&out; popped = pops(pc, 12, a, &hr); break;
    case 9: context->SetTarget(bitmap); context->BeginDraw(); a[0] = (DWORD)g1; popped = pops(pc, 15, a, &hr); break;
    case 10: a[0] = 4; a[2] = (DWORD)d3d; a[3] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 11: a[0] = 4; a[1] = (DWORD)d3d; a[3] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 12: a[0] = 2000; a[2] = 0x1e0000; a[3] = (DWORD)&value; popped = pops(pd, 5, a, &hr); break;
    case 13: a[0] = 2000; a[1] = 0x1e0000; a[3] = (DWORD)&value; popped = pops(pd, 5, a, &hr); break;
    case 14: a[0] = (DWORD)g1; a[1] = (DWORD)&out; popped = pops(pf, 5, a, &hr); break;
    case 15: a[0] = (DWORD)d3d; a[1] = 4; a[2] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 16: a[0] = 4; a[1] = (DWORD)dxgi; a[2] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 17: a[0] = 4; a[1] = (DWORD)device; a[2] = (DWORD)&out; popped = pops(pf, 15, a, &hr); break;
    case 18: a[0] = (DWORD)g1; popped = pops(p3, 3, a, &hr); break;
    case 19: a[0] = (DWORD)g1; popped = pops(p3, 4, a, &hr); break;
    case 20: a[0] = (DWORD)texture; a[1] = (DWORD)&rect; popped = pops(p3, 6, a, &hr); break;
    case 21: a[0] = (DWORD)texture; popped = pops(p3, 7, a, &hr); break;
    case 22: a[0] = (DWORD)texture; popped = pops(p3, 8, a, &hr); break;
    case 23: a[0] = a[1] = 100; popped = pops(p3, 12, a, &hr); break;
    case 24: a[0] = (DWORD)&value; popped = pops(desktop, 45, a, &hr); break;
    case 25: popped = pops(visual, 35, a, &hr); break;
    case 26: a[0] = (DWORD)memory[0]; a[1] = (DWORD)memory[1]; popped = pops(visual, 36, a, &hr); break;
    case 27: a[0] = (DWORD)memory[0]; popped = pops(visual, 37, a, &hr); break;
    case 28: case 29: case 30:
    {
        IUnknown *commit = NULL; if (FAILED(desktop->QueryInterface(IID_commit, (void **)&commit))) return 7;
        if (n == 28) { a[0] = 36; a[1] = 24; } else if (n == 30) { a[0] = (DWORD)memory[0]; a[1] = (DWORD)memory[1]; }
        popped = pops(commit, 3, a, &hr); value = memory[0][0] | memory[1][0]; break;
    }
    }
    printf("%s: %d bytes with the object, %08lx, out %s, value %lx\n", names[n], popped, hr, out ? "set" : "0", value); fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0); return 0;
}
