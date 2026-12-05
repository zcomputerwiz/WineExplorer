/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Black-box probe (Windows 11 and Wine): the Windows App SDK's CoreMessagingXP.dll, loaded into this process, runs a
 * Microsoft.UI.Dispatching DispatcherQueue on this thread. A zero-interval DispatcherQueueTimer is started from another thread,
 * as Microsoft.ui.xaml does in Notepad. Hooks on this thread record every message 0x60 that reaches CoreMessagingXP's windows
 * (sent or posted, nesting depth), the windows' class names and styles, and when the Tick runs.
 * Only the public WinRT interfaces are used (slots as in the Windows App SDK metadata).
 * B230 switches (environment): CMXP_STAGES (a plain window of the probe drained with the probe's own packets at each setup
 * step), CMXP_TEBDIFF (data-only TEB diff across the setup, pointers shown by module), CMXP_CLEAR9E8 (drain with the
 * Win32ClientInfo[61] completion-list slot cleared), CMXP_LAYOUT=1/2/3 (the list buffer around a drain), CMXP_WAITTEST (a
 * message wait instead of the drain), CMXP_IAT32 (32-bit: CoreMessagingXP's GetProcAddress import entry redirected to a
 * logger of user32 #2669/#2670 arguments, results and stack delta), CMXP_STAGE_MIMIC, CMXP_STAGE_HOOKS.
 * Usage: cmxp-timer-probe.exe [path to CoreMessagingXP.dll]
 */
#define COBJMACROS
#include <windows.h>
#include <psapi.h>
#include <stdio.h>

typedef HRESULT (WINAPI *create_string_t)(const WCHAR *, UINT32, void **);
typedef HRESULT (WINAPI *ro_init_t)(int);
typedef HRESULT (WINAPI *get_factory_t)(void *, void **);

typedef HRESULT (WINAPI *qi_t)(void *, const GUID *, void **);
typedef ULONG (WINAPI *ref_t)(void *);
typedef HRESULT (WINAPI *out_t)(void *, void **);
typedef HRESULT (WINAPI *i64_t)(void *, INT64);
typedef HRESULT (WINAPI *bool_t)(void *, BOOLEAN);
typedef HRESULT (WINAPI *void_t)(void *);
typedef HRESULT (WINAPI *add_t)(void *, void *, INT64 *);
typedef HRESULT (WINAPI *enqueue_t)(void *, void *, BOOLEAN *);

#define SLOT(obj, n) ((*(void ***)(obj))[n])

static const GUID IID_IUnknown_ = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IAgileObject_ = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
/* Microsoft.UI.Dispatching.IDispatcherQueueControllerStatics (seen in Notepad's trace as the controller factory's interface) */
static const GUID IID_IDQControllerStatics = {0xf18d6145, 0x722b, 0x593d, {0xbc, 0xf2, 0xa6, 0x1e, 0x71, 0x3f, 0x00, 0x37}};

static DWORD t0, main_tid;
static int depth;
static int ticks;
static void *g_timer;
static HWND cm_windows[8];
static int ncm;

static DWORD ms(void) { return GetTickCount() - t0; }

static int is_cm_window(HWND h)
{
    int i;
    for (i = 0; i < ncm; i++) if (cm_windows[i] == h) return 1;
    return 0;
}

static LRESULT CALLBACK callwnd(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *cwp = (CWPSTRUCT *)l;
    if (code == HC_ACTION && cwp->message == 0x60)
    {
        printf("  [%4lu] %*ssent 0x60 (%#Ix, %#Ix) to %p%s\n", ms(), depth * 2, "", cwp->wParam, cwp->lParam, cwp->hwnd,
               is_cm_window(cwp->hwnd) ? "" : " (other window)");
        depth++;
    }
    return CallNextHookEx(NULL, code, w, l);
}

static LRESULT CALLBACK callwndret(int code, WPARAM w, LPARAM l)
{
    CWPRETSTRUCT *cwp = (CWPRETSTRUCT *)l;
    if (code == HC_ACTION && cwp->message == 0x60 && depth > 0) depth--;
    return CallNextHookEx(NULL, code, w, l);
}

static LRESULT CALLBACK getmsg(int code, WPARAM w, LPARAM l)
{
    MSG *msg = (MSG *)l;
    if (code == HC_ACTION && msg->message == 0x60 && w == PM_REMOVE)
        printf("  [%4lu] %*sposted 0x60 (%#Ix, %#Ix) to %p retrieved\n", ms(), depth * 2, "", msg->wParam, msg->lParam, msg->hwnd);
    return CallNextHookEx(NULL, code, w, l);
}

/* a delegate: IUnknown plus Invoke at slot 3 */
struct delegate { void **vtbl; LONG ref; int kind; };
static HRESULT WINAPI d_qi(struct delegate *d, const GUID *iid, void **out)
{
    /* the parameterized delegate interfaces have generated ids: the first id asked that is not a known COM one is the delegate's */
    static GUID delegate_iid;
    static int have_iid;
    WCHAR s[64];

    StringFromGUID2(iid, s, 64);
    if (IsEqualGUID(iid, &IID_IUnknown_) || IsEqualGUID(iid, &IID_IAgileObject_)
        || (have_iid && IsEqualGUID(iid, &delegate_iid)))
    {
        *out = d;
        d->ref++;
        return S_OK;
    }
    if (!have_iid && iid->Data4[0] != 0xc0)   /* not one of the {0000xxxx-0000-0000-c000-000000000046} COM ids */
    {
        delegate_iid = *iid;
        have_iid = 1;
        printf("  delegate QI %ls: taken as the delegate's id\n", s);
        *out = d;
        d->ref++;
        return S_OK;
    }
    printf("  delegate QI %ls: no\n", s);
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI d_addref(struct delegate *d) { return ++d->ref; }
static ULONG WINAPI d_release(struct delegate *d) { return --d->ref; }
static HRESULT WINAPI d_invoke(struct delegate *d, void *a, void *b)
{
    if (d->kind == 0)
    {
        ticks++;
        printf("  [%4lu] %*sTICK %d on thread %s\n", ms(), depth * 2, "", ticks, GetCurrentThreadId() == main_tid ? "main" : "other");
    }
    else printf("  [%4lu] %*sTryEnqueue work runs on thread %s\n", ms(), depth * 2, "", GetCurrentThreadId() == main_tid ? "main" : "other");
    return S_OK;
}
static void *d_vtbl[] = { d_qi, d_addref, d_release, d_invoke };
static struct delegate tick_handler = { d_vtbl, 1, 0 }, work_handler = { d_vtbl, 1, 1 };

static void *g_queue;

static DWORD WINAPI starter(void *arg)
{
    int i;
    for (i = 0; i < 3; i++)
    {
        HRESULT hr;
        Sleep(400);
        hr = ((void_t)SLOT(g_timer, 11))(g_timer);   /* Start */
        printf("  [%4lu] Start from another thread: %#lx\n", ms(), hr);
    }
    Sleep(300);
    {
        BOOLEAN ok = 0;
        HRESULT hr = ((enqueue_t)SLOT(g_queue, 7))(g_queue, &work_handler, &ok);   /* TryEnqueue */
        printf("  [%4lu] TryEnqueue from another thread: %#lx, %d\n", ms(), hr, ok);
    }
    return 0;
}

static WNDPROC orig_proc;
static int sub_depth;

/* CMXP_PORTS=1: the depth of every I/O completion port in the process (handle scan with NtQueryIoCompletion, which
 * fails for other object types), printed around each 0x60 the window procedure gets */
static void port_depths(const char *when)
{
    static LONG (WINAPI *pQ)(HANDLE, int, void *, ULONG, ULONG *);
    ULONG_PTR hv;
    if (!getenv("CMXP_PORTS")) return;
    if (!pQ) pQ = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryIoCompletion");
    printf("  [%4lu] %*sports %s:", ms(), sub_depth * 2, "", when);
    for (hv = 4; hv < 0x800; hv += 4)
    {
        LONG d = -1;
        ULONG len;
        if (!pQ((HANDLE)hv, 0, &d, sizeof(d), &len)) printf(" %Ix=%ld", hv, d);
    }
    printf("\n");
    {
        /* and every timer: NtQueryTimer(TimerBasicInformation) = remaining time, signaled state */
        static LONG (WINAPI *pT)(HANDLE, int, void *, ULONG, ULONG *);
        struct { LARGE_INTEGER remaining; BOOLEAN state; } ti;
        if (!pT) pT = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryTimer");
        printf("  [%4lu] %*stimers %s:", ms(), sub_depth * 2, "", when);
        for (hv = 4; hv < 0x800; hv += 4)
        {
            ULONG len;
            memset(&ti, 0, sizeof(ti));
            if (!pT((HANDLE)hv, 0, &ti, sizeof(ti), &len)) printf(" %Ix=%s/%I64d", hv, ti.state ? "sig" : "unsig", ti.remaining.QuadPart);
        }
        printf("\n");
    }
}
/* CMXP_SELFDRAIN=1: at the first (5,5), before CoreMessagingXP sees it, the probe itself associates a wait packet on a signaled
 * event with each completion port of the process in turn and calls ordinal 2670 on CoreMessagingXP's window: does a drain on
 * CoreMessagingXP's own port and window send a nested (3,0) to the window procedure? */
static void self_drain(HWND h)
{
    LONG (WINAPI *pQ)(HANDLE, int, void *, ULONG, ULONG *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryIoCompletion");
    LONG (WINAPI *pC)(HANDLE *, ACCESS_MASK, void *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateWaitCompletionPacket");
    LONG (WINAPI *pA)(HANDLE, HANDLE, HANDLE, PVOID, PVOID, LONG, ULONG_PTR, BOOLEAN *) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtAssociateWaitCompletionPacket");
    ULONG (WINAPI *pD)(HWND, void *, void *, void *) = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), (LPCSTR)2670);
    ULONG_PTR hv, b[2][4];
    static ULONG_PTR key[2];

    for (hv = 4; hv < 0x800; hv += 4)
    {
        LONG d0 = -1, d1 = -1, d2 = -1;
        ULONG len, r;
        HANDLE ev, pkt;
        BOOLEAN already = 0;
        if (pQ((HANDLE)hv, 0, &d0, sizeof(d0), &len)) continue;
        ev = CreateEventW(NULL, TRUE, TRUE, NULL);
        pC(&pkt, 1, NULL);
        pA(pkt, (HANDLE)hv, ev, key, NULL, 0, 0, &already);
        pQ((HANDLE)hv, 0, &d1, sizeof(d1), &len);
        printf("  [%4lu] %*sself drain: port %Ix depth %ld -> %ld after associate (already %d)\n", ms(), sub_depth * 2, "", hv, d0, d1, already);
        r = pD(h, NULL, b[0], b[1]);
        pQ((HANDLE)hv, 0, &d2, sizeof(d2), &len);
        printf("  [%4lu] %*sself drain: drain returns %lu, depth %ld\n", ms(), sub_depth * 2, "", r, d2);
        if (d2 == d1) { LARGE_INTEGER z = {{0}}; ULONG_PTR k, a, io[2];
            LONG (WINAPI *pR)(HANDLE, ULONG_PTR *, ULONG_PTR *, void *, LARGE_INTEGER *) =
                (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtRemoveIoCompletion");
            pR((HANDLE)hv, &k, &a, io, &z); }   /* not the window's port: take the probe's packet back */
        CloseHandle(pkt);
        CloseHandle(ev);
    }
}

/* CMXP_SELFDRAIN=2: a plain window of the probe registered on the same thread (second window, same port) and drained with a
 * packet of the probe's: does the thread or CoreMessagingXP's window decide that no (3,0) is sent? */
#ifdef _WIN64
#define TEB_CM_SLOT 0x9e8
#define GDI_LO 0x2f0
#define GDI_HI 0x7d8
#else
#define TEB_CM_SLOT 0x7c0
#define GDI_LO 0x1d4
#define GDI_HI 0x6b4
#endif
static LRESULT CALLBACK plain_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == 0x60) printf("  [%4lu]   plain window gets 0x60 (%#Ix, %#Ix) ism %#lx\n", ms(), w, l, InSendMessageEx(NULL));
    return DefWindowProcW(h, m, w, l);
}
static void self_drain2(HWND cm)
{
    LONG (WINAPI *pQ)(HANDLE, int, void *, ULONG, ULONG *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryIoCompletion");
    LONG (WINAPI *pC)(HANDLE *, ACCESS_MASK, void *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateWaitCompletionPacket");
    LONG (WINAPI *pA)(HANDLE, HANDLE, HANDLE, PVOID, PVOID, LONG, ULONG_PTR, BOOLEAN *) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtAssociateWaitCompletionPacket");
    ULONG_PTR (WINAPI *pI)(HWND, ULONG *, void *, ULONG_PTR) = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), (LPCSTR)2669);
    ULONG (WINAPI *pD)(HWND, void *, void *, void *) = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), (LPCSTR)2670);
    WNDCLASSW wc = {0};
    HWND w2;
    HANDLE port, ev, pkt;
    ULONG existing = 0xcc, len, r;
    LONG d0 = -1, d1 = -1, d2 = -1;
    BOOLEAN already = 0;
    ULONG_PTR b[2][4];
    static ULONG_PTR key[2];
    int pass;

    wc.lpfnWndProc = plain_proc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = L"SelfDrainPlain";
    RegisterClassW(&wc);
    w2 = CreateWindowExW(0, L"SelfDrainPlain", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    port = (HANDLE)pI(w2, &existing, NULL, 0);
    printf("  [%4lu] self drain 2: plain window %p registered: port %p existing %lu error %lu\n", ms(), w2, port, existing, GetLastError());
    if (!port) return;
    for (pass = 0; pass < 2; pass++)   /* drain the plain window, then CoreMessagingXP's */
    {
        HWND target = pass ? cm : w2;
        ev = CreateEventW(NULL, TRUE, TRUE, NULL);
        pC(&pkt, 1, NULL);
        pQ(port, 0, &d0, sizeof(d0), &len);
        pA(pkt, port, ev, key, NULL, 0, 0, &already);
        pQ(port, 0, &d1, sizeof(d1), &len);
        r = pD(target, NULL, b[0], b[1]);
        pQ(port, 0, &d2, sizeof(d2), &len);
        printf("  [%4lu] self drain 2: drain of %s window: depth %ld -> %ld -> %ld, returns %lu\n", ms(), pass ? "CoreMessagingXP's" : "the plain",
               d0, d1, d2, r);
        CloseHandle(pkt);
        CloseHandle(ev);
    }
}

/* CMXP_STAGES=1: a plain window of the probe is registered at program start (the thread's first CoreMessaging window) and
 * drained with a packet of the probe's at each setup stage: from which stage on is no (3,0) sent? */
static void list_windows(void);
static LRESULT CALLBACK stage_cwp(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *c = (CWPSTRUCT *)l;
    if (code >= 0 && c->message == 0x60) printf("  hook: CALLWNDPROC 0x60 hwnd %p (%#Ix, %#Ix)\n", c->hwnd, c->wParam, c->lParam);
    return CallNextHookEx(NULL, code, w, l);
}
static LRESULT CALLBACK stage_gm(int code, WPARAM w, LPARAM l)
{
    MSG *m = (MSG *)l;
    if (code >= 0 && m->message == 0x60) printf("  hook: GETMESSAGE 0x60 hwnd %p (%#Ix, %#Ix)\n", m->hwnd, m->wParam, m->lParam);
    return CallNextHookEx(NULL, code, w, l);
}
static BOOL CALLBACK stage_enum(HWND h, LPARAM l)
{
    WCHAR cls[128];
    GetClassNameW(h, cls, 128);
    printf("  thread window %p class %ls parent %p\n", h, cls, GetAncestor(h, GA_PARENT));
    if (!wcscmp(cls, L"DcppUserAdapterWindowClass")) *(HWND *)l = h;
    return TRUE;
}
static void stage_drain(const char *stage)
{
    static HWND w2;
    static HANDLE port;
    LONG (WINAPI *pQ)(HANDLE, int, void *, ULONG, ULONG *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryIoCompletion");
    LONG (WINAPI *pC)(HANDLE *, ACCESS_MASK, void *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateWaitCompletionPacket");
    LONG (WINAPI *pA)(HANDLE, HANDLE, HANDLE, PVOID, PVOID, LONG, ULONG_PTR, BOOLEAN *) =
        (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtAssociateWaitCompletionPacket");
    ULONG (WINAPI *pD)(HWND, void *, void *, void *);
    HANDLE ev, pkt;
    ULONG len, r;
    LONG d1 = -1, d2 = -1;
    BOOLEAN already = 0;
    ULONG_PTR b[2][4];
    static ULONG_PTR key[2];

    memset(b, 0xcd, sizeof(b));
    if (!getenv("CMXP_STAGES")) return;
    pD = (void *)GetProcAddress(LoadLibraryA("user32.dll"), (LPCSTR)2670);
    if (!w2)
    {
        ULONG_PTR (WINAPI *pI)(HWND, ULONG *, void *, ULONG_PTR) = (void *)GetProcAddress(LoadLibraryA("user32.dll"), (LPCSTR)2669);
        WNDCLASSW wc = {0};
        ULONG existing = 0xcc;
        wc.lpfnWndProc = plain_proc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = L"StagePlain";
        RegisterClassW(&wc);
        w2 = CreateWindowExW(0, L"StagePlain", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
        port = (HANDLE)pI(w2, &existing, NULL, 0);
        printf("stage: plain window %p registered first: port %p existing %lu\n", w2, port, existing);
        if (getenv("CMXP_STAGE_HOOKS"))
        {
            SetWindowsHookExW(WH_CALLWNDPROC, stage_cwp, NULL, GetCurrentThreadId());
            SetWindowsHookExW(WH_GETMESSAGE, stage_gm, NULL, GetCurrentThreadId());
        }
    }
    if (!port) return;
    if (getenv("CMXP_STAGE_HOOKS"))
    {
        HWND cmw = NULL;
        MSG msg;
        HWND h = NULL;
        while ((h = FindWindowExW(HWND_MESSAGE, h, NULL, NULL)))
            if (GetWindowThreadProcessId(h, NULL) == GetCurrentThreadId()) stage_enum(h, (LPARAM)&cmw);
        if (cmw && getenv("CMXP_STAGE_DESTROY") && !strcmp(stage, "after CreateOnCurrentThread"))
        {
            BOOL ok = DestroyWindow(cmw);
            printf("stage: DestroyWindow(CoreMessagingXP's window %p) %d\n", cmw, ok);
        }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { if (msg.message == 0x60) printf("  pending posted 0x60 hwnd %p\n", msg.hwnd); DispatchMessageW(&msg); }
    }
    ev = CreateEventW(NULL, TRUE, TRUE, NULL);
    pC(&pkt, 1, NULL);
    pA(pkt, port, ev, key, NULL, 0, 0, &already);
    pQ(port, 0, &d1, sizeof(d1), &len);
    if (getenv("CMXP_SUBCLASS")) list_windows();
    {
        ULONG_PTR *slot = (ULONG_PTR *)((BYTE *)NtCurrentTeb() + TEB_CM_SLOT), saved = *slot;
        if (saved)
        {
            ULONG_PTR *obj = (ULONG_PTR *)saved;
            HMODULE m = NULL;
            char mn[64] = "?";
            int i;
            printf("stage %s: teb+0x9e8 set; object qwords:", stage);
            for (i = 0; i < 6; i++)
            {
                m = NULL;
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)obj[i], &m);
                if (m) { K32GetModuleBaseNameA(GetCurrentProcess(), m, mn, sizeof(mn)); printf(" [%s]", mn); }
                else printf(" %s", obj[i] ? (obj[i] < 0x10000 ? "small" : "ptr") : "0");
                if (obj[i] && obj[i] < 0x10000) printf("=%Ix", obj[i]);
            }
            printf("\n");
        }
        if (saved && getenv("CMXP_CLEAR9E8"))
        {
            *slot = 0;
            printf("stage %s: drain with teb+0x9e8 cleared ...\n", stage);
            r = pD(w2, NULL, b[0], b[1]);
            pQ(port, 0, &d2, sizeof(d2), &len);
            printf("stage %s: (cleared) depth -> %ld, drain returns %lu\n", stage, d2, r);
            *slot = saved;
            pA(pkt, port, ev, key, NULL, 0, 0, &already);
            pQ(port, 0, &d1, sizeof(d1), &len);
        }
    }
    if (getenv("CMXP_WAITTEST"))   /* the packet is taken by a message wait instead of the drain: depth, buffer, messages */
    {
        ULONG_PTR *obj = *(ULONG_PTR **)((BYTE *)NtCurrentTeb() + TEB_CM_SLOT);
        static __declspec(align(16)) ULONG_PTR rec2[4];
        LONG dw = -1, da = -1;
        DWORD wr;
        MSG msg;
        HANDLE pkt3, ev3 = CreateEventW(NULL, TRUE, TRUE, NULL);
        LONG (WINAPI *pR)(HANDLE, ULONG_PTR *, ULONG_PTR *, void *, LARGE_INTEGER *) =
            (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtRemoveIoCompletion");
        LARGE_INTEGER z = {{0}};
        ULONG_PTR k, a, io[2];
        pR(port, &k, &a, io, &z);   /* the plain packet back */
        memset(rec2, 0, sizeof(rec2)); rec2[1] = getenv("CMXP_WAITFLAGS") ? strtoul(getenv("CMXP_WAITFLAGS"), NULL, 16) : 0x77;
        pC(&pkt3, 1, NULL);
        pA(pkt3, port, ev3, rec2, NULL, 0, 0, &already);
        pQ(port, 0, &dw, sizeof(dw), &len);
        wr = MsgWaitForMultipleObjectsEx(0, NULL, 0, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        pQ(port, 0, &da, sizeof(da), &len);
        printf("stage %s: wait test: depth %ld, MsgWait returns %lu, depth %ld, buf[1] %Ix (record %p), record %Ix %Ix\n", stage, dw, wr, da,
               obj ? obj[1] : 0, rec2, rec2[0], rec2[1]);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            printf("  wait test: message %#x hwnd %p (%#Ix, %#Ix)\n", msg.message, msg.hwnd, msg.wParam, msg.lParam);
            DispatchMessageW(&msg);
        }
        pQ(port, 0, &da, sizeof(da), &len);
        printf("stage %s: wait test after peek: depth %ld, buf[1] %Ix\n", stage, da, obj ? obj[1] : 0);
        if (da > 0) pR(port, &k, &a, io, &z);
        CloseHandle(pkt3); CloseHandle(ev3);
        pA(pkt, port, ev, key, NULL, 0, 0, &already);
    }
    if (getenv("CMXP_LAYOUT"))   /* distinctive packet values; the buffer before and after */
    {
        ULONG_PTR *obj = *(ULONG_PTR **)((BYTE *)NtCurrentTeb() + TEB_CM_SLOT), before[16];
        int i;
        LONG (WINAPI *pR)(HANDLE, ULONG_PTR *, ULONG_PTR *, void *, LARGE_INTEGER *) =
            (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtRemoveIoCompletion");
        LARGE_INTEGER z = {{0}};
        ULONG_PTR k, a, io[2];
        HANDLE pkt2, ev2 = CreateEventW(NULL, TRUE, TRUE, NULL);
        pR(port, &k, &a, io, &z);   /* take the plain packet back */
        pC(&pkt2, 1, NULL);
        static ULONG_PTR rec[8];
        int mode = atoi(getenv("CMXP_LAYOUT"));
        memset(rec, 0, sizeof(rec));
        if (mode == 2) for (i = 0; i < 8; i++) rec[i] = 0x51 + i;
        pA(pkt2, port, ev2, rec, mode == 1 ? (void *)0x2220 : NULL, 0x3330, 0x4440, &already);
        printf("stage %s: layout mode %d, key record at %p\n", stage, mode, rec);
        if (obj)
        {
            memcpy(before, obj, sizeof(before));
            r = pD(w2, NULL, b[0], b[1]);
            printf("stage %s: layout drain returns %lu\n", stage, r);
            for (i = 0; i < 16; i++) printf("  buf[%2d] %16Ix -> %16Ix%s\n", i, before[i], obj[i], before[i] != obj[i] ? "  *" : "");
            printf("  key record after: %Ix %Ix %Ix (previous head %Ix)\n", rec[0], rec[1], rec[2], before[1]);
            if (obj[3]) { ULONG_PTR *p3 = (ULONG_PTR *)obj[3]; printf("  buf[3] points at: %Ix %Ix %Ix %Ix\n", p3[0], p3[1], p3[2], p3[3]); }
        }
        else
        {
            r = pD(w2, NULL, b[0], b[1]);
            printf("stage %s: layout drain (no buffer) returns %lu\n", stage, r);
        }
        CloseHandle(pkt2); CloseHandle(ev2);
        pA(pkt, port, ev, key, NULL, 0, 0, &already);
    }
    printf("stage %s: drain ...\n", stage);
    r = pD(w2, NULL, b[0], b[1]);
    pQ(port, 0, &d2, sizeof(d2), &len);
    printf("stage %s: depth %ld -> %ld, drain returns %lu, out %Ix %Ix %Ix %Ix / %Ix %Ix %Ix %Ix\n", stage, d1, d2, r,
           b[0][0], b[0][1], b[0][2], b[0][3], b[1][0], b[1][1], b[1][2], b[1][3]);
    if (getenv("CMXP_STAGE_HOOKS"))
    {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { printf("  after drain: posted %#x hwnd %p (%#Ix, %#Ix)\n", msg.message, msg.hwnd, msg.wParam, msg.lParam); DispatchMessageW(&msg); }
    }
    CloseHandle(pkt);
    CloseHandle(ev);
}

/* CMXP_TEBDIFF: the main thread's TEB qwords that change across a step (pointers shown by module only) */
static ULONG_PTR teb_snap[0x2000 / sizeof(ULONG_PTR)];
#ifndef _WIN64
static UINT64 teb64_snap[0x1f0 / 8];
static UINT64 *teb64_ci(void) { ULONG t64 = *(ULONG *)((BYTE *)NtCurrentTeb() + 0xf70); return t64 ? (UINT64 *)(t64 + 0x800) : NULL; }
#endif
static void teb_save(void)
{
    memcpy(teb_snap, NtCurrentTeb(), sizeof(teb_snap));
#ifndef _WIN64
    if (teb64_ci()) memcpy(teb64_snap, teb64_ci(), sizeof(teb64_snap));
#endif
}
#ifndef _WIN64
/* CMXP_IAT32: CoreMessagingXP's import entries for user32 #2669 / #2670 (data) point at logging stubs: the 32-bit arguments,
 * the bytes the callee pops (its argument count), the result, and for #2670 the TEB64 slot buffer around the call */
static DWORD real_fn[3], rets[64], esps[64], args1[64];
static LONG dep;
static void __stdcall log_pre(int which, DWORD *a)
{
    args1[dep] = a[1];
    printf("  iat32 #%d(%lx, %lx, %lx, %lx, %lx)", which == 1 ? 2669 : 2670, a[0], a[1], a[2], a[3], a[4]);
    if (which == 2 && teb64_ci() && teb64_ci()[61])
    {
        ULONG *b = (ULONG *)(ULONG_PTR)teb64_ci()[61];
        printf(" buf %lx %lx %lx %lx", b[0], b[1], b[2], b[3]);
    }
    printf("\n");
}
static void __stdcall log_post(int which, DWORD eax, int popped)
{
    printf("  iat32 #%d returns %lx, callee popped %d bytes", which == 1 ? 2669 : 2670, eax, popped);
    if (which == 1 && args1[dep]) printf(", *a1 = %lx", *(ULONG *)args1[dep]);
    if (which == 2 && teb64_ci() && teb64_ci()[61])
    {
        ULONG *b = (ULONG *)(ULONG_PTR)teb64_ci()[61];
        printf(", buf %lx %lx %lx %lx", b[0], b[1], b[2], b[3]);
        if (b[0]) printf(", record at b[0]: %lx %lx %lx", ((ULONG *)b[0])[0], ((ULONG *)b[0])[1], ((ULONG *)b[0])[2]);
        if (b[2] && b[2] > 0x10000) printf(", record at b[2]: %lx %lx %lx", ((ULONG *)b[2])[0], ((ULONG *)b[2])[1], ((ULONG *)b[2])[2]);
    }
    printf("\n");
}
#define IAT_STUB(n) \
__declspec(naked) static void stub##n(void) { __asm { \
    __asm pushad \
    __asm lea eax, [esp + 36] \
    __asm push eax \
    __asm push n \
    __asm call log_pre \
    __asm popad \
    __asm mov eax, dep \
    __asm pop dword ptr rets[eax * 4] \
    __asm mov dword ptr esps[eax * 4], esp \
    __asm inc dep \
    __asm call dword ptr real_fn[n * 4] \
    __asm dec dep \
    __asm mov ecx, dep \
    __asm mov edx, esp \
    __asm sub edx, dword ptr esps[ecx * 4] \
    __asm pushad \
    __asm push edx \
    __asm push eax \
    __asm push n \
    __asm call log_post \
    __asm popad \
    __asm mov ecx, dep \
    __asm push dword ptr rets[ecx * 4] \
    __asm ret } }
IAT_STUB(1)
IAT_STUB(2)
static FARPROC (WINAPI *real_gpa)(HMODULE, LPCSTR);
static FARPROC WINAPI my_gpa(HMODULE m, LPCSTR name)
{
    FARPROC r = real_gpa(m, name);
    if (IS_INTRESOURCE(name) && m == GetModuleHandleA("user32.dll") && r)
    {
        int which = LOWORD(name) == 2669 ? 1 : LOWORD(name) == 2670 ? 2 : 0;
        printf("  iat32: GetProcAddress(user32, #%u)%s\n", LOWORD(name), which ? " -> logging stub" : "");
        if (which) { real_fn[which] = (DWORD)r; return (FARPROC)(which == 1 ? stub1 : stub2); }
    }
    return r;
}
static void iat32_hook(HMODULE mod)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress);
    int found = 0;
    if (!getenv("CMXP_IAT32") || !dir->VirtualAddress) return;
    for (; d->Name; d++)
    {
        IMAGE_THUNK_DATA32 *o = (IMAGE_THUNK_DATA32 *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA32 *f = (IMAGE_THUNK_DATA32 *)(base + d->FirstThunk);
        int is_user32 = !_stricmp((char *)base + d->Name, "user32.dll");
        for (; o->u1.Ordinal; o++, f++)
        {
            int which = 0;
            DWORD old;
            if (!IMAGE_SNAP_BY_ORDINAL32(o->u1.Ordinal))
            {
                IMAGE_IMPORT_BY_NAME *n = (IMAGE_IMPORT_BY_NAME *)(base + o->u1.AddressOfData);
                if (strcmp((char *)n->Name, "GetProcAddress")) continue;
                real_gpa = (void *)f->u1.Function;
                VirtualProtect(&f->u1.Function, 4, PAGE_READWRITE, &old);
                f->u1.Function = (DWORD)my_gpa;
                VirtualProtect(&f->u1.Function, 4, old, &old);
                printf("iat32: GetProcAddress import of %s redirected\n", (char *)base + d->Name);
                continue;
            }
            if (!is_user32) continue;
            if (IMAGE_ORDINAL32(o->u1.Ordinal) == 2669) which = 1;
            if (IMAGE_ORDINAL32(o->u1.Ordinal) == 2670) which = 2;
            if (!which) continue;
            real_fn[which] = f->u1.Function;
            VirtualProtect(&f->u1.Function, 4, PAGE_READWRITE, &old);
            f->u1.Function = (DWORD)(which == 1 ? stub1 : stub2);
            VirtualProtect(&f->u1.Function, 4, old, &old);
            found++;
        }
    }
    printf("iat32: %d user32 ordinal imports redirected\n", found);
}
#else
static void iat32_hook(HMODULE mod) { }
#endif

static void slot64(const char *what)
{
#ifndef _WIN64
    UINT64 *ci = teb64_ci();
    if (getenv("CMXP_TEBDIFF") && ci) printf("  slot64 %s: TEB64 client info +0x1e8 = %I64x, 32-bit TEB +0x7c0 = %lx\n", what, ci[61], *(ULONG *)((BYTE *)NtCurrentTeb() + 0x7c0));
#endif
}
static void teb64_diff(const char *what)
{
#ifndef _WIN64
    UINT64 *ci = teb64_ci();
    int i;
    if (!ci) { printf("  teb64 %s: no 64-bit TEB\n", what); return; }
    for (i = 0; i < 0x1f0 / 8; i++)
        if (ci[i] != teb64_snap[i]) printf("  teb64 %s: Win32ClientInfo+%#x %I64x -> %I64x\n", what, i * 8, teb64_snap[i], ci[i]);
    if (ci[61])
    {
        ULONG *b = (ULONG *)(ULONG_PTR)ci[61];
        printf("  teb64 %s: slot 61 buffer dwords %lx %lx %lx %lx %lx %lx\n", what, b[0], b[1], b[2], b[3], b[4], b[5]);
    }
#endif
}
static void teb_diff(const char *what)
{
    ULONG_PTR *t = (ULONG_PTR *)NtCurrentTeb();
    int i, n = 0;
    if (!getenv("CMXP_TEBDIFF")) return;
    for (i = 0; i < 0x2000 / (int)sizeof(ULONG_PTR); i++)
    {
        HMODULE m1 = NULL, m2 = NULL;
        char a[64] = "", b2[64] = "";
        if (t[i] == teb_snap[i]) continue;
        if (i * sizeof(ULONG_PTR) >= GDI_LO && i * sizeof(ULONG_PTR) < GDI_HI) continue;   /* GDI batch */
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)teb_snap[i], &m1);
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)t[i], &m2);
        if (m1) K32GetModuleBaseNameA(GetCurrentProcess(), m1, a, sizeof(a));
        if (m2) K32GetModuleBaseNameA(GetCurrentProcess(), m2, b2, sizeof(b2));
        printf("  teb %s: +%#x %Ix%s%s -> %Ix%s%s\n", what, i * (int)sizeof(ULONG_PTR), m1 ? 0 : teb_snap[i], m1 ? " in " : "", a, m2 ? 0 : t[i], m2 ? " in " : "", b2);
        if (++n > 60) break;
    }
}

/* CMXP_STAGE_MIMIC: CreateOnCurrentThread's main-thread steps by hand, a drain after each (no CoreMessagingXP object yet) */
static void CALLBACK mimic_cb(HWND h, UINT m, ULONG_PTR d, LRESULT r) { printf("  mimic: send callback %#x result %#Ix\n", m, r); }
static void stage_mimic(void)
{
    ULONG_PTR (WINAPI *pI)(HWND, ULONG *, void *, ULONG_PTR) = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), (LPCSTR)2669);
    const char *v = getenv("CMXP_STAGE_MIMIC");
    WNDCLASSW wc = {0};
    HWND mw;
    ULONG existing = 0xcc;
    ULONG_PTR port;
    MSG msg;
    void *r8 = (BYTE *)GetModuleHandleA("ntdll.dll") + 0x17e738;

    if (!v) return;
    wc.lpfnWndProc = plain_proc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = L"StageMimic";
    RegisterClassW(&wc);
    mw = CreateWindowExW(0, L"StageMimic", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    port = pI(mw, &existing, strchr(v, 'n') ? NULL : r8, strchr(v, '0') ? 0 : 2);
    printf("mimic: second window %p Init2 -> port %Ix existing %lu\n", mw, port, existing);
    stage_drain("mimic after second Init2");
    SetTimer(mw, 1, 0x7fffffff, NULL);
    stage_drain("mimic after SetTimer");
    if (strchr(v, 'w'))
    {
        LONG_PTR o = SetWindowLongPtrW(mw, -2, -2);
        printf("mimic: SetWindowLongPtrW(-2) -> %Id error %lu\n", o, GetLastError());
        stage_drain("mimic after SetWindowLongPtr(-2)");
    }
    SendMessageCallbackW(mw, 0x60, 5, 5, mimic_cb, 0);
    if (!strchr(v, 'p')) while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    stage_drain("mimic after (5,5)");
    if (strchr(v, 'd')) { DestroyWindow(mw); stage_drain("mimic after destroy"); }
}

static LRESULT CALLBACK subclass_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    LRESULT r;
    static int self_drained;
    if (m == 0x60 && w == 5 && !self_drained && getenv("CMXP_SELFDRAIN"))
    {
        self_drained = 1;
        if (atoi(getenv("CMXP_SELFDRAIN")) == 2) self_drain2(h);
        else self_drain(h);
    }
    printf("  [%4lu] %*sWNDPROC %#x (%#Ix, %#Ix) ism %#lx\n", ms(), sub_depth * 2, "", m, w, l, InSendMessageEx(NULL));
    if (m == 0x60 && w == 1 && getenv("CMXP_DELAY"))
    {
        /* hold the wake before CoreMessagingXP sees it, so that the thread that started the timer runs on first */
        Sleep(atoi(getenv("CMXP_DELAY")));
        printf("  [%4lu] %*s(held %s ms)\n", ms(), sub_depth * 2, "", getenv("CMXP_DELAY"));
    }
    if (m == 0x60) port_depths("before");
    sub_depth++;
    r = CallWindowProcW(orig_proc, h, m, w, l);
    sub_depth--;
    if (m == 0x60) port_depths("after");
    printf("  [%4lu] %*s  -> returns %#Ix\n", ms(), sub_depth * 2, "", r);
    return r;
}

static void list_windows(void)
{
    HWND h = NULL;
    while ((h = FindWindowExW(HWND_MESSAGE, h, NULL, NULL)))
    {
        WCHAR cls[128];
        WNDCLASSEXW wc = {sizeof(wc)};
        if (GetWindowThreadProcessId(h, NULL) != main_tid) continue;
        GetClassNameW(h, cls, 128);
        GetClassInfoExW(GetModuleHandleW(NULL), cls, &wc) || GetClassInfoExW((HINSTANCE)GetClassLongPtrW(h, GCLP_HMODULE), cls, &wc);
        printf("  window %p class %ls, style %#lx exstyle %#lx, class style %#lx, cls extra %d, wnd extra %d, wndproc in %s\n",
               h, cls, (DWORD)GetWindowLongPtrW(h, GWL_STYLE), (DWORD)GetWindowLongPtrW(h, GWL_EXSTYLE),
               (DWORD)GetClassLongPtrW(h, GCL_STYLE), (int)GetClassLongPtrW(h, GCL_CBCLSEXTRA), (int)GetClassLongPtrW(h, GCL_CBWNDEXTRA),
               GetWindowLongPtrW(h, GWLP_WNDPROC) ? "a module" : "?");
        if (ncm < 8) cm_windows[ncm++] = h;
        if (!wcscmp(cls, L"DcppUserAdapterWindowClass") && !orig_proc && getenv("CMXP_SUBCLASS"))
            orig_proc = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)subclass_proc);
    }
}

int main(int argc, char **argv)
{
    static const WCHAR default_path[] = L"C:\\Program Files\\WindowsApps\\Microsoft.WindowsAppRuntime.2_2.7.0.0_x64__8wekyb3d8bbwe\\CoreMessagingXP.dll";
    HMODULE combase = LoadLibraryA("combase.dll"), cmxp;
    create_string_t create_string = (void *)GetProcAddress(combase, "WindowsCreateString");
    ro_init_t ro_init = (void *)GetProcAddress(combase, "RoInitialize");
    get_factory_t get_factory;
    WCHAR path[MAX_PATH];
    void *name, *factory = NULL, *statics = NULL, *controller = NULL, *queue = NULL, *timer = NULL;
    INT64 token = 0;
    HRESULT hr;
    MSG msg;
    DWORD end;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, path, MAX_PATH);
    else lstrcpyW(path, default_path);
    main_tid = GetCurrentThreadId();
    slot64("program start");
    stage_drain("start");
    ro_init(0);   /* single-threaded, like a UI thread */
    stage_drain("after RoInitialize");
    if (!(cmxp = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH))) { printf("load %ls failed %lu\n", path, GetLastError()); return 1; }
    stage_drain("after loading CoreMessagingXP");
    iat32_hook(cmxp);
    teb_save();
    stage_mimic();
    teb_diff("across the replay");
    teb_save();
    get_factory = (void *)GetProcAddress(cmxp, "DllGetActivationFactory");
    create_string(L"Microsoft.UI.Dispatching.DispatcherQueueController", 50, &name);
    hr = get_factory(name, &factory);
    printf("factory %#lx\n", hr);
    if (FAILED(hr)) return 1;
    hr = ((qi_t)SLOT(factory, 0))(factory, &IID_IDQControllerStatics, &statics);
    printf("statics %#lx\n", hr);
    if (FAILED(hr)) return 1;
    hr = ((out_t)SLOT(statics, 7))(statics, &controller);   /* CreateOnCurrentThread */
    teb_diff("across statics + CreateOnCurrentThread");
    if (getenv("CMXP_TEBDIFF")) teb64_diff("across statics + CreateOnCurrentThread");
    printf("CreateOnCurrentThread %#lx\n", hr);
    stage_drain("after CreateOnCurrentThread");
    if (FAILED(hr)) return 1;
    hr = ((out_t)SLOT(controller, 6))(controller, &queue);   /* get_DispatcherQueue */
    printf("get_DispatcherQueue %#lx\n", hr);
    if (FAILED(hr)) return 1;
    g_queue = queue;
    hr = ((out_t)SLOT(queue, 6))(queue, &timer);   /* CreateTimer */
    printf("CreateTimer %#lx\n", hr);
    stage_drain("after CreateTimer");
    if (FAILED(hr)) return 1;
    g_timer = timer;
    printf("put_Interval %#lx, ", ((i64_t)SLOT(timer, 7))(timer, getenv("CMXP_INTERVAL") ? _atoi64(getenv("CMXP_INTERVAL")) : 0));
    printf("put_IsRepeating %#lx, ", ((bool_t)SLOT(timer, 10))(timer, getenv("CMXP_REPEAT") != NULL));
    printf("add_Tick %#lx\n", ((add_t)SLOT(timer, 13))(timer, &tick_handler, &token));

    list_windows();
    SetWindowsHookExW(WH_CALLWNDPROC, callwnd, NULL, main_tid);
    SetWindowsHookExW(WH_CALLWNDPROCRET, callwndret, NULL, main_tid);
    SetWindowsHookExW(WH_GETMESSAGE, getmsg, NULL, main_tid);

    t0 = GetTickCount();
    if (getenv("CMXP_START_MAIN"))
    {
        port_depths("before Start");
        printf("  [%4lu] Start on the main thread: %#lx\n", ms(), ((void_t)SLOT(timer, 11))(timer));
        port_depths("after Start");
        slot64("after Start");
        stage_drain("after Start");
    }
    else
        CloseHandle(CreateThread(NULL, 0, starter, NULL, 0, NULL));
    if ((argc > 2 && !strcmp(argv[2], "busy")) || getenv("CMXP_BUSY"))
    {
        printf("  main thread busy (no messages) for 700 ms\n");
        Sleep(700);
        printf("  [%4lu] main thread pumps\n", ms());
    }
    end = t0 + 2500;
    SetTimer(NULL, 0, 2500, NULL);
    while (GetMessageW(&msg, NULL, 0, 0))
    {
        if (msg.message == WM_TIMER && !msg.hwnd) break;
        DispatchMessageW(&msg);
        if (GetTickCount() > end) break;
    }
    printf("end: %d ticks\n", ticks);
    if (getenv("CMXP_HANDLES"))
    {
        /* the type of every handle of this process (what CoreMessagingXP's wait packets point at) */
        typedef LONG (WINAPI *query_object_t)(HANDLE, int, void *, ULONG, ULONG *);
        query_object_t query = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
        ULONG_PTR h;

        for (h = 4; h < 0x800; h += 4)
        {
            struct { USHORT len, max; WCHAR *buf; WCHAR text[128]; } type;
            if (query((HANDLE)h, 2, &type, sizeof(type), NULL)) continue;
            printf("handle %#Ix: %.*ls\n", h, type.len / 2, type.buf);
        }
    }
    return 0;
}
