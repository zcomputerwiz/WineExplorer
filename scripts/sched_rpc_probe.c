/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The Task Scheduler's RPC interface called directly (bound as Wine's dlls/schedsvc/tests/rpcapi.c binds it), for the
 * suite's section c7_sched. Client stubs come from Wine's include/wine/schrpc.idl (widl, at build time).
 *
 * Usage: sched_rpc_probe.exe MODE [PATH]
 *   ver                SchRpcHighestVersion: answers only while a scheduler runs in this session     "ver=HRESULT"
 *   reg PATH           SchRpcRegisterTask, TASK_CREATE                                              "reg=HRESULT"
 *   upd PATH           SchRpcRegisterTask, TASK_UPDATE                                              "upd=HRESULT"
 *   del PATH           SchRpcDelete                                                                  "del=HRESULT"
 *   mkdir PATH         SchRpcCreateFolder                                                            "mkdir=HRESULT"
 * An RPC failure (no scheduler in the session: 0x6d9) prints "MODE=exception:CODE".
 */
#include <windows.h>
#include <rpc.h>
#include <stdio.h>
#include <taskschd.h>
#include "schrpc.h"

void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T n) { return HeapAlloc(GetProcessHeap(), 0, n); }
void __RPC_USER MIDL_user_free(void __RPC_FAR *p) { HeapFree(GetProcessHeap(), 0, p); }

static const WCHAR xml[] =
    L"<?xml version=\"1.0\"?>\n<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
    L"  <RegistrationInfo><Description>probe</Description></RegistrationInfo>\n"
    L"  <Settings><Enabled>false</Enabled><Hidden>false</Hidden></Settings>\n"
    L"  <Actions><Exec><Command>C:\\windows\\system32\\whoami.exe</Command></Exec></Actions>\n</Task>\n";

static const WCHAR *mode;

static LONG WINAPI filter(EXCEPTION_POINTERS *e)
{
    printf("%ls=exception:%#lx\n", mode, e->ExceptionRecord->ExceptionCode);
    fflush(stdout);
    ExitProcess(3);
}

int wmain(int argc, WCHAR **argv)
{
    unsigned char *binding;
    WCHAR *path = NULL;
    TASK_XML_ERROR_INFO *info = NULL;
    DWORD version = 0;
    HRESULT hr;

    if (argc < 2) return 2;
    mode = argv[1];
    if (wcscmp(mode, L"ver") && argc < 3) return 2;
    SetUnhandledExceptionFilter(filter);
    RpcStringBindingComposeA(NULL, (unsigned char *)"ncalrpc", NULL, NULL, NULL, &binding);
    RpcBindingFromStringBindingA(binding, &schrpc_handle);
    RpcStringFreeA(&binding);
    if (!wcscmp(mode, L"ver")) hr = SchRpcHighestVersion(&version);
    else if (!wcscmp(mode, L"reg")) hr = SchRpcRegisterTask(argv[2], xml, TASK_CREATE, NULL, TASK_LOGON_NONE, 0, NULL, &path, &info);
    else if (!wcscmp(mode, L"upd")) hr = SchRpcRegisterTask(argv[2], xml, TASK_UPDATE, NULL, TASK_LOGON_NONE, 0, NULL, &path, &info);
    else if (!wcscmp(mode, L"del")) hr = SchRpcDelete(argv[2], 0);
    else if (!wcscmp(mode, L"mkdir")) hr = SchRpcCreateFolder(argv[2], NULL, 0);
    else return 2;
    printf("%ls=%#lx\n", mode, hr);
    return 0;
}
