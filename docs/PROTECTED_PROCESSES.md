# Protected processes (PP and PPL) in session 0 (B238 design note, draft 5)

Status: **draft 5, 2026-12-01, for the Session 0 reviewer, then Codex. Design only, no code.** Nothing here is
implemented; B206's blanket refusal (577) stays until this note is signed off and built.

**The owner's decisions on draft 4** (2026-12-01, verbatim): "We don't need to go beyond what Windows does for
security - so yes, a sandbox and protected service manager is a good idea, but we need to make sure it doesn't
interfere with the intended functionality of Windows services." So:

- **Approved:** one Linux uid with Landlock signal scoping and seccomp (C9/S1, section 2), and session 0's
  `services.exe` as a protected SCM, an eligible builtin at WinTcb-light, mode `server` (C11, section 1).
- **No more than Windows:** draft 4's trust-label ACE on protected services' keys is dropped (the keys keep Windows'
  measured descriptors), and every rule earlier drafts marked as a Wine rule or stronger than Windows was gone through:
  it now follows Windows, or is kept only where Wine needs it to make Windows' own guarantee real (a Linux-level or
  Wine-architecture gap that Windows' kernel closes another way). Section 6a is the table.
- **No interference with services:** section 6b lists what must keep working for ordinary services and programs in
  session 0, with Wine's code paths, and section 8 adds the suite rows.

## Scope (the owner's rule, 2026-11-30)

The owner, verbatim: "we can design this - remember that we are doing this best effort, and the processes that use
it will likely be using session 0 ( and we can refuse if it is not ). A compromised Linux system is out of scope."

So:

- **Protection exists only for processes in session 0.** Session 0 has its own wineserver and its own Linux
  account; the server enforces the Windows rules, and Linux account separation (from user sessions) plus Landlock
  signal scoping, seccomp and non-dumpable processes (inside session 0) back them (section 2).
- **Anywhere else, a request for protection is refused**, with the error Windows gives a caller who may not create
  one (measured, section 6). User sessions, a session's system role, plain prefixes, the setup account and
  development mode never run a protected process.
- **Best effort against Windows-level attackers**: other processes, other users, administrators and SYSTEM acting
  through Windows APIs (Win32, native calls, Wine's server requests made directly). **Out of scope**: root, a
  compromised Linux system, a Linux user who can act as session 0's Linux account by Linux means, kernel bugs, and
  hardware. A route from Windows APIs to an unconstrained process of that account **is** in scope (C8, S1).
- The users are session 0 services: third-party antimalware services (`SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT`;
  the host runs one, a third-party service configured with level 3), LSA-like services, and Wine's own system
  services. Running Microsoft's licensing service under Wine stays paused by the owner and is not part of this
  design.

## Evidence

- Microsoft's public documentation (pages listed in the appendix), the public SDK constants already in Wine's headers
  (`include/winbase.h`, `include/winternl.h`, `include/processthreadsapi.h`), Wine's source at batch 1171
  (Wine `claude/batch-1171` 02a65bd0: `server/process.c`, `server/token.c`, `server/handle.c`, `server/mapping.c`,
  `server/sysrun.c`, `dlls/kernelbase/process.c`, `dlls/ntdll/unix/process.c`).
- **Black-box measurements on the Windows 11 host** (build 26300), own probes, built 64- and 32-bit with MSVC; the two
  builds agree everywhere except the WoW64 flag:
  - unelevated (`ppaccess.c`, `ppchild.c`);
  - **elevated, read-only towards the system** (`ppelev.c`, `ppchild.c` with sub-probes; started with
    `Start-Process -Verb RunAs`, the owner answered UAC): per-right opens of every protected type running on the host,
    with and without SeDebugPrivilege enabled; open, query and close only;
  - termination behaviour only on **protected children our probe started** (Defender's `MpCmdRun.exe -h`, an
    embedded-signed image that prints its usage and exits).
  Sources and raw output stay outside the repository (the session group's notes folder, `b238-probes/`). The
  B206/B207 measurements of the same day are reused.
- **Windows service-key descriptors** (`regsd.c`, unelevated: owner, group, DACL, mandatory label and process trust
  label need only `READ_CONTROL`; the plain SACL needs SeSecurityPrivilege, and the elevated run for it was declined
  at the UAC prompt, so the SACL's audit ACEs are unmeasured).
- **Landlock signal scoping on Linux** (`llscope.c`, run as `nobody` in the runner distribution wexgpo2) and Debian
  13's packaged kernel configuration (section 2).
- **An alignment probe** (`ppalign.c`, written 2026-12-01: a protected own child created with `DEBUG_PROCESS`, under
  a debugged creator, inside a kill-on-close job, assigned to a job; the creator's handle duplicated into and
  inherited by other processes). It needs elevation; the UAC prompt was cancelled (the third declined prompt in a
  row), so it did not run, and those rows are designed from the measured access rules and marked unmeasured.
- No disassembly, symbols, kernel debugging or tracing of Windows internals, no debugger attach, no drivers, no
  system settings changed. The lab VMs were not used.
- **Still unmeasured**: a protected **caller** (dominance between protected processes), PP WinTcb and PPL CodeGen
  targets, `ChangeServiceConfig2` setting a level, job membership and job termination of a protected process, whether
  the creator's extra rights go to the creator or to an attribute-named parent (a probe for it is written,
  `ppparent.c`; its elevated run was not approved at the UAC prompt, so it did not run), inheritance of handles to a
  protected process, a debugged parent creating a protected child, the service keys' audit SACLs, Landlock on Debian
  13's 6.12 kernel itself (its configuration was read; the probe ran on WSL's 6.18).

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
is measured where marked: our elevated probe created a child at each level the host allowed and read the byte back.

| Level | Value | PS_PROTECTION | Windows' documentation | Host, elevated, embedded-signed image | Wine (this design) |
|---|---|---|---|---|---|
| `PROTECTION_LEVEL_WINTCB_LIGHT` | 0 | 0x61 PPL WinTcb | internal use | 577 | eligible builtin programs only (the SCM) |
| `PROTECTION_LEVEL_WINDOWS` | 1 | 0x52 PP Windows (measured) | internal use | created | eligible builtin programs only |
| `PROTECTION_LEVEL_WINDOWS_LIGHT` | 2 | 0x51 PPL Windows (measured) | internal use | created | eligible builtin programs only (`wexci`) |
| `PROTECTION_LEVEL_ANTIMALWARE_LIGHT` | 3 | 0x31 PPL Antimalware (measured) | internal use (services: antimalware vendors) | created | registered antimalware signer (section 3) |
| `PROTECTION_LEVEL_LSA_LIGHT` | 4 | 0x41 PPL Lsa (measured) | internal use | created | eligible builtin programs only |
| `PROTECTION_LEVEL_WINTCB` | 5 | 0x62 PP WinTcb | not implemented | 577 | 577 (no Wine image reaches it) |
| `PROTECTION_LEVEL_CODEGEN_LIGHT` | 6 | 0x21 PPL CodeGen | not implemented | 577 | 577 (no Wine image reaches it) |
| `PROTECTION_LEVEL_AUTHENTICODE` | 7 | 0x12 PP Authenticode (measured) | not implemented | created | 577 (no Wine image reaches it) |
| `PROTECTION_LEVEL_PPL_APP` | 8 | 0x81 PPL App (measured) | third-party apps | created | 577 (no Wine image reaches it; no Store apps in session 0) |
| `PROTECTION_LEVEL_SAME` | 0xffffffff | the caller's | the only documented attribute value | | resolved by the server from the creating process |
| `PROTECTION_LEVEL_NONE` | 0xfffffffe | 0 | query result only | | 87 as a request (measured) |

For levels 5-8 Wine answers what Windows answers when the image does not reach the level (577, measured for 0, 5
and 6): no Wine image reaches them (builtin programs reach only their listed level, native images at most
Antimalware), so this is not an extra refusal. PP Windows for eligible builtins only: the orchestrator's position.

### Dominance

When process A opens process B (or a thread of B):

- B unprotected: no protection rule; only the descriptor (and SeDebugPrivilege) decide.
- B protected: A **dominates** B when A's type is at least B's (PP ≥ PPL) **and** A's signer is at least B's signer.
  A PPL never dominates a PP. A dominating caller gets what the descriptor grants; any other caller gets at most
  B's **allowed set** (section 2), plus the creator's extra rights if A is B's recorded creator.

**Documented, unmeasured; accepted as designed** (the orchestrator's answer and Codex's). Measuring it needs our
code running protected. Wine computes it in one server function (`protection_dominates( a, b )`).

### Who may create a protected process (measured)

| Caller | Image | Request | Result |
|---|---|---|---|
| unelevated | unsigned (our probe) | flag, or the attribute with levels 0-8 | 577, nothing started |
| unelevated or elevated | catalog-signed Windows image (`PING.EXE`) | attribute, levels 0-8 | 577 at every level |
| unelevated | embedded-signed Microsoft antimalware image (`MpCmdRun.exe`) | attribute, levels 0-8 | **5** at every level |
| **elevated administrator** | the same image | levels 1, 2, 3, 4, 7, 8 | **created**, protected as the table above |
| elevated administrator | the same image | levels 0, 5, 6 | 577 |
| any | any | attribute `PROTECTION_LEVEL_SAME`, unprotected caller | an ordinary, unprotected process |
| any | any | attribute without `CREATE_PROTECTED_PROCESS`, or an unknown level | 87 |
| any | missing file / not an image | flag | the image error first (3, 216) |

**Wine copies that, in session 0 only** (the orchestrator's answer: keep the administrator rule, guarded by the
eligibility list; Codex agrees once the launch contract below binds the bytes). A caller may create a protected
process when it is:

1. an **elevated administrator or SYSTEM** in session 0 (a token with the Administrators group enabled, or SYSTEM;
   high or system integrity), at a level its image reaches and **for an image whose eligibility allows this caller**
   (section 3: each eligible builtin program says `scm` or `elevated`; registered antimalware images may be created
   by either);
2. a **protected process** asking for `PROTECTION_LEVEL_SAME` (resolved in the server to the creator's own byte), or
   an explicit level it dominates by the documented rule.

Anyone else in session 0 gets 5 for an image that reaches the level and 577 for one that does not. The image check
comes first, as on Windows.

**The request reaches the server intact (C7).** Today kernelbase consumes the attribute and clears `SAME`
(`dlls/kernelbase/process.c` near lines 341 and 718-730). The design carries the requested value through:
kernelbase passes `PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL` on as `PS_ATTRIBUTE_PROTECTION_LEVEL` with the raw level
(`SAME` included), ntdll forwards it in `new_process`, and **the server** resolves `SAME` from `current->process` and
decides. No client-side protection decision is trusted.

### `SERVICE_CONFIG_LAUNCH_PROTECTED` and the SCM

Microsoft's documentation: values `SERVICE_LAUNCH_PROTECTED_NONE` 0, `_WINDOWS` 1 and `_WINDOWS_LIGHT` 2 (internal
Windows use), `_ANTIMALWARE_LIGHT` 3 (antimalware vendors); the service must be signed appropriately before a level
is applied; once the service runs protected, unprotected callers cannot `ChangeServiceConfig(2)`, `ControlService
(Ex)`, `DeleteService` or `SetServiceObjectSecurity` on it; the service marks itself unprotected on uninstall.
Measured on the host (unelevated `QueryServiceConfig2`): 13 of 326 services carry a level.

**Approved (the owner, C11): session 0's SCM runs protected, PPL WinTcb, as on Windows** (the host's `services.exe`
reads 0x61). Codex showed that an unprotected SCM cannot keep the protected-service rules: code injected by an
administrator could skip the caller checks or restart a service unprotected. `services.exe` in session 0 becomes an
eligible builtin program at WinTcb-light, mode `server`, in its own Landlock domain (section 2); all its DLLs are
builtins already. Administrators can no longer debug session 0's SCM, as on Windows.

- **Launch:** the SCM is started by session 0's server at its start through the admission path (section 3) as the
  `server`-mode eligible program; it **registers once per server lifetime**, and only the process whose admission
  record says "SCM" may register (R1, C12). An SCM that ends is not replaced: session 0 restarts (M6).
- **Stored launch state: as Windows.** Windows stores the level as the `LaunchProtected` value of
  `HKLM\SYSTEM\CurrentControlSet\Services\<name>` (measured: 3 for WinDefend and MDCoreSvc, 2 for AppXSvc, wscsvc,
  SecurityHealthService; absent for Spooler). **Measured descriptors** (owner, group, DACL, mandatory label, trust
  label; SACL audit entries unmeasured):

  | Key | Owner | DACL | Mandatory label | Trust label |
  |---|---|---|---|---|
  | WinDefend (3), MDCoreSvc (3), AppXSvc (2), Spooler (unprotected) | SYSTEM | the inherited Services DACL: Users read, **Administrators full control**, SYSTEM full control, CREATOR OWNER full control on subkeys, app packages read | none | **none** |
  | wscsvc (2), SecurityHealthService (2) | SYSTEM | protected (no inheritance): Administrators and Users **read**, SYSTEM full control, two service SIDs full control, interactive and service users read | none | **none** |

  Windows uses no trust label on these keys; SYSTEM (and, for most protected services, Administrators) can change a
  protected service's stored launch state, effective at the service's next start. **Wine does the same** (the owner:
  no more than Windows): protected services' keys keep the Services descriptors Wine already gives them (the
  inherited Services DACL), no trust-label ACE, no registry rule. Draft 4's trust-label proposal is withdrawn.
- `ChangeServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)`: values 0-3, others 87. Setting 1 or 2 needs an eligible
  builtin service program with mode `scm`; setting 3 needs the image to verify against a registered antimalware
  signer; otherwise **577 (unmeasured on Windows; the orchestrator's position)**.
- The protected-service restrictions of Microsoft's documentation (no `ChangeServiceConfig(2)`, `ControlService(Ex)`,
  `DeleteService`, `SetServiceObjectSecurity` on a running protected service from an unprotected caller) are enforced
  in the protected SCM against the caller's protection, read from the server through the pipe client's process.
- In a user session the SCM is the forwarder to session 0 (T5.3), so the rule is session 0's.
- **Residual risk**, as on Windows: a bug in the SCM's own request handling; an administrator or SYSTEM rewriting a
  protected service's key for its next start; the documented limits of section 3 (trusted code that verified).

## 2. Access enforcement in session 0's server

### The allowed sets, measured

**SeDebugPrivilege made no difference** for any protected target. The sets were the same for a system process of a
signer and for our own child of that signer opened by a separate process, and the same from 64- and 32-bit callers.

| Target (PS_PROTECTION) | Process rights a non-dominating caller may get | Thread rights | Measured on |
|---|---|---|---|
| PPL Antimalware (0x31), PPL Lsa (0x41), PPL WinTcb (0x61) | `SUSPEND_RESUME`, `QUERY_LIMITED`, `SET_LIMITED`, `SYNCHRONIZE` | `SET_LIMITED`, `QUERY_LIMITED`, `THREAD_RESUME`, `SYNCHRONIZE` | Defender (both elevations), `smss`, `csrss`, `wininit`, `services` (elevated + SeDebug); own children at levels 3 and 4 (non-creator) |
| PP Windows (0x52), PPL Windows (0x51), PPL App (0x81) | the same plus `PROCESS_TERMINATE` and `PROCESS_SET_QUOTA` | the same plus `THREAD_SUSPEND_RESUME` | `SecurityHealthService` and the licensing service (opens only); own children at levels 1, 2, 8 |
| PP Authenticode (0x12) | the first row plus `PROCESS_TERMINATE` | the first row plus `THREAD_SUSPEND_RESUME` | own child at level 7 |
| PP WinSystem (0x72) | `QUERY_LIMITED`, `SYNCHRONIZE` | `QUERY_LIMITED`, `SYNCHRONIZE` | `System` (elevated + SeDebug) |
| PP WinTcb (0x62), PPL CodeGen (0x21) | unmeasured; Wine never creates them | | |

Never granted to a non-dominating caller, for any signer (each measured alone): process `CREATE_THREAD`,
`SET_SESSIONID`, `VM_OPERATION`, `VM_READ`, `VM_WRITE`, `DUP_HANDLE`, `CREATE_PROCESS`, `SET_INFORMATION`,
`QUERY_INFORMATION`, `DELETE`, `READ_CONTROL`, `WRITE_DAC`, `WRITE_OWNER`; thread `TERMINATE`, `ALERT`,
`GET_CONTEXT`, `SET_CONTEXT`, `SET_INFORMATION`, `QUERY_INFORMATION`, `SET_THREAD_TOKEN`, `IMPERSONATE`,
`DIRECT_IMPERSONATION` and the four standard rights. This matches Microsoft's documented deny lists.

**The creator's extra rights (measured, every level we could create):** the creating process also gets
`PROCESS_TERMINATE` and `THREAD_TERMINATE`, through its `CreateProcess` handles (process 0x103901 or 0x103801, thread
0x101c03 or 0x101c01 by signer) and through later opens, even at Antimalware and Lsa, where a separate process is
refused both. **They go to the actual creating process**, never to an attribute-named parent (Codex's answer:
nomination gives placement and inheritance, not authority; Windows' choice unmeasured).

**`MAXIMUM_ALLOWED` and generic rights (measured):** the descriptor's answer is computed first (SeDebugPrivilege
included) and then judged whole: it fails with 5 when it contains a right outside the set; where the descriptor
itself grants only rights inside the set (Defender's engine without SeDebugPrivilege: 0x101000), it succeeds with
that mask. The generic rights always map outside the set and fail. A request is never narrowed.

### Handle transfers: Windows' handle model (C1, C2, aligned)

On Windows a handle carries the access granted when it was made; protection is checked when access is **granted**
(an open, a creation, a duplication that asks for more), not when a handle is passed on with the same or less access.
Draft 3's recipient rule on every transfer (Codex C1) went beyond that; draft 5 follows Windows (the owner's rule),
and closes Codex's real concern, handles reaching processes **without any check where Windows checks**, by making
every granting path check:

`protection_permits( target, access, holder )`, where `target` is the protected process (or the process owning a
protected thread), `access` the **final mapped mask** being granted, and `holder` the process that will hold it: true
if `target` is unprotected, or `holder` dominates `target`, or `access` lies within `target`'s allowed set plus, when
`holder` is `target`'s recorded creator, `PROCESS_TERMINATE` / `THREAD_TERMINATE`.

- **Opens** (`check_object_access()`): for the caller (`current->process`, never the impersonated token's owner),
  after the descriptor and the SeDebugPrivilege shortcut have produced the mask; the predicate judges the mask.
- **Creation**: the creator's handles get the allowed set plus the creator's rights (measured).
- **`DuplicateHandle` asking for more access** than the source handle holds: checked, as Wine already does for growth
  with both the caller's and the destination's token, now with the predicate for both processes.
- **Duplication with the same or less access, and inheritance** (both implementations, standard handles): **passed on
  as Windows passes them**, without a new check. A process that holds a handle may give it away, as on Windows. A
  process with `PROCESS_DUP_HANDLE` on a creator can take the creator's handles, as on Windows, where
  `PROCESS_DUP_HANDLE` on a process is control of that process. (Windows' behaviour for these two paths with a
  protected target is unmeasured: the elevated probe did not run; this follows Windows' general handle model.)
- **The unchecked allocators** (`alloc_handle_no_access_check()` and the entry-level allocator) may only receive a mask
  that a granting path above already checked; the implementation audit (below) lists every caller.
- **`DUPLICATE_MAKE_GLOBAL`** (a Wine extension with no Windows counterpart: a handle with no holder, usable by every
  process) is refused for process and thread handles whose target is protected. Kept because the Windows guarantee is
  per holder, and a global handle has none (section 6a).
- **Debug-event handles, X3 remote objects, the launch and sysrun paths**: the predicate for the process that receives
  the newly granted handle.

### Debugging (C3, aligned)

On Windows, debugging a process means holding handles that the protection rule refuses to non-dominating callers
(`PROCESS_VM_READ`, `PROCESS_VM_WRITE`, `THREAD_GET_CONTEXT`, `THREAD_SET_CONTEXT`..., measured above), so only a
dominating process can debug a protected one. Wine applies that same rule to every way a debugger can attach:

- `DebugActiveProcess` / `NtDebugActiveProcess` on a protected process: allowed only if the caller dominates it.
- **Creation with a debugger** (an explicit `DEBUG_PROCESS`/`DEBUG_ONLY_THIS_PROCESS`, a debug port attribute, or the
  inherited debugger, `parent->debug_obj` with `parent->debug_children`, `server/process.c` near lines 1754-1763): the
  debug object is attached only if the process that debugs through it (the debug object's creator) dominates the new
  protected process. Otherwise an explicit request fails with 5, and an **inherited** debugger is simply not attached
  to the protected child (the parent stays debugged; the child runs undebugged), which keeps a debugged program able
  to start protected services. Windows' exact answers for these creation cases are unmeasured (the elevated probe did
  not run).
- `get_process_debug_info` (near line 1965), Wine's backing for `ProcessDebugObjectHandle` and `ProcessDebugFlags`:
  requires `PROCESS_QUERY_INFORMATION`, as Windows' `NtQueryInformationProcess` does for those classes (Wine asks only
  for `QUERY_LIMITED` today, a stock difference fixed for every process, protected or not). A non-dominating caller
  never holds that right on a protected process (measured), so it gets no debug object.
- Debug-event handles go to the debugger, which dominates by the rules above.

### Jobs (C4, aligned)

On Windows, putting a process into a job needs `PROCESS_SET_QUOTA` and `PROCESS_TERMINATE` on it, and a job holder may
then terminate every member. Measured: a non-dominating caller holds both rights on a PP or PPL **Windows**-signer (and
App) process, and neither on an Antimalware, Lsa or WinTcb process (the creator holds `TERMINATE` but not
`SET_QUOTA`). Draft 3's "never in a job" went beyond Windows; draft 5 applies Windows' assignment rule to every path
by which Wine puts a process into a job:

- `AssignProcessToJobObject`: the handle must carry `SET_QUOTA | TERMINATE`, granted by the protection rule.
- **Creation** (inherited job, `PROC_THREAD_ATTRIBUTE_JOB_LIST`, `server/process.c` near lines 1595-1603 and
  1704-1722): the new protected process joins a job only if its creator would be allowed to assign it, that is, if the
  creator holds or could get `SET_QUOTA | TERMINATE` on it (it dominates it, or the child's signer row grants them).
  Otherwise an inherited job is left as with `CREATE_BREAKAWAY_FROM_JOB` and an explicit job list fails with 5.
  Windows' answers here are unmeasured.
- Once a protected process is in a job, the job works as on Windows: `TerminateJobObject`, kill-on-close
  (`terminate_job()`, near line 2477), limits and notifications reach it. That is safe for the same reason as on
  Windows: it could only join through a party allowed to terminate it.

### Memory, context, injection and the rest

All of these need a right a non-dominating caller never gets (measured: `ReadProcessMemory` through limited handles,
the creator's included, fails with 5; `ProcessDebugPort` gives `STATUS_ACCESS_DENIED`). Each server request re-checks
because Wine has extra paths:

| Operation | Needs | Wine path to check |
|---|---|---|
| `ReadProcessMemory` / `WriteProcessMemory` / `VirtualQueryEx` / `VirtualAllocEx` / `VirtualProtectEx` | `VM_READ` / `VM_WRITE` / `VM_OPERATION` / `QUERY_INFORMATION` | `read_process_memory`, `write_process_memory`, the APC-based remote virtual calls |
| `CreateRemoteThread(Ex)`, `NtCreateThreadEx` into it, `QueueUserAPC` | `CREATE_THREAD`, `THREAD_SET_CONTEXT` | `new_thread` with a remote process, `queue_apc` |
| `Get/SetThreadContext` | `THREAD_GET_CONTEXT` / `SET_CONTEXT` | `get_thread_context`, `set_thread_context` |
| Hooks, AppInit DLLs | | as on Windows: they load DLLs, and every DLL mapped into a protected process is judged at the map (section 3), so an unsigned hook or AppInit DLL fails to load there |
| `NtSetInformationProcess` | `SET_INFORMATION` or `SET_LIMITED` | `set_process_info`: only the limited classes with a limited handle |
| `TerminateProcess` / `TerminateThread`, `SuspendThread`, `NtSuspendProcess` | per set | `terminate_process`, `terminate_thread`, `suspend_thread`, process suspend |
| Console control events | none | unchanged: Wine's server delivers them (`server/request.c` near line 879); protected services have no console |
| Creation with a protected **parent** attribute | `PROCESS_CREATE_PROCESS` on the parent | refused at the handle |
| `NtQuerySystemInformation` process lists, toolhelp | none | protected processes stay visible (measured) |

**The implementation audit (C15)**: before P1 lands, list every server request that takes a process or thread
handle or object (`server/process.c`, `thread.c`, `debugger.c`, `handle.c`, `token.c`, the X3/X4 and sysrun files)
and every Unix loader path in ntdll, with the check each one gets; the list goes into the code review and a suite
row checks a sample of each class. The actual ordering of the SeDebugPrivilege shortcut and `MAXIMUM_ALLOWED` in
`check_object_access()` is verified there against the source, not assumed.

### Linux backing: one uid, Landlock signal scoping, seccomp, placement and the launch invariant

The server's rule is only as good as the Linux boundary under it. A Linux account can `ptrace`, read
`/proc/<pid>/mem` and `fd`, send signals, `prlimit` and `sched_setaffinity` any process of the same uid (signals need
nothing more than the same uid: Codex C9), and write files the process maps.

**Why not separate accounts (S1, the reviewer on draft 3).** Every per-account design (R5's two, draft 3's five)
breaks the server's own control of its clients: session 0's server signals them (`SIGUSR1` for APCs, suspend and
thread context, `server/thread.c` near lines 946, 1587, 1604; `SIGQUIT` to kill, near line 1766; all through
`send_thread_signal`/`tgkill`, `server/ptrace.c` near line 253) and reads and writes their memory through
`/proc/<pid>/mem` (`server/ptrace.c` near lines 363, 398). Linux does not let `session0_user` signal another uid
without `CAP_KILL`; giving the server `CAP_KILL` makes it root-equivalent (owner 2026-11-24: session 0 is not), a
saved uid lets everyone signal, and a root relay is too slow for APCs. **Draft 3's C9 proposal is withdrawn.**

**The design: one uid, Landlock signal scoping, seccomp, non-dumpable** (the reviewer's proposal, tested before
being written in):

- **One Linux account, `session0_user`**, for every session 0 client, protected or not. The server and the native
  helper are the only session 0 processes outside a Landlock domain.
- **Only the signal scope is used.** The ruleset handles no filesystem access, no network access and no
  abstract-socket scope, so files, sockets, named pipes, RPC and COM between session 0 processes are unchanged
  (section 6b).
- **Every session 0 client runs in a Landlock domain with `LANDLOCK_SCOPE_SIGNAL`** from launch: the launcher
  (section 2's launch invariant: the helper, or the small native launcher that starts session 0's first clients)
  sets `PR_SET_NO_NEW_PRIVS`, creates a ruleset whose only content is the signal scope, and calls
  `landlock_restrict_self` before `execve`. Domains survive `execve` and are inherited by every descendant; no
  process can leave one. So no Windows code in session 0 ever runs outside a domain.
- **Each protected process gets its own new domain**, created by the helper at its launch (the helper is outside any
  domain, so the new domain is not nested in a less-protected one). Unprotected clients sit in other domains.
  A process in a domain cannot signal any process outside its domain or its nested domains (measured below), so no
  unprotected client, and no lower-protected process, can signal a protected process; protected processes of
  different values cannot signal each other either (stricter than Windows' dominance, which does not reach Linux
  signals anyway). **The server, outside every domain, signals everyone** (measured).
- **Non-dumpable** (launch invariant, below) closes `ptrace`, `/proc/<pid>/mem`, `fd` and `environ` for the same uid;
  Landlock also refuses `ptrace` from inside a domain to a process outside it.
- **A small seccomp filter in every unprotected client** (installed by the same launcher, also inherited and
  irreversible) for what Landlock's scope does not cover, measured below to cross domains: `prlimit64`,
  `sched_setaffinity`, `sched_setscheduler`, `sched_setparam`, `sched_setattr`, `setpriority` and `ioprio_set` only
  with pid/who 0 (self); `process_vm_readv`/`writev`, `kcmp`, `process_madvise`, `process_mrelease`, `migrate_pages`
  and `move_pages` refused for other pids. **Wine's own cross-process versions of these all go through the
  server**, which is outside every domain and unfiltered (section 6b gives the code paths: `SetPriorityClass` and
  thread priorities end in `setpriority` on the target thread's tid in `server/thread.c` near line 224, affinity in
  `sched_setaffinity` near line 775; ntdll's own Unix code calls only `setrlimit` on itself, `sched_yield` and
  `sched_getcpu`); the P5 audit repeats the search over every Unix library.
- **The server checks it at every session 0 connection**: `/proc/<pid>/status` shows `NoNewPrivs: 1` and
  `Seccomp: 2` (filter mode) for an unprotected client, set only by the launcher; a client without them is refused.
  (Landlock domains are not visible in `/proc`; the seccomp filter installed in the same launcher step is the proof
  the launcher ran.) Protected processes are checked by the admission record instead (section 3).
- **No protected admission on a kernel without the signal scope** (C13): the server asks
  `landlock_create_ruleset(NULL, 0, LANDLOCK_CREATE_RULESET_VERSION)` at start; ABI below 6 means protection is
  refused (577) for the server's lifetime, with one log line.

**Measured (2026-11-30, probe `llscope.c`, run as `nobody` in wexgpo2, WSL kernel 6.18.33, Landlock ABI 7; one uid
throughout):**

| From | To | `kill` (0 and `SIGUSR1`), `tgkill`, `pidfd_send_signal` | `prlimit`, `sched_setaffinity`, `setpriority` |
|---|---|---|---|
| outside any domain (the server's position) | outside any domain | allowed | allowed |
| a domain | outside any domain | **EPERM** | allowed |
| outside any domain | a domain (a protected process) | **allowed** | allowed |
| a sibling domain | a domain | **EPERM** | **allowed** (hence the seccomp filter) |
| an outer domain | a domain nested in it | allowed | allowed |
| a domain | the same domain (a child that inherited it) | allowed | allowed |
| a nested domain | its outer domain, or a cousin domain | **EPERM** | |
| kernel-generated `SIGCHLD` from a domain | its parent outside any domain | delivered | |

`ptrace`, `process_vm_readv` and `/proc/<pid>/mem` were refused in every row, including outside any domain, because
the host kernel runs Yama at `ptrace_scope` 1 (a global setting of the shared WSL kernel, not changed for the probe);
those rows therefore show Yama, not Landlock, and the design relies on non-dumpable for them. **Debian 13's own
kernel** (`linux-image-6.12.117+deb13-amd64`, its packaged config read without installing it) has
`CONFIG_SECURITY_LANDLOCK=y`, `landlock` first in `CONFIG_LSM`, `CONFIG_SECCOMP_FILTER=y` and Yama; the signal scope
is Landlock ABI 6, which Linux 6.12 introduced. The probe ran on WSL's 6.18, not on 6.12 itself: the suite's first
`s0_protect` row repeats it on the image's kernel.

**Placement (C8): every child goes through a placement rule.** A protected process's children inherit its domain,
so an unprotected child must not be its descendant in Linux terms:

- protected child (`SAME` or a dominated level): launched by the helper into a new domain of its own;
- **unprotected child** of a protected process, `CreateProcessAsUser` and protection downgrades included: launched by
  the native helper (outside any domain) into a new unprotected domain with the seccomp filter, with no inherited
  descriptors beyond the Windows handles the server passes;
- ntdll's direct `fork`/`exec` paths (`fork_and_exec`, Unix programs started from Windows code) are refused in a
  protected process; every launch is the helper's.

**The launch invariant (C10, D1).** Non-dumpability set late by ntdll is not enough: `execve` resets it, and native
loader code runs before any Windows code (`server/process.c` notes this near line 1400). So:

1. The server creates an **admission record** (section 3) and asks the native helper to launch.
2. The helper forks, stays `session0_user` (it drops to it if it runs with more), sets `PR_SET_NO_NEW_PRIVS`, creates
   the new Landlock domain (and, for an unprotected child, installs the seccomp filter), closes every descriptor except
   the server connection it was given, and `execve`s **Wine's root-owned loader** with a **server-built
   environment**: none of `LD_*`, `WINEDLLPATH`, `WINEDLLOVERRIDES`, `WINELOADER`, `WINEPREFIX` from the creator, no
   creator cwd; only the Windows command line and the Windows environment block pass, as data (D1).
3. The loader's first action, before mapping ntdll or any library, is `prctl(PR_SET_DUMPABLE, 0)`; nothing in a
   protected process `execve`s again (Wine's preloader re-exec happens before step 3 or not at all; the design picks
   the order in P2 and the suite checks it).
4. At its server connection the server checks the peer: `session0_user`, a pidfd pin, the admission cookie, and
   **`/proc/<pid>` owned by root** (the kernel makes a non-dumpable process's `/proc` entries root-owned), before it
   accepts the connection as the admitted process. A failure kills the half-started process; there is no fallback to
   an unprotected launch (C13).
5. Protected processes never change credentials afterwards.

Between steps 2 and 3 the new process is already in its own domain, so no other client can signal it; it is
dumpable for those instructions, which is why only root-owned code runs there.

**Files.** The sealed snapshot (section 3) means files writable by `session0_user` do not matter for native images;
builtins and the loader are root-owned.

**Ordering (R4, C13).** No real protected admission exists until the Landlock/seccomp launch of every session 0
client, the helper's launch invariant and the image policy with `wexci` are all in place, on a kernel with Landlock
ABI 6, **including in `WINE_EXPERIMENTAL` builds**: the environment gate limits
availability, it does not supply the boundary. Before that, protection exists only as P1's simulated protection in
dedicated test binaries (a lab `-D` flag, never in shipped builds).

**What stays open, by the owner's scope:** root, anyone who can run an unconstrained process as `session0_user` by
Linux means (a login or a `su` to it: it is not a login account), kernel bugs in Landlock or seccomp, the native
helper's own bugs, and a session 0 server bug that lets a program steer it. Not open: user sessions' processes (other
uids, no `CAP_KILL`).

### Cross-server: X1 holders, X3/X4 remote processes, the session links

- **Process and thread objects never cross to a user's server for session 0's processes** (M3's first rule; the owner
  refuses the kind in session 0 itself, X3). This design adds a test.
- **Session 0 opening a session's process** (X3/X4) is unaffected: no process in a user session is protected.
- **X1's synchronisation objects and X5's sections**: protection covers process and thread objects only; a named
  object a protected process uses is protected by its descriptor alone. **Such objects are untrusted input to the
  protected process** (C14): a descriptor does not stop SYSTEM or an administrator, so a protected program keeps its
  executable and control state private (unnamed sections, private memory) and treats every named object, shared
  memory, COM activation and configuration it consumes as hostile input. The snapshot sections that back its images
  are never named and never handed to a link.
- **The session links refuse** any frame that would create or address a protected process outside session 0: B216's
  `WEX_X_LAUNCH` refuses `CREATE_PROTECTED_PROCESS` and the protection attribute in session 0 before anything is sent;
  the user's server refuses a launch request that carries them. The X0 consent broker and the elevation paths never
  start protected processes.
- **A session's system role** is a user session's process: no protection; its requests are forwarded to session 0's
  SCM.

## 3. Image and DLL policy

Windows: the image and every DLL it loads must be signed at or above the process's signer level; protected
antimalware services need SHA-256 page-hash signing, non-Windows DLLs signed with the same registered certificate,
catalog signing allowed for third parties, and the script engines blocked. Measured: Windows does not let an
arbitrary system program run protected (`PING.EXE` refused at every level, elevated too). Wine has no
code-integrity check today.

### The levels an image can earn

| Image | As the **program** (main image) | As a **DLL** | Decided by |
|---|---|---|---|
| **Eligible builtin program**: a Wine builtin EXE (the "Wine builtin DLL" marker), Wine's own file (under Wine's installed library directory; root-owned; not writable by group or others; every parent directory the same) **and listed** in the eligibility list | its listed level, for the callers its mode allows | | the server: header, `fstat` of the mapping's fd, the list |
| Any other Wine builtin program (`cmd.exe`, `reg.exe`, `taskkill.exe`, `rundll32.exe`, ...) | nothing (577) | | the server |
| Any Wine builtin DLL (same file conditions) | | up to WinTcb | the server |
| A Wine placeholder (fake) DLL in the machine root's `system32` | | nothing itself; the loader maps the builtin it names | |
| **Native PE signed by a registered antimalware signer** | up to Antimalware | up to Antimalware | `wexci`, **capped by the server** |
| Native PE with any other Authenticode signature | nothing | at most Authenticode, which no Wine level accepts | `wexci` |
| Unsigned or not verifying | 577 | `STATUS_INVALID_IMAGE_HASH` | |

**The eligibility list (D3)**, `/etc/wineexplorer/protected-programs.conf`, root-owned, shipped by the WineExplorer
package; each entry: the builtin program, its level, and its **mode**:

- `server`: started only by session 0's server itself (the SCM, `services.exe`, WinTcb-light);
- `scm`: started only by the SCM as a service (`wexci.exe` at Windows-light, Wine's LSA-like service at Lsa-light);
- `elevated`: may also be created by an elevated administrator or SYSTEM.

Each entry is a **reviewed launch contract** (C14): the program's accepted command lines and environment, and the
extension points it has (none, for these three: no plug-in DLLs, scripts or COM servers loaded by name from
configuration). A new entry is a reviewed change. **The registered antimalware signers**,
`/etc/wineexplorer/protected-signers.d/*.conf` (written by the vendor's Debian package or the Linux administrator),
also root-owned, never in the registry. `InstallELAMCertificateInfo` returns `ERROR_NOT_SUPPORTED`.

**The script engines** (`jscript.dll`, `jscript9.dll`, `vbscript.dll`, `scrobj.dll`, `scrrun.dll`) are refused in
**Antimalware** processes, as Microsoft documents for protected antimalware services, by **identity**, not file name
(C14): Wine's builtin modules of those names wherever they load from (a copy or a rename is not builtin and fails as
unsigned), and a native module whose export directory names one of the five. Draft 3 refused them at every level
(R3, because builtins earned up to WinTcb by location); with the eligibility list only reviewed programs run at the
builtin levels, so draft 5 follows Microsoft's documented scope (the owner's rule). The reviewer may want R3 back if a
listed program could be steered into loading a script engine.

**Loader inputs.** Image File Execution Options (`GlobalFlag`, `VerifierDlls`), `AppInit_DLLs` and shims can only
choose **which** DLL is mapped; every mapped file is still judged at the map (below), so an unsigned choice fails as
it does on Windows, with no separate rule. IFEO `Debugger` redirects the creator's launch to a debugger, which then
asks for the protected child under a debug object: the debugging rule decides (section 2). **Wine's own overrides,
which have no Windows counterpart** (`DllOverrides` and code-loading `AppDefaults` in the registry, and
`WINEDLLOVERRIDES`, also stripped by D1), are ignored in protected processes (D2): they switch builtin and native
loading in ways Windows' loader has no equivalent for (section 6a).

**Best effort, said plainly:** no revocation checks; the machine's trust roots are session 0's store; page hashes are
checked at load, not per page fault; the policy trusts code that verified: a signed DLL with a bug, or one that maps
unsigned code itself (a raw `mmap` from inside cannot be stopped), defeats it, as a vulnerable signed DLL does on
Windows.

### Where the check runs: complete mediation of loading (C5, C6)

- **PE image views: the server.** `map_image_view` (`server/mapping.c` near line 1964) refuses
  (`STATUS_INVALID_IMAGE_HASH`) an image view in a protected process whose mapping does not carry a signing level at
  or above the process's signer (for the main image, the program level). The level is stored on the mapping object at
  `create_mapping` with `SEC_IMAGE`.
- **`map_builtin_view`** (near line 2025) takes client-supplied image metadata without a mapping object: **refused in
  protected processes**. A protected process loads builtins only through server mapping objects, which the server
  classifies. If the P2 audit finds a startup path that needs it, that path gets a server-side mapping object
  instead.
- **Ordinary (non-image) section views** with execute access in a protected process: **allowed, as on Windows**,
  where protection checks image sections only and protected processes may run dynamic code; the documented
  limitation above covers it. Draft 3's refusal of file-backed executable views is dropped.
- **Writable shared image sections (C5).** On Windows every process that maps the same image shares its shared
  sections, protected or not; Wine does the same: a protected process may load an image with shared sections, and
  they are shared with the other processes that map that image. Wine keeps them in a separate temporary backing file
  reused by source-file identity (`server/mapping.c` near lines 543-550, 660-727, 1899); for a native image the
  protected process maps the sealed snapshot (below), so its shared sections are shared among the processes that map
  that snapshot. Draft 3's refusal is dropped. The one Wine-specific point kept: the backing file is opened only by
  the server and handed to mapping processes as their view, never as a writable handle to any other process
  (section 6a).
- **The snapshot.** For a protected caller (and for the main image of a protected admission), `create_mapping` of a
  native image backs the mapping with a **sealed copy** (`memfd_create`, copy, `F_SEAL_WRITE | F_SEAL_GROW |
  F_SEAL_SHRINK`); the level is computed over the copy. Builtins need no copy (root-owned).
- **Unix libraries and the bootstrap (C6, D1).** The helper execs only Wine's root-owned loader with the sanitised
  environment; ntdll's `.so`, every Unix library of a builtin module, and their dependencies resolve only from
  root-owned directories (Wine's library directory and the system's), each file root-owned and not writable by group
  or others; `LD_PRELOAD`, `LD_LIBRARY_PATH` and `WINEDLLPATH` do not exist in the child's environment (D1). ntdll
  checks each `.so` it `dlopen`s against those rules in a protected process.

### Admission binds the image to the process (C7)

A protected process is admitted through a **server-owned admission record**, created when the server accepts the
creation request, holding: the main image's **mapping object** (the sealed snapshot or the classified builtin), the
resolved `PS_PROTECTION` (`SAME` resolved from the creator), the recorded creator, the helper
launch's identity, and a one-time cookie passed to the helper with the server connection. The child's first server
connection presents the cookie; the server checks the peer as in section 2's launch invariant, binds the record to
that process, **consumes it once**, and at `init_process_done` requires that the main image the process mapped is
that exact mapping object. Any mismatch kills the process and fails the creation (577). Neither a client-reported
verification nor a path name is trusted.

### `wexci`: the code-integrity service (R2, C12)

- An eligible builtin, **PPL Windows** (R2), mode `scm` (D3: started only as a service), in its own Landlock domain,
  single-purpose.
- **Registration (C12):** only the process whose admission record says "code integrity" may register, and **one at a
  time**: a registration carries a generation number; a new `wexci` may register only after the previous one ended,
  and every outstanding request of an older generation fails (577).
- **Requests and replies:** the server sends the sealed snapshot's fd, a request id and the generation; a reply is
  accepted only from the registered process, for a pending request id of the current generation, about that snapshot.
  Deadline 10 s, then 577.
- **The server caps the answer (C12):** whatever `wexci` replies, a native image never earns more than Antimalware,
  and Antimalware only when its leaf certificate's thumbprint (sent back with the reply and re-checked by the server
  against the root-owned signer list) is registered. A compromised `wexci` can therefore certify a native image at
  Antimalware at worst, never a builtin-only level.
- **Its risk:** `wexci`'s parsers (PKCS#7, ASN.1, X.509, the PE hash) see attacker-chosen input; a parser bug is code
  execution in `wexci`. Running at PPL Windows, in its own Landlock domain, under the server's cap, such a compromise
  can mislabel native images up to Antimalware and nothing more; it cannot signal Lsa or WinTcb processes (other
  domains) or open them (not dominated). Mitigations: one request at a time, restart every N requests, answers logged with the
  image hash, fuzzing in P3's tests.

## 4. Query surfaces

| Surface | Today (02a65bd0) | Design |
|---|---|---|
| `NtQueryInformationProcess(ProcessProtectionInformation)` (61), one byte | not handled | the `PS_PROTECTION` byte from the server; needs `QUERY_LIMITED` (measured); 0 for unprotected; length 1 exactly; Wine never sets the audit bit |
| `PROCESS_EXTENDED_BASIC_INFORMATION` flags | B207: `IsProtectedProcess`, `IsSecureProcess` 0 | `IsProtectedProcess` = type ≠ 0, PP and PPL (measured: 0x1 on every protected process, 0 on audit-only `lsass`); `IsSecureProcess` stays 0 |
| `GetProcessInformation(ProcessProtectionLevelInfo)` | not handled | the byte mapped to `PROTECTION_LEVEL_*` (measured for 1-4, 7, 8, 0x61 → 0, 0x72 → 5), `NONE` for 0; size 4 (other sizes to measure) |
| PEB `IsProtectedProcess`, `IsProtectedProcessLight` | 0 | set at process start from the server's answer |
| `QueryServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)` | not handled | the SCM's stored value |
| `ProcessImageFileName`, `ProcessBasicInformation`, times, WoW64, session | work with `QUERY_LIMITED` | unchanged (measured) |
| `ProcessDebugPort` and other `QUERY_INFORMATION` classes | | `STATUS_ACCESS_DENIED` at the handle (measured) |

In user sessions every surface answers "unprotected".

## 5. How B206's refusal changes

| Request | Today (B206) | After this design |
|---|---|---|
| Any protection request outside session 0 | 577 | 577, or 5 when the image has a certificate directory (section 6) |
| Unelevated caller in session 0 | 577 | 577 / 5, the same split |
| Elevated administrator or SYSTEM in session 0, an `elevated`-mode program or a registered antimalware image | 577 | the protected process |
| The SCM starting a service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 and a registered signer | (no such config) | PPL Antimalware, in its own domain |
| The SCM starting an `scm`-mode builtin service at level 1, 2 or 4 | (no such config) | PP / PPL Windows or PPL Lsa, in its own domain |
| A protected process, `SAME`, or a dominated level | 577 | runs at that level, in its own domain |
| Image that does not reach the level, a non-listed builtin program, a mode that does not allow the caller | 577 | 577 |
| A debugged creator (inherited debugger) | 577 | the child starts, undebugged (unmeasured on Windows) |
| An explicit debugger, or an explicit job list, not dominating / not allowed to assign | 577 | 5 (unmeasured on Windows) |
| Entitled caller, levels 5-8 | 577 | 577 (no Wine image reaches them, as measured for 0, 5, 6) |
| `SAME` from an unprotected caller | ordinary process | unchanged (measured; resolved in the server) |
| Attribute without the flag, unknown level, `NONE` | 87 | unchanged (measured) |
| Any request before the Landlock/seccomp launch, the launch invariant and `wexci` are in place, or on a kernel without Landlock ABI 6 (C13) | 577 | 577 (no real admission; experimental builds included) |

## 6. Error answers outside session 0

Measured: a caller who may not create protection gets 577 for an image Windows cannot verify at the level and 5 for
an embedded-signed one; image errors come first; nothing is started; `PROCESS_INFORMATION` is zeroed. In a user
session no caller may create protection, so Wine answers **5 when the image has a certificate directory
(`IMAGE_DIRECTORY_ENTRY_SECURITY` present and non-empty), 577 otherwise, with no verification outside session 0**.
This is **approximate**: an embedded signature that would not verify, or not reach the level, gets 5 where Windows
might give 577. It only chooses an error code.

## 6a. Alignment with Windows (the owner's rule)

Every rule earlier drafts marked as a Wine rule or stronger than Windows, and what draft 5 does with it.

| Rule | Windows | Wine (draft 5) | Reason |
|---|---|---|---|
| Trust-label ACE on protected services' keys (draft 4) | no trust label; Administrators or SYSTEM can write the key (measured) | **dropped**: Windows' descriptors | the owner's rule |
| Recipient check on same-access duplication and inheritance (draft 3, C1) | a handle keeps its access when passed on (handle model; the protected case unmeasured) | **dropped**: checked only where access is granted (open, creation, duplication asking for more) | aligned; every granting path checks, so no bypass of a Windows check remains |
| `DUPLICATE_MAKE_GLOBAL` refused for protected targets | no such feature | **kept** | a Wine extension: a handle with no holder would defeat the per-holder rule Windows enforces |
| No debug object ever (draft 3, C3) | debugging needs rights only a dominating process gets (measured); creation cases unmeasured | **aligned**: a debugger attaches only if it dominates; an inherited debugger is not attached to the protected child | Windows' access rule applied to Wine's attach paths |
| `get_process_debug_info` needing more than `QUERY_LIMITED` | `ProcessDebugObjectHandle` needs `PROCESS_QUERY_INFORMATION` | **aligned** for every process | a stock difference, fixed |
| Never in a job (draft 3, C4) | assignment needs `SET_QUOTA` and `TERMINATE` (measured per signer); members are terminated with the job | **aligned**: every join path needs those rights; jobs then work as on Windows | Windows' rule applied to Wine's creation-time joins |
| Shared writable image sections refused (draft 3, C5) | shared among all mappers | **dropped**: shared as on Windows; the backing file never handed out as a writable handle | aligned |
| File-backed executable views refused (draft 3) | not part of protection (dynamic code allowed) | **dropped** | aligned |
| Script engines refused at every level (R3) | documented for Antimalware | **aligned** to Antimalware | the owner's rule; R3 can return if the reviewer shows a listed program could load one |
| IFEO, AppInit, shims ignored (D2) | they only select DLLs; unsigned ones fail the signature check | **aligned**: no separate rule; the map check decides | Windows' mechanism |
| Wine's `DllOverrides`, `AppDefaults`, `WINEDLLOVERRIDES` ignored (D2) | no counterpart | **kept** | Wine-only loader switches |
| `map_builtin_view` refused in protected processes (C6) | no counterpart (images map from section objects) | **kept** | a Wine request that bypasses the server's image check |
| Unix libraries from root-owned directories only (C6) | no counterpart | **kept** | the Unix side of Wine's loader is code Windows does not have |
| Sealed snapshot of native images | a file mapped as an image cannot be opened for writing while mapped | **kept** | Linux lets a file change under a mapping; the snapshot gives Windows' guarantee |
| Server cap: native images at most Antimalware (C12) | code integrity is in the kernel; native images reach higher levels only with Microsoft's roots | **kept** | Wine's code integrity runs in a user-mode process (`wexci`); the cap stops a compromised `wexci` from claiming more than a native image can have |
| Admission record binding image and process (C7) | the kernel creates the process from the checked image section | **kept** | Wine's process start runs in the new process's own user-mode loader |
| Landlock signal scope, seccomp filter, non-dumpable, launch through the helper, placement of unprotected children (S1, C8, C10, D1) | the kernel refuses other processes' access to a protected process | **kept** | Linux grants a same-uid process signals, `ptrace` and `/proc` access that Windows' kernel denies; these restore the Windows result |
| No protected admission without Landlock ABI 6 (C13) | | **kept** | without the scope the Windows guarantee cannot be given |
| Eligibility list for builtin programs | only images signed for the level can run at it (catalog-signed system programs refused, measured) | **kept** | Wine's builtins carry no signatures; the list stands in for the signer EKUs |
| Destination check when duplication asks for more access | access check on the new access (details unmeasured) | **kept** as Wine's existing growth check (caller and destination), with the predicate | Wine's existing behaviour for growth |
| Creator rights to the actual creator, not an attribute-named parent | unmeasured | **kept** (Codex's answer) | the elevated probe did not run |

## 6b. What must keep working in session 0 (the owner's rule)

Protection changes behaviour only for requests whose target is a **protected** process or thread, and the sandbox
changes only Linux-level signals and a few scheduling calls between session 0 processes. Everything below must keep
working unchanged; section 8 has a suite row for each.

| Function | How Wine does it | Effect of this design |
|---|---|---|
| Start, stop, pause, continue, query, configure services | the SCM (now protected) over its pipe; services start through the native helper | none for unprotected services; the SCM's process starts go through the helper (each service launch is one helper round trip: the suite times it against today's start) |
| Services opening, terminating, suspending other unprotected processes | server requests (`open_process`, `terminate_process`, `server/process.c`; the server sends the signals, `server/ptrace.c` near line 253) | none: the target is unprotected; the server is outside every domain |
| `SetPriorityClass`, thread priorities, `SetProcessAffinityMask`, thread affinity on other processes | `NtSetInformationProcess`/`Thread` → server `set_process_info`/`set_thread_info` → `setpriority(PRIO_PROCESS, thread->unix_tid)` (`server/thread.c` near line 224) and `sched_setaffinity(thread->unix_tid)` (near line 775) | none: done by the server, not by the calling client, so the seccomp filter (pid 0 only) never sees them |
| Working-set and quota limits (`SetProcessWorkingSetSize`, `ProcessQuotaLimits`) | ntdll and the server record them; no Linux call on another pid | none |
| I/O priority (`ProcessIoPriority`, thread I/O priority) | stored; Wine calls no `ioprio_set` | none |
| Job objects (create, assign, limits, kill-on-close, completion ports) | server (`server/process.c` jobs) | none for unprotected members; protected members per section 2 |
| Administrators debugging unprotected services (`winedbg`, Visual Studio-style debuggers through the debug API) | server debug objects; the server reads memory through `/proc/<pid>/mem` and signals threads | none: the target is unprotected and the server is outside every domain. Not available: a native Linux debugger (`gdb`) started **from inside** session 0 attaching to another session 0 process (Landlock refuses `ptrace` across domains); Linux root keeps it |
| Service crash and recovery actions (restart, run a program, reboot) | the SCM | none: restarts go through the helper like any start |
| DLL services in `svchost.exe` | the SCM starts `svchost`, which loads service DLLs | none: `svchost` is unprotected, launched into its own unprotected domain with the seccomp filter |
| Interactive and desktop services, session 0 window stations | server objects, the session 0 desktop | none |
| RPC, COM, named pipes, ALPC, shared memory and events between services | server objects, file descriptors and Unix sockets | none: the Landlock ruleset has no filesystem, network or abstract-socket rules |
| Unix programs started by services (`start /unix`, helpers) | ntdll `fork_and_exec` | none for unprotected services (the child inherits their domain and filter); refused only inside protected processes |
| Console control events | server (`server/request.c` near line 879) | none |
| X0's session 0 sections (`s0_base`, `s0_xproc`, `s0_xsync`, `s0_xsync_ntsync`, `s0_xsection`, `s0_wts`, `s0_userlaunch`, the GPO lab) | as documented in `docs/SESSION0_CROSS_SERVER.md` | none intended; each runs unchanged with the sandbox on (section 8) |

What does change, as on Windows: protected processes refuse the rights in section 2 to non-dominating callers (task
managers and WMI see them with `QUERY_LIMITED` only), administrators cannot debug or inject into the SCM or a
protected service, and a running protected service cannot be stopped or reconfigured by unprotected callers.

## 7. Implementation outline (for after sign-off)

1. **P1 server core**: `PS_PROTECTION` on `struct process`, the dominance function, the measured sets, the creator
   record, the predicate on every granting path, `DUPLICATE_MAKE_GLOBAL`, debug and job rules (aligned), the query
   classes, PEB bits, `GetProcessInformation`, kernelbase/ntdll carrying the raw level. The implementation audit
   (C15). Protection only simulated, in dedicated test binaries (lab `-D` flag).
2. **P2 image policy and admission**: builtin classification, eligibility list and modes, sealed snapshot,
   `map_image_view` enforcement, `map_builtin_view` refusal, Wine's own overrides ignored (D2), the admission
   record, error answers.
3. **P3 `wexci`** (PPL Windows), registration generations, the server's cap, the signer files, fuzzing.
4. **P5 Landlock and seccomp at client launch** (S1): the launcher for session 0's first clients and the native
   helper put every session 0 client in a signal-scoped domain and every unprotected one under the seccomp filter;
   the server's connection check (`NoNewPrivs`, `Seccomp: 2`) and its ABI check; the launch invariant (D1),
   placement of unprotected children (C8), the `/proc` ownership check.
5. **P4 SCM**: protected `services.exe`, `SERVICE_CONFIG_LAUNCH_PROTECTED`, the stored-state registry rule, the
   protected-service restrictions.

**No real protected admission before P2, P3 and P5 are all in, and never on a kernel without Landlock ABI 6** (C13);
P4 after P5 (R4). STOCK_CHANGES lists the
stock parts; protocol numbers from session 0.

## 8. Test plan

### Wine conformance tests (stock, run on Windows too)

`dlls/kernel32/tests/process.c` (`test_ProtectedProcess`, extending B206's) and `dlls/ntdll/tests/info.c`:

- Query classes on self and an unprotected child (class 61, `ProcessProtectionLevelInfo`, extended flags).
- On Windows, where a protected target can be opened: byte, level and `IsProtectedProcess` agree; every process and
  thread right alone, `MAXIMUM_ALLOWED`, generic rights, duplication. On Wine the same assertions run against the
  simulated protected process of P1, one per signer row Wine uses.
- Creation: unsigned image, every level, with and without the flag, `SAME` and `NONE`, `CREATE_SUSPENDED`; the 577/5
  split unelevated.
- 64-bit and 32-bit (WoW64) builds; a 32-bit caller on a 64-bit target and the reverse.

### Suite sections (WineExplorer, normal suite, after `s0_base`)

`s0_protect` (a probe `scripts/pp-probe.c`, 64- and 32-bit; real admission only once P2, P3, P5 are in):

- **Positive**: a lab antimalware test service (level 3, test signer registered in the lab's signer file) starts
  protected in its own domain; its `SAME` child likewise; an `scm`-mode builtin test service at level 2; an
  `elevated`-mode builtin test program created by an elevated administrator; the SCM itself reads 0x61; the creator
  holds `PROCESS_TERMINATE` and `THREAD_TERMINATE`; queries through limited
  handles.
- **Access, from a separate unprotected session 0 process as SYSTEM with SeDebugPrivilege and as an elevated
  administrator, for each signer row Wine uses**: every right alone, `MAXIMUM_ALLOWED`, generic rights;
  `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`, `CreateRemoteThread`, `QueueUserAPC`,
  `Get/SetThreadContext`, `DebugActiveProcess`, `get_process_debug_info`, `TerminateProcess` (by row),
  `SuspendThread` (by row); an impersonating caller.
- **Transfer paths (C1, C2, aligned)**: the creator duplicates its `TERMINATE` handle to another process with the
  same access → allowed, and the receiver can terminate (as Windows' handle model); duplication asking for more →
  refused for a non-dominating destination; inheritance passes the handle unchanged; opening the protected process
  directly from the receiver → the allowed set only; `DUPLICATE_MAKE_GLOBAL` → refused.
- **Debug and jobs (C3, C4, aligned)**: an explicit `DEBUG_PROCESS` creation by a non-dominating creator → 5; a
  debugged parent with `debug_children` creating a protected child → the child runs, undebugged, and the debugger gets
  no event for it; `NtQueryInformationProcess(ProcessDebugObjectHandle)` with a `QUERY_LIMITED` handle →
  `STATUS_ACCESS_DENIED` (for unprotected targets too); `AssignProcessToJobObject` on a Windows-row protected process by
  a caller holding `SET_QUOTA | TERMINATE` → joins, and `TerminateJobObject` ends it; on an Antimalware process → 5; a
  creator inside a job creating an Antimalware child → the child is not in the job and survives kill-on-close; a
  creator inside a job creating a Windows-row child → the child joins.
- **Image (C6, D2)**: unsigned exe (577); an unregistered signer at level 3 (577); a registered exe loading an
  unsigned DLL; each script engine in an Antimalware process and a renamed copy (refused); a non-listed builtin
  program; an `scm`-mode program created by an administrator (577); an image with a shared writable section (loads;
  the section is shared with another process mapping the same file); an executable view of a file-backed data
  section (allowed); a `map_builtin_view` request from a protected process (refused); IFEO `VerifierDlls` and
  `AppInit_DLLs` naming unsigned DLLs (the DLL fails to load, the process runs); a `DllOverrides` entry (without
  effect); the exe rewritten on disk after start; a builtin copied to a `session0_user`-writable path.
- **Kernel (S1)**: the first row repeats `llscope.c` on the image's own kernel (Debian 13, 6.12): Landlock ABI 6 or
  later, a domain cannot signal outside it, the unsandboxed side can signal in, siblings cannot signal each other,
  `prlimit`/`sched_setaffinity`/`setpriority` cross domains without the seccomp filter and fail with it. Every later
  row depends on it.
- **Launch and isolation (C8, C10, S1, D1)**: `LD_PRELOAD`, `LD_LIBRARY_PATH`, `WINEDLLPATH`, `WINEDLLOVERRIDES` and
  a creator cwd set by the creator do not reach the protected child; its `/proc/<pid>` is root-owned from its first
  server request; every session 0 client shows `NoNewPrivs: 1` and (unprotected) `Seccomp: 2`, and a client started
  without the launcher is refused at connection; from an unprotected session 0 client, raw `kill`, `tgkill`,
  `pidfd_send_signal`, `ptrace`, `process_vm_readv`, `/proc/<pid>/mem`, `prlimit`, `sched_setaffinity` and
  `setpriority` against a protected process all fail; from `wexci` the same against an Lsa or WinTcb process fail;
  **the server's own signals still work** on protected processes (an APC queued by a dominating caller runs,
  `SuspendThread` by an allowed caller suspends, termination by the creator ends it); an unprotected child of a
  protected process is in an unprotected domain under the filter; a helper failure refuses the creation (no
  fallback); on a kernel reporting Landlock ABI below 6 (a lab boot parameter `lsm=` without landlock) every
  protected request is 577.
- **SCM (C11)**: session 0's SCM reads 0x61; `ChangeServiceConfig(2)`, `ControlService` stop, `DeleteService`,
  `SetServiceObjectSecurity` on a running protected service from an unprotected caller → refused; the service
  lowering its own level → allowed; an administrator writing `LaunchProtected` 0 to the key directly → succeeds, as on
  Windows, and the service starts unprotected at its next start.
- **Services keep working (section 6b)**: with the sandbox on, start/stop/pause/continue/query of unprotected
  services; a service opening, suspending and terminating another unprotected process; `SetPriorityClass`, thread
  priority, `SetProcessAffinityMask`, `SetProcessWorkingSetSize` on another process (each takes effect: the target's
  nice value and affinity read from `/proc`); job assignment, limits and kill-on-close for unprotected processes;
  `winedbg` attaching to an unprotected service as an administrator; a crashing service restarted by its recovery
  action; a DLL service in `svchost`; RPC, COM and a named pipe between two services; a service starting a Unix
  program; a service launch through the helper timed against the same launch today.
- **Existing sections unchanged**: `s0_base`, `s0_xproc`, `s0_xsync`, `s0_xsync_ntsync`, `s0_xsection`, `s0_wts`,
  `s0_userlaunch` and the GPO lab pass with the sandbox and the protected SCM on, with no edits to their checks.
- **Scope**: user session processes asking for every level and `SAME` (577 / 5, nothing started), a session's system
  role, B216's launch with protection, a user's server opening session 0's protected process, the setup account and
  a plain prefix.
- **`wexci`**: malformed signatures give 577 and leave it running; a killed `wexci` makes pending checks time out with
  577 and is replaced under a new generation.
- **Restart**: session 0 restarted with a protected service running: it comes back protected (M6).

Each failure case asserts that nothing changed (the process still runs, its memory marker unchanged).

## 9. Decisions and open points

Decided by the owner (2026-12-01): the single-uid Landlock sandbox with seccomp (C9/S1), and the protected SCM (C11),
with nothing beyond what Windows does (section 6a) and no interference with services (section 6b).

Open, for the reviewer: whether R3 (script engines refused at every level) should return; the rows the elevated
alignment probe would have measured (debugging at creation, job joins at creation, handle passing) can be measured
whenever the owner is at the machine for the UAC prompt (`ppalign.c`, in `b238-probes/`).

## Changes from draft 4

| Item | Where answered |
|---|---|
| The owner: C9 and C11 approved | section 2 (one uid, Landlock, seccomp), section 1 (protected SCM) |
| The owner: no more than Windows | the trust-label ACE dropped; section 6a goes through every Wine rule; transfer, debugging, jobs, shared sections, executable views and script engines aligned |
| The owner: no interference with services | section 6b, with Wine's code paths; seccomp list checked against them; section 8 rows |
| Levels 5-8 for entitled callers | 577 as Windows answers when no image reaches the level (was 87) |

## Changes from draft 3

| Item | Where answered |
|---|---|
| S1 the server signals its clients (`SIGUSR1`, `SIGQUIT`, `/proc/<pid>/mem`), so per-account isolation breaks it | section 2: one uid, Landlock signal scoping for every session 0 client, a seccomp filter in unprotected clients, non-dumpable, no admission without Landlock ABI 6; draft 3's C9 accounts withdrawn; measured with `llscope.c` |
| C11: guard the stored launch state with the key's descriptor; measure Windows' descriptors and trust labels | section 1: measured (no trust label, Administrators or SYSTEM can write); proposal: a trust label ACE judged from the caller's process (withdrawn in draft 5: Windows' descriptors) |
| P5 | "Landlock + seccomp at client launch" (section 7) |
| Creator vs attribute parent | stays unmeasured, the actual creator by default |

## Changes from draft 2

| Item | Where answered |
|---|---|
| C1 recipient check on every transfer path | draft 3: a recipient rule on every transfer; draft 5: every granting path checked, passing on as Windows (section 2, "Handle transfers") |
| C2 `DUPLICATE_MAKE_GLOBAL` | section 2, same |
| C3 inherited debugging, `get_process_debug_info` | section 2, "Debugging" |
| C4 jobs at creation and kill-on-close | section 2, "Jobs" |
| C5 shared writable section backing | section 3, "complete mediation" |
| C6 `map_builtin_view`, Unix libraries, overrides | section 3, same, and D2 |
| C7 admission binding, kernelbase dropping the attribute and `SAME` | section 1 (request intact), section 3 "Admission" |
| C8 unprotected children leave protected accounts | section 2, placement (now: a new unprotected domain from the helper) |
| C9 accounts within `wexsys-pp` | draft 3 proposed one account per protection value; withdrawn in draft 4 (S1) for Landlock domains |
| C10 non-dumpable as a launch invariant | section 2, launch invariant |
| C11 a compromised SCM | section 1, **proposal**: protected SCM; stored state writable only by it |
| C12 authenticated registration, CI replies, native ceiling | section 1 (SCM), section 3 (`wexci`) |
| C13 no real protection under `WINE_EXPERIMENTAL` before isolation | section 2 ordering, section 7 |
| C14 named objects and eligibility as untrusted inputs; script engine identity | section 2 cross-server, section 3 |
| C15 audit of token.c, thread/debug paths, loader | section 2, implementation audit |
| D1 server-built environment, test with `LD_PRELOAD` and `WINEDLLPATH` | section 2 launch invariant, section 8 |
| D2 IFEO, AppInit, DllOverrides, AppDefaults ignored | section 3 |
| D3 eligibility modes; registration once (SCM) or one at a time (`wexci`) | section 3, section 1 |
| Creator vs attribute parent | creator (Codex's answer); unmeasured, the elevated probe was not approved at UAC |
| Dominance, destination rule | accepted, documented but unmeasured; destination rule marked a Wine rule |
| Administrator creation | kept, guarded by eligibility modes and the admission contract |

## Appendix: measurements and sources

### Host measurements (2026-11-30, Windows 11 build 26300)

- Unelevated `ppaccess` (64 and 32 bit): protection byte, level and extended flags of every openable process;
  per-right, `MAXIMUM_ALLOWED`, generic and combined opens, duplication and limited-handle queries on
  `DefenderSessionHelper.exe` (PPL Antimalware) and unprotected controls; 13 of 326 services report a
  `SERVICE_CONFIG_LAUNCH_PROTECTED` level.
- Unelevated `ppchild`: levels 0-8: `PING.EXE` 577, `MpCmdRun.exe` 5.
- Elevated `ppelev` (64 and 32 bit, with and without SeDebugPrivilege): every protected process read; per-right
  opens on the first of each byte and on `smss`, `csrss`, `wininit`, `services`, `lsass`, Defender's engine;
  unprotected controls. Open, query, close only.
- Elevated `ppchild` (64 and 32 bit) on `MpCmdRun.exe -h`, suspended: levels 1, 2, 3, 4, 7, 8 created (0, 5, 6:
  577); the creator's handle masks and opens; a separate process's per-right opens without and with
  SeDebugPrivilege, then its `TerminateProcess` (succeeds for levels 1, 2, 7, 8, refused for 3, 4); the creator's
  `TerminateProcess` (succeeds at every level). Every child ended.
- `ppparent` (creator versus attribute-named parent): written, not run (the elevation prompt was not approved).
- `regsd` (unelevated; the elevated run for the SACL was declined at UAC): owner, group, DACL, mandatory label and
  process trust label of the Services keys of WinDefend, MDCoreSvc, AppXSvc, wscsvc, SecurityHealthService and
  Spooler; their `LaunchProtected` values; a `KEY_SET_VALUE` open (closed at once, nothing written; refused for the
  unelevated caller).
- `llscope` (Linux, wexgpo2, WSL kernel 6.18.33, Landlock ABI 7, as `nobody`): signals, `ptrace`, `process_vm_readv`,
  `/proc/<pid>/mem`, `prlimit`, `sched_setaffinity`, `setpriority` between processes outside any domain, in sibling,
  nested and shared domains; `SIGCHLD` across a domain. Debian 13's `linux-image-6.12.117+deb13-amd64` configuration
  read from the package (`CONFIG_SECURITY_LANDLOCK=y`, `landlock` first in `CONFIG_LSM`, `CONFIG_SECCOMP_FILTER=y`).
- B206/B207 measurements (same host, same day): unsigned image 577; attribute rules; `PROCESS_INFORMATION` zeroed.

### Microsoft documentation read

Process Security and Access Rights; Thread Security and Access Rights; `UpdateProcThreadAttribute`;
`SERVICE_LAUNCH_PROTECTED_INFO`; Protecting Anti-Malware Services; `PROCESS_PROTECTION_LEVEL_INFORMATION`
(learn.microsoft.com, read 2026-11-30).

### Wine source read (02a65bd0)

`server/process.c` (process type, `process_map_access`, default descriptor, `open_process`, `terminate_process`,
debug inheritance, job joins, `terminate_job`), `server/token.c` (`check_object_access`, the SeDebugPrivilege
shortcut), `server/handle.c` (`duplicate_handle`, `copy_handle_table`, `inherit_handle`, global handles),
`server/mapping.c` (the builtin marker, `create_mapping`, shared-section backing, `map_image_view`,
`map_builtin_view`), `server/sysrun.c` (`sysrun_process_is_tcb_system`), `server/thread.c` and `server/ptrace.c`
(the server's signals to its clients and its `/proc/<pid>/mem` access, line numbers as the reviewer gave them), `dlls/kernelbase/process.c` (attribute and
flag mapping, `GetProcessInformation`), `dlls/ntdll/unix/process.c` (the B206 refusal, the B207 extended
information).
