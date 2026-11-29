/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): what the system compositor (Windows.UI.Composition.Compositor) answers when the Windows App SDK's
 * FrameworkUdk asks it for interface {4ba72ec1-8968-4103-9111-0d70575add0f} and calls its slot 8 with a popup window and an out
 * pointer (seen at the interface boundary in the lab while Notepad opens a menu flyout; the result is then asked for its runtime
 * class name). Prints the compositor's IIDs, the QueryInterface result, slot 8 for a live window (twice), NULL and a destroyed
 * window, and for the object handed out: runtime class name, IIDs, and QueryInterface for the public target and visual interfaces.
 * Black-box: interface-boundary calls only.
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o compositor-target-probe.exe compositor-target-probe.cpp -lole32 -luuid -lruntimeobject
 */
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <stdio.h>

static const GUID IID_ICompositor_ = {0xb403ca50, 0x7f8c, 0x4e83, {0x98, 0x5f, 0xcc, 0x45, 0x06, 0x00, 0x36, 0xd8}};

static const GUID IID_Private = {0x4ba72ec1, 0x8968, 0x4103, {0x91, 0x11, 0x0d, 0x70, 0x57, 0x5a, 0xdd, 0x0f}};
static const GUID IID_System = {0x9cbd9312, 0x070d, 0x4588, {0x9b, 0xf3, 0xbb, 0xf5, 0x28, 0xcf, 0x3e, 0x84}};

static const struct { const char *name; GUID iid; } known[] =
{
    {"ICompositionObject",   {0xbcb4ad45, 0x7609, 0x4550, {0x93, 0x4f, 0x16, 0x00, 0x2a, 0x68, 0xfd, 0xed}}},
    {"ICompositionTarget",   {0xa1bea8ba, 0xd726, 0x4663, {0x81, 0x29, 0x6b, 0x5e, 0x79, 0x27, 0xff, 0xa6}}},
    {"IDesktopWindowTarget", {0x6329d6ca, 0x3366, 0x490e, {0x9d, 0xb3, 0x25, 0x31, 0x29, 0x29, 0xac, 0x51}}},
    {"IVisual",              {0x117e202d, 0xa859, 0x4c89, {0x87, 0x3b, 0xc2, 0xaa, 0x56, 0x67, 0x88, 0xe3}}},
    {"IContainerVisual",     {0x02f6bc74, 0xed20, 0x4773, {0xaf, 0xe6, 0xd4, 0x9b, 0x4a, 0x93, 0xdb, 0x32}}},
    {"ICompositionBrush",    {0xab0d7608, 0x30c0, 0x40e9, {0xb5, 0x68, 0xb6, 0x0a, 0x6b, 0xd1, 0xfb, 0x46}}},
    {"IClosable",            {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}}},
    {"IAgileObject",         {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}}},
    {"IWeakReferenceSource", {0x00000038, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}}},
};

typedef HRESULT (STDMETHODCALLTYPE *slot8_fn)(void *, HWND, void **, void *);

struct dq_options { DWORD size; int thread_type; int apartment_type; };
typedef HRESULT (WINAPI *create_dq_fn)(struct dq_options, void **);

static void print_guid(const GUID *g)
{
    printf("{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1],
           g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}

static void describe(const char *what, IInspectable *obj)
{
    HSTRING name = NULL;
    ULONG count = 0, i;
    IID *iids = NULL;
    HRESULT hr;

    hr = obj->GetRuntimeClassName(&name);
    printf("%s: GetRuntimeClassName %#lx \"%ls\"\n", what, hr, name ? WindowsGetStringRawBuffer(name, NULL) : L"");
    if (name) WindowsDeleteString(name);
    hr = obj->GetIids(&count, &iids);
    printf("%s: GetIids %#lx, %lu:", what, hr, count);
    for (i = 0; i < count; i++) { printf(" "); print_guid(&iids[i]); }
    printf("\n");
    CoTaskMemFree(iids);
    for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
    {
        IUnknown *unk = NULL;
        hr = obj->QueryInterface(known[i].iid, (void **)&unk);
        printf("%s: QI %s %#lx\n", what, known[i].name, hr);
        if (unk) unk->Release();
    }
}

/* "dbg VARIANT": run this program with VARIANT as a debuggee and print what reaches a debugger: debug strings, exception codes
 * and parameters, the HRESULT and message of an originated WinRT error (0x40080201) and the HRESULTs of stowed exceptions in a
 * fail-fast (c0000602 / c000027b). Boundary observation: exception records and strings the system hands any debugger. */
static void read_remote(HANDLE proc, ULONG_PTR addr, void *buf, SIZE_T size)
{
    SIZE_T got = 0;
    memset(buf, 0, size);
    if (addr) ReadProcessMemory(proc, (void *)addr, buf, size, &got);
}

static int debug_child(const char *variant)
{
    char cmd[MAX_PATH + 64], self[MAX_PATH];
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    DEBUG_EVENT ev;
    HANDLE proc;

    GetModuleFileNameA(NULL, self, sizeof(self));
    snprintf(cmd, sizeof(cmd), "\"%s\" %s", self, variant);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, NULL, &si, &pi))
    {
        printf("CreateProcess failed %lu\n", GetLastError());
        return 1;
    }
    proc = pi.hProcess;
    for (;;)
    {
        DWORD status = DBG_CONTINUE;
        if (!WaitForDebugEvent(&ev, 60000)) { printf("debug: timeout\n"); break; }
        if (ev.dwDebugEventCode == OUTPUT_DEBUG_STRING_EVENT)
        {
            OUTPUT_DEBUG_STRING_INFO *s = &ev.u.DebugString;
            WCHAR wbuf[1024];
            char buf[1024];
            if (s->fUnicode)
            {
                read_remote(proc, (ULONG_PTR)s->lpDebugStringData, wbuf, sizeof(wbuf) - 2);
                printf("debug string: %ls", wbuf);
            }
            else
            {
                read_remote(proc, (ULONG_PTR)s->lpDebugStringData, buf, sizeof(buf) - 1);
                printf("debug string: %s", buf);
            }
        }
        else if (ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
        {
            EXCEPTION_RECORD *r = &ev.u.Exception.ExceptionRecord;
            DWORD i;
            if (r->ExceptionCode == EXCEPTION_BREAKPOINT && ev.u.Exception.dwFirstChance) { ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE); continue; }
            printf("exception %#lx first %lu flags %#lx params %lu:", r->ExceptionCode, ev.u.Exception.dwFirstChance,
                   r->ExceptionFlags, r->NumberParameters);
            for (i = 0; i < r->NumberParameters; i++) printf(" %#Ix", r->ExceptionInformation[i]);
            printf("\n");
            if (r->ExceptionCode == 0x40080201 && r->NumberParameters >= 3)   /* an originated WinRT error */
            {
                WCHAR msg[512];
                read_remote(proc, r->ExceptionInformation[2], msg, sizeof(msg) - 2);
                printf("  originated error hr %#lx: \"%ls\"\n", (DWORD)r->ExceptionInformation[0], msg);
            }
            if ((r->ExceptionCode == 0xc0000602 || r->ExceptionCode == 0xc000027b) && r->NumberParameters >= 2)
            {
                ULONG_PTR array[8];
                DWORD n = r->ExceptionInformation[1] < 8 ? (DWORD)r->ExceptionInformation[1] : 8;
                read_remote(proc, r->ExceptionInformation[0], array, n * sizeof(ULONG_PTR));
                for (i = 0; i < n; i++)
                {
                    DWORD stowed[4];
                    read_remote(proc, array[i], stowed, sizeof(stowed));
                    printf("  stowed %lu: size %lu signature %#lx hr %#lx\n", i, stowed[0], stowed[1], stowed[2]);
                }
            }
            status = DBG_EXCEPTION_NOT_HANDLED;
        }
        else if (ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT)
        {
            printf("debuggee exit %#lx\n", ev.u.ExitProcess.dwExitCode);
            ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
            break;
        }
        else if (ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && ev.u.LoadDll.hFile) CloseHandle(ev.u.LoadDll.hFile);
        else if (ev.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && ev.u.CreateProcessInfo.hFile) CloseHandle(ev.u.CreateProcessInfo.hFile);
        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, status);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "dbg"))
    {
        char args[128];
        snprintf(args, sizeof(args), "%s %s", argv[2], argc > 3 ? argv[3] : "");
        return debug_child(args);
    }
    struct dq_options options = {sizeof(options), 2 /* DQTYPE_THREAD_CURRENT */, 2 /* DQTAT_COM_STA */};
    IInspectable *compositor = NULL, *first = NULL, *second = NULL, *other = NULL;
    HSTRING_HEADER header;
    void *priv = NULL, *controller = NULL;
    create_dq_fn create_dq;
    HSTRING class_name;
    HWND hwnd, gone;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    RoInitialize(RO_INIT_SINGLETHREADED);
    create_dq = (create_dq_fn)GetProcAddress(LoadLibraryW(L"CoreMessaging.dll"), "CreateDispatcherQueueController");
    hr = create_dq ? create_dq(options, &controller) : E_FAIL;
    printf("CreateDispatcherQueueController %#lx\n", hr);

    WindowsCreateStringReference(L"Windows.UI.Composition.Compositor", 33, &header, &class_name);
    hr = RoActivateInstance(class_name, &compositor);
    printf("RoActivateInstance %#lx\n", hr);
    if (FAILED(hr)) return 1;
    describe("compositor", compositor);

    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"probe popup", WS_POPUP | WS_VISIBLE, 100, 100, 200, 150, NULL, NULL, NULL, NULL);
    gone = CreateWindowExW(0, L"STATIC", L"gone", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    DestroyWindow(gone);

    /* the interface the system FrameworkUdk of Windows 11 asks for, slot 9 with the window */
    hr = compositor->QueryInterface(IID_System, &priv);
    printf("QI {9cbd9312-070d-4588-9bf3-bbf528cf3e84} %#lx\n", hr);
    if (SUCCEEDED(hr) && argc > 1 && !strcmp(argv[1], "slot9"))   /* its third argument is not known: may end the process */
    {
        hr = ((slot8_fn)(*(void ***)priv)[9])(priv, hwnd, (void **)&other, NULL);
        printf("{9cbd9312} slot 9(live window) %#lx %p\n", hr, other);
        if (other) { describe("{9cbd9312} result", other); other->Release(); other = NULL; }
        ((IUnknown *)priv)->Release();
        priv = NULL;
    }
    if (priv) { ((IUnknown *)priv)->Release(); priv = NULL; }

    hr = compositor->QueryInterface(IID_Private, &priv);
    printf("QI {4ba72ec1-8968-4103-9111-0d70575add0f} %#lx\n", hr);
    if (FAILED(hr) && !(argc > 1 && argv[1][0] == 'v' && argv[1][1] == 'H')) return 0;

    if (argc > 1 && argv[1][0] == 'v')   /* variants of the argument shape, one per process (a wrong one may fail fast) */
    {
        typedef HRESULT (STDMETHODCALLTYPE *shape_fn)(void *, HWND, ULONG_PTR, ULONG_PTR);
        ULONG_PTR zero = 0;
        shape_fn fn = priv ? (shape_fn)(*(void ***)priv)[8] : NULL;
        switch (argv[1][1])
        {
        case 'b': hr = fn(priv, hwnd, (ULONG_PTR)&first, (ULONG_PTR)&zero); break;   /* (hwnd, out, pointer to 0) */
        case 'n':   /* (hwnd, out, 0) for a window without a redirection bitmap, as the popups of WinUI have */
            hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"probe popup 2", WS_POPUP | WS_VISIBLE,
                                   120, 120, 200, 150, NULL, NULL, NULL, NULL);
            hr = fn(priv, hwnd, (ULONG_PTR)&first, 0);
            break;
        case 'c': hr = fn(priv, hwnd, 0, (ULONG_PTR)&first); break;                  /* (hwnd, FALSE, out) */
        case 'd': hr = fn(priv, hwnd, 1, (ULONG_PTR)&first); break;                  /* (hwnd, TRUE, out) */
        case 'h':   /* (composition surface handle, out, 0): the argument looks like a handle, not a window */
        case 'H':   /* the same through {9cbd9312} slot 9 (Windows 11) */
        {
            typedef HRESULT (WINAPI *create_handle_fn)(DWORD, SECURITY_ATTRIBUTES *, HANDLE *);
            /* 'h'/'H': a composition surface handle; 's'/'S' (below, same cases): a shared visual handle, dcomp.dll export
             * ordinal 1040, which dcompi of the Windows App Runtime imports (dcomp-visualhandle-probe.c) */
            BOOL visual = (argv[1][2] == 's');
            create_handle_fn create_handle = (create_handle_fn)GetProcAddress(LoadLibraryW(L"dcomp.dll"),
                    visual ? (const char *)(ULONG_PTR)1040 : "DCompositionCreateSurfaceHandle");
            HANDLE handle = NULL;
            if (visual)   /* HRESULT (HANDLE *) (STOCK_CHANGES, dcomp export 1040) */
                hr = create_handle ? ((HRESULT (WINAPI *)(HANDLE *))create_handle)(&handle) : E_FAIL;
            else
                hr = create_handle ? create_handle(0x0003 /* COMPOSITIONOBJECT_ALL_ACCESS */, NULL, &handle) : E_FAIL;
            printf("%s %#lx %p\n", visual ? "shared visual handle (ordinal 1040)" : "DCompositionCreateSurfaceHandle", hr, handle);
            if (FAILED(hr)) break;
            if (argv[1][1] == 'H')
            {
                void *sys = NULL;
                hr = compositor->QueryInterface(IID_System, &sys);
                if (SUCCEEDED(hr)) hr = ((shape_fn)(*(void ***)sys)[9])(sys, (HWND)handle, (ULONG_PTR)&first, 0);
            }
            else hr = fn(priv, (HWND)handle, (ULONG_PTR)&first, 0);
            break;
        }
        case 'p':   /* the public ICompositorDesktopInterop::CreateDesktopWindowTarget (slot 3), for comparison in this session */
        {
            static const GUID IID_DesktopInterop = {0x29e691fa, 0x4567, 0x4dca, {0xb3, 0x19, 0xd0, 0xf2, 0x07, 0xeb, 0x68, 0x07}};
            typedef HRESULT (STDMETHODCALLTYPE *create_fn)(void *, HWND, BOOL, void **);
            void *interop = NULL;
            hr = compositor->QueryInterface(IID_DesktopInterop, &interop);
            printf("QI ICompositorDesktopInterop %#lx\n", hr);
            if (SUCCEEDED(hr)) hr = ((create_fn)(*(void ***)interop)[3])(interop, hwnd, FALSE, (void **)&first);
            break;
        }
        case 's':   /* session and desktop of this process */
        {
            DWORD session = 0;
            BOOL composition = FALSE;
            HRESULT (WINAPI *is_enabled)(BOOL *) = (HRESULT (WINAPI *)(BOOL *))GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmIsCompositionEnabled");
            ProcessIdToSessionId(GetCurrentProcessId(), &session);
            hr = is_enabled ? is_enabled(&composition) : E_FAIL;
            printf("session %lu, DwmIsCompositionEnabled %#lx %d\n", session, hr, composition);
            return 0;
        }
        default:  hr = E_INVALIDARG;
        }
        printf("slot 8 variant %s: %#lx %p, zero now %#Ix\n", argv[1], hr, first, zero);
        if (SUCCEEDED(hr) && first && argv[1][1] != 'H' && argv[1][1] != 'h') describe("result", first);
        if (SUCCEEDED(hr) && first && (argv[1][1] == 'H' || argv[1][1] == 'h'))
        {
            /* the object of {9cbd9312} slot 9 is not an IInspectable (its slot 4 takes the visual): QueryInterface only */
            IUnknown *icomp = NULL;
            IUnknown *sprite = NULL;
            IUnknown *unk = NULL;
            unsigned int k;
            for (k = 0; k < sizeof(known) / sizeof(known[0]); k++)
            {
                IUnknown *q = NULL;
                HRESULT qhr = ((IUnknown *)first)->QueryInterface(known[k].iid, (void **)&q);
                printf("result: QI %s %#lx\n", known[k].name, qhr);
                if (q) q->Release();
            }
            {
                static const GUID iid_inspectable = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};
                ((IUnknown *)first)->QueryInterface(iid_inspectable, (void **)&unk);
            }
            printf("result: QI IInspectable %s, same pointer %d\n", unk ? "S_OK" : "refused", unk == (IUnknown *)first);
            if (unk)
            {
                ULONG count = 0, i;
                IID *iids = NULL;
                describe("result as IInspectable", (IInspectable *)unk);
                /* which listed interface is the pointer that slot 8/9 handed out */
                if (SUCCEEDED(((IInspectable *)unk)->GetIids(&count, &iids)))
                {
                    for (i = 0; i < count; i++)
                    {
                        IUnknown *q = NULL;
                        ((IUnknown *)first)->QueryInterface(iids[i], (void **)&q);
                        if (q == (IUnknown *)first) { printf("handed-out pointer is "); print_guid(&iids[i]); printf("\n"); }
                        if (q) q->Release();
                    }
                    CoTaskMemFree(iids);
                }
                unk->Release();
            }
            if (argc > 2 && !strcmp(argv[2], "root") && SUCCEEDED(compositor->QueryInterface(IID_ICompositor_, (void **)&icomp)))
            {
                typedef HRESULT (STDMETHODCALLTYPE *slot4_fn)(void *, IUnknown *);
                typedef HRESULT (STDMETHODCALLTYPE *create_sprite_fn)(void *, IUnknown **);   /* ICompositor slot 22 */
                hr = ((create_sprite_fn)(*(void ***)icomp)[22])(icomp, &sprite);
                printf("CreateSpriteVisual %#lx\n", hr);
                if (sprite)
                {
                    hr = ((slot4_fn)(*(void ***)first)[4])(first, (IUnknown *)sprite);
                    printf("result slot 4(sprite visual) %#lx\n", hr);
                    hr = ((slot4_fn)(*(void ***)first)[4])(first, NULL);
                    printf("result slot 4(NULL) %#lx\n", hr);
                    sprite->Release();
                }
                icomp->Release();
            }
            ((IUnknown *)first)->Release();
        }
        return 0;
    }

    hr = ((slot8_fn)(*(void ***)priv)[8])(priv, hwnd, (void **)&first, NULL);
    printf("slot 8(live window) %#lx %p\n", hr, first);
    if (first) describe("result", first);
    hr = ((slot8_fn)(*(void ***)priv)[8])(priv, hwnd, (void **)&second, NULL);
    printf("slot 8(same window again) %#lx, same object %d\n", hr, first && first == second);
    hr = ((slot8_fn)(*(void ***)priv)[8])(priv, NULL, (void **)&other, NULL);
    printf("slot 8(NULL) %#lx %p\n", hr, other);
    if (other) { other->Release(); other = NULL; }
    hr = ((slot8_fn)(*(void ***)priv)[8])(priv, gone, (void **)&other, NULL);
    printf("slot 8(destroyed window) %#lx %p\n", hr, other);
    if (other) other->Release();
    if (second) second->Release();
    if (first) first->Release();
    DestroyWindow(hwnd);
    return 0;
}
