/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * X1 (docs/SESSION0_CROSS_SERVER.md, "X1 design"): Global\ events, mutexes and semaphores across servers, for the
 * suite section s0_xsync. Each mode prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL"; exit status
 * 0 only if all passed. NAME is relative to Global\.
 *   event NAME manual|auto 0|1 SDDL|- SECONDS     create the event, print created=, hold SECONDS
 *   mutex NAME owned|free SDDL|- SECONDS          create the mutex (owned: by this thread for the whole hold)
 *   sem NAME INITIAL MAX SDDL|- SECONDS           create the semaphore, hold SECONDS
 *   set|reset|pulse NAME                          open the event (EVENT_MODIFY_STATE) and do it
 *   wait NAME MS EXPECT                           open (SYNCHRONIZE), wait MS ms (-1: INFINITE): EXPECT is the result
 *                                                 (0, 128 abandoned, 258 timeout)
 *   waitall NAME1 NAME2 MS EXPECT                 a wait-all on two objects
 *   waitany NAME1 NAME2 MS EXPECT                 a wait-any on two objects (EXPECT: the index or 258)
 *   sem-release NAME COUNT PREV|-ERROR            open (SEMAPHORE_MODIFY_STATE) and release COUNT: the previous count,
 *                                                 or -ERROR when it must fail with that error
 *   query-event NAME MANUAL STATE                 NtQueryEvent: the type (1 manual) and state
 *   query-sem NAME COUNT MAX                      NtQuerySemaphore
 *   recursion NAME                                take the mutex twice, release twice, a third release gives 288;
 *                                                 OwnedByCaller while held
 *   hold-mutex NAME MS                            take the mutex, hold MS ms, release it
 *   abandon NAME                                  a thread takes the mutex and ends without releasing it
 *   apc NAME                                      an alertable wait on the unsignaled event ends with an APC (192), the
 *                                                 APC ran once
 *   modify-denied NAME                            opened with SYNCHRONIZE only: SetEvent gives 5
 *   open-denied NAME                              the open is refused (5)
 *   exists NAME                                   CreateEvent of an existing event: a handle and 183
 *   mismatch NAME                                 CreateMutex and OpenSemaphore of an event's name give 6
 *   name NAME                                     NtQueryObject(ObjectNameInformation) is \BaseNamedObjects\NAME
 *   local-absent NAME                             Local\NAME (another session's) is not visible (2)
 *   local-event NAME SECONDS                      create Local\NAME and hold it
 *   mixed NAME lg|gl local|remote MS [DELAY]      a wait-any on {local, Global\NAME} in that order; the winner's index
 *                                                 is expected (local: set by this program after DELAY ms, 1500)
 *   mixed-all NAME                                a mixed wait-all is refused (50, B204)
 *   orphan, caps, selfset, kill-waiter, vquery, apc-race: see their comments
 */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EVENT_QUERY_STATE
#define EVENT_QUERY_STATE 0x0001
#endif
#ifndef SEMAPHORE_QUERY_STATE
#define SEMAPHORE_QUERY_STATE 0x0001
#endif

typedef NTSTATUS (WINAPI *query_fn)( HANDLE, int, void *, ULONG, ULONG * );

static int failures;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok" : "FAIL", what);
    fflush(stdout);
    if (!ok) failures++;
}

static void global_name(char *buf, size_t size, const char *name)
{
    snprintf(buf, size, "Global\\%s", name);
}

static SECURITY_ATTRIBUTES *make_sa(SECURITY_ATTRIBUTES *sa, const char *sddl)
{
    sa->nLength = sizeof(*sa);
    sa->bInheritHandle = FALSE;
    sa->lpSecurityDescriptor = NULL;
    if (!sddl || !strcmp(sddl, "-")) return NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sa->lpSecurityDescriptor, NULL))
    {
        printf("FAIL sddl %s (%lu)\n", sddl, GetLastError());
        failures++;
        return NULL;
    }
    return sa;
}

static DWORD wait_ms(const char *ms)
{
    long v = atol(ms);
    return v < 0 ? INFINITE : (DWORD)v;
}

static HANDLE open_event(const char *name, DWORD access)
{
    char full[128];
    global_name(full, sizeof(full), name);
    return OpenEventA(access, FALSE, full);
}

/* an event, mutex or semaphore of that name, whichever it is */
static HANDLE open_any(const char *name, DWORD access)
{
    char full[128];
    HANDLE h;

    global_name(full, sizeof(full), name);
    if ((h = OpenEventA(access, FALSE, full))) return h;
    if ((h = OpenMutexA(access, FALSE, full))) return h;
    return OpenSemaphoreA(access, FALSE, full);
}

static int finish(const char *mode)
{
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    fflush(stdout);
    return failures ? 1 : 0;
}

static int apc_count;
static void CALLBACK apc_proc(ULONG_PTR arg) { apc_count++; }
static DWORD WINAPI apc_thread(void *arg)
{
    Sleep(500);
    QueueUserAPC(apc_proc, (HANDLE)arg, 0);
    return 0;
}

static DWORD WINAPI abandon_thread(void *arg)
{
    return WaitForSingleObject((HANDLE)arg, 5000);  /* ends owning it */
}

static volatile int apc_delay = 1000;
static DWORD WINAPI apc_thread_ms(void *arg)
{
    Sleep(apc_delay);
    QueueUserAPC(apc_proc, (HANDLE)arg, 0);
    return 0;
}

static volatile int set_delay = 1500;
static DWORD WINAPI set_later_thread(void *arg)
{
    Sleep(set_delay);
    SetEvent((HANDLE)arg);
    return 0;
}

static DWORD WINAPI timed_thread(void *arg)
{
    return WaitForSingleObject((HANDLE)arg, 20000);
}

int main(int argc, char **argv)
{
    char full[128], msg[256];
    SECURITY_ATTRIBUTES sa;
    HANDLE h, h2;
    DWORD r;

    if (argc < 3)
    {
        printf("usage: see the source\n");
        return 2;
    }
    global_name(full, sizeof(full), argv[2]);

    if (!strcmp(argv[1], "event") && argc >= 7)
    {
        h = CreateEventA(make_sa(&sa, argv[5]), !strcmp(argv[3], "manual"), atoi(argv[4]), full);
        printf("created=%d\n", h && GetLastError() != ERROR_ALREADY_EXISTS);
        snprintf(msg, sizeof(msg), "CreateEvent %s (%lu)", full, h ? 0 : GetLastError());
        check(h != NULL, msg);
        printf("%s=%s\n", argv[1], failures ? "FAIL" : "PASS");
        fflush(stdout);
        if (h) Sleep(atoi(argv[6]) * 1000);
        return failures ? 1 : 0;
    }
    if (!strcmp(argv[1], "mutex") && argc >= 6)
    {
        h = CreateMutexA(make_sa(&sa, argv[4]), !strcmp(argv[3], "owned"), full);
        snprintf(msg, sizeof(msg), "CreateMutex %s (%lu)", full, h ? 0 : GetLastError());
        check(h != NULL, msg);
        printf("%s=%s\n", argv[1], failures ? "FAIL" : "PASS");
        fflush(stdout);
        if (h) Sleep(atoi(argv[5]) * 1000);
        if (h && !strcmp(argv[3], "owned")) ReleaseMutex(h);
        return failures ? 1 : 0;
    }
    if (!strcmp(argv[1], "sem") && argc >= 7)
    {
        h = CreateSemaphoreA(make_sa(&sa, argv[5]), atoi(argv[3]), atoi(argv[4]), full);
        snprintf(msg, sizeof(msg), "CreateSemaphore %s (%lu)", full, h ? 0 : GetLastError());
        check(h != NULL, msg);
        printf("%s=%s\n", argv[1], failures ? "FAIL" : "PASS");
        fflush(stdout);
        if (h) Sleep(atoi(argv[6]) * 1000);
        return failures ? 1 : 0;
    }
    if (!strcmp(argv[1], "set") || !strcmp(argv[1], "reset") || !strcmp(argv[1], "pulse"))
    {
        BOOL ok;
        h = open_event(argv[2], EVENT_MODIFY_STATE);
        snprintf(msg, sizeof(msg), "OpenEvent %s (%lu)", full, h ? 0 : GetLastError());
        check(h != NULL, msg);
        if (h)
        {
            ok = !strcmp(argv[1], "set") ? SetEvent(h) : !strcmp(argv[1], "reset") ? ResetEvent(h) : PulseEvent(h);
            snprintf(msg, sizeof(msg), "%s (%lu)", argv[1], ok ? 0 : GetLastError());
            check(ok, msg);
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "wait") && argc >= 5)
    {
        DWORD t0;
        h = open_any(argv[2], SYNCHRONIZE | MUTANT_QUERY_STATE);
        if (!h) h = open_any(argv[2], SYNCHRONIZE);
        snprintf(msg, sizeof(msg), "open %s (%lu)", full, h ? 0 : GetLastError());
        check(h != NULL, msg);
        if (h)
        {
            printf("pid=%lu\nwaiting\n", GetCurrentProcessId());
            fflush(stdout);
            t0 = GetTickCount();
            r = WaitForSingleObject(h, wait_ms(argv[3]));
            snprintf(msg, sizeof(msg), "wait gave %lu (expected %s) after %lu ms, error %lu", r, argv[4],
                     GetTickCount() - t0, r == WAIT_FAILED ? GetLastError() : 0);
            check(r == (DWORD)atol(argv[4]), msg);
        }
        return finish(argv[1]);
    }
    if ((!strcmp(argv[1], "waitall") || !strcmp(argv[1], "waitany")) && argc >= 6)
    {
        HANDLE hs[2];
        hs[0] = open_any(argv[2], SYNCHRONIZE);
        hs[1] = open_any(argv[3], SYNCHRONIZE);
        check(hs[0] && hs[1], "open both");
        if (hs[0] && hs[1])
        {
            printf("waiting\n");
            fflush(stdout);
            r = WaitForMultipleObjects(2, hs, !strcmp(argv[1], "waitall"), wait_ms(argv[4]));
            snprintf(msg, sizeof(msg), "%s gave %lu (expected %s), error %lu", argv[1], r, argv[5],
                     r == WAIT_FAILED ? GetLastError() : 0);
            check(r == (DWORD)atol(argv[5]), msg);
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "sem-release") && argc >= 5)
    {
        LONG prev = -1;
        BOOL ok;
        h = open_any(argv[2], SEMAPHORE_MODIFY_STATE);
        check(h != NULL, "OpenSemaphore");
        if (h)
        {
            ok = ReleaseSemaphore(h, atoi(argv[3]), &prev);
            if (argv[4][0] == '-')
                snprintf(msg, sizeof(msg), "release fails with %s: %d (%lu)", argv[4] + 1, ok, GetLastError()),
                check(!ok && GetLastError() == (DWORD)atol(argv[4] + 1), msg);
            else
                snprintf(msg, sizeof(msg), "release: %d prev %ld (expected %s)", ok, prev, argv[4]),
                check(ok && prev == atol(argv[4]), msg);
        }
        return finish(argv[1]);
    }
    if ((!strcmp(argv[1], "query-event") || !strcmp(argv[1], "query-sem")) && argc >= 5)
    {
        query_fn fn;
        ULONG info[2] = { 99, 99 }, len = 0;
        NTSTATUS st;
        int is_event = !strcmp(argv[1], "query-event");

        fn = (query_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"), is_event ? "NtQueryEvent" : "NtQuerySemaphore");
        h = is_event ? open_event(argv[2], EVENT_QUERY_STATE) : open_any(argv[2], SEMAPHORE_QUERY_STATE);
        check(h != NULL, "open for query");
        if (h)
        {
            st = fn(h, 0, info, sizeof(info), &len);
            if (is_event) info[0] = info[0] == 0;  /* EVENT_TYPE: NotificationEvent 0 = manual */
            snprintf(msg, sizeof(msg), "query %08lx: %lu %lu (expected %s %s)", st, info[0], info[1], argv[3], argv[4]);
            check(!st && info[0] == (ULONG)atol(argv[3]) && info[1] == (ULONG)atol(argv[4]), msg);
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "recursion"))
    {
        query_fn fn = (query_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryMutant");
        struct { LONG count; BOOLEAN owned, abandoned; } info = { 0 };
        BOOL r1, r2, r3;

        h = open_any(argv[2], SYNCHRONIZE | MUTANT_QUERY_STATE);
        check(h != NULL, "OpenMutex");
        if (h)
        {
            check(WaitForSingleObject(h, 5000) == 0, "first acquisition");
            check(WaitForSingleObject(h, 0) == 0, "second acquisition (recursive)");
            check(!fn(h, 0, &info, sizeof(info), NULL) && info.owned && info.count == -1,
                  "OwnedByCaller while held (CurrentCount -1)");
            r1 = ReleaseMutex(h);
            r2 = ReleaseMutex(h);
            SetLastError(0);
            r3 = ReleaseMutex(h);
            snprintf(msg, sizeof(msg), "releases %d %d %d, error %lu", r1, r2, r3, GetLastError());
            check(r1 && r2 && !r3 && GetLastError() == ERROR_NOT_OWNER, msg);
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "hold-mutex") && argc >= 4)
    {
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenMutex");
        if (h)
        {
            check(WaitForSingleObject(h, 10000) == 0, "acquired");
            printf("holding\n");
            fflush(stdout);
            Sleep(atoi(argv[3]));
            check(ReleaseMutex(h), "released");
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "abandon"))
    {
        HANDLE t;
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenMutex");
        if (h)
        {
            t = CreateThread(NULL, 0, abandon_thread, h, 0, NULL);
            WaitForSingleObject(t, 10000);
            GetExitCodeThread(t, &r);
            check(r == 0, "the thread took the mutex and ended");
            Sleep(2000);  /* the waiter in session 0 reports the abandonment */
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "apc"))
    {
        HANDLE self;
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenEvent");
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        if (h)
        {
            CloseHandle(CreateThread(NULL, 0, apc_thread, self, 0, NULL));
            r = WaitForSingleObjectEx(h, 10000, TRUE);
            snprintf(msg, sizeof(msg), "alertable wait gave %lu (expected 192), APCs %d", r, apc_count);
            check(r == WAIT_IO_COMPLETION && apc_count == 1, msg);
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "modify-denied"))
    {
        h = open_event(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenEvent(SYNCHRONIZE)");
        if (h)
        {
            SetLastError(0);
            snprintf(msg, sizeof(msg), "SetEvent refused (%lu)", GetLastError());
            check(!SetEvent(h) && GetLastError() == ERROR_ACCESS_DENIED, "SetEvent with SYNCHRONIZE only gives 5");
        }
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "open-denied"))
    {
        h = open_event(argv[2], SYNCHRONIZE);
        snprintf(msg, sizeof(msg), "the open is refused with 5 (%lu)", h ? 0 : GetLastError());
        check(!h && GetLastError() == ERROR_ACCESS_DENIED, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "exists"))
    {
        SetLastError(0);
        h = CreateEventA(NULL, TRUE, FALSE, full);
        snprintf(msg, sizeof(msg), "CreateEvent of an existing name: handle %d, error %lu", h != NULL, GetLastError());
        check(h && GetLastError() == ERROR_ALREADY_EXISTS, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "mismatch"))
    {
        SetLastError(0);
        h = CreateMutexA(NULL, FALSE, full);
        snprintf(msg, sizeof(msg), "CreateMutex of an event's name gives 6 (%lu)", h ? 0 : GetLastError());
        check(!h && GetLastError() == ERROR_INVALID_HANDLE, msg);
        SetLastError(0);
        h2 = OpenSemaphoreA(SYNCHRONIZE, FALSE, full);
        snprintf(msg, sizeof(msg), "OpenSemaphore of an event's name gives 6 (%lu)", h2 ? 0 : GetLastError());
        check(!h2 && GetLastError() == ERROR_INVALID_HANDLE, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "name"))
    {
        BYTE buf[1024];
        UNICODE_STRING *us = (UNICODE_STRING *)buf;
        WCHAR expect[128];
        ULONG len;
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "open");
        swprintf(expect, 128, L"\\BaseNamedObjects\\%hs", argv[2]);
        if (h && !NtQueryObject(h, 1 /* ObjectNameInformation */, buf, sizeof(buf), &len))
            check(us->Length == wcslen(expect) * sizeof(WCHAR) && !memcmp(us->Buffer, expect, us->Length),
                  "the name is \\BaseNamedObjects\\NAME");
        else check(0, "NtQueryObject");
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "local-event") && argc >= 4)
    {
        char local[128];
        snprintf(local, sizeof(local), "Local\\%s", argv[2]);
        h = CreateEventA(NULL, TRUE, FALSE, local);
        check(h != NULL, "CreateEvent Local");
        printf("%s=%s\n", argv[1], failures ? "FAIL" : "PASS");
        fflush(stdout);
        if (h) Sleep(atoi(argv[3]) * 1000);
        return failures ? 1 : 0;
    }
    if (!strcmp(argv[1], "local-absent"))
    {
        char local[128];
        snprintf(local, sizeof(local), "Local\\%s", argv[2]);
        h = OpenEventA(SYNCHRONIZE, FALSE, local);
        snprintf(msg, sizeof(msg), "another session's Local\\ event is not visible (%lu)", h ? 0 : GetLastError());
        check(!h && GetLastError() == ERROR_FILE_NOT_FOUND, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "orphan") && argc >= 5)
    {
        /* session 0 restarts during SECONDS: the INFINITE waiter stays blocked without CPU, a finite wait on the dead
         * handle times out, SetEvent on it gives 6, and NEWNAME (the new session 0's) opens */
        FILETIME c, e, k0, u0, k1, u1;
        ULONGLONG cpu;
        HANDLE t;

        h = open_event(argv[2], SYNCHRONIZE | EVENT_MODIFY_STATE);
        check(h != NULL, "OpenEvent");
        if (!h) return finish(argv[1]);
        t = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)WaitForSingleObject, h, 0, NULL);
        Sleep(1000);
        GetThreadTimes(t, &c, &e, &k0, &u0);
        printf("waiting\n");
        fflush(stdout);
        Sleep(atoi(argv[3]) * 1000);
        check(WaitForSingleObject(t, 0) == WAIT_TIMEOUT, "the INFINITE waiter still waits after the restart");
        GetThreadTimes(t, &c, &e, &k1, &u1);
        cpu = (((ULONGLONG)k1.dwHighDateTime << 32 | k1.dwLowDateTime) - ((ULONGLONG)k0.dwHighDateTime << 32 | k0.dwLowDateTime)) +
              (((ULONGLONG)u1.dwHighDateTime << 32 | u1.dwLowDateTime) - ((ULONGLONG)u0.dwHighDateTime << 32 | u0.dwLowDateTime));
        snprintf(msg, sizeof(msg), "its CPU time grew by %llu ms (under 50)", cpu / 10000);
        check(cpu < 50 * 10000, msg);
        r = WaitForSingleObject(h, 500);
        snprintf(msg, sizeof(msg), "a finite wait on the dead handle gives %lu (258)", r);
        check(r == WAIT_TIMEOUT, msg);
        SetLastError(0);
        snprintf(msg, sizeof(msg), "SetEvent on the dead handle gives 6");
        check(!SetEvent(h) && GetLastError() == ERROR_INVALID_HANDLE, msg);
        h2 = open_event(argv[4], SYNCHRONIZE);
        snprintf(msg, sizeof(msg), "the new session 0's %s opens (%lu)", argv[4], h2 ? 0 : GetLastError());
        check(h2 != NULL, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "caps") && argc >= 4)
    {
        /* C2: the per-peer maximum of pending waits (NAME, manual and unsignaled): the next wait fails with 1450, other
         * X calls still work (an event set, a creation answered), a timed one among them still times out, and the
         * set releases them all */
        int n = atoi(argv[3]), i, released = 0;
        HANDLE *threads = calloc(n, sizeof(HANDLE)), other;
        DWORD code;

        h = open_event(argv[2], SYNCHRONIZE | EVENT_MODIFY_STATE);
        check(h != NULL, "OpenEvent");
        if (!h || !threads) return finish(argv[1]);
        threads[0] = CreateThread(NULL, 64 * 1024, timed_thread, h, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        for (i = 1; i < n; i++)
            threads[i] = CreateThread(NULL, 64 * 1024, (LPTHREAD_START_ROUTINE)WaitForSingleObject, h,
                                      STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        Sleep(n / 20 * 100 + 3000);
        r = WaitForSingleObject(h, 2000);
        snprintf(msg, sizeof(msg), "the wait over the cap gives %lu, error %lu (WAIT_FAILED, 1450)", r, GetLastError());
        check(r == WAIT_FAILED && GetLastError() == ERROR_NO_SYSTEM_RESOURCES, msg);
        snprintf(full, sizeof(full), "Global\\%s-other", argv[2]);
        other = CreateEventA(NULL, TRUE, FALSE, full);
        snprintf(msg, sizeof(msg), "a creation at the cap is answered (%lu)", other ? 0 : GetLastError());
        check(other != NULL, msg);
        check(other && SetEvent(other), "a SetEvent at the cap works");
        WaitForSingleObject(threads[0], 30000);
        GetExitCodeThread(threads[0], &code);
        snprintf(msg, sizeof(msg), "the timed wait among them returned %lu (258)", code);
        check(code == WAIT_TIMEOUT, msg);
        check(SetEvent(h), "SetEvent releases the waiters");
        for (i = 1; i < n; i++)
        {
            if (WaitForSingleObject(threads[i], 20000) == 0 && GetExitCodeThread(threads[i], &code) && code == 0)
                released++;
        }
        snprintf(msg, sizeof(msg), "%d of %d waiters released", released, n - 1);
        check(released == n - 1, msg);
        return finish(argv[1]);
    }
    /* ---- step 5: waits mixing a local event (this program's own) and a Global\ object ---- */
    if (!strcmp(argv[1], "mixed") && argc >= 6)
    {
        /* mixed NAME lg|gl local|remote MS: a wait-any on {local, Global\NAME} in that order; "local": this program
         * sets its local event after 1.5 s; "remote": session 0 sets NAME meanwhile. The index of that one is expected */
        HANDLE hs[2], l, t;
        int local_first = !strcmp(argv[3], "lg"), expect;

        l = CreateEventA(NULL, FALSE, FALSE, NULL);
        h = open_any(argv[2], SYNCHRONIZE);
        check(l && h, "the local event and the global object");
        if (!l || !h) return finish(argv[1]);
        hs[0] = local_first ? l : h;
        hs[1] = local_first ? h : l;
        expect = !strcmp(argv[4], "local") ? !local_first : local_first;
        if (!strcmp(argv[4], "local"))
        {
            if (argc >= 7) set_delay = atoi(argv[6]);  /* the lab rows: after session 0 decided a remote grant */
            t = CreateThread(NULL, 0, set_later_thread, l, 0, NULL);
            CloseHandle(t);
        }
        printf("waiting\n");
        fflush(stdout);
        r = WaitForMultipleObjects(2, hs, FALSE, wait_ms(argv[5]));
        snprintf(msg, sizeof(msg), "the mixed wait-any returned %lu (%d: the %s one), error %lu", r, expect, argv[4],
                 r == WAIT_FAILED ? GetLastError() : 0);
        check(r == (DWORD)expect, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "mixed-all"))
    {
        HANDLE hs[2];
        hs[0] = CreateEventA(NULL, TRUE, TRUE, NULL);
        hs[1] = open_any(argv[2], SYNCHRONIZE);
        check(hs[0] && hs[1], "the local event and the global object");
        if (!hs[0] || !hs[1]) return finish(argv[1]);
        r = WaitForMultipleObjects(2, hs, TRUE, 1000);
        snprintf(msg, sizeof(msg), "a mixed wait-all returned %lu, error %lu (WAIT_FAILED, 50: B204)", r, GetLastError());
        check(r == WAIT_FAILED && GetLastError() == ERROR_NOT_SUPPORTED, msg);
        return finish(argv[1]);
    }

    /* ---- the lab rows (s0_x1lab; session 0's lab hooks hold replies or count waits) ---- */
    if (!strcmp(argv[1], "selfset"))
    {
        /* R2: this program's own Global\ event (session 0 holds it only through this program's reference): a thread
         * waits, the main thread sets it; the lab drops the reference after the wait's reply */
        HANDLE t;
        h = CreateEventA(NULL, FALSE, FALSE, full);
        check(h != NULL, "CreateEvent");
        if (!h) return finish(argv[1]);
        t = CreateThread(NULL, 0, timed_thread, h, 0, NULL);
        Sleep(1500);
        check(SetEvent(h), "SetEvent");
        WaitForSingleObject(t, 25000);
        GetExitCodeThread(t, &r);
        snprintf(msg, sizeof(msg), "the waiter got %lu (0)", r);
        check(r == 0, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "kill-waiter") && argc >= 4)
    {
        /* G1: a thread waits on the semaphore; after MS (the grant decided meanwhile, its reply held by the lab) it is
         * terminated */
        HANDLE t;
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenSemaphore");
        if (!h) return finish(argv[1]);
        t = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)WaitForSingleObject, h, 0, NULL);
        Sleep(500);
        printf("waiting\n");
        fflush(stdout);
        Sleep(atoi(argv[3]));
        check(WaitForSingleObject(t, 0) == WAIT_TIMEOUT, "the waiter has not returned yet (its reply is held)");
        check(TerminateThread(t, 77), "TerminateThread");
        Sleep(6000);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "vquery") && argc >= 4)
    {
        /* system APCs into another process's waiting thread: NtQueryVirtualMemory across processes */
        MEMORY_BASIC_INFORMATION mbi;
        HANDLE p = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION, FALSE, atoi(argv[2]));
        int i, n = atoi(argv[3]), good = 0;
        check(p != NULL, "OpenProcess");
        for (i = 0; p && i < n; i++)
        {
            if (VirtualQueryEx(p, (void *)0x10000, &mbi, sizeof(mbi))) good++;
            Sleep(100);
        }
        snprintf(msg, sizeof(msg), "%d of %d queries answered", good, n);
        check(good == n, msg);
        return finish(argv[1]);
    }
    if (!strcmp(argv[1], "apc-race") && argc >= 4)
    {
        /* a user APC arrives after the grant was decided (the lab holds its reply): the wait returns the grant and the
         * APC stays queued for the next alertable wait */
        HANDLE self;
        h = open_any(argv[2], SYNCHRONIZE);
        check(h != NULL, "OpenEvent");
        if (!h) return finish(argv[1]);
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        apc_delay = atoi(argv[3]);
        CloseHandle(CreateThread(NULL, 0, apc_thread_ms, self, 0, NULL));
        printf("waiting\n");
        fflush(stdout);
        r = WaitForSingleObjectEx(h, 40000, TRUE);
        snprintf(msg, sizeof(msg), "the alertable wait returned %lu (0: the grant), APCs run %d (0)", r, apc_count);
        check(r == 0 && apc_count == 0, msg);
        r = SleepEx(0, TRUE);
        snprintf(msg, sizeof(msg), "the next alertable wait runs the APC: %lu (192), APCs %d (1)", r, apc_count);
        check(r == WAIT_IO_COMPLETION && apc_count == 1, msg);
        return finish(argv[1]);
    }
    printf("unknown mode %s\n", argv[1]);
    return 2;
}
