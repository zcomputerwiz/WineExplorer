# Protected processes (PP and PPL) in session 0 (B238 design note, draft 1)

Status: **draft 1, 2026-11-30, for the Session 0 reviewer's sign-off. Design only, no code.** Nothing here is
implemented; B206's blanket refusal (577) stays until this note is signed off and built.

## Scope (the owner's rule, 2026-11-30)

The owner, verbatim: "we can design this - remember that we are doing this best effort, and the processes that use
it will likely be using session 0 ( and we can refuse if it is not ). A compromised Linux system is out of scope."

So:

- **Protection exists only for processes in session 0.** Session 0 has its own wineserver and its own Linux
  account(s); the server enforces the Windows rules and Linux account separation backs them (below).
- **Anywhere else, a request for protection is refused**, with the error Windows gives an unprotected caller
  (measured, section 6). User sessions, a session's system role, plain prefixes, the setup account and development
  mode never run a protected process.
- **Best effort against Windows-level attackers**: other processes, other users, administrators and SYSTEM acting
  through Windows APIs (Win32, native calls, Wine's server requests). **Out of scope**: root, a compromised Linux
  system, a Linux user who can act as session 0's Linux account, kernel bugs, and hardware.
- The users are session 0 services: third-party antimalware services (`SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT`,
  for example the host's `MBAMService`, a third-party service configured with level 3), LSA-like services, Wine's
  own system services, and Office licensing later (running Microsoft's licensing service under Wine stays paused by
  the owner and is not part of this design).

## Evidence

- Microsoft's public documentation (pages listed in the appendix), the public SDK constants already in Wine's headers
  (`include/winbase.h`, `include/winternl.h`, `include/processthreadsapi.h`), Wine's source at batch 1171
  (Wine `claude/batch-1171` 02a65bd0: `server/process.c`, `server/token.c`, `server/handle.c`, `server/mapping.c`,
  `dlls/kernelbase/process.c`, `dlls/ntdll/unix/process.c`).
- **Black-box measurements on the Windows 11 host** (build 26300, unelevated administrator, own probes
  `ppaccess.c` and `ppchild.c`, built 64- and 32-bit with MSVC; results identical for both except the WoW64 flag;
  sources and raw output stay outside the repository). The B206/B207 measurements of the same day are reused
  (`CREATE_PROTECTED_PROCESS` and the attribute with an unsigned image).
- No disassembly, symbols, kernel debugging or tracing of Windows internals. The lab VMs were not used.
- **What the host could not show unelevated**: a PP (not light) target, a WinTcb/Windows/Lsa signer target, any
  protected *caller*, and a protected child created by us (section 6). Those rows are marked "documented" or
  "unmeasured" below, and an elevated measurement list is in the open questions.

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

Measured: the host's `DefenderSessionHelper.exe` reads `0x31` (PPL, Antimalware), `GetProcessInformation
(ProcessProtectionLevelInfo)` gives 3 (`PROTECTION_LEVEL_ANTIMALWARE_LIGHT`) for it and `PROTECTION_LEVEL_NONE`
(0xfffffffe) for an unprotected process.

### The API's levels and the byte they mean

`PROTECTION_LEVEL_*` (`include/winbase.h`, Microsoft's `PROCESS_PROTECTION_LEVEL_INFORMATION` page) as a requested
level and the resulting `PS_PROTECTION`:

| Level | Value | PS_PROTECTION | Windows' documentation | Wine (this design) |
|---|---|---|---|---|
| `PROTECTION_LEVEL_WINTCB_LIGHT` | 0 | 0x61 PPL WinTcb | internal use | Wine builtin images only |
| `PROTECTION_LEVEL_WINDOWS` | 1 | 0x52 PP Windows | internal use | Wine builtin images only |
| `PROTECTION_LEVEL_WINDOWS_LIGHT` | 2 | 0x51 PPL Windows | internal use | Wine builtin images only |
| `PROTECTION_LEVEL_ANTIMALWARE_LIGHT` | 3 | 0x31 PPL Antimalware | internal use (services: for antimalware vendors) | registered signer (section 3) |
| `PROTECTION_LEVEL_LSA_LIGHT` | 4 | 0x41 PPL Lsa | internal use | Wine builtin images only (open question 4) |
| `PROTECTION_LEVEL_WINTCB` | 5 | 0x62 PP WinTcb | not implemented | refused, 87 (open question 5) |
| `PROTECTION_LEVEL_CODEGEN_LIGHT` | 6 | 0x21 PPL CodeGen | not implemented | refused, 87 |
| `PROTECTION_LEVEL_AUTHENTICODE` | 7 | 0x12 PP Authenticode | not implemented | refused, 87 |
| `PROTECTION_LEVEL_PPL_APP` | 8 | 0x81 PPL App | third-party apps | refused, 87 (no Store apps in session 0) |
| `PROTECTION_LEVEL_SAME` | 0xffffffff | the caller's | the only documented attribute value | as Windows |
| `PROTECTION_LEVEL_NONE` | 0xfffffffe | 0 | query result only | 87 as a request (measured) |

"Refused, 87": Windows 11 answers levels 0-8 alike with 577 for an unprotected caller and an unsigned image
(measured), so Windows' own rule for the "not implemented" levels is not observable from outside. In session 0 Wine
refuses the levels it does not implement with `ERROR_INVALID_PARAMETER` only when the caller is entitled to ask for
protection at all (a protected caller or the SCM); an unprotected caller gets the same answer as for any level
(section 6), so no answer differs from what an unprotected Windows caller sees.

### Dominance

When process A opens process B (or a thread of B):

- B unprotected: no protection rule; only the descriptor (and SeDebugPrivilege) decide.
- B protected: A **dominates** B when A's type is at least B's (PP ≥ PPL) **and** A's signer is at least B's signer.
  A PPL never dominates a PP. A dominating caller gets what the descriptor grants; any other caller gets at most
  B's **allowed set** (section 2), whatever the descriptor, its privileges or its integrity level say.

This is the rule as the public literature describes it; Microsoft's documentation states it only for the "a
protected process can access less-protected ones, not the other way round" direction. It is not measurable without
a protected caller (open question 1). Wine's own rule is this one, computed by one server function
(`protection_dominates( caller, target )`), so a correction after an elevated measurement is one place.

### Who may ask for protection (creation)

Measured on the host, an unprotected caller (unelevated):

| Image | Request | Result |
|---|---|---|
| unsigned (our probe) | `CREATE_PROTECTED_PROCESS`, or the attribute with levels 0-8 | 577, nothing started |
| catalog-signed Windows image (`PING.EXE`) | attribute, levels 0-8 | 577 for every level |
| embedded-signed Microsoft antimalware image (`MpCmdRun.exe` of the Defender platform) | attribute, levels 0-8 | **5** for every level (the same image starts normally without the flag) |
| any image | attribute `PROTECTION_LEVEL_SAME` | an ordinary, unprotected process |
| any image | attribute without `CREATE_PROTECTED_PROCESS`, or an unknown level | 87 |
| missing file / not an image | flag | the image error first (3, 216) |

So Windows checks the image before the caller's right: an image it cannot verify gives 577, a verifiable image asked
for by a caller who may not have it gives 5. Wine copies that order. In session 0 the callers that **may** create a
protected process are:

1. **The SCM** (session 0's `services.exe`) starting a service whose `SERVICE_CONFIG_LAUNCH_PROTECTED` is set, at the
   service's configured level (below).
2. **A protected process** asking for `PROTECTION_LEVEL_SAME` (its own level; Microsoft's antimalware page describes
   this for a protected service's children), or for an explicit level it dominates.
3. Nobody else. An unprotected caller in session 0, SYSTEM and administrators included, gets 577 or 5 as measured.

The image (and every DLL it loads) must also meet the signer level (section 3); otherwise 577.

### `SERVICE_CONFIG_LAUNCH_PROTECTED` (`ChangeServiceConfig2` / `QueryServiceConfig2`, level 12)

Microsoft's documentation: values `SERVICE_LAUNCH_PROTECTED_NONE` 0, `_WINDOWS` 1 and `_WINDOWS_LIGHT` 2 (internal
Windows use), `_ANTIMALWARE_LIGHT` 3 (antimalware vendors); the service must be signed appropriately before a level
is applied; once the service runs protected, unprotected callers cannot `ChangeServiceConfig(2)`, `ControlService
(Ex)`, `DeleteService` or `SetServiceObjectSecurity` on it (administrators cannot stop it; only start-type auto,
query, start, interrogate and descriptor read remain); the service marks itself unprotected on uninstall, because
nobody else can.

Measured on the host (unelevated `QueryServiceConfig2`, 326 services): 13 services carry a level, among them a
third-party antimalware service (3), Defender's services (3), and several Windows services (2, and 1 for the
licensing service). So the query works for any caller with `SERVICE_QUERY_CONFIG` and reads plain values.

Wine today: neither sechost/advapi32 nor `programs/services` knows the level (grep at 02a65bd0). Design:

- `ChangeServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)` in session 0's SCM: values 0-3, others 87. Setting 1 or 2
  needs a Wine builtin service image; setting 3 needs the service image to verify against a **registered
  antimalware signer** (section 3); otherwise 577 (unmeasured on Windows for a set call; open question 6). Setting
  a level on a service whose image cannot be checked now (missing file) is refused the same way.
- The protected-service restrictions above are enforced in the SCM against the caller's protection (the SCM asks the
  server for the caller's `PS_PROTECTION` through the pipe client's process, like it already asks for its token).
- In a user session the SCM is the forwarder to session 0 (T5.3), so the rule is session 0's.

## 2. Access enforcement in session 0's server

### The allowed set, measured

Target: the host's `DefenderSessionHelper.exe` (PPL Antimalware) in the probe's own session (1), owned by the same
user; controls: the same user's unprotected processes in the same session, which granted every right singly and
`MAXIMUM_ALLOWED` = 0x1fffff. Each right was asked for alone with `OpenProcess`/`OpenThread`; 64- and 32-bit
probes agree.

| Process right | Unprotected caller | | Thread right | Unprotected caller |
|---|---|---|---|---|
| `PROCESS_TERMINATE` 0x1 | 5 | | `THREAD_TERMINATE` 0x1 | 5 |
| `PROCESS_CREATE_THREAD` 0x2 | 5 | | `THREAD_SUSPEND_RESUME` 0x2 | 5 |
| `PROCESS_SET_SESSIONID` 0x4 | 5 | | `THREAD_ALERT` 0x4 | 5 |
| `PROCESS_VM_OPERATION` 0x8 | 5 | | `THREAD_GET_CONTEXT` 0x8 | 5 |
| `PROCESS_VM_READ` 0x10 | 5 | | `THREAD_SET_CONTEXT` 0x10 | 5 |
| `PROCESS_VM_WRITE` 0x20 | 5 | | `THREAD_SET_INFORMATION` 0x20 | 5 |
| `PROCESS_DUP_HANDLE` 0x40 | 5 | | `THREAD_QUERY_INFORMATION` 0x40 | 5 |
| `PROCESS_CREATE_PROCESS` 0x80 | 5 | | `THREAD_SET_THREAD_TOKEN` 0x80 | 5 |
| `PROCESS_SET_QUOTA` 0x100 | 5 | | `THREAD_IMPERSONATE` 0x100 | 5 |
| `PROCESS_SET_INFORMATION` 0x200 | 5 | | `THREAD_DIRECT_IMPERSONATION` 0x200 | 5 |
| `PROCESS_QUERY_INFORMATION` 0x400 | 5 | | `THREAD_SET_LIMITED_INFORMATION` 0x400 | **granted** |
| `PROCESS_SUSPEND_RESUME` 0x800 | **granted** | | `THREAD_QUERY_LIMITED_INFORMATION` 0x800 | **granted** |
| `PROCESS_QUERY_LIMITED_INFORMATION` 0x1000 | **granted** | | `THREAD_RESUME` 0x1000 | **granted** |
| `PROCESS_SET_LIMITED_INFORMATION` 0x2000 | **granted** | | | |
| `DELETE`, `READ_CONTROL`, `WRITE_DAC`, `WRITE_OWNER` | 5 | | the same four | 5 |
| `SYNCHRONIZE` | **granted** | | `SYNCHRONIZE` | **granted** |
| `MAXIMUM_ALLOWED` | **5** (not narrowed) | | `MAXIMUM_ALLOWED` | 5 |
| `GENERIC_READ`, `_WRITE`, `_EXECUTE`, `_ALL` | 5 each | | | |
| QUERY_LIMITED \| SET_LIMITED \| SUSPEND_RESUME \| SYNCHRONIZE together | granted, exactly 0x103800 | | | |
| QUERY_LIMITED \| TERMINATE | 5 (all or nothing) | | | |

This matches Microsoft's documented deny lists (process: the four standard rights, `PROCESS_ALL_ACCESS`,
`CREATE_PROCESS`, `CREATE_THREAD`, `DUP_HANDLE`, `QUERY_INFORMATION`, `SET_INFORMATION`, `SET_QUOTA`,
`VM_OPERATION`, `VM_READ`, `VM_WRITE`; thread: `ALL_ACCESS`, `DIRECT_IMPERSONATION`, `GET_CONTEXT`, `IMPERSONATE`,
`QUERY_INFORMATION`, `SET_CONTEXT`, `SET_INFORMATION`, the token right, `TERMINATE`) with two signer-dependent
extras the page does not list: `PROCESS_TERMINATE` and `THREAD_SUSPEND_RESUME` are also denied for this Antimalware
target. (Caveat: the target's descriptor could not be read, by design; the controls and the exact match with the
documented lists make the protection rule, not the descriptor, the likely cause.)

**Wine's allowed sets** (a non-dominating caller; a request with any bit outside the set fails whole with
`STATUS_ACCESS_DENIED`):

| Target signer | Process | Thread |
|---|---|---|
| Antimalware, Lsa, Windows, WinTcb (PP or PPL) | `QUERY_LIMITED` \| `SET_LIMITED` \| `SUSPEND_RESUME` \| `SYNCHRONIZE` (measured for Antimalware) | `QUERY_LIMITED` \| `SET_LIMITED` \| `THREAD_RESUME` \| `SYNCHRONIZE` (measured for Antimalware) |
| Authenticode, CodeGen, App (not granted in Wine, kept for completeness) | the same plus `PROCESS_TERMINATE` (documented: not on the deny list) | the same plus `THREAD_SUSPEND_RESUME` |

Lsa, Windows and WinTcb follow the Antimalware row by assumption (unmeasured; open question 1). Since session 0's
users are antimalware, LSA-like and Wine's own services, the strict row is the one that matters.

### Where the check runs

One rule in the server, at every place a handle to a process or thread is granted:

- **`check_object_access()`** (`server/token.c` near line 2129) for a process or thread object whose process is
  protected: compute `protection_dominates( current->process, target )` before the descriptor check; if it does not
  dominate, refuse any request outside the allowed set, and refuse `MAXIMUM_ALLOWED` and the generic rights (as
  measured), then let the descriptor decide the rest. **The SeDebugPrivilege shortcut** a few lines below
  (`sysrun_active` and an enabled SeDebugPrivilege grant everything) **must come after** the protection rule:
  SeDebugPrivilege does not open a protected process (Microsoft's protected-process pages; consistent with
  administrators being unable to stop protected services).
- The caller is always `current->process` (the process making the request), never the impersonated token: protection
  is a property of the calling process, not of a token. An impersonating thread of a protected process keeps its
  process's protection; a thread of an unprotected process impersonating a protected process's token gains nothing.
- **`alloc_handle_no_access_check()` callers** (handles the server makes without a check): each one that can hand
  out a process or thread handle is audited and either goes through the rule or is one of the listed exceptions
  below. Today those are the creator's handles (`new_process`), `DuplicateHandle` when the access does not grow
  (section "duplication"), the debugger's handles in debug events, and Wine extensions (X3's remote objects, the
  sysrun/launch paths). A test lists the audit (section 7).
- **The creator's handles.** On Windows the creator of a protected process is a dominating process (the SCM, or a
  protected parent), so its full handles are consistent with the rule (unmeasured: the host refused every creation).
  Wine gives the creator the access the rule gives it: full if it dominates, the allowed set otherwise. The SCM is
  the one non-protected creator (until open question 2 is answered): it gets the allowed set plus `PROCESS_TERMINATE`
  for the services it started, which it needs to clean up a service that does not stop (this exception is the SCM's
  own, keyed to the SCM's server-side identity mark (the C1 mark B216 step 2 gives session 0's launcher-capable
  system process, `sysrun_process_is_tcb_system` on that branch), and listed in the audit).

### Handle duplication (measured)

| Operation | Windows (unprotected caller, PPL Antimalware target) |
|---|---|
| duplicate my limited handle, `DUPLICATE_SAME_ACCESS` | works, access stays 0x1000 |
| duplicate my limited handle asking for `PROCESS_ALL_ACCESS` or `VM_READ` | 5 |
| `DuplicateHandle` with the protected process as **source** process | 5 (needs `PROCESS_DUP_HANDLE`, which is never granted) |
| `DuplicateHandle` with the protected process as **target** process | 5 (the same right on the target) |

Wine: `duplicate_handle()` (`server/handle.c` near line 570) already calls `check_object_access()` when the access
grows; with the rule inside that function, growth to a denied right fails for free. The source and target process
handles are obtained with `PROCESS_DUP_HANDLE`, so both directions fail at the handle. Two Wine-only points:

- `DuplicateHandle` checks `current->token` and `dst->token`; the protection rule must use `current->process` **and**
  `dst` (the destination process): duplicating a full handle to a protected process into an unprotected process is
  refused when the destination does not dominate, even if the caller does (a protected process handing its own
  powers to an unprotected one is how Windows' designs avoid leaks; Windows' answer is unmeasured: open question 1).
- A protected process duplicating handles **out of itself** to others is allowed (it holds its own pseudo-handle).

### Debugging, memory, context and injection

All of these need a right that a non-dominating caller never gets, so they fail at the handle on Windows (measured:
`ReadProcessMemory` through the limited handle fails with 5, `ProcessDebugPort` with `STATUS_ACCESS_DENIED`). In Wine
they all go through handles too, but each server request is checked again because Wine has extra paths:

| Operation | Needs | Wine path to check |
|---|---|---|
| `DebugActiveProcess`, `NtDebugActiveProcess` | `PROCESS_ALL_ACCESS`-class rights | `debug_process` request; also refuse `DEBUG_PROCESS` creation of a protected child unless the creator dominates (the debugger would get full handles from debug events) |
| `ReadProcessMemory` / `WriteProcessMemory` / `VirtualQueryEx` / `VirtualAllocEx` / `VirtualProtectEx` | `VM_READ` / `VM_WRITE` / `VM_OPERATION` / `QUERY_INFORMATION` | `read_process_memory`, `write_process_memory`, the APC-based remote virtual calls |
| `CreateRemoteThread(Ex)`, `NtCreateThreadEx` into it, `QueueUserAPC` | `CREATE_THREAD`, `THREAD_SET_CONTEXT` | `new_thread` with a remote process, `queue_apc` |
| `Get/SetThreadContext` | `THREAD_GET_CONTEXT` / `SET_CONTEXT` | `get_thread_context`, `set_thread_context` |
| `SetWindowsHookEx`, `CreateRemoteThread` via a debugger, AppInit DLLs, `SetThreadToken` | `THREAD_SET_THREAD_TOKEN` etc. | hooks: a protected process has no UI (Microsoft: protected antimalware processes cannot have UI), so win32u refuses to load a global hook DLL into a protected process; AppInit_DLLs is ignored for protected processes |
| `NtSetInformationProcess` (priority, affinity...) | `SET_INFORMATION` or `SET_LIMITED` | `set_process_info`: only the limited classes with a limited handle |
| `TerminateProcess` / `TerminateThread` | `TERMINATE` | `terminate_process`, `terminate_thread` |
| Job objects: assign, terminate the job | `PROCESS_SET_QUOTA` \| `TERMINATE` | `assign_job` with a handle (refused: no `SET_QUOTA`); `TerminateJobObject` on a job that already holds a protected process: unmeasured (open question 7); Wine refuses to terminate a protected member it could not terminate by handle |
| Console control events, `GenerateConsoleCtrlEvent` | none (conhost injects) | a protected process gets no console from an unprotected one (antimalware services are console-less) |
| Process creation with a protected **parent** attribute (`PROC_THREAD_ATTRIBUTE_PARENT_PROCESS`) | `PROCESS_CREATE_PROCESS` on the parent | refused at the handle |
| `NtQuerySystemInformation` process lists, toolhelp | none | protected processes stay visible (measured: enumerated normally) |

### Linux backing (session 0's accounts)

The server's rule is only as good as the Linux boundary under it. Today every session 0 program runs as session 0's
one Linux account (`session0_user`, the `wexsys` account of the system tier work orders), as clients of session 0's
server. The same Linux account can bypass any server rule: `ptrace`, `/proc/<pid>/mem`, `/proc/<pid>/fd`, signals,
and writes to files the process maps.

- **Phase 1 (required): non-dumpable.** A protected process makes itself non-dumpable (`prctl(PR_SET_DUMPABLE, 0)`)
  in ntdll before any image beyond ntdll is mapped, as the system role already does (`server/sysrun.c`). This shuts
  `ptrace` and `/proc/<pid>/mem`, `fd`, `environ` for the same uid (Yama or not), the main paths to memory and
  handles.
- **Phase 2 (required for antimalware and LSA-like levels): a separate Linux account.** Signals (`SIGKILL`,
  `SIGSTOP`) and `pidfd_send_signal` stay open to the same uid; so does `prlimit` and `sched_setaffinity`. Protected
  processes therefore run as their own account, `wexsys-pp` (one account for all levels: dominance between protected
  processes is the server's rule, Linux only has to keep the unprotected ones out), started through the native helper
  that session 0 already uses for root-capable actions (owner 2026-11-24: a helper trusting only session 0's
  wineserver). The account is in session 0's system group so the server's peer check (`wex_sysrun_peer_ok`-style:
  its server, its group, a pidfd pin) accepts it, and it is not a login account.
- **Files.** The protected process maps image files; a writer of those files could change code after the check. The
  image policy (section 3) closes this with a sealed snapshot, so files writable by `session0_user` do not matter.
- **What stays open, by the owner's scope:** root, anyone who can become `wexsys` or `wexsys-pp` on Linux, the
  native helper's own bugs, and a session 0 server bug that lets a program steer it.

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
  the user's server refuses a launch request that carries them, as defence in depth. The X0 consent broker and
  the elevation paths never start protected processes.
- **A session's system role** (`services.exe` in forward mode and friends) is a user session's process: no protection
  there; its requests are forwarded to session 0's SCM, which applies section 1.

## 3. Image and DLL policy

Windows: the image and every DLL it loads must be signed at or above the process's signer level; Microsoft's
antimalware page adds that the service EXE must be page-hash signed with SHA-256, every non-Windows DLL it loads
must be signed with the same (registered) certificate, catalog signing is allowed for third-party binaries, and the
script engines (`scrobj.dll`, `scrrun.dll`, `jscript.dll`, `jscript9.dll`, `vbscript.dll`) are blocked inside
protected antimalware processes. Wine has no code-integrity check today.

### The levels an image can earn

| Image | Earns | How it is decided |
|---|---|---|
| **Wine builtin PE module** (the "Wine builtin DLL" marker the server already reads in `server/mapping.c`, and the file is Wine's own: under Wine's installed library directory, owned by root, not writable by group or others, every parent directory the same) | every signer up to **WinTcb** | the server, from the image header it already parses and an `fstat` of the mapping's fd |
| A **Wine placeholder (fake) DLL** in the machine root's `system32` | nothing itself; the loader maps the builtin it names, which is judged as above | |
| **Native PE with an Authenticode signature that `WinVerifyTrust` (`WINTRUST_ACTION_GENERIC_VERIFY_V2`) accepts**, chain to a root in session 0's machine store, embedded or catalog | **Authenticode** only | the code-integrity service (below) |
| Native PE whose signing certificate is a **registered antimalware signer** (thumbprint, algorithm and optional EKU, the same data an ELAM resource carries) | **Antimalware** | the code-integrity service against the root-owned list |
| Native PE with Microsoft's protected-process or Windows EKUs | **Authenticode** only (Wine cannot check Microsoft's own roots, which are not in Linux trust stores, and running Microsoft's protected components is not a goal) | |
| Unsigned, or a signature that does not verify | nothing: 577 | |

**The registered antimalware signers** live in a root-owned file outside Wine (`/etc/wineexplorer/protected-
signers.d/*.conf`, written by the vendor's Debian package or the Linux administrator), never in the registry:
Windows administrators and SYSTEM can write session 0's HKLM, and on Windows they cannot register an antimalware
signer either (that takes a Microsoft-signed ELAM driver). `InstallELAMCertificateInfo` in Wine returns
`ERROR_NOT_SUPPORTED` (unmeasured on Windows for a non-ELAM file; open question 3). Lsa, Windows and WinTcb levels
are earned by Wine builtins only.

**Best effort, said plainly:** no revocation checks (offline machines), the machine's trust roots are whatever
session 0's store holds, page hashes are checked at load (whole-image hash plus the page-hash attribute when
present), not per page fault, and the policy trusts code that verified: a signed DLL with a bug, or a signed DLL that
maps unsigned code itself (Wine's loader runs in the process; a raw `mmap` cannot be stopped from inside), defeats
it, as a vulnerable signed DLL does on Windows.

### Where the check runs

- **Enforcement: the server, at image mapping.** `map_image_view` (`server/mapping.c` near line 1964) refuses
  (`STATUS_INVALID_IMAGE_HASH`) an image view in a protected process whose mapping does not carry a signing level at
  or above the process's signer. The level is stored on the mapping object when it is created (`create_mapping`
  with `SEC_IMAGE`), so the same check covers the loader, `LoadLibrary`, and a protected process mapping an image
  section on its own. Mapping into another process is already impossible without `VM_OPERATION`.
- **The snapshot.** For a protected caller, `create_mapping` of an image backs the mapping with a **sealed copy** of
  the file (`memfd_create`, copy, `F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK`), and the level is computed over the
  copy's bytes. A later write to the file (any writer, `session0_user` included) cannot change what was checked.
  Builtin modules need no copy (root-owned, checked by `fstat`). Cost: one copy per native image per protected
  process load; protected processes are few.
- **Verification of native images: a code-integrity service in session 0** (`wexci.exe`, a Wine builtin, itself PPL
  WinTcb, single-purpose, registered with the server the way B216's launcher registers). The server sends it the
  snapshot's fd and the required level; it runs `WinVerifyTrust` over the snapshot and compares the leaf certificate
  with the registered signers; it answers a level. The call is asynchronous like X3's open (`STATUS_PENDING`, a call
  object, a deadline: 10 s, then 577). The server does not parse PKCS#7 itself (no crypto in the server); it trusts
  the answer because the service is protected and builtin, and only that registered process may answer.
- **Process creation.** `NtCreateUserProcess` with protection in session 0: ntdll asks for the main image's level
  (the same mapping path, so the snapshot covers the exe too) before the server creates the process; the server
  checks the creator's right (section 1) after the image level, as Windows orders them. The new process is created
  protected from its first instruction (`PS_PROTECTION` set in `new_process`), non-dumpable, and in phase 2 under
  `wexsys-pp`.
- **The script engines** listed above are refused in Antimalware processes by the loader rule (a short builtin deny
  list next to the level check), as Microsoft documents.
- **Unix libraries** of builtin modules (`.so`) are only ever loaded by ntdll from Wine's own library directory; the
  policy adds a check that the directory is root-owned for protected processes, nothing else.

## 4. Query surfaces

| Surface | Today (02a65bd0) | Design |
|---|---|---|
| `NtQueryInformationProcess(ProcessProtectionInformation)` (61), one byte | not handled (default branch) | the `PS_PROTECTION` byte from the server (`get_process_info` gains it); needs `QUERY_LIMITED` (measured: works through the limited handle); 0 for unprotected processes; length 1 exactly |
| `PROCESS_EXTENDED_BASIC_INFORMATION` flags | B207: `IsProtectedProcess` and `IsSecureProcess` left 0 | `IsProtectedProcess` (bit 0) = type ≠ 0, for PP **and** PPL (measured: 0x9 for the Antimalware PPL, `IsCrossSessionCreate` also set); `IsSecureProcess` stays 0 (no VBS/IUM in Wine; measured 0 everywhere we could read) |
| `GetProcessInformation(ProcessProtectionLevelInfo)` | not handled in kernelbase | maps the byte to `PROTECTION_LEVEL_*` (table in section 1), `PROTECTION_LEVEL_NONE` for 0; size must be 4 (other sizes: `ERROR_BAD_LENGTH`, as kernelbase's `ProcessMachineTypeInfo`; to measure) |
| PEB `IsProtectedProcess`, `IsProtectedProcessLight` bits (`include/winternl.h`) | 0 | set by ntdll at process start from the server's answer |
| `QueryServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)` | not handled | the SCM's stored value (section 1) |
| `ProcessImageFileName`, `ProcessBasicInformation`, times, WoW64, session | work with `QUERY_LIMITED` | unchanged (measured: all work through the limited handle on a protected target) |
| `ProcessDebugPort` and other `QUERY_INFORMATION` classes | | `STATUS_ACCESS_DENIED` at the handle (measured) |

In user sessions every surface answers "unprotected" (0, `PROTECTION_LEVEL_NONE`), which is the truth there.

## 5. How B206's refusal changes

| Request | Today (B206) | After this design |
|---|---|---|
| Any protection request outside session 0 | 577 | **577**, or **5** for an image with an embedded Authenticode signature (the measured answer to an unprotected caller; open question 8) |
| Unprotected caller in session 0 (SYSTEM and administrators included) | 577 | 577 / 5 as above |
| The SCM starting a service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 and a registered, verifying signer | (no such config) | **runs PPL Antimalware** |
| The SCM starting a builtin service with level 1 or 2 | (no such config) | runs PP / PPL Windows |
| A protected process, `PROTECTION_LEVEL_SAME`, image at its level | 577 | **runs at the caller's level** |
| A protected process, an explicit level it dominates | 577 | runs at that level |
| A protected process, a level it does not dominate | 577 | 5 (unmeasured; open question 1) |
| Any caller, levels 5-8 | 577 | 577 / 5 for unprotected callers, 87 for entitled callers |
| `PROTECTION_LEVEL_SAME` from an unprotected caller | ordinary process | unchanged (measured) |
| Attribute without the flag, unknown level, `NONE` | 87 | unchanged (measured) |
| Image fails the policy | 577 | 577 |

What stays refused for good: protection anywhere but session 0; Microsoft's own protected components (no Microsoft
roots); levels 5-8; UI in protected processes.

## 6. Error answers outside session 0

Measured (section 1): an unprotected caller gets 577 for an image Windows cannot verify (unsigned, or a catalog-
signed system image) and 5 for an embedded-signed one; image errors (3, 216) come first; nothing is started and
`PROCESS_INFORMATION` is zeroed (B206 measurements). In a user session every caller is unprotected, so the design
copies that: 577, or 5 when the image carries an embedded Authenticode signature that verifies (a check that only
chooses the error code; it grants nothing). If the reviewer prefers, 577 alone is the simpler, already shipped
answer (open question 8).

## 7. Implementation outline (for after sign-off)

1. **P1 server core** (stock-shaped, upstreamable without session 0): `PS_PROTECTION` on `struct process`, the
   dominance function, the allowed sets in `check_object_access()` ahead of the SeDebugPrivilege shortcut, the
   duplication destination rule, the query classes and PEB bits, `GetProcessInformation`. No process can become
   protected yet except through a lab hook (`-D` lab flag) for the tests.
2. **P2 creation and image policy**: builtin classification, the sealed snapshot, `map_image_view` enforcement,
   creator rules, the session 0 gate, error answers, non-dumpable.
3. **P3 code-integrity service** (`wexci.exe`) and the registered-signer file.
4. **P4 SCM**: `SERVICE_CONFIG_LAUNCH_PROTECTED`, the protected-service restrictions, the SCM's creator exception.
5. **P5 separate Linux account** (`wexsys-pp`) through the native helper.

Each step ships behind its tests; STOCK_CHANGES lists the stock parts (the protocol gains a field in
`get_process_info` and the snapshot request: protocol numbers from session 0).

## 8. Test plan

### Wine conformance tests (stock, run on Windows too)

`dlls/kernel32/tests/process.c` (`test_ProtectedProcess`, extending B206's) and `dlls/ntdll/tests/info.c`:

- Query classes on self and an unprotected child: class 61 gives 0 with length 1, other lengths
  `STATUS_INFO_LENGTH_MISMATCH` (measure first); `GetProcessInformation(ProcessProtectionLevelInfo)` gives
  `PROTECTION_LEVEL_NONE`, size errors as measured; extended basic information `IsProtectedProcess` 0.
- Where a protected target exists (Windows only, skipped when none can be opened): find one with `QUERY_LIMITED`,
  check the byte, the level and `IsProtectedProcess` agree; every process and thread right alone (the tables in
  section 2), `MAXIMUM_ALLOWED`, the generic rights, the combinations; the duplication cases. On Wine these run
  against the lab-hook protected process (P1) instead, so the same assertions hold on both.
- Creation: unsigned image, every level, with and without the flag, `SAME` and `NONE`, with `CREATE_SUSPENDED`
  (B206's rows, kept).
- 64-bit and 32-bit (WoW64) builds; a 32-bit caller on a 64-bit target and the reverse.

### Suite sections (WineExplorer, normal suite, after `s0_base`)

`s0_protect` (a probe `scripts/pp-probe.c`, 64- and 32-bit, both architectures of the protected process):

- **Positive**: a lab test service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 signed by a test signer registered in
  the lab's `/etc/wineexplorer/protected-signers.d` starts protected (byte 0x31, level 3, PEB bits); its child with
  `PROTECTION_LEVEL_SAME` is protected at the same level; a builtin test service at level 2 runs PPL Windows; the
  protected service can open its own unprotected children fully; queries work through limited handles.
- **Negative, access**: from an unprotected session 0 process as SYSTEM with SeDebugPrivilege enabled, and as an
  administrator: every process right and every thread right alone (the section 2 tables, one row each),
  `MAXIMUM_ALLOWED`, each generic right; `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`,
  `CreateRemoteThread`, `QueueUserAPC`, `Get/SetThreadContext`, `DebugActiveProcess`, `TerminateProcess`,
  `SuspendThread`, `DuplicateHandle` growth, out of and into the protected process, the duplication destination
  rule, `AssignProcessToJobObject`, `TerminateJobObject`, a parent-process attribute naming it; `ControlService`
  stop, `ChangeServiceConfig(2)`, `DeleteService`, `SetServiceObjectSecurity` on the protected service.
- **Negative, image**: unsigned exe (577), signed by an unregistered test certificate at level 3 (577), registered
  exe loading an unsigned DLL (`LoadLibrary` fails with `STATUS_INVALID_IMAGE_HASH`'s error), loading `jscript.dll`
  (refused), the exe file rewritten on disk after start (the running process is unchanged; a new start checks the
  new bytes), a builtin module copied to a `session0_user`-writable path (not builtin, 577).
- **Negative, scope**: a user session's process asking for every level and `SAME` (577 / 5 as section 6, nothing
  started), a session's system role likewise, B216's launch with protection refused in session 0, a user's server
  opening session 0's protected process (refused as every session 0 process: M3), the setup account and a plain
  prefix (B206's answer).
- **Linux backing**: as `session0_user`, `ptrace(PTRACE_ATTACH)` and opening `/proc/<pid>/mem` of the protected
  process fail (phase 1); `kill -STOP` fails (phase 2, `wexsys-pp`).
- **Restart**: session 0 restarted with a protected service running: the service comes back protected (M6).

Each failure case asserts that nothing changed (the process still runs, its memory marker unchanged).

## 9. Open questions for the owner

1. **An elevated measurement on the host** (it needs administrator rights; the orchestrator decides): `OpenProcess`
   /`OpenThread` per right on the host's PP and PPL processes of other signers (WinTcb PPL: `csrss.exe`,
   `services.exe`; WinTcb PP: `smss.exe`; Windows PPL: an AppX or update service; Lsa if `lsass.exe` runs PPL) with
   and without SeDebugPrivilege, to confirm the allowed sets per signer and that SeDebugPrivilege does not help.
   Dominance between protected processes (a protected caller) cannot be measured without a signed protected
   caller; accept the documented rule?
2. **Should session 0's `services.exe` itself run as PPL WinTcb**, as on Windows? It would then dominate every
   protected service (full handles, no SCM exception) but could no longer be debugged by administrators. The draft
   keeps it unprotected with a narrow creator exception.
3. **Registered antimalware signers from a root-owned file** (not the registry, not ELAM): acceptable? It means a
   vendor's Debian package or the Linux administrator registers the signer; `InstallELAMCertificateInfo` fails.
4. **Lsa level**: offer `PROTECTION_LEVEL_LSA_LIGHT` to Wine's own LSA-like services only (builtins), or also to a
   registered third-party signer (LSA plug-ins)?
5. **PP (not light) levels**: offer `PROTECTION_LEVEL_WINDOWS` (PP Windows) to builtins only, and refuse `WINTCB`,
   `CODEGEN_LIGHT`, `AUTHENTICODE`, `PPL_APP` (documented as not implemented or app-only)? The draft does.
6. **`ChangeServiceConfig2` with a level the image cannot meet**: Windows' answer is unmeasured (needs an
   administrator); 577 proposed.
7. **Job objects**: may `TerminateJobObject` kill a protected member? Unmeasured; the draft refuses (the stricter
   choice).
8. **Outside session 0**: copy Windows' 577-or-5 split (needs a cheap embedded-signature check), or keep B206's 577
   for every image?
9. **A separate Linux account (`wexsys-pp`) in phase 2**, through the native helper: agreed as the price of keeping
   unprotected session 0 programs from signalling protected ones?

## Appendix: measurements and sources

### Host measurements (2026-11-30, Windows 11 build 26300, unelevated administrator)

- `ppaccess` (64 and 32-bit): enumerated every process; protection byte, level and extended flags through
  `QUERY_LIMITED`; per-right opens, `MAXIMUM_ALLOWED`, generic and combined opens, duplication, limited-handle
  queries, on every protected process it could open (one: `DefenderSessionHelper.exe`, PPL Antimalware, session 1,
  extended flags 0x9) and on unprotected controls of the same user and session (every right granted). All other
  protected candidates (system processes) refused even `QUERY_LIMITED` to an unelevated caller, by their
  descriptors. 13 of 326 services report a `SERVICE_CONFIG_LAUNCH_PROTECTED` level.
- `ppchild` (64 and 32-bit): `CREATE_PROTECTED_PROCESS` with the attribute, levels 0-8, suspended: `PING.EXE`
  (catalog-signed) 577 at every level; Defender's `MpCmdRun.exe` (embedded signature, runs normally without the
  flag) 5 at every level. No protected child could be created, so the creator's handle rights are unmeasured.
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
`dlls/kernelbase/process.c` (the attribute and flag mapping, `GetProcessInformation`), `dlls/ntdll/unix/process.c`
(the B206 refusal, the B207 extended information).
