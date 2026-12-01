# Protected processes (PP and PPL) in session 0 (B238 design note, draft 2)

Status: **draft 2, 2026-11-30, for Codex's review after the Session 0 reviewer's comments on draft 1. Design only,
no code.** Nothing here is implemented; B206's blanket refusal (577) stays until this note is signed off and built.

Draft 2 folds in the reviewer's R1-R5, the orchestrator's positions on draft 1's open questions, and an elevated,
read-only host measurement the owner approved ("Yes, elevated is OK"). The changes from draft 1 are listed at the
end ("Changes from draft 1").

## Scope (the owner's rule, 2026-11-30)

The owner, verbatim: "we can design this - remember that we are doing this best effort, and the processes that use
it will likely be using session 0 ( and we can refuse if it is not ). A compromised Linux system is out of scope."

So:

- **Protection exists only for processes in session 0.** Session 0 has its own wineserver and its own Linux
  accounts; the server enforces the Windows rules and Linux account separation backs them (section 2).
- **Anywhere else, a request for protection is refused**, with the error Windows gives a caller who may not create
  one (measured, section 6). User sessions, a session's system role, plain prefixes, the setup account and
  development mode never run a protected process.
- **Best effort against Windows-level attackers**: other processes, other users, administrators and SYSTEM acting
  through Windows APIs (Win32, native calls, Wine's server requests). **Out of scope**: root, a compromised Linux
  system, a Linux user who can act as one of session 0's Linux accounts, kernel bugs, and hardware.
- The users are session 0 services: third-party antimalware services (`SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT`;
  the host runs one, a third-party service configured with level 3), LSA-like services, and Wine's own system
  services. Running Microsoft's licensing service under Wine stays paused by the owner and is not part of this
  design.

## Evidence

- Microsoft's public documentation (pages listed in the appendix), the public SDK constants already in Wine's headers
  (`include/winbase.h`, `include/winternl.h`, `include/processthreadsapi.h`), Wine's source at batch 1171
  (Wine `claude/batch-1171` 02a65bd0: `server/process.c`, `server/token.c`, `server/handle.c`, `server/mapping.c`,
  `dlls/kernelbase/process.c`, `dlls/ntdll/unix/process.c`).
- **Black-box measurements on the Windows 11 host** (build 26300), own probes, built 64- and 32-bit with MSVC; the two
  builds agree everywhere except the WoW64 flag:
  - unelevated (`ppaccess.c`, `ppchild.c`);
  - **elevated, read-only towards the system** (`ppelev.c`, `ppchild.c` with sub-probes; started with
    `Start-Process -Verb RunAs`, the owner answered UAC): per-right opens of every protected type running on the host,
    with and without SeDebugPrivilege enabled; open, query and close only, nothing terminated, suspended, written or
    changed in a system process;
  - termination behaviour only on **protected children our probe started** (Defender's `MpCmdRun.exe -h`, an
    embedded-signed image that prints its usage and exits; started suspended, inspected, terminated or resumed).
  Sources and raw output stay outside the repository (the session group's notes folder, `b238-probes/`). The
  B206/B207 measurements of the same day are reused.
- No disassembly, symbols, kernel debugging or tracing of Windows internals, no debugger attach, no drivers, no
  system settings changed. The lab VMs were not used.
- **Still unmeasured**: a protected **caller** (dominance between protected processes needs our code running
  protected, which needs a signature we do not have), PP WinTcb and PPL CodeGen targets (none running, and our
  image is refused at those levels), `ChangeServiceConfig2` setting a level, job termination of a protected member.

## 1. Levels and signers

### The protection value

A process's protection is one byte, `PS_PROTECTION` (`NtQueryInformationProcess(ProcessProtectionInformation)`,
class 61): bits 0-2 the type, bit 3 audit, bits 4-7 the signer.

| Type | Value | | Signer | Value |
|---|---|---|---|---|
| None | 0 | | None | 0 |
| ProtectedLight (PPL) | 1 | | Authenticode | 1 |
| Protected (PP) | 2 | | CodeGen | 2 |
| | | | Antimalware | 3 |
| | | | Lsa | 4 |
| | | | Windows | 5 |
| | | | WinTcb | 6 |
| | | | WinSystem | 7 |
| | | | App | 8 |

Running on the host (elevated read): `System`, `Registry`, `Secure System`, `Memory Compression` 0x72 (PP
WinSystem); `smss`, `csrss` (both sessions), `wininit`, `services` 0x61 (PPL WinTcb); Defender's engine, core
service and session helpers 0x31 (PPL Antimalware); `SecurityHealthService` and three service hosts 0x51 (PPL
Windows); the licensing service 0x52 (PP Windows); `lsass` **0x08** (type 0, audit bit only: LSA protection in audit
mode; `GetProcessInformation` still reports `PROTECTION_LEVEL_LSA_LIGHT`, `IsProtectedProcess` is 0).

### The API's levels and the byte they mean

`PROTECTION_LEVEL_*` (`include/winbase.h`, Microsoft's `PROCESS_PROTECTION_LEVEL_INFORMATION` page). The byte column
is measured: our elevated probe created a child at each level that the host allowed and read the byte back.

| Level | Value | PS_PROTECTION | Windows' documentation | Host, elevated, embedded-signed image | Wine (this design) |
|---|---|---|---|---|---|
| `PROTECTION_LEVEL_WINTCB_LIGHT` | 0 | 0x61 PPL WinTcb | internal use | 577 | eligible builtin programs only |
| `PROTECTION_LEVEL_WINDOWS` | 1 | 0x52 PP Windows (measured) | internal use | created | eligible builtin programs only |
| `PROTECTION_LEVEL_WINDOWS_LIGHT` | 2 | 0x51 PPL Windows (measured) | internal use | created | eligible builtin programs only |
| `PROTECTION_LEVEL_ANTIMALWARE_LIGHT` | 3 | 0x31 PPL Antimalware (measured) | internal use (services: antimalware vendors) | created | registered antimalware signer (section 3) |
| `PROTECTION_LEVEL_LSA_LIGHT` | 4 | 0x41 PPL Lsa (measured) | internal use | created | eligible builtin programs only |
| `PROTECTION_LEVEL_WINTCB` | 5 | 0x62 PP WinTcb | not implemented | 577 | refused, 87 |
| `PROTECTION_LEVEL_CODEGEN_LIGHT` | 6 | 0x21 PPL CodeGen | not implemented | 577 | refused, 87 |
| `PROTECTION_LEVEL_AUTHENTICODE` | 7 | 0x12 PP Authenticode (measured) | not implemented | created | refused, 87 |
| `PROTECTION_LEVEL_PPL_APP` | 8 | 0x81 PPL App (measured) | third-party apps | created | refused, 87 (no Store apps in session 0) |
| `PROTECTION_LEVEL_SAME` | 0xffffffff | the caller's | the only documented attribute value | | as Windows |
| `PROTECTION_LEVEL_NONE` | 0xfffffffe | 0 | query result only | | 87 as a request (measured) |

"Refused, 87" applies only to a caller who may create protection at all (below); any other caller gets 577 or 5 as
Windows gives it, so no answer differs from what such a Windows caller sees. The orchestrator's position (draft 1's
question 5): PP Windows for eligible builtins only; levels 5-8 refused.

### Dominance

When process A opens process B (or a thread of B):

- B unprotected: no protection rule; only the descriptor (and SeDebugPrivilege) decide.
- B protected: A **dominates** B when A's type is at least B's (PP ≥ PPL) **and** A's signer is at least B's signer.
  A PPL never dominates a PP. A dominating caller gets what the descriptor grants; any other caller gets at most
  B's **allowed set** (section 2), plus the creator's extra rights if A created B.

**Documented, unmeasured.** This is the rule as the public literature describes it; Microsoft's documentation states
only that protected processes are shielded from less-protected ones. Measuring it needs our code running protected,
which needs a signature we do not have. Wine computes it in one server function (`protection_dominates( caller,
target )`), so a correction is one place.

### Who may create a protected process (measured)

| Caller | Image | Request | Result |
|---|---|---|---|
| unelevated | unsigned (our probe) | flag, or the attribute with levels 0-8 | 577, nothing started |
| unelevated or elevated | catalog-signed Windows image (`PING.EXE`) | attribute, levels 0-8 | 577 at every level |
| unelevated | embedded-signed Microsoft antimalware image (`MpCmdRun.exe`) | attribute, levels 0-8 | **5** at every level |
| **elevated administrator** | the same image | levels 1, 2, 3, 4, 7, 8 | **created**, protected as the table above |
| elevated administrator | the same image | levels 0, 5, 6 | 577 (the image does not reach those levels) |
| any | any | attribute `PROTECTION_LEVEL_SAME`, unprotected caller | an ordinary, unprotected process |
| any | any | attribute without `CREATE_PROTECTED_PROCESS`, or an unknown level | 87 |
| any | missing file / not an image | flag | the image error first (3, 216) |

So on Windows an image that cannot reach the level gives 577; an image that can, requested by an unelevated caller,
gives 5; an elevated administrator gets the protected process. No special parent is needed.

**Wine copies that, in session 0 only.** A caller may create a protected process when it is:

1. an **elevated administrator or SYSTEM** in session 0 (a token with the Administrators group enabled, or SYSTEM;
   high or system integrity), at a level its image reaches (section 3); this covers the SCM, which runs as SYSTEM;
2. a **protected process** asking for `PROTECTION_LEVEL_SAME` (Microsoft's antimalware page describes this for a
   protected service's children; for an unprotected caller `SAME` means no protection, measured), or for an explicit
   level it dominates (dominance unmeasured: until it is measured, an explicit level from a protected caller must
   also be one it dominates by the documented rule).

Anyone else in session 0 gets 5 for an image that reaches the level and 577 for one that does not, as measured. The
image check comes first, as on Windows.

This replaces draft 1's "only the SCM or a protected parent" rule and its SCM creator exception: Windows' own rule,
now measured, already lets the SCM (SYSTEM) create protected services, and the creator's extra rights (section 2)
give it the termination right it needs, without a Wine-specific exception (R1, below).

### `SERVICE_CONFIG_LAUNCH_PROTECTED` (`ChangeServiceConfig2` / `QueryServiceConfig2`, level 12)

Microsoft's documentation: values `SERVICE_LAUNCH_PROTECTED_NONE` 0, `_WINDOWS` 1 and `_WINDOWS_LIGHT` 2 (internal
Windows use), `_ANTIMALWARE_LIGHT` 3 (antimalware vendors); the service must be signed appropriately before a level
is applied; once the service runs protected, unprotected callers cannot `ChangeServiceConfig(2)`, `ControlService
(Ex)`, `DeleteService` or `SetServiceObjectSecurity` on it (administrators cannot stop it; only start-type auto,
query, start, interrogate and descriptor read remain); the service marks itself unprotected on uninstall, because
nobody else can.

Measured on the host (unelevated `QueryServiceConfig2`, 326 services): 13 services carry a level, among them a
third-party antimalware service (3), Defender's services (3), and several Windows services (2, and 1 for the
licensing service). The query works for any caller with `SERVICE_QUERY_CONFIG`.

Wine today: neither sechost/advapi32 nor `programs/services` knows the level (grep at 02a65bd0). Design:

- `ChangeServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)` in session 0's SCM: values 0-3, others 87. Setting 1 or 2
  needs an eligible builtin service program; setting 3 needs the service image to verify against a registered
  antimalware signer (section 3); otherwise **577 (unmeasured on Windows; the orchestrator's position)**. Setting a
  level on a service whose image cannot be checked now (missing file) is refused the same way.
- The protected-service restrictions above are enforced in the SCM against the caller's protection (the SCM asks the
  server for the caller's `PS_PROTECTION` through the pipe client's process, as it already asks for its token).
- In a user session the SCM is the forwarder to session 0 (T5.3), so the rule is session 0's.
- **The SCM stays unprotected** (the orchestrator's position, accepted by the reviewer with two conditions): the
  SCM process is **non-dumpable**, and the SCM is identified by an **SCM-specific mark the server records**: the
  process that registers as the service manager, once per server lifetime, the way B216 records its launcher
  (never `sysrun_process_is_tcb_system`, `server/sysrun.c:187`, which every LocalSystem service in session 0
  passes). The mark is what the SCM's restrictions use to recognise the SCM's own requests (for example the
  per-service bookkeeping of which processes are protected services). **The remaining risk** (written down at the
  reviewer's request): an administrator with SeDebugPrivilege can inject into the unprotected SCM (on Windows the SCM
  is PPL WinTcb and cannot be injected). That gains little: `SUSPEND_RESUME` on a protected process is open to every
  caller anyway (measured), and the SCM's extra right, `PROCESS_TERMINATE` as the creator of the services it
  started, lets such an administrator kill those services, which is a denial of service, not access to their
  memory or handles.

## 2. Access enforcement in session 0's server

### The allowed sets, measured

**SeDebugPrivilege made no difference** for any protected target: with it enabled, an elevated administrator got
exactly the sets below and nothing more; without it, the descriptor narrowed them further (system processes' DACLs
give administrators little). Unprotected controls (session 0 service hosts) gave everything with SeDebugPrivilege.
The sets were the same for a system process of a signer and for our own child of that signer opened by a separate
process, and the same from 64- and 32-bit callers.

| Target (PS_PROTECTION) | Process rights a non-dominating caller may get | Thread rights | Measured on |
|---|---|---|---|
| PPL Antimalware (0x31), PPL Lsa (0x41), PPL WinTcb (0x61) | `SUSPEND_RESUME`, `QUERY_LIMITED`, `SET_LIMITED`, `SYNCHRONIZE` | `SET_LIMITED`, `QUERY_LIMITED`, `THREAD_RESUME`, `SYNCHRONIZE` | Defender (system, both elevations), `smss`, `csrss`, `wininit`, `services` (elevated + SeDebug); own children at levels 3 and 4 (non-creator) |
| PP Windows (0x52), PPL Windows (0x51), PPL App (0x81) | the same plus `PROCESS_TERMINATE` and `PROCESS_SET_QUOTA` | the same plus `THREAD_SUSPEND_RESUME` | `SecurityHealthService` and the licensing service (elevated + SeDebug, opens only); own children at levels 1, 2, 8 |
| PP Authenticode (0x12) | the first row plus `PROCESS_TERMINATE` | the first row plus `THREAD_SUSPEND_RESUME` | own child at level 7 |
| PP WinSystem (0x72) | `QUERY_LIMITED`, `SYNCHRONIZE` | `QUERY_LIMITED`, `SYNCHRONIZE` | `System` (elevated + SeDebug) |
| PP WinTcb (0x62), PPL CodeGen (0x21) | unmeasured; Wine never creates them | | |

Never granted to a non-dominating caller, for any signer (each measured alone): process `CREATE_THREAD`,
`SET_SESSIONID`, `VM_OPERATION`, `VM_READ`, `VM_WRITE`, `DUP_HANDLE`, `CREATE_PROCESS`, `SET_INFORMATION`,
`QUERY_INFORMATION`, `DELETE`, `READ_CONTROL`, `WRITE_DAC`, `WRITE_OWNER`; thread `TERMINATE`, `ALERT`,
`GET_CONTEXT`, `SET_CONTEXT`, `SET_INFORMATION`, `QUERY_INFORMATION`, `SET_THREAD_TOKEN`, `IMPERSONATE`,
`DIRECT_IMPERSONATION` and the four standard rights. This matches Microsoft's documented deny lists, which leave the
signer-dependent rights (`PROCESS_TERMINATE`, `SET_QUOTA`, `THREAD_SUSPEND_RESUME`) unstated.

**The creator's extra rights (measured, every level we could create, 64 and 32 bit):** the process that created the
protected process also gets `PROCESS_TERMINATE` and `THREAD_TERMINATE`, both through the handles `CreateProcess`
returned and through a later `OpenProcess`/`OpenThread`, even for Antimalware and Lsa, where a separate process
(elevated, SeDebugPrivilege enabled) is refused both. A separate process did terminate our Windows-, Authenticode-
and App-level children (allowed set), and was refused for the Antimalware and Lsa children. The creator's
`CreateProcess` handles carry exactly the allowed set plus those rights (process 0x103901 or 0x103801, thread
0x101c03 or 0x101c01 by signer).

**`MAXIMUM_ALLOWED` and generic rights (measured):** the descriptor's maximum is computed first and then judged
whole: with SeDebugPrivilege (everything) or a descriptor granting a denied right, `MAXIMUM_ALLOWED` fails with 5;
where the descriptor itself allows only rights inside the set (Defender's engine without SeDebugPrivilege: 0x101000;
`smss`'s thread: 0x101800), it succeeds with that mask. `GENERIC_READ`, `_WRITE`, `_EXECUTE`, `_ALL` always map to
something outside the set and fail. A request is all or nothing: never narrowed.

**Wine's allowed sets** are the measured rows, by signer. Wine only creates PPL Windows, PP Windows, PPL WinTcb, PPL
Lsa (eligible builtins) and PPL Antimalware (registered signers), so every row it uses is measured.

### Where the check runs

One rule in the server, at every place a handle to a process or thread is granted:

- **`check_object_access()`** (`server/token.c` near line 2129) for a process or thread object whose process is
  protected: compute the descriptor's answer (with `MAXIMUM_ALLOWED` expanded), then, unless the caller dominates,
  refuse the request if it contains a right outside the allowed set plus the creator's rights where the caller is the
  recorded creator. **The SeDebugPrivilege shortcut** a few lines below (`sysrun_active` and an enabled
  SeDebugPrivilege grant everything) **must not bypass this**: it feeds the descriptor's answer, and the protection
  rule judges the result (measured: SeDebugPrivilege changes nothing for a protected target).
- The caller is always `current->process` (the process making the request), never the impersonated token: protection
  is a property of the calling process. An impersonating thread of a protected process keeps its process's
  protection; a thread of an unprotected process impersonating a protected process's token gains nothing.
- **The creator** is recorded in `new_process` as a pinned reference to the creating process object (not a pid, and
  not the `PROC_THREAD_ATTRIBUTE_PARENT_PROCESS` parent, which needs `PROCESS_CREATE_PROCESS` on the named parent and
  so cannot name a protected one; whether Windows gives the rights to the creator or to an attribute-named parent is
  unmeasured, open question 2). It is dropped when either process ends.
- **`alloc_handle_no_access_check()` callers** (handles the server makes without a check): each one that can hand
  out a process or thread handle is audited and either goes through the rule or is a listed exception. Today those
  are the creator's handles (`new_process`: the allowed set plus the creator's rights, as measured), `DuplicateHandle`
  when the access does not grow, the debugger's handles in debug events, and Wine extensions (X3's remote objects, the
  sysrun/launch paths). The suite lists the audit (section 8).

### Handle duplication (measured)

| Operation | Windows (non-dominating caller) |
|---|---|
| duplicate my limited handle, `DUPLICATE_SAME_ACCESS` | works, access unchanged (0x1000) |
| duplicate my limited handle asking for `PROCESS_ALL_ACCESS` or `VM_READ` | 5 (also from the creator's `CreateProcess` handle) |
| `DuplicateHandle` with the protected process as **source** process | 5 (needs `PROCESS_DUP_HANDLE`, never granted) |
| `DuplicateHandle` with the protected process as **target** process | 5 (the same right on the target) |

Wine: `duplicate_handle()` (`server/handle.c` near line 570) already calls `check_object_access()` when the access
grows; with the rule inside that function, growth to a denied right fails for free. Two Wine-only points:

- `DuplicateHandle` checks `current->token` and `dst->token`; the protection rule uses `current->process` **and**
  `dst` (the destination process): copying a full handle to a protected process into a process that does not dominate
  it is refused, even when the caller does (unmeasured on Windows: open question 1).
- A protected process duplicating handles out of itself to others is allowed (it holds its own pseudo-handle).

### Debugging, memory, context and injection

All of these need a right a non-dominating caller never gets, so they fail at the handle on Windows (measured:
`ReadProcessMemory` through limited handles, the creator's included, fails with 5; `ProcessDebugPort` gives
`STATUS_ACCESS_DENIED`). In Wine they go through handles too, but each server request is checked again because Wine
has extra paths:

| Operation | Needs | Wine path to check |
|---|---|---|
| `DebugActiveProcess`, `NtDebugActiveProcess` | `PROCESS_ALL_ACCESS`-class rights | `debug_process`; also refuse `DEBUG_PROCESS` creation of a protected child unless the creator dominates (the debugger would get full handles from debug events) |
| `ReadProcessMemory` / `WriteProcessMemory` / `VirtualQueryEx` / `VirtualAllocEx` / `VirtualProtectEx` | `VM_READ` / `VM_WRITE` / `VM_OPERATION` / `QUERY_INFORMATION` | `read_process_memory`, `write_process_memory`, the APC-based remote virtual calls |
| `CreateRemoteThread(Ex)`, `NtCreateThreadEx` into it, `QueueUserAPC` | `CREATE_THREAD`, `THREAD_SET_CONTEXT` | `new_thread` with a remote process, `queue_apc` |
| `Get/SetThreadContext` | `THREAD_GET_CONTEXT` / `SET_CONTEXT` | `get_thread_context`, `set_thread_context` |
| Hooks, AppInit DLLs, `SetThreadToken` | `THREAD_SET_THREAD_TOKEN` etc. | a protected process has no UI (Microsoft: protected antimalware processes cannot have UI), so win32u refuses to load a global hook DLL into a protected process; AppInit_DLLs is ignored for protected processes |
| `NtSetInformationProcess` (priority, affinity...) | `SET_INFORMATION` or `SET_LIMITED` | `set_process_info`: only the limited classes with a limited handle |
| `TerminateProcess` / `TerminateThread` | `TERMINATE` | `terminate_process`, `terminate_thread`: by the measured sets and the creator rule |
| `SuspendThread`, `NtSuspendProcess` | `THREAD_SUSPEND_RESUME` / `PROCESS_SUSPEND_RESUME` | `suspend_thread`, process suspend: by the sets (process suspend is open to every caller, as on Windows) |
| Job objects: assign, terminate the job | `PROCESS_SET_QUOTA` \| `TERMINATE` | `assign_job` with a handle (refused where the set lacks `SET_QUOTA`); `TerminateJobObject` on a job holding a protected member it could not terminate by handle: **refused (unmeasured; the orchestrator's position)** |
| Console control events | none (conhost injects) | a protected process gets no console from an unprotected one (antimalware services are console-less) |
| Creation with a protected **parent** attribute | `PROCESS_CREATE_PROCESS` on the parent | refused at the handle |
| `NtQuerySystemInformation` process lists, toolhelp | none | protected processes stay visible (measured) |

### Linux backing: two accounts (R5)

The server's rule is only as good as the Linux boundary under it. Today every session 0 program runs as session 0's
one Linux account (`session0_user`, the `wexsys` account of the system tier work orders), as clients of session 0's
server. The same Linux account can bypass any server rule: `ptrace`, `/proc/<pid>/mem`, `/proc/<pid>/fd`, signals,
`prlimit`, and writes to files the process maps.

- **Non-dumpable, always.** A protected process makes itself non-dumpable (`prctl(PR_SET_DUMPABLE, 0)`) in ntdll
  before any image beyond ntdll is mapped, as the system role already does (`server/sysrun.c`). This shuts `ptrace`
  and `/proc/<pid>/mem`, `fd`, `environ` for the same uid. The unprotected SCM is non-dumpable too (section 1).
- **Two separate Linux accounts** (R5, accepted by the orchestrator), so neither unprotected session 0 programs nor
  vendor code can signal Wine's higher-signer processes:
  - **`wexsys-pp`**: eligible builtin protected processes (Windows, WinTcb, Lsa levels) and `wexci` (section 3);
  - **`wexsys-am`**: third-party Antimalware processes and their `PROTECTION_LEVEL_SAME` children.
  Both are started through the native helper session 0 already uses for root-capable actions (owner 2026-11-24: a
  helper trusting only session 0's wineserver), are in session 0's system group so the server's peer check accepts
  them (its server, its group, a pidfd pin), and are not login accounts. Dominance between protected processes is the
  server's rule; Linux only has to keep the others out (signals, `prlimit`, `sched_setaffinity`, `pidfd_send_signal`).
- **Files.** The protected process maps image files; a writer of those files could change code after the check. The
  sealed snapshot (section 3) closes this, so files writable by `session0_user` do not matter.
- **Ordering (R4).** A protected service must never run on the shared `session0_user` account, where any session 0
  program can signal it. So the SCM part (P4) does not ship before the accounts (P5); until P5 lands, creating any
  protected process is behind `WINE_EXPERIMENTAL` (section 7).
- **What stays open, by the owner's scope:** root, anyone who can become one of these accounts on Linux, the native
  helper's own bugs, and a session 0 server bug that lets a program steer it.

### Cross-server: X1 holders, X3/X4 remote processes, the session links

- **Process and thread objects never cross to a user's server for session 0's processes**: M3's first rule ("a
  user's server never opens session 0's processes or another user's"), and the owner refuses the kind in session 0
  itself (X3). That rule now also protects protected processes; this design adds a test, not a mechanism.
- **Session 0 opening a session's process** (X3/X4) is unaffected: no process in a user session is protected.
- **X1's event, mutex and semaphore holders and X5's sections**: protection on Windows covers process and thread
  objects only; a named object a protected process creates in `\BaseNamedObjects` is protected by its descriptor
  alone. Nothing changes. One rule: a section that backs an image mapped into a protected process (the sealed
  snapshot) is never named and never handed to a link.
- **The session links must refuse** any frame that would create or address a protected process outside session 0:
  B216's `WEX_X_LAUNCH` (a session 0 service launching into a user session) refuses `CREATE_PROTECTED_PROCESS` and
  the protection attribute in session 0 before anything is sent (the error a user session would give, section 6);
  the user's server refuses a launch request that carries them, as defence in depth. The X0 consent broker and the
  elevation paths never start protected processes.
- **A session's system role** (`services.exe` in forward mode and friends) is a user session's process: no protection
  there; its requests are forwarded to session 0's SCM, which applies section 1.

## 3. Image and DLL policy

Windows: the image and every DLL it loads must be signed at or above the process's signer level; Microsoft's
antimalware page adds that the service EXE must be page-hash signed with SHA-256, every non-Windows DLL it loads
must be signed with the same (registered) certificate, catalog signing is allowed for third-party binaries, and the
script engines (`scrobj.dll`, `scrrun.dll`, `jscript.dll`, `jscript9.dll`, `vbscript.dll`) are blocked inside
protected antimalware processes. Measured: Windows does not let an arbitrary system program run protected
(the catalog-signed `PING.EXE` is refused at every level, elevated too). Wine has no code-integrity check today.

### The levels an image can earn

| Image | As the **program** (main image) | As a **DLL** | How it is decided |
|---|---|---|---|
| **Eligible builtin program**: a Wine builtin EXE (the "Wine builtin DLL" marker the server reads in `server/mapping.c`), Wine's own file (under Wine's installed library directory, owned by root, not writable by group or others, every parent directory the same), **and listed** in the root-owned eligibility list with its maximum level | up to its listed level (Windows, Windows-light, WinTcb-light, Lsa-light) | | the server, from the header, an `fstat` of the mapping's fd and the list |
| Any other Wine builtin program (`cmd.exe`, `reg.exe`, `taskkill.exe`, `rundll32.exe`, ...) | **nothing** (577): a general tool running protected would dominate the protected services | | the same |
| Any Wine builtin DLL (the same file conditions) | | up to **WinTcb** | the server |
| A Wine placeholder (fake) DLL in the machine root's `system32` | | nothing itself; the loader maps the builtin it names, judged as above | |
| **Native PE whose signing certificate is a registered antimalware signer** (thumbprint, algorithm and optional EKU, the data an ELAM resource carries), signature verifying | up to **Antimalware** | up to **Antimalware** | `wexci` against the root-owned signer list |
| Native PE with any other Authenticode signature `WinVerifyTrust` accepts | **nothing** for the program (Wine creates no Authenticode-level process) | up to **Authenticode**, which no Wine level accepts: so in practice refused | `wexci` |
| Native PE with Microsoft's protected-process or Windows EKUs | treated as other Authenticode (Wine cannot check Microsoft's own roots, which are not in Linux trust stores, and running Microsoft's protected components is not a goal) | | |
| Unsigned, or a signature that does not verify | nothing: 577 | nothing: `STATUS_INVALID_IMAGE_HASH` | |

**The eligibility list and the registered signers** live in root-owned files outside Wine
(`/etc/wineexplorer/protected-programs.conf` for builtin programs, shipped by the WineExplorer package: `wexci.exe`
at Windows-light, Wine's LSA-like service at Lsa-light, others only by a reviewed change;
`/etc/wineexplorer/protected-signers.d/*.conf` for antimalware signers, written by the vendor's Debian package or the
Linux administrator), never in the registry: Windows administrators and SYSTEM can write session 0's HKLM, and on
Windows they cannot register an antimalware signer either (that takes a Microsoft-signed ELAM driver).
`InstallELAMCertificateInfo` in Wine returns `ERROR_NOT_SUPPORTED` (unmeasured on Windows for a non-ELAM file). Lsa,
Windows and WinTcb levels are earned by eligible builtins only (the orchestrator's position on draft 1's question 4).

**The script engines are refused at every protected level** (R3), not only Antimalware, because builtins earn up to
WinTcb by location: `jscript.dll`, `jscript9.dll`, `vbscript.dll`, `scrobj.dll`, `scrrun.dll`, as a short builtin
deny list next to the level check.

**Best effort, said plainly:** no revocation checks (offline machines), the machine's trust roots are whatever
session 0's store holds, page hashes are checked at load (whole-image hash plus the page-hash attribute when
present), not per page fault, and the policy trusts code that verified: a signed DLL with a bug, or a signed DLL that
maps unsigned code itself (Wine's loader runs in the process; a raw `mmap` cannot be stopped from inside), defeats
it, as a vulnerable signed DLL does on Windows.

### Where the check runs

- **Enforcement: the server, at image mapping.** `map_image_view` (`server/mapping.c` near line 1964) refuses
  (`STATUS_INVALID_IMAGE_HASH`) an image view in a protected process whose mapping does not carry a signing level at
  or above the process's signer (and, for the main image, the program level). The level is stored on the mapping
  object when it is created (`create_mapping` with `SEC_IMAGE`), so the same check covers the loader, `LoadLibrary`,
  and a protected process mapping an image section on its own. Mapping into another process is already impossible
  without `VM_OPERATION`.
- **The snapshot.** For a protected caller (and for the main image of a protected creation), `create_mapping` of a
  native image backs the mapping with a **sealed copy** of the file (`memfd_create`, copy, `F_SEAL_WRITE |
  F_SEAL_GROW | F_SEAL_SHRINK`), and the level is computed over the copy's bytes. A later write to the file cannot
  change what was checked. Builtin modules need no copy (root-owned, checked by `fstat`). Cost: one copy per native
  image per protected process load; protected processes are few.
- **Verification of native images: a code-integrity service in session 0, `wexci.exe`**, an eligible Wine builtin
  running **PPL Windows** (R2: not WinTcb), single-purpose, under `wexsys-pp`, registered with the server once, the
  way B216's launcher registers. The server sends it the snapshot's fd and the required level; it runs
  `WinVerifyTrust` over the snapshot and compares the leaf certificate with the registered signers; it answers a
  level. The call is asynchronous like X3's open (`STATUS_PENDING`, a call object, a deadline: 10 s, then 577). The
  server does not parse PKCS#7 itself (no crypto in the server).
- **`wexci`'s risk (R2).** The server trusts `wexci`'s answer, so `wexci`'s parsers (PKCS#7, ASN.1, X.509 in
  wintrust and crypt32, the PE hash) are the attack surface: a native image is attacker-chosen input, and a parser bug
  is code execution inside `wexci`, which could then answer "Antimalware" for anything. Running it as PPL Windows
  (not WinTcb) keeps such a compromise below Wine's WinTcb processes; it still dominates Antimalware and Lsa-light
  processes in Wine's signer order. Mitigations: `wexci` handles one request at a time, has no other job, restarts
  per N requests, and its answers are logged with the image hash; fuzzing its input path is part of P3's tests.
- **Process creation.** `NtCreateUserProcess` with protection in session 0: ntdll asks for the main image's level
  (the same mapping path, so the snapshot covers the exe too) before the server creates the process; the server
  checks the creator's right (section 1) after the image level, as Windows orders them. The new process is created
  protected from its first instruction (`PS_PROTECTION` set in `new_process`), non-dumpable, under `wexsys-pp` or
  `wexsys-am`.
- **Unix libraries** of builtin modules (`.so`) are only ever loaded by ntdll from Wine's own library directory; the
  policy adds a check that the directory is root-owned for protected processes, nothing else.

## 4. Query surfaces

| Surface | Today (02a65bd0) | Design |
|---|---|---|
| `NtQueryInformationProcess(ProcessProtectionInformation)` (61), one byte | not handled (default branch) | the `PS_PROTECTION` byte from the server (`get_process_info` gains it); needs `QUERY_LIMITED` (measured: works through the limited handle); 0 for unprotected processes; length 1 exactly; Wine never sets the audit bit |
| `PROCESS_EXTENDED_BASIC_INFORMATION` flags | B207: `IsProtectedProcess` and `IsSecureProcess` left 0 | `IsProtectedProcess` (bit 0) = type ≠ 0, for PP **and** PPL (measured: 0x1 on every protected process, 0 on audit-only `lsass`; 0x9 with `IsCrossSessionCreate`); `IsSecureProcess` stays 0 (no VBS/IUM in Wine) |
| `GetProcessInformation(ProcessProtectionLevelInfo)` | not handled in kernelbase | maps the byte to `PROTECTION_LEVEL_*` (table in section 1; measured for levels 1-4, 7, 8 and 0x61 → 0, 0x72 → 5), `PROTECTION_LEVEL_NONE` for 0; size must be 4 (other sizes to measure) |
| PEB `IsProtectedProcess`, `IsProtectedProcessLight` bits (`include/winternl.h`) | 0 | set by ntdll at process start from the server's answer |
| `QueryServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)` | not handled | the SCM's stored value (section 1) |
| `ProcessImageFileName`, `ProcessBasicInformation`, times, WoW64, session | work with `QUERY_LIMITED` | unchanged (measured: all work through the limited handle on a protected target) |
| `ProcessDebugPort` and other `QUERY_INFORMATION` classes | | `STATUS_ACCESS_DENIED` at the handle (measured) |

In user sessions every surface answers "unprotected" (0, `PROTECTION_LEVEL_NONE`), which is the truth there.

## 5. How B206's refusal changes

| Request | Today (B206) | After this design |
|---|---|---|
| Any protection request outside session 0 | 577 | 577, or 5 when the image has a certificate directory (section 6) |
| Unelevated caller in session 0 | 577 | 577 / 5, the same split |
| Elevated administrator or SYSTEM in session 0, an image that reaches the level | 577 | **the protected process** (as measured on Windows) |
| The SCM (SYSTEM) starting a service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 and a registered, verifying signer | (no such config) | runs PPL Antimalware under `wexsys-am` |
| The SCM starting an eligible builtin service with level 1 or 2 | (no such config) | runs PP / PPL Windows under `wexsys-pp` |
| A protected process, `PROTECTION_LEVEL_SAME`, image at its level | 577 | runs at the caller's level |
| A protected process, an explicit level it dominates | 577 | runs at that level |
| Any image that does not reach the level (unsigned, an unlisted builtin program, a plain Authenticode signature) | 577 | 577 |
| Entitled caller, levels 5-8 | 577 | 87 |
| `PROTECTION_LEVEL_SAME` from an unprotected caller | ordinary process | unchanged (measured) |
| Attribute without the flag, unknown level, `NONE` | 87 | unchanged (measured) |

What stays refused for good: protection anywhere but session 0; Microsoft's own protected components (no Microsoft
roots); levels 5-8; general builtin tools as protected programs; UI in protected processes.

## 6. Error answers outside session 0

Measured (section 1): a caller who may not create protection gets 577 for an image Windows cannot verify at the level
(unsigned, or a catalog-signed system image) and 5 for an embedded-signed one; image errors (3, 216) come first;
nothing is started and `PROCESS_INFORMATION` is zeroed (B206 measurements). In a user session no caller may create
protection, so Wine answers (the orchestrator's position and the reviewer's rule): **5 when the image has a
certificate directory (`IMAGE_DIRECTORY_ENTRY_SECURITY` present and non-empty), 577 otherwise, with no verification
at all outside session 0**. This is **approximate**: an embedded signature that would not verify, or one that does
not reach the level, gets 5 where Windows might give 577. It only chooses an error code; it grants nothing.

## 7. Implementation outline (for after sign-off)

1. **P1 server core** (stock-shaped, upstreamable without session 0): `PS_PROTECTION` on `struct process`, the
   dominance function, the measured allowed sets and the creator rule in `check_object_access()` (judging the
   SeDebugPrivilege and `MAXIMUM_ALLOWED` result), the duplication destination rule, the query classes and PEB bits,
   `GetProcessInformation`. No process can become protected yet except through a lab hook (`-D` lab flag) for the
   tests.
2. **P2 creation and image policy**: builtin and eligibility classification, the sealed snapshot, `map_image_view`
   enforcement, the creator rules, the session 0 gate, the error answers, non-dumpable. **Creation of a protected
   process stays behind `WINE_EXPERIMENTAL` until P5 lands** (R4).
3. **P3 `wexci`** (PPL Windows) and the root-owned eligibility and signer files; fuzzing of its input path.
4. **P5 the two Linux accounts** (`wexsys-pp`, `wexsys-am`) through the native helper.
5. **P4 SCM**: `SERVICE_CONFIG_LAUNCH_PROTECTED`, the protected-service restrictions, the SCM mark, the SCM
   non-dumpable. **P4 does not ship before P5** (R4); P5 is listed first for that reason.

Each step ships behind its tests; STOCK_CHANGES lists the stock parts (the protocol gains a field in
`get_process_info` and the snapshot request: protocol numbers from session 0).

## 8. Test plan

### Wine conformance tests (stock, run on Windows too)

`dlls/kernel32/tests/process.c` (`test_ProtectedProcess`, extending B206's) and `dlls/ntdll/tests/info.c`:

- Query classes on self and an unprotected child: class 61 gives 0 with length 1, other lengths
  `STATUS_INFO_LENGTH_MISMATCH` (measure first); `GetProcessInformation(ProcessProtectionLevelInfo)` gives
  `PROTECTION_LEVEL_NONE`, size errors as measured; extended basic information `IsProtectedProcess` 0.
- On Windows, where a protected target can be opened (skipped otherwise): the byte, the level and
  `IsProtectedProcess` agree; every process and thread right alone (section 2's rows for that signer),
  `MAXIMUM_ALLOWED` (fails, or succeeds only inside the set), the generic rights, the duplication cases. On Wine the
  same assertions run against the lab-hook protected process (P1), one per signer row Wine uses.
- Creation: unsigned image, every level, with and without the flag, `SAME` and `NONE`, with `CREATE_SUSPENDED`
  (B206's rows, kept); in a non-elevated test run the 577/5 split.
- 64-bit and 32-bit (WoW64) builds; a 32-bit caller on a 64-bit target and the reverse.

### Suite sections (WineExplorer, normal suite, after `s0_base`)

`s0_protect` (a probe `scripts/pp-probe.c`, 64- and 32-bit, both architectures of the protected process; behind
`WINE_EXPERIMENTAL` until P5):

- **Positive**: a lab test service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 signed by a test signer registered in the
  lab's `/etc/wineexplorer/protected-signers.d` starts protected (byte 0x31, level 3, PEB bits) under `wexsys-am`; its
  child with `PROTECTION_LEVEL_SAME` is protected at the same level; an eligible builtin test service at level 2 runs
  PPL Windows under `wexsys-pp`; an elevated administrator in session 0 creates the test image protected; the
  creator holds `PROCESS_TERMINATE` and `THREAD_TERMINATE` and can end its child; queries work through limited
  handles.
- **Negative, access**, from a separate unprotected session 0 process as SYSTEM with SeDebugPrivilege enabled, and as
  an elevated administrator, for each signer row Wine uses: every process right and every thread right alone (one
  row each, granted or refused as section 2), `MAXIMUM_ALLOWED`, each generic right; `ReadProcessMemory`,
  `WriteProcessMemory`, `VirtualAllocEx`, `CreateRemoteThread`, `QueueUserAPC`, `Get/SetThreadContext`,
  `DebugActiveProcess`, `TerminateProcess` (refused for Antimalware and Lsa, allowed for Windows rows), `SuspendThread`
  (by row), `DuplicateHandle` growth, out of and into the protected process, the duplication destination rule,
  `AssignProcessToJobObject`, `TerminateJobObject`, a parent-process attribute naming it; `ControlService` stop,
  `ChangeServiceConfig(2)`, `DeleteService`, `SetServiceObjectSecurity` on the protected service; the creator rule
  does not pass to a second process the creator starts.
- **Negative, image**: unsigned exe (577), signed by an unregistered test certificate at level 3 (577), a registered
  exe loading an unsigned DLL (`STATUS_INVALID_IMAGE_HASH`'s error), loading each of the five script engines at a
  builtin level and at Antimalware (refused), a non-listed builtin program (`cmd.exe`, `taskkill.exe`) at every level
  (577), the exe file rewritten on disk after start (the running process is unchanged; a new start checks the new
  bytes), a builtin module copied to a `session0_user`-writable path (not builtin, 577), an unelevated session 0
  caller (5 / 577).
- **Negative, scope**: a user session's process asking for every level and `SAME` (577 / 5 by the certificate
  directory, nothing started), a session's system role likewise, B216's launch with protection refused in session 0,
  a user's server opening session 0's protected process (refused as every session 0 process: M3), the setup account
  and a plain prefix (B206's answer).
- **Linux backing**: as `session0_user`, `ptrace(PTRACE_ATTACH)` and opening `/proc/<pid>/mem` of a protected process
  and of the SCM fail; `kill -STOP` of a `wexsys-pp` and a `wexsys-am` process fails from `session0_user`, and of a
  `wexsys-pp` process from `wexsys-am`.
- **`wexci`**: malformed signatures (truncated PKCS#7, oversized certificate chains, wrong page hashes) give 577 and
  leave `wexci` running; a killed `wexci` (by root, in the test) makes pending checks time out with 577 and is
  restarted.
- **Restart**: session 0 restarted with a protected service running: the service comes back protected (M6).

Each failure case asserts that nothing changed (the process still runs, its memory marker unchanged).

## 9. Open questions for the owner

1. **Dominance and the duplication destination rule** stay documented but unmeasured (no protected caller of ours
   can be made). Accept them as designed?
2. **The creator's extra rights**: Wine gives them to the creating process. Windows might give them to an
   attribute-named parent instead (`PROC_THREAD_ATTRIBUTE_PARENT_PROCESS`); measurable elevated with our own
   children only, on request.
3. **Administrators in session 0 may create protected processes**, as measured on Windows. With the eligibility
   list and the registered signers that only ever starts programs meant to run protected. Keep Windows' rule, or
   narrow it to the SCM and protected parents (draft 1's rule)?

## Changes from draft 1

- **Measured (elevated, read-only):** allowed sets per signer (Antimalware, Lsa, WinTcb-light: no `TERMINATE`;
  Windows and App: `TERMINATE`, `SET_QUOTA`, thread `SUSPEND_RESUME`; Authenticode: `TERMINATE`, thread
  `SUSPEND_RESUME`; WinSystem: query and wait only); SeDebugPrivilege changes nothing; the creator's
  `PROCESS_TERMINATE` and `THREAD_TERMINATE`; the `MAXIMUM_ALLOWED` rule; elevated administrators may create
  protected processes (levels 1-4, 7, 8 for an embedded-signed Microsoft image; 0, 5, 6 refused with 577); the byte
  for each created level; `lsass` in audit mode. Draft 1's "Lsa/Windows/WinTcb follow the Antimalware row by
  assumption" is replaced by the measured rows (Windows differs).
- **Creation rule** follows the measurement (administrators and SYSTEM in session 0, protected parents); draft 1's
  SCM creator exception is gone, replaced by the measured creator rule keyed to the creating process object (R1's
  concern: no `sysrun_process_is_tcb_system`, only processes the creator created). The SCM keeps an SCM-specific
  mark recorded once at registration (R1) for its own restrictions.
- **R1** SCM mark; **R2** `wexci` at PPL Windows, its parser risk written down; **R3** script engines refused at
  every level; **R4** P4 after P5, creation behind `WINE_EXPERIMENTAL` until P5; **R5** two Linux accounts,
  `wexsys-pp` and `wexsys-am`.
- **New (from the measurement): an eligibility list for builtin programs.** Draft 1 let every Wine builtin earn up to
  WinTcb; with administrators allowed to create protected processes, that would have let `taskkill.exe` or
  `cmd.exe` run as PPL WinTcb and dominate the protected services. Only listed builtin programs may be the main
  image; builtin DLLs keep earning up to WinTcb.
- **Positions taken:** the SCM unprotected and non-dumpable, with the remaining risk written down; registered
  signers in root-owned files; Lsa for builtins only; PP Windows for builtins only and levels 5-8 refused; 577 for
  `ChangeServiceConfig2` and refusal for job termination, both unmeasured; the 577-or-5 split outside session 0 by
  the certificate directory only, approximate; the separate accounts.

## Appendix: measurements and sources

### Host measurements (2026-11-30, Windows 11 build 26300)

- Unelevated `ppaccess` (64 and 32 bit): enumerated every process; protection byte, level and extended flags through
  `QUERY_LIMITED`; per-right opens, `MAXIMUM_ALLOWED`, generic and combined opens, duplication, limited-handle
  queries on the one protected process it could open (`DefenderSessionHelper.exe`, PPL Antimalware, session 1,
  extended flags 0x9) and on unprotected controls of the same user and session (every right granted). 13 of 326
  services report a `SERVICE_CONFIG_LAUNCH_PROTECTED` level.
- Unelevated `ppchild`: the attribute with levels 0-8: `PING.EXE` 577, `MpCmdRun.exe` 5.
- Elevated `ppelev` (64 and 32 bit, with and without SeDebugPrivilege): every protected process listed in section 1
  read; per-right opens on the first of each byte and on `smss`, `csrss`, `wininit`, `services`, `lsass`, Defender's
  engine; unprotected session 0 service hosts as controls. Open, query, close only.
- Elevated `ppchild` (64 and 32 bit) on `MpCmdRun.exe -h`, suspended: levels 1, 2, 3, 4, 7, 8 created (0, 5, 6: 577);
  the creator's handle masks and opens; a separate `ppelev` process's per-right opens without and with
  SeDebugPrivilege, then its `TerminateProcess` (succeeds for levels 1, 2, 7, 8, refused for 3, 4); the creator's
  `TerminateProcess` (succeeds at every level). Every child ended (exit code 9 or 11).
- B206/B207 measurements (same host, same day): unsigned image 577; attribute rules (24 for a bad size, 87 without
  the flag or for unknown levels and `NONE`, `SAME` gives an ordinary process); `PROCESS_INFORMATION` zeroed.

### Microsoft documentation read

Process Security and Access Rights; Thread Security and Access Rights; `UpdateProcThreadAttribute`;
`SERVICE_LAUNCH_PROTECTED_INFO`; Protecting Anti-Malware Services; `PROCESS_PROTECTION_LEVEL_INFORMATION`
(learn.microsoft.com, read 2026-11-30).

### Wine source read (02a65bd0)

`server/process.c` (process type mapping, `process_map_access`, default descriptor, `open_process`,
`terminate_process`), `server/token.c` (`check_object_access`, the SeDebugPrivilege shortcut), `server/handle.c`
(`duplicate_handle`), `server/mapping.c` (the builtin marker, `create_mapping`, `map_image_view`),
`server/sysrun.c` (`sysrun_process_is_tcb_system`), `dlls/kernelbase/process.c` (the attribute and flag mapping,
`GetProcessInformation`), `dlls/ntdll/unix/process.c` (the B206 refusal, the B207 extended information).
