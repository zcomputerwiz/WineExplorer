# Work orders: RpcServerInqCallAttributes, descriptors at creation, activation-state registry, protected-process smoke test

Drafted 2026-12-12 by the SPP reviewer for the Orchestrator to issue. Base: Wine `development` and WineExplorer `master`
(57a73510 or later); each item on its own branch off the current head. All items are stock Wine changes: keep them small,
list each in `docs/STOCK_CHANGES.md`, add Wine tests. Read `CLAUDE.md` and `docs/TOOLING.md` first.

Every rule below is stated from Microsoft's public documentation of the functions and from measurement on the Windows
host (`docs/` conventions: measure first, record the machine and build). No item needs, and none may use, any Microsoft
binary's internals. If a measurement disagrees with the public documentation, Windows' measured answer wins and the test
says so.

## WO-A: `RpcServerInqCallAttributesW` and `RpcServerInqCallAttributesA` (now `@ stub`)

State. Both are `@ stub` in `dlls/rpcrt4/rpcrt4.spec`. A program that imports them still loads, but the call fails when
it is made, which stops a server that asks for its client's identity in a call. `I_RpcBindingInqLocalClientPID` exists
(`rpc_binding.c`), `RpcImpersonateClient` and `RpcRevertToSelfEx` exist. `include/rpcdce.h` has no `RPC_CALL_ATTRIBUTES`
types.

What to do.

1. `include/rpcdce.h`: add `RPC_CALL_ATTRIBUTES_V1_A/W`, `V2_A/W`, `V3_A/W` and the `RPC_CALL_ATTRIBUTES` aliases, the
   `RPC_QUERY_*` flags and the `RPC_CALL_STATUS_*`, `RPC_CALL_TYPE_*` constants, exactly as the public headers document them.
2. `dlls/rpcrt4`: implement `RpcServerInqCallAttributesW/A( RPC_BINDING_HANDLE client_binding, void *attributes )`. Check
   `Version` (1, 2 or 3; else `RPC_S_INVALID_ARG`) and the structure's declared fields; a NULL binding means the current
   call (valid only inside a server call: else `RPC_S_NO_CALL_ACTIVE`). Fill, per `Flags`:
   - `AuthenticationLevel`, `AuthenticationService`, `NullSession` from the call's authentication state (for ncalrpc
     without authentication: the values Windows returns; measure);
   - `RPC_QUERY_CLIENT_PRINCIPAL_NAME` and `RPC_QUERY_SERVER_PRINCIPAL_NAME`: copy into the caller's buffer, set the length
     fields, return `ERROR_MORE_DATA` with the needed length when the buffer is too small (documented);
   - V2 fields: `KernelModeCaller`, `ProtocolSequence`, `IsClientLocal`, `ClientPID`, `CallStatus`, `CallType`, `OpNum`,
     `InterfaceUuid`; V3 as documented.
   - `ClientPID` is the point of the item: today the bridge reports client PID 0 because process ids are per wineserver
     (`STOCK_CHANGES`, the session 0 bridge). Report what `I_RpcBindingInqLocalClientPID` reports for the same call, and
     document in the test and in `STOCK_CHANGES` that across the bridge the value is 0 (never a pid that names another
     process).
3. Never leave a field of a version the caller asked for uninitialised. Fields for a query flag the caller did not set
   are left alone, as documented.

Tests (`dlls/rpcrt4/tests/server.c`, a new `test_RpcServerInqCallAttributes`; run on Windows first and compare): each
version's size and the field values for an ncalrpc call with and without `RpcServerRegisterAuthInfo`; each query flag
alone; too-small principal name buffers (`ERROR_MORE_DATA`, lengths); NULL binding outside a call; invalid version; the
ANSI and wide forms agree. Both architectures.

Done when: the two exports are real, the tests pass on both architectures with no `todo_wine` that Windows does not also
need, and a lab program calling `RpcServerInqCallAttributesW(NULL, &attrs)` with `RPC_QUERY_CLIENT_PID` inside a call gets
`RPC_S_OK` and a pid or 0.

## WO-B: what DACL a directory created with a descriptor ends up with

State. B41 (file and directory ACLs on the machine root) is fixed for set-after-creation, and its creation part (a
descriptor passed to `CreateFile` or `CreateDirectory`) was fixed on 2026-12-02. No test, as far as the docs say, checks the
result for a directory created with an explicit descriptor that names a service SID (S-1-5-80-...), a non-inherited
SYSTEM and Administrators grant, a Backup Operators ACE and container-inherit flags. A directory created with a wrong DACL
is never repaired by a program that assumes the DACL it asked for, so a gap here shows up later as `ERROR_ACCESS_DENIED`
(5) for the account the DACL named.

What to do. A probe (`scripts/`, like `b238-pp-probe.c`) and then a Wine test, run on the Windows host and on a Wine
session-0 guest (system tier, as the account a service would run as):

1. Create `C:\ProgramData\<probe>\<sub>` with `CreateDirectoryW` and a `SECURITY_ATTRIBUTES` whose descriptor holds:
   a DACL with full control for SYSTEM (S-1-5-18) and Administrators (S-1-5-32-544); delete, read, write and execute for a
   service SID (derive it with `LsaLookupNames`-free construction from a service name as Windows documents:
   `S-1-5-80-<sha1 of the upper-cased name>`); delete only for Backup Operators (S-1-5-32-551); all ACEs
   `CONTAINER_INHERIT_ACE`. Also the same with `OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE`.
2. Read the result with `GetNamedSecurityInfoW` and `GetFileSecurityW`: owner, group, DACL entries (SID, mask, flags),
   `SE_DACL_PROTECTED`/`AUTO_INHERITED` control bits. Create a child directory and a file inside and read theirs
   (inheritance).
3. As the service-SID account (a service started with that SID, or an impersonating token carrying it), try: create a file
   in the directory, write and delete it, list the directory, delete the directory. Record the access result per row.
4. Repeat with the directory created when the parent already has its own inheritable ACEs (the default for
   `C:\ProgramData`), and with an existing directory (the descriptor is not re-applied; the result must match Windows).
5. Compare row by row. Each difference is a Wine bug: record it (KNOWN_BUGS) and fix it in the server/ntdll path that
   applies the descriptor at creation (`server/file.c`, `dlls/ntdll/unix/file.c`), keeping the application atomic (no window
   in which the directory exists with the default DACL).

Done when: the rows match Windows, or each mismatch has a KNOWN_BUGS row and a fix; the test is in `dlls/kernel32/tests` or
`dlls/advapi32/tests`; and the service-SID account's access results are in the doc.

## WO-C: the activation-state registry chain is readable and a failing "not activated" answer is not fatal for a client

State. A program may read activation state through the registry (the machine hive files and keys under
`SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform` and `SYSTEM\WPA`) and expects the documented
"not activated" answer (`0xC004D301`) rather than an error to stop its start-up.

What to do. On a fresh image (installed disk, session 0 up) and on the Windows host, list which of those keys and values
exist, their types and ACLs (read-only: no key or value is written). Report the differences in a table. For each key a
program needs and Wine lacks, decide with the owner whether an empty key or a documented default belongs in the image
(`wexcomp`/setup) or nowhere. Do not invent values for keys Windows fills from activation data.

Done when: the table is in `docs/` with the image tag, and every missing key is either created (with the Windows ACL) or
listed as intentionally absent.

## WO-D: protected-process smoke test with a real program (lab only)

State. B238 WO-2 and WO-3 are on `development` with simulated protection: only a server built with
`-DWEX_B238_PP_LAB_TEST` grants a protected level; a shipped build answers 577. No record shows a real service process
started that way and checked. See `docs/PROTECTED_PROCESSES_WO2.md`.

What to do. Build a lab server with the flag (lab only, never in an image). From a program, `CreateProcess` a small test
executable with `PS_ATTRIBUTE_PROTECTION_LEVEL` at the level the program that needs it asks for (the owner or the
requester states the level; measure what a Windows PPL or PP process at that level reports), then in the child read the
PEB bit `IsProtectedProcess` (bit 0x02 of the byte after `BeingDebugged`), call `NtQueryInformationProcess(
ProcessProtectionInformation)` and `GetProcessInformation(ProcessProtectionLevelInfo)`, and from the parent check what a
handle to the child grants (`OpenProcess` with `PROCESS_VM_READ`, `PROCESS_QUERY_LIMITED_INFORMATION`, `PROCESS_TERMINATE`).
Run it as the account and in the session a service would use (session 0, system tier), 64- and 32-bit.

Done when: a table of PEB bit, class 61 result, level and the parent's handle rights per case is in
`docs/PROTECTED_PROCESSES_WO2.md`'s results section, shipped builds still answer 577, and nothing of the lab build is in an
image. This proves the signalling only; it is not a claim that the process is kernel-protected.

## Not work orders

- Registry overrides read by a program (a directory name in a value): ordinary registry reads; nothing for Wine.
- A program's own store layout, file names and the code that decides what to do with a "not activated" answer: the
  program's, not Wine's.

## Order and ownership

WO-A and WO-B are independent and can run in parallel; WO-B needs a Windows host probe first. WO-C needs a fresh image
(read-only) and is quick. WO-D needs a lab server build and waits for a free build machine. The Orchestrator issues them;
the reviewer checks the results against the measured Windows rows before anything is merged.
