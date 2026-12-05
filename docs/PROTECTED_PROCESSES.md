# Protected processes (PP and PPL) in session 0 (B238 design note, draft 14)

Status: **signed off by the owner, 2026-12-01** ("Sign off, 10% limit"), after Codex and the Session 0 reviewer
found draft 14 ready for implementation. The implementation follows the work orders in
`docs/PROTECTED_PROCESSES_WORK_ORDERS.md`. No code yet; draft 14 with the reviewer's last addition (Z5: the abort
names its cause, and no restart loop) and, after sign-off, the owner's threshold (10%) and the sealed session mapping
as an admission condition.** Draft 14: any task in `D` at the bound aborts, with no `vfork`
exception (Z1); the teardown is a real systemd restart job with a stated total bound (Z2); every sweep-issued stop is
tracked and a failed `SIGCONT` is an abort (Z3); `ENOENT` and `ESRCH` are both ordinary exit races (Z4). Draft 13: Codex
confirmed X6 (credential order) and X12 (securebits, preloader), and found candidate selection and exit confirmation
substantially right; draft 13 adds confirmed quiescence (Y1), the closed-creation invariant (Y2), a complete abort
exit (Y3), rollback that respects earlier stops (Y4), identity-safe `/proc` reading (Y5) and a plain statement of the
availability cost (Y6). Draft 12 gave the sweep its protocol and fail-safe (X10, X11) and made the securebits and
preloader assumptions explicit (X12).
Nothing here is implemented; B206's blanket refusal (577) stays until this note is signed off and built.

Codex on draft 10: after one blocking correction the design is ready to implement, with these kept as
implementation-acceptance gates before protection is enabled: the release-image route inventory, kernel enforcement
on the image's kernel (the Yama-off rows and the forced-write self-test), B239 and B241, script and service
compatibility, and the helper-route performance threshold (**10%**, the owner's decision at sign-off). Draft 11 makes that
correction (the launch child's credential-drop order, X6), Codex's two recommendations (the server refuses
unexpected actual groups, X7; a positive first-run check for the passwd home, X8), and the reviewer's start-up sweep
keyed on cgroup membership (X9). Draft 10 answered X1-X5. "After draft 10" at the end maps every item.

Draft 6 answered Codex's review of draft 5 (items K1-K8 below; all of K1-K5 and K7 are about making Windows' own
guarantee real on Linux, so they sit in section 6a's "kept for a Wine/Linux reason" column) and the reviewer's
additions (an eligibility criterion, an SCM launch path, an audit row). "Changes from draft 5" at the end maps each
item.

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
| `ReadProcessMemory` / `WriteProcessMemory` / `VirtualAllocEx` / `VirtualProtectEx` | `VM_READ` / `VM_WRITE` / `VM_OPERATION` | `read_process_memory`, `write_process_memory`, the APC-based remote virtual calls |
| `VirtualQueryEx` and `NtQueryVirtualMemory` (basic, mapped-file name, image and region classes) | `QUERY_LIMITED` only, **for protected targets too** (measured on a PPL Antimalware target, below) | the `APC_VIRTUAL_QUERY` path with a `QUERY_LIMITED` handle, as today; no protected-target exception |
| `CreateRemoteThread(Ex)`, `NtCreateThreadEx` into it, `QueueUserAPC` | `CREATE_THREAD`, `THREAD_SET_CONTEXT` | `new_thread` with a remote process, `queue_apc` |
| `Get/SetThreadContext` | `THREAD_GET_CONTEXT` / `SET_CONTEXT` | `get_thread_context`, `set_thread_context` |
| Hooks, AppInit DLLs | | as on Windows: they load DLLs, and every DLL mapped into a protected process is judged at the map (section 3), so an unsigned hook or AppInit DLL fails to load there |
| `NtSetInformationProcess` | `SET_INFORMATION` or `SET_LIMITED` | `set_process_info`: only the limited classes with a limited handle |
| `TerminateProcess` / `TerminateThread`, `SuspendThread`, `NtSuspendProcess` | per set | `terminate_process`, `terminate_thread`, `suspend_thread`, process suspend |
| Console control events | none | unchanged: Wine's server delivers them (`server/request.c` near line 879); protected services have no console |
| Creation with a protected **parent** attribute | `PROCESS_CREATE_PROCESS` on the parent | refused at the handle |
| `NtQuerySystemInformation` process lists, toolhelp | none | protected processes stay visible (measured) |

### Every server path that signals, stops, terminates or queues an APC (K7)

Codex asked for every call site of the server's effect primitives, with the authorization of each external request.
Listed from Wine 02a65bd0 (a script over `server/*.c`; line numbers approximate):

| Effect | Reached from | Authorization today | Design |
|---|---|---|---|
| `terminate_process` | request `terminate_process` (`process.c` ~1920) | handle with `PROCESS_TERMINATE` | the predicate decides at the open; unchanged at use |
| | `terminate_job` (`process.c` ~456): request `terminate_job` (~2483) and `job_close_handle` kill-on-close (~470) | `JOB_OBJECT_TERMINATE` on the job | members joined only under the assignment rule (section 2, Jobs) |
| | `kill_process` (~1349) ← `process_poll_event`, `receive_fd`/`send_client_fd` protocol errors (`request.c`), `kill_unverified` (`sysrun.c` ~375) | server-internal: the process's own connection failed, or sysrun refused it | unchanged (the target's own fault) |
| | `kill_console_processes` (~1232) ← `kill_thread` of a console's last renderer | server-internal | protected processes have no console from a less-protected creator (helper launches are console-less unless the creator dominates) |
| | `detach_debugged_processes` (~1379), debugger exit with kill-on-exit | the debugger | only a dominating debugger is ever attached (section 2) |
| | `kill_all_processes` (~1214) | server shutdown | unchanged |
| `kill_thread` | request `terminate_thread` (`thread.c` ~1982) | `THREAD_TERMINATE` | predicate at the open |
| | `new_thread` failure cleanup (~1864) | the creator's own new thread | creating a thread in another process needs `PROCESS_CREATE_THREAD` |
| | protocol errors in `request.c` (~121-354), `thread_poll_event` (~560) | the thread's own connection | unchanged |
| `stop_thread` (signal) | `suspend_thread` ← requests `suspend_thread` (`thread.c` ~2140) and `suspend_process` (`process.c` ~2538) | `THREAD_SUSPEND_RESUME` / `PROCESS_SUSPEND_RESUME` | predicate at the open (process suspend is open to every caller on Windows too, measured) |
| | requests `get_thread_context` (~2477), `set_thread_context` (~2562) | `THREAD_GET_CONTEXT` / `THREAD_SET_CONTEXT` | never granted to a non-dominating caller |
| | `suspend_process` in `debugger.c` (~435-645) | the attached debugger | dominating only |
| `send_thread_signal` | `queue_apc` (`thread.c` ~1587, ~1604) ← request `queue_apc` (~2400) | user APC: `THREAD_SET_CONTEXT`; system APCs on a process: `PROCESS_VM_OPERATION` (alloc, free, protect, flush, lock, unlock, unmap), `PROCESS_CREATE_THREAD`, `PROCESS_DUP_HANDLE`, WineExplorer's `APC_WEX_REGKEY` `PROCESS_DUP_HANDLE`, `APC_VIRTUAL_QUERY` `PROCESS_QUERY_LIMITED_INFORMATION` (~2342) | all but the query are rights a non-dominating caller never gets; **`APC_VIRTUAL_QUERY` with `QUERY_LIMITED` matches Windows** (measured on Windows 11, 64-bit and WoW64, by the B239/B240 session: `NtQueryVirtualMemory` on another process needs only `PROCESS_QUERY_LIMITED_INFORMATION` for `MemoryBasicInformation`, `MemoryMappedFilenameInformation`, `MemoryImageInformation` and `MemoryRegionInformation`; only `MemoryWorkingSetExInformation` needs `PROCESS_QUERY_INFORMATION`). **Measured on a protected target too** (the b206-b207 session, Windows 11 host, 2026-12): through a `PROCESS_QUERY_LIMITED_INFORMATION` handle to `DefenderSessionHelper.exe` (PPL Antimalware, level 3), with `explorer.exe` as the unprotected control, `MemoryBasicInformation`, `MemoryMappedFilenameInformation`, `MemoryRegionInformation`, `MemoryImageInformation` and `VirtualQueryEx` all succeed from a 64-bit caller, exactly as on the control, and a 32-bit caller's access checks pass on both (no `ACCESS_DENIED`). So a non-dominating holder of `QUERY_LIMITED` can read a protected process's memory layout, **as on Windows**, with no protected-target exception: not a gap to close. (Other protected processes refuse the `QUERY_LIMITED` open itself to unelevated callers through their descriptors; the open rules above cover that.) |
| | `thread_queue_apc` ← `async_terminate`, `async_set_result` (`async.c` ~254, ~589), `timer_callback` (`timer.c` ~106) | the thread's own I/O and timers | unchanged (completion of the protected process's own requests, as on Windows) |
| | `stop_thread` (~946), `kill_thread` (~1766) | the rows above | |
| | `propagate_console_signal_cb` (`console.c` ~555): Ctrl+C/Break to a console's processes | the console's process group | as above: no console shared with a less-protected creator |
| `kill` of a Unix pid | `process_sigkill` (`process.c` ~768); console `SIGINT` (`request.c` ~879) | the rows above | |

Draft 6 adds no use-time dominance check (Codex: it would silently defeat the handle model); it checks the right where
it is granted, and every effect above is reached only through a right, a debugger the rule admits, a job the rule
admits, or the process's own connection. Tests send each request directly with a handle holding exactly the allowed
set (section 8).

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
  (section 6b). **The abstract-socket scope** (`LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET`, the reviewer's optional item)
  is not adopted: it stops a process in a domain from connecting to abstract sockets created outside its domain,
  which D-Bus session buses and X11 (both use abstract addresses on Linux) and other daemons' sockets rely on, and no
  protected process is reachable through an abstract socket it did not create (protected processes use Wine's server
  objects and named pipes, which are server-mediated). It can be added per protected process later if one listens on
  an abstract socket.
- **Every session 0 client runs in a Landlock domain with `LANDLOCK_SCOPE_SIGNAL`** from launch, and **every
  route to a session 0 connection is bound to a launch the server authorised** (K1, below), so a process outside a
  domain cannot become a session 0 client by any Windows route. Domains survive `execve` and are inherited by every
  descendant; no process can leave one.
- **Where domains come from.** (a) The native helper (outside any domain) creates a new domain for each process it
  launches: every protected process the SCM does not dominate, every process a less-protected creator asks for, and
  session 0's first clients. (b) **The protected SCM launches the children it dominates itself** (the reviewer's
  proposal, with Codex's conditions, K8 below): it forks, and the child sets `PR_SET_NO_NEW_PRIVS`, creates a new
  domain **nested in the SCM's** and installs the filter before `execve`. A nested child cannot signal the SCM or its
  siblings (both are outside its domain: measured), and the SCM, which dominates it, can signal it, which matches the
  Windows rule. (c) **An ordinary client creating an ordinary Windows child** (`CreateProcess` in an unprotected
  service) no longer forks it itself: the server asks the helper, which places the child in a new domain nested in
  nothing (a sibling) with the filter (V1: a child the client forked could not be told apart from a process the
  client handed its connection to). (d) **Unix programs** a client starts (`fork_and_exec` of a non-PE file) are
  still forked by the client and inherit its domain and filter; they are not Wine clients unless they run `wine`,
  which then asks for a placed launch (below).
- **Each protected process the SCM does not dominate gets a sibling domain from the helper** (PP Windows, 0x52, is
  PP and so not dominated by the PPL WinTcb SCM). A process in a domain cannot signal any process outside its domain
  or its nested domains (measured), so no unprotected client and no lower-protected process can signal a protected
  process. **The server, outside every domain, signals everyone** (measured).
- **Non-dumpable** from the first instruction of the protected process's executable (K4, launch invariant below)
  closes `ptrace`, `/proc/<pid>/mem`, `fd`, `environ` and `maps` for the same uid; Landlock's own `ptrace` restriction
  (a domain cannot trace a process outside it, kernel documentation) is a second layer, to be measured with Yama off.
- **A seccomp filter in every session 0 client, protected ones included** (K2: a compromised `wexci` at PPL Windows
  must not reach a non-dominated Lsa or WinTcb process either), installed in the same launch step, inherited and
  irreversible, for what Landlock's scope does not cover (measured below to cross domains):
  - `prlimit64`, `sched_setaffinity`, `sched_setscheduler`, `sched_setparam`, `sched_setattr`, `setpriority`
    (`PRIO_PROCESS` with who 0 only; `PRIO_PGRP` and `PRIO_USER` refused) and `ioprio_set` (who 0 only): self only;
  - `process_vm_readv`/`writev`, `kcmp`, `process_madvise`, `process_mrelease`, `migrate_pages`, `move_pages`: refused
    for other pids (these are also `ptrace`-checked; the filter does not depend on that);
  - `io_uring_setup`, `io_uring_enter`, `io_uring_register`: refused (`ENOSYS`), because io_uring operations are not
    seen by seccomp (K6); Wine does not use io_uring (no call in ntdll or the server);
  - `userfaultfd(2)`: refused; and the device route (V8): `/dev/userfaultfd` stays mode 0600 root (the kernel's and
    Debian's default; the image's udev rules and the inventory confirm no rule loosens it), and the filter refuses
    every `ioctl` whose command is in the userfaultfd range (`USERFAULTFD_IOC_NEW` and the `UFFDIO_*` commands, type
    0xAA), so neither a device descriptor nor a fault-handler descriptor received from elsewhere can be used (K6: a
    fault handler on a shared mapping could stall another process's faults; Wine does not use it);
  - both ABIs: the filter has rules for `AUDIT_ARCH_X86_64` and `AUDIT_ARCH_I386` (32-bit code can enter the kernel
    through `int 0x80` in any process, WoW64 included) and refuses x32 syscall numbers; pid arguments are compared as
    32-bit values (K6).
  **Wine's own cross-process versions of the scheduling calls all go through the server**, which is outside every
  domain and unfiltered (section 6b: `SetPriorityClass` and thread priorities end in `setpriority` on the target
  thread's tid in `server/thread.c` near line 224, affinity in `sched_setaffinity` near line 775; ntdll's own Unix code
  calls only `setrlimit` on itself, `sched_yield` and `sched_getcpu`); the P5 audit repeats the search over every Unix
  library.
- **Other signal routes (K6), tested rather than assumed:** process-group and session signals (`kill(-pgid)`) are
  checked per target by Landlock; the helper puts every process it launches in a new session (`setsid`), and an SCM
  child calls `setsid` too, so no client shares a process group with a process it does not dominate. `F_SETOWN`/`SIGIO`
  to another process is covered by Landlock's scope (its `file_send_sigiotask` check); `SIGCHLD` goes only to the
  Linux parent, which is the helper, the SCM or a same-domain parent; a parent-death signal (`PR_SET_PDEATHSIG`) is set
  by a process on itself and fires when its own parent ends. `pidfd_open` is allowed (a pidfd grants nothing by
  itself); `pidfd_getfd` and `pidfd_send_signal` are checked like `ptrace` and `kill`.
- **`/proc` disclosure (K6), classified:** for a non-dumpable process `mem`, `environ`, `fd`, `fdinfo`, `maps`,
  `smaps`, `stack`, `syscall`, `auxv` and `pagemap` are root-owned or `ptrace`-checked; `cmdline`, `stat`, `statm`,
  `status` (name, state, ids, memory sizes, signal masks) and `cgroup` stay readable by every process on the machine,
  as for any Linux process. On Windows a `QUERY_LIMITED` holder gets the image name and times but the command line
  only with `VM_READ`; so a protected process's **command line is more visible than on Windows**. Accepted, best
  effort: eligible programs and protected services take no secrets on their command line (a launch-contract item,
  section 3); mounting `/proc` with `hidepid` is a machine-wide choice outside this design.
- **No protected admission on a kernel without the signal scope, or when the launch step fails** (C13): the server asks
  `landlock_create_ruleset(NULL, 0, LANDLOCK_CREATE_RULESET_VERSION)` at start; ABI below 6 means protection is
  refused (577) for the server's lifetime, with one log line. The launcher reports the result of `landlock_restrict_self`
  and of the seccomp installation over its connection; any failure ends the launch (no fallback), so the gate is
  successful enforcement, not only the kernel version (Codex's note on C13).
- **No protected admission unless the session mapping is sealed, with no fallback** (the reviewer, after B239's
  design): B239 falls back to the old temporary backing file, with a server warning, where sealed memfds or `/proc`
  are unavailable. On a server that took that fallback, protected admission is refused (577) for the server's lifetime,
  with one log line, exactly like the Landlock ABI check: the sealed, fixed-size, read-only-to-clients session mapping
  (section 9, B239) is one of protection's preconditions.

### Admission: trusted placement, then kernel-verified identity (K1, V1, V2)

Draft 5 trusted `/proc` status bits (forgeable); draft 7 trusted possession of an inherited socket (a confined client
can pass the real descriptor with `SCM_RIGHTS` to an unconfined process of the same uid, for example one a root
daemon started, which is in scope), and its `SO_PEERCRED` check named the socketpair's creator, not the child that
inherited the endpoint (today ntdll creates that socketpair, `dlls/ntdll/unix/process.c` near line 817, and hands an
end to `new_process`, `server/process.c` near line 888). Draft 8 keeps four checks apart, as Codex asks:

1. **Confinement by placement.** Every session 0 Windows process is created by a **trusted launcher**: the native
   helper (outside any domain) or, for children it dominates, the protected SCM's own launch path (section 2,
   placement). The launcher forks, applies `PR_SET_NO_NEW_PRIVS`, the new Landlock domain and the seccomp filter, and
   only then `execve`s; each step's result goes back to the launcher before `execve`, and a failure ends the launch.
   No Windows client forks a Wine client any more (section 2, "Where domains come from", c).
2. **Launch authorisation.** The server creates the process object for a `new_process` request it accepts (from a
   client, the SCM, `wex-s0-run`, or a placed-launch request, below), and issues a **launch record** for it to the
   launcher, over the launcher's own authenticated channel.
3. **Child identity.** The launcher sends the server the child's **pidfd** (by `SCM_RIGHTS`, taken right after
   `fork`, so pid reuse cannot confuse it) together with the record. The child, at its first message on a fresh
   connection to the master socket, sends `SCM_CREDENTIALS` (the kernel fills in the sender's real pid, uid and gid;
   a process cannot claim another pid without `CAP_SYS_ADMIN`, out of scope) and the record's id. The server checks
   the credentials' pid against the pidfd it holds (the pattern `server/request.c` near lines 380-449 already uses
   for its trusted peers), the uid against session 0's account, and the pidfd's process still being alive.
4. **One-use consumption.** The record is consumed by that connection and bound to that process object; a second
   connection with the same record, or a record whose pidfd's process has exited, is refused and logged.

**Nothing a client holds admits anyone.** The `new_process` socketpair goes away for session 0 (the child opens its
own connection, as above); a descriptor passed to an unconfined process of session 0's account gives it nothing,
because admission needs a record registered by a trusted launcher for that exact process.

**The master socket's other users (Q1, V6, V7).** Every current user starts Wine as session 0's account from root,
outside any domain. Each moves to `wex-s0-run`, a root-only command that asks the helper for a placed launch:

| User | Where | What it does | Replacement |
|---|---|---|---|
| Group Policy refresh (production) | `installer/scripts/wex-gpupdate.sh` near line 151, `s0_wexpolicy()` | `wine wexpolicy` as `wexsys` on the machine root, with a narrow `env -i` environment, `</dev/null 2>/dev/null`, `PIPESTATUS[0]` | `s0_wexpolicy()` calls `wex-s0-run` with exactly the same variables and redirections; `PIPESTATUS[0]` keeps working because `wex-s0-run` exits with the child's status |
| Policy file staging | `wex-gpupdate.sh` near line 438, `stage_file()` | `runuser -u wexsys -- cat FILE` (reads a file as the account) | unchanged: it runs `cat` with fixed arguments, not a Wine client; it cannot be steered into running code (in the Q2 inventory as such) |
| Domain state for Windows programs | `installer/scripts/wex-domain-join.sh` near line 156, `refresh_state()` (root, per connection on `wex-domain-join.socket`, which group `wexsys` may connect to) | `systemd-run -p User=wexsys wex-domain-state.sh`, which calls `wine reg add` | `refresh_state()` calls `wex-s0-run` |
| Image build and update | `scripts/setup-machine-root.sh` near line 265, `machine_wine()` | Wine steps as the account, with a temporary writable `S0_WINE_HOME` (so caches stay out of the machine root), `WINELINKFAKEDLLS=1` and other variables, a configured Wine binary and machine root | `machine_wine()` calls `wex-s0-run --home "$S0_WINE_HOME" --prefix "$MACHINE_ROOT" --wine "$WINE_BIN" --path ... VAR=VALUE...` with exactly today's variables |
| The suite's session 0 helpers | `scripts/test_sysrun_server.sh` `s0_run()` near line 825, `s0_wine()` near line 4972, used by nearly every `s0_*` and `gp_*` section | start programs of session 0 (its SCM, probes, `reg`), with `timeout 120` | both call `wex-s0-run` with today's variables; `timeout` keeps working (cancellation below) |
| Session 0's SCM at boot | `wex-session0-services.service` (`User=wexsys`, `ExecStart=wine wineboot.exe --init`) | starts session 0's services | the unit runs `wex-s0-run` as root; for `services.exe` the server takes the protected `server`-mode admission path (section 1) |
| `wineserver -k`, `-w` on session 0 | system tier scripts | server control, no Windows code | `wex-s0-run --server-control`, accepted only for control requests |
| Account and polkit checks | `installer/tests/ad/accountsd-guest.sh` | `runuser -u wexsys -- busctl ...` (expects polkit to refuse) | not a Wine client: unchanged |

**`wex-s0-run`** (root-only: mode 0700, and the helper accepts this verb only from uid 0, checked with
`SCM_CREDENTIALS`):

- **Inputs, selected by root** (root is trusted; the child is confined either way): `--prefix` (default the
  configured machine root), `--home` (default the machine root; `setup-machine-root.sh` passes its temporary
  writable home), `--wine` (default the installed Wine; any path given must be root-owned and not writable by group
  or others, as the loader rules require), `--path`, `--cwd`, and `VAR=VALUE` pairs. The child's environment is
  exactly these (`env -i` semantics, as the scripts use today); no allow-list, so `WINELINKFAKEDLLS=1` and the others
  pass; `s0_wexpolicy()` keeps its narrower set by passing only what it passes today. Writable state for programs
  that do not use `$HOME`: the helper sets `XDG_CACHE_HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME` and `XDG_STATE_HOME`
  under `/var/lib/wineexplorer/session0-state` (owned by `wexsys`) unless root passes them; a Unix program that
  writes under `getpwuid()`'s home gets `EACCES` there (the passwd home is root-owned, Q2). This is **conditional
  compatibility** (W5): the shipped programs that run as `wexsys` and what they write are listed below, each with an
  explicit writable place, and anything else is a stated limitation (section 6b).

  | Program run as `wexsys` | What it writes, and where it looks | Writable place |
  |---|---|---|
  | Wine itself (`wine`, ntdll, the server's clients) | the prefix (`WINEPREFIX`), and `$HOME` only when no prefix is set (ntdll reads `$HOME` before `getpwuid`) | the machine root (`WINEPREFIX` and `HOME` set by the helper) |
  | Windows services and their profiles (LocalSystem, LocalService, NetworkService) | `C:\windows\system32\config\systemprofile` and the service profiles, inside the prefix | the machine root |
  | `wexpolicy` (Group Policy writer) | the registry and the policy store, in the prefix | the machine root |
  | `wex-domain-state.sh` | the registry through `wine reg` | the machine root |
  | fontconfig, Mesa's shader cache, GLib/GIO, gnupg if used by a script | `XDG_CACHE_HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `MESA_SHADER_CACHE_DIR`, `GNUPGHOME` (all honoured before `getpwuid`) | `/var/lib/wineexplorer/session0-state/...`, set by the helper |
  | `dbus-launch` / session bus autolaunch (only if a client starts one) | `~/.dbus` via `getpwuid()` | none: it fails to save its address file and still starts the bus in its caller's domain; a limitation |
  | `setup-machine-root.sh`'s Wine steps | its own temporary home (`S0_WINE_HOME`) | passed with `--home` |

  The suite runs first-run initialisation (an empty `session0-state`, a fresh machine root) and an update of the
  machine root through `wex-s0-run`, and checks **positively** (X8) that each program in the table initialised: the
  machine root's registry and profiles exist, `wexpolicy` wrote its records, `wex-domain-state.sh` wrote its keys,
  fontconfig and Mesa created their caches under `session0-state`; that a **second run reuses** that state (the
  caches are not rebuilt, the profiles are the same); and, as a secondary check, that no `EACCES` under the passwd
  home appears in their logs.
- **Standard streams:** its own fds 0-2 go to the child (by `SCM_RIGHTS` through the helper); pipes and redirections
  behave as today.
- **Exit status:** it waits and exits with the child's status, or `128 + signal` if the child was killed by a signal,
  as a shell reports it.
- **Lifetime and cancellation (V7, W2, X2).** A process-group signal is not enough: a script under `wex-s0-run` that
  runs `wine long.exe` gets a placed payload in its own session, and the payload's own Windows children and `setsid`
  descendants leave any process group. So every placed launch belongs to an **invocation**, tracked in cgroups:
  - **An invocation** is created for each `wex-s0-run` call, and for each process the SCM starts (one per service
    start). Its cgroup is `inv-<id>` in the helper's subtree (below).
  - **A launch** inside it gets `inv-<id>/launch-<n>`: the payload and its Unix descendants (forked children inherit
    the cgroup, `setsid` or not).
  - **Which invocation a placed launch joins:** a launch requested through a placed-launch capability joins the
    invocation of the process the capability was issued to; a Windows child that a payload creates (`CreateProcess`)
    joins its creator's invocation as a **new launch**, not inside its creator's launch; a service the payload asks the
    SCM to start joins the SCM's invocation for that service, not the caller's (Windows semantics of `StartService`).
  - **Three different endings (X2).** A requester's channel (the `wine` front end of a script, `wex-s0-run`) ends in
    one of three ways, and only two of them cancel:
    1. **Normal completion:** the payload it started exits; the requester reports its exit status, sends an
       acknowledged **complete** message, and only then closes. Nothing is killed: survivors (Windows children, their
       launches, background Unix processes the payload left, as a shell leaves them) keep running in their cgroups, as
       on Windows, where a process's end does not end its children. This is how `wex-s0-run wine wineboot.exe --init`
       leaves session 0's SCM and services running, and how `wine parent.exe` leaves its worker running.
    2. **Cancellation:** the requester forwards a `SIGTERM`, `SIGINT`, `SIGHUP` or `SIGQUIT` it received (from
       `timeout`, a user, `systemctl stop`), or asks to cancel explicitly. The helper sends the signal to every process
       in the requester's scope (`launch-<n>` for a script's front end, the whole `inv-<id>` for `wex-s0-run`), then
       writes `cgroup.kill` after 10 seconds if any remain (a payload that ignores `SIGTERM` still ends).
    3. **Loss of the requester:** its channel closes **without** a complete message (it was killed with `SIGKILL`, or
       crashed): treated as cancellation of its scope.
  - **Supervision mode:** `wex-s0-run --supervise` waits after normal completion until the invocation's cgroup is
    empty, so a unit that runs it (and wants stop semantics for everything it started, like systemd's
    `KillMode=control-group`) keeps the invocation under its lifetime: stopping the unit then cancels the whole
    invocation. The default is not to supervise, which matches `runuser`-started Wine today.
  - **Resource accounting:** the payloads are accounted under the helper's subtree, not the calling unit's. Units that
    need limits for their payload pass them to `wex-s0-run` (`--cgroup-limit`), which the helper applies to the
    invocation's cgroup.
- **Who may write the cgroups (X1).** Writing a cgroup's `cgroup.kill` or `cgroup.freeze` stops or kills every process
  in it inside the kernel, without Wine's checks or `kill(2)`'s; writing `cgroup.procs` migrates processes. So no
  session 0 client may write any of them:
  - **The helper runs as root** in its own unit with `Delegate=yes`; the delegated subtree, every `inv-*` and
    `launch-*` directory and every control file in them are **owned by root**, directories mode 0755, files as the
    kernel creates them for their owner (writable by root only). Linux allows migrating a process into a cgroup only
    with write access to the destination's `cgroup.procs` **and** to the common ancestor's, so a client of `wexsys`
    can neither migrate itself out of its launch nor move another process; it cannot create cgroups there either.
  - **Nothing in the hierarchy is delegated to `wexsys`:** its systemd user manager is masked (Q2), and the inventory
    script checks that no directory under `/sys/fs/cgroup` is owned by or writable for `wexsys`.
  - **Placement before the child executes:** the helper creates the child with `clone3` and `CLONE_INTO_CGROUP` (a
    descriptor of the target `launch-<n>` directory), so the child exists only inside its launch cgroup, before it
    runs any code of its own. For the SCM's own launch path (K8, below), the SCM is not root and cannot write those
    files: it forks the child **stopped** (the child blocks on a pipe before anything else), sends the child's pidfd
    to the helper, the helper moves it into a new `launch-<n>` and replies, and only then does the SCM release it to
    `execve`. A child that the helper cannot place is killed.
  - **The helper's own process** sits in a leaf of its unit's cgroup (the kernel's no-internal-process rule), not in
    any `inv-*`.
- **Terminal (V7):** the child is a new session (`setsid`) with no controlling terminal. A terminal on fds 0-2 still
  carries input and output, and Ctrl+C at that terminal reaches the wrapper and is forwarded; job control (Ctrl+Z,
  `fg`) and programs that need a controlling terminal are **not supported** through `wex-s0-run`. Session 0's users
  of it are non-interactive (unit commands, scripts, the suite), so nothing current loses anything; it is listed as a
  limitation.
- On a machine without session 0 (`S0_CLIENT=0`, plain prefixes, development mode) the scripts keep their current
  paths.

**A Unix script that a session 0 service runs and that calls `wine` itself is served (Q1, V1, T1).** Windows services
run scripts that start programs; refusing it would break intended functionality. In session 0, ntdll's Unix launch
gives the child a **placed-launch capability**: an inherited descriptor (named in the environment as
`WINE_S0_LAUNCH_FD`) for a socket the server issued to the launching Windows process. It is **a right to ask, not a
right to connect**: a `wine` started below it sends its command line, current directory, environment block and fds
0-2 through it, and the server then creates the new process object and has the helper place it (steps 1-4 above),
like any `CreateProcess`. The `wine` front end waits and relays the exit status. So:

- **T1 (the reviewer):** the new process gets a copy of the **issuing process's primary token and its job**, as if
  that process had called `CreateProcess` itself; never LocalSystem by default. (Today `server/process.c` near line
  933 gives every parentless session 0 connection LocalSystem: B241, the orchestrator's, fixed separately before B238
  with the same capability.)
- A process that receives the descriptor some other way, including an unconfined process of the account started by a
  root daemon (V1), can only ask for a **placed, confined** process with the issuer's token and job, which the issuer
  could have started itself; it is never admitted as a client itself. The capability lives as long as a holder keeps
  the descriptor open; the token and job are copied when it is issued.
- A Unix program started by a **protected** process goes through the helper (section 2, placement) and receives a
  capability for an unprotected process's token, never the protected process's protection.

### Routes to an unconfined process of session 0's account: the image inventory (Q2, V5)

The sandbox holds only while every process of session 0's account (`wexsys`) that runs code an attacker could
influence is in a domain. An unconfined process of that account could signal a protected process directly. Root and
Linux-level access to the account stay out of scope; **a trusted root service doing what it was built for, steered
by a confined client, is in scope** (Codex). The inventory below comes from the image's sources in this repository:
the live-build package list (`installer/live-build/config/package-lists/wineexplorer.list.chroot`) and WineExplorer's
own units, D-Bus services, polkit rules and sshd drop-in (`installer/systemd`, `installer/dbus`, `installer/polkit`,
`installer/ssh`). Debian's own priority-required/important packages that live-build adds, and package postinst
side effects, are only visible on a built image: the script `scripts/b238-route-inventory.sh` (P5, specified below)
lists them on an installed image, and its output for the release image is attached to the implementation's review
(the build machine is the orchestrator's).

**The account itself (found during this inventory).** `wexsys` is created with `--home-dir "$MACHINE_ROOT"`
(`scripts/setup-machine-root.sh` near line 707): its passwd home is the machine root, **which the account can
write**, so `.ssh/authorized_keys`, `.forward` or `.config/systemd/user` could be planted there today by any
session 0 client. Fix: the passwd home becomes `/var/lib/wineexplorer/session0-home`, owned by root, mode 0555 and
empty; `HOME` stays the machine root in the environment Wine gets (the scripts and the helper set it explicitly), so
Wine behaves as today. **Supplementary groups (the reviewer, X5):** `wexsys` may be in its own group and session 0's
system group only (no `docker`, `lxd`/`incus`, `libvirt`, `disk`, `kvm`, `adm`, `shadow`, `sudo`, `video`...). The
account's configuration is not enough, because a running process keeps the groups it started with and passes them to
children, so the allow-list is applied **at every credential transition** and checked **on running processes**:

- **the launch child's credential transition, in this order (X6).** The root helper keeps its own credentials; only
  the child it forked for a launch (already in its `launch-<n>` cgroup through `CLONE_INTO_CGROUP`) changes, and each
  step is checked, any failure ending the child with a status the helper reports, before any payload code runs:
  1. `prctl(PR_GET_SECUREBITS)` must return 0 (X12: `SECBIT_NO_SETUID_FIXUP` would stop the kernel's automatic
     clearing at step 4, and `SECBIT_KEEP_CAPS` would keep the permitted set); then `setresgid(g, g, g)` with
     `wexsys`'s primary group, and `setgroups` with exactly the allow-list (the child is still root, so it holds
     `CAP_SETGID`);
  2. `PR_CAP_AMBIENT_CLEAR_ALL`; `capset` with an empty inheritable set while keeping the permitted and effective sets;
     `PR_CAPBSET_DROP` for every capability (this needs `CAP_SETPCAP`, still effective);
  3. `PR_SET_NO_NEW_PRIVS`;
  4. `setresuid(u, u, u)` with `wexsys`'s uid: changing all three user ids from 0 to non-zero clears the permitted and
     effective sets under the securebits checked in step 1; then, not relying on that alone (X12), `capset` with
     empty permitted, effective and inheritable sets (lowering is always allowed);
  5. verify: `getresuid` and `getresgid` are `wexsys`'s three times; `getgroups` is exactly the allow-list; `capget`
     shows empty permitted, effective and inheritable sets; `prctl(PR_GET_SECUREBITS)` is 0; `/proc/self/status` shows
     `CapBnd` and `CapAmb` zero and `NoNewPrivs: 1`;
  then, unprivileged and under `PR_SET_NO_NEW_PRIVS`, the rest of the launch (section 2, launch invariant): `setsid`,
  the Landlock domain, the seccomp filter, closing descriptors, `execve`. Draft 10 listed zeroing every capability
  before `setresuid`, which would have removed `CAP_SETPCAP` and `CAP_SETUID` and failed every launch;
- **the server's own groups (X7):** systemd's `SupplementaryGroups=` only adds to the groups the account's NSS entry
  gives, so it cannot narrow them. The server's unit keeps an empty `CapabilityBoundingSet=`, and **the server checks
  its actual groups at start-up** (`getgroups` and its primary group): any group outside the allow-list makes it log
  an error and exit (session 0 does not start) rather than run with it. The same check runs in the helper's launch
  child (step 5 above) and in the inventory script;
- the inventory script and the suite read `/proc/<pid>/status` (`Groups:`, `CapPrm`, `CapEff`, `CapInh`, `CapBnd`,
  `CapAmb`) of the server, the helper's children, the SCM and representative services and Unix helpers, against the
  allow-list and all-zero capability sets, besides `id -G wexsys`;
- a change of `wexsys`'s groups (by setup or an update) restarts session 0 (its server, and with it every client), so
  no process keeps old groups; setup refuses to add a group outside the allow-list.

**WineExplorer's own units and services (from the repository):**

| Entry | Runs as, trigger | Reachable by `wexsys`? | Disposition |
|---|---|---|---|
| `wex-session0.service` | `wexsys`, `wineserver --session0` at boot | no (systemd starts it) | the server: outside any domain by design |
| `wex-session0-services.service` | `wexsys`, `wine wineboot.exe --init` | no | **today an unconfined Wine client**: becomes `wex-s0-run` (Q1) |
| `wex-gpupdate.path` → `wex-gpupdate.service` | root; `PathChanged=` on the `Refresh` file in the machine root, which `wexsys` writes | yes: a client can trigger a refresh | the service's Wine step becomes `wex-s0-run` (Q1); its `runuser ... cat` reads files only. Triggering a refresh is intended (gpsvc does it) |
| `wex-gpupdate.timer` → `wex-gpupdate-background.service` | root, every 5 min | no | as above |
| `wex-domain-join.socket` (`/run/wex-domain-join.sock`, root:wexsys 0660, `Accept=yes`) → `wex-domain-join@.service` | root, `NoNewPrivileges=true`, per connection | **yes** | `refresh_state()` started `wex-domain-state.sh` as `wexsys` through `systemd-run` (an unconfined Wine client): becomes `wex-s0-run` (Q1). **Its other verbs (W3)**, from `cmd_serve` (`installer/scripts/wex-domain-join.sh` near lines 736-790): a request is at most 32 `key=value` lines with a fixed set of keys (`op`, `domain`, `user`, `userdomain`, `password`, `ou`, `workgroup`, `name`, `nametype`, `force`, `flags`; others refused); `op` is one of `join`, `leave`, `rename`, `validate`, `verify`, `reset`, `dclist`, `dsgetdc`, `scquery`, `status`; each runs the join tools as root with the values as quoted arguments or on standard input (the password), never as a command or a path to execute, and none starts a process as `wexsys` or touches another process. So it is no route to an unconfined `wexsys` process and no route into a protected process. **Who may ask it to join or leave** is a separate, pre-existing question (any `wexsys` client, not only an administrator's) reported to the orchestrator, outside B238. Test: every `op` from a confined client creates no `wexsys` process outside a domain |
| `wex-domain-query.socket` (0666) → `wex-domain-query@.service` | `DynamicUser=true` per connection | yes | runs as a dynamic uid, not `wexsys`: no route to the account |
| `wex-accountsd.socket` (root:wexsession0 0660) → `wex-accountsd.service` | `wexaccounts` | if `wexsys` is in `wexsession0` | another account; it creates and deletes users through accountsservice under polkit (the account-checks test shows polkit refuses `wexsys`); no process as `wexsys` |
| `wex-journal-bridge.socket` (wexjournal:wexsys 0660) → service | `wexjournal` | yes | another account; writes the journal; no process as `wexsys` |
| `wexprefetchd.socket` (0666) | `wexcache` | yes | another account; no process as `wexsys` |
| `wex-accounts.path`, `wex-accounts-blank.path` (`/etc/passwd`, `/etc/shadow`, `/etc/group`) | root | no (root-owned files) | not triggerable by `wexsys` |
| `wex-accounts.timer` and the boot units (`wex-boot1`, `wex-bootlog`, `wex-failure-check`, `wex-oobe`, `wex-setup`, `wex-textsetup`, `wex-startup-check`, `wex-timesync1`, `wex-locale-gen`, `wex-journal-bridge`) | root or their own accounts, at boot or by timer | no direct trigger | none starts a process as `wexsys` (repository grep for `runuser`, `setpriv`, `su`, `systemd-run` with `User=wexsys`: only the three rows above) |
| D-Bus `org.wineexplorer.Boot1`, `org.wineexplorer.TimeSync1` | root, activated as `wex-boot1.service`, `wex-timesync1.service`, polkit-gated (`installer/polkit/*.policy`) | callable | act as root on boot and time settings; start nothing as `wexsys`; polkit rules decide who may call |
| wexhost | a Wine DLL inside the calling client (`src/dlls/wexhost`) | n/a | not a separate service; no root command-running verb. It calls system D-Bus services from the client (polkit-gated, rows below) and launches desktop apps with `g_app_info_launch` and `e1s6.c`'s `fork`. **GLib may launch a `DBusActivatable` application by sending `Activate`/`Open` over the session bus** instead of forking (W3), so the app then runs wherever that bus's activation runs. **Disposition (X4): the invariant is that no unconfined bus or activation manager of `wexsys` is reachable.** A bus a client starts itself runs in that client's domain, so activation through it stays confined; an existing unconfined one would not. It holds because: no systemd user manager exists for `wexsys` (masked), so there is no `/run/user/<uid>/bus` and no systemd-backed activation; nothing on the image starts a `dbus-daemon` as `wexsys` outside the helper (the inventory script checks it); at session 0's start, and after every restart of the helper, the **sweep** ends every process of `wexsys` outside the server's unit cgroup and the helper's subtree (section 2, "The start-up sweep"), so a leftover unconfined bus does not survive into a running session 0; a bus of **another** user (a desktop user's session bus, found through X11 autolaunch or an address file) refuses `wexsys` (D-Bus's `EXTERNAL` authentication checks the connecting uid); the passwd home has no `~/.dbus` address file. Leaving `DBUS_SESSION_BUS_ADDRESS` out of the environment only avoids **accidental** discovery; it is not what enforces confinement, since a client can set it itself. Tests: an unconfined `dbus-daemon` of `wexsys` started by root before session 0 starts is gone after the sweep; a client that sets `DBUS_SESSION_BUS_ADDRESS` to a desktop user's bus is refused by that bus; `/run/user/<uid of wexsys>/bus` does not exist; `dbus-launch --autolaunch` from a client starts a bus in that client's domain; `gio launch` of a `DBusActivatable` test application from a client runs it in the client's domain |
| sshd drop-in (`installer/ssh/sshd-wineexplorer.conf`) | | | WineExplorer installs no SSH server; the drop-in gains `DenyUsers wexsys` (and the helper's account) for images where one is added |

**Debian packages on the image (from the package list):**

| Package (class) | Route | Disposition |
|---|---|---|
| `sudo`, `pkexec` (setuid) | run a program as another user | `PR_SET_NO_NEW_PRIVS` in every client makes setuid/setgid bits inert, so neither gains anything; no sudoers entry for `wexsys` |
| `polkitd` | authorisation for other services | a polkit rule (`installer/polkit/49-wexsys.rules`, new) returns `NO` for every action whose subject is `wexsys`, except an explicit list of actions session 0 needs (none known today); it only matters for services that consult polkit, which the rows here record |
| `systemd` (logind, user managers, `systemd-run`, linger) | a user manager or a transient unit as `wexsys` | no login session exists for `wexsys` (no shell; `runuser`'s PAM stack has no `pam_systemd`); `user@<uid>.service` masked; any existing linger file removed and `set-user-linger`/`set-self-linger` refused by the polkit rule; existing user managers or user buses for `wexsys`: none can exist on an image built this way, and the inventory script reports any (with their `DBUS_SESSION_BUS_ADDRESS`) for cleanup; `manage-units` refused (transient units with `User=`) |
| `dbus` (system bus activation) | activating a service | the inventory covers **the bus's effective configuration**, not one directory (W3): the inventory script asks the running system bus for its activatable names (`org.freedesktop.DBus.ListActivatableNames`) and, for each, resolves the activation file the daemon actually uses from every service directory it is configured with (`/usr/share`, `/usr/local/share`, `/etc`, `/run`, `/lib/dbus-1/system-services`, and any `<servicedir>` in `/etc/dbus-1/system.d` and `/usr/share/dbus-1/system.d`), then the `User=` and, for `SystemdService=`, the unit's `User=`/`DynamicUser=`; none in the package list runs as `wexsys` (accountsservice, polkit, NetworkManager, wpa_supplicant, logind, hostnamed, timedated, localed, WineExplorer's two). Session buses: none for `wexsys` outside a domain (wexhost row); their activation directories (`$XDG_DATA_DIRS/dbus-1/services`, `~/.local/share/dbus-1/services`) are root-owned or absent for `wexsys`. Test: activation of every activatable name from a confined client creates no `wexsys` process outside a domain |
| `network-manager` (dispatcher scripts) | root scripts on connection events | NetworkManager's polkit actions are refused for `wexsys`, so it cannot change connections, hostnames or DNS through NetworkManager. **Dispatcher scripts (W3):** the inventory script lists every file in `/etc/NetworkManager/dispatcher.d` (and its `pre-up.d`, `pre-down.d`, `no-wait.d`) and `/usr/lib/NetworkManager/dispatcher.d`; for each, the events it handles, the environment it reads (`CONNECTION_ID`, `DEVICE_IFACE`, DHCP options, `CONNECTION_FILENAME`), whether any value comes from a source `wexsys` can write (a connection file, the hostname, a file in the machine root), and whether it runs a command chosen by that value. The package list's NetworkManager ships `01-ifupdown` (runs `run-parts /etc/network/if-*.d`, root-owned scripts, with the interface and method as data). Disposition per script; a script that runs anything chosen by `wexsys`-writable data is a finding to fix before release. Test: from a confined client, every NetworkManager D-Bus method that changes state → refused |
| `accountsservice` | create/delete users | polkit-gated (refused for `wexsys`, tested) |
| `unattended-upgrades` (timer) | root package upgrades | not steerable by `wexsys` (reads root-owned apt configuration) |
| `spice-vdagent`, `qemu-guest-agent`, `open-vm-tools`, `hyperv-daemons` | host-driven agents; the guest agents can run commands as root on the **hypervisor host's** request | not reachable from session 0 (their channels are root-owned devices); the host is outside the threat model |
| `lightdm`, Xorg, PAM (`login`, `lightdm`, `su`, `runuser`, `sudo`, `polkit-1`, `cron` if present) | a login as `wexsys` | `wexsys` has `/usr/sbin/nologin` and a locked password; **the inventory script prints each PAM stack in order**, with any `pam_exec` line and whether `pam_access` is called before it; `/etc/security/access.conf` gets `-:wexsys:ALL` and only counts in stacks that call `pam_access` (recorded per stack) |
| `cron`, `at` (if live-build adds them: not in the package list) | a job started as the user | `crontab` and `at` are setgid/setuid, so `PR_SET_NO_NEW_PRIVS` stops them. **Only `wexsys` is excluded, and everyone else's effective permission stays exactly as it was (W4, X3).** For each of cron and at, by which files exist: (a) an allow file exists: remove `wexsys` from it if listed (an allow file takes precedence over a deny file; other users unchanged); (b) only a deny file exists: add `wexsys` to it; (c) **neither exists**: leave both absent when absence already excludes `wexsys`, which is the case for `at` on Debian (no files means only root may use it) and for cron only when the site configuration makes absence root-only; when absence means "every user may" (Debian's cron default), create the deny file containing `wexsys` only, which changes nothing for anyone else. Setup also removes `wexsys`'s existing jobs (`/var/spool/cron/crontabs/wexsys`; `atq`/`atrm` as root for its `at` jobs). Tests, for each of cron and at and each of the three cases (allow file exists, only deny file exists, neither): `wexsys` is refused, and an ordinary test user's access is the same before and after setup |
| CUPS (not in the package list) | backends run as root or `lp` | not installed; if added, its queue administration is polkit- and `lpadmin`-gated (refused for `wexsys`), and the inventory lists backends |
| udev rules (`RUN`, `PROGRAM`, `IMPORT{program}`, `SYSTEMD_WANTS`) | root programs or units on device events | events come from the kernel and from daemons as well as from `/sys/.../uevent` writes (W3). Disposition, in two parts: (1) **what `wexsys` can make the kernel or a daemon emit**: the inventory script lists every device node `wexsys` can open (by mode and its groups: expected only `/dev/null`, `zero`, `full`, `random`, `urandom`, `tty`, `ptmx`, `pts/*`, `fuse`, `shm`, and `dri/renderD*` if the render group is in its allow-list, which it is not) and every daemon API it may call (the polkit-gated ones above); opening those creates no device events (pseudo-terminals and FUSE mounts are not uevents; user namespaces' network devices raise events only in their own namespace); (2) **every rule with `RUN`, `PROGRAM`, `IMPORT{program}` or `SYSTEMD_WANTS`**, listed with the subsystem it matches and the properties it passes to the program, so that a later change that lets `wexsys` cause such an event is visible. Test: `udevadm monitor` on the image while a confined client opens every device it can and calls every permitted daemon method → no event from those actions |
| socket-activated units with `User=` | per-connection processes | the inventory script lists every `.socket` with its permissions, `Accept=`, and the service's `User=`; in the package list only WineExplorer's own (above) |
| root ptrace or crash helpers (`systemd-coredump`, `gdb`) | reading or changing a process's memory | none in the package list; non-dumpable processes produce no core dump (`suid_dumpable` 0); the inventory reports any installed |
| MTA (`.forward`, procmail) | mail delivery runs a pipe as the user | none in the package list; the passwd home is root-owned and empty anyway |

**`scripts/b238-route-inventory.sh`** (P5; run on an installed image as root, read-only): prints setuid/setgid files,
`id -G wexsys` against the allow-list, `wexsys`'s passwd entry and home ownership, existing processes, user managers,
linger files and user buses of `wexsys`, every system D-Bus activation file with its `User=`/`SystemdService=`, every
socket, timer and path unit with its trigger and the service's `User=`, every PAM stack in order (marking `pam_exec`
and `pam_access`), cron/at presence, spools and allow files, udev `RUN` rules, NetworkManager dispatcher scripts,
CUPS backends, MTA presence, and `/dev/userfaultfd`'s mode. Its output for the release image, with a disposition per
line, is a gate for real protected admission (C13).

### The start-up sweep (the reviewer, X9; protocol X10, fail-safe X11)

An unconfined process of `wexsys` left from before session 0 started (a bus, a script started by root) could signal
protected processes. The sweep finds and ends such processes. It keys on **where a process is in the cgroup tree**,
not on the helper's memory of what it placed, so a restarted helper (whose memory is empty) does not end all of
session 0. Reading `/proc` is not atomic and credentials and cgroups can change while it reads, so the sweep is a
protocol, run by the helper as root, not a single pass.

**What is allowed, and what a candidate is.**

- **Allowed** processes are those whose cgroup is the server's unit cgroup (`wex-session0.service`: the server and
  what it starts itself) or inside the helper's delegated subtree (every placed process, `inv-*/launch-*`). The
  placement invariants keep every legitimate client allowed from its first instruction: helper children are born in
  their `launch-<n>` (`CLONE_INTO_CGROUP`); a child the SCM forks inherits the SCM's own cgroup, which is inside the
  subtree, until the helper moves it into its own launch, so it is never outside the allowed set either.
- **A candidate** is a process outside both whose thread group has **any thread** with a real, effective or saved
  uid equal to `wexsys`'s (credentials are per thread, so every `/proc/<pid>/task/<tid>/status` is read, not only the
  leader's). A thread group whose threads hold `wexsys` and other uids at the same time (a root daemon acting
  temporarily as `wexsys` in one thread) is **mixed**: it is not killed; if it is still mixed on the next pass, the
  sweep aborts (below), since the inventory should have explained it.

**Reading a process without mistaking it for another (Y5).** The helper uses **process** pidfds (`pidfd_open(pid,
0)`, never `PIDFD_THREAD`). A pidfd is not a `/proc` directory, so to read `/proc` for it the helper: (1) opens the
pidfd; (2) opens `/proc/<pid>` as a directory descriptor (`O_DIRECTORY`); (3) checks through the pidfd that the process is still alive (`pidfd_send_signal` with
signal 0). While a process is alive its pid number cannot be reused, so the directory opened in (2) is that process's;
from then on every read goes through `openat(dirfd, "status"/"cgroup"/"task/...")`, and reads through a directory
descriptor of a process that has died fail (`ESRCH`, or `ENOENT` for an entry that is gone) rather than reading
another one. A process that dies between the steps, or while it is read, is an ordinary exit race (`ESRCH` or
`ENOENT`): it is skipped when discovered, and counted as exited when it was a stopped candidate; any other failure is
an abort.

**The closed-creation invariant (Y2).** Repeated scans find what exists; they cannot rule out a process of **another**
uid that switches to `wexsys` later (a privileged thread calling `setresuid`), or a process an external manager moves
into or out of an allowed cgroup afterwards. So the design requires that, **throughout a sweep and throughout
protected operation**, no such route exists, and checks it:

- **No other process becomes `wexsys`:** on the image, nothing but the helper switches to `wexsys` (the Q2 inventory:
  `runuser`/`systemd-run`/`su` uses moved to `wex-s0-run`, cron and at closed, no PAM login); the inventory script's
  output is the gate.
- **No external migration into or out of the allowed cgroups:** systemd does not touch processes inside the helper's
  delegated subtree; moving a process into the server's unit cgroup or the subtree from outside needs write access to
  root-owned `cgroup.procs` files (X1) or a systemd unit operation (`StartTransientUnit` with PIDs, `systemctl
  --attach`), which polkit refuses `wexsys` (Q2).
- **Root deliberately breaking it** (running a `setresuid` to `wexsys` by hand, writing `cgroup.procs` as root) stays
  out of scope, as root does throughout this note.
- `CLONE_PARENT` and reparenting do not evade the sweep: it enumerates every process in `/proc`, whatever its parent.

**Before the sweep (serialisation, X10).**

1. **Admission is gated.** The helper tells the server a sweep is starting; the server admits no protected process
   until the helper reports the sweep clean (at session 0's start, admission has not begun yet).
2. **Launches and migrations are serialised.** The helper takes its launch lock: it starts no placed launch, moves
   no SCM child into a launch, and answers launch requests only after the sweep (they wait, they are not refused).
   The SCM's own forks still happen, but they land in the SCM's cgroup inside the subtree (above), so they are never
   candidates and cannot race the sweep.

**The passes (X10).** Bounded: at most 10 passes, and at most 5 seconds of wall time.

3. **Discover and validate.** Enumerate `/proc`; for each pid, take a process pidfd and its `/proc` directory
   descriptor as described above (Y5; a vanished pid, `ESRCH`, is skipped); read `cgroup` and every
   `task/<tid>/status` through that directory descriptor. Classify: allowed, candidate, mixed, or other user.
4. **Validate the whole new set before touching anything.** If any candidate turns out to be the server, or is in the
   server's unit cgroup or the helper's subtree, the classification is wrong: **abort** (below) before any signal.
5. **Stop the new candidates, and confirm they stopped (Y1, Y4).** First record each candidate's **prior state**: a
   thread group whose every task is already in state `T` (stopped by someone else before the sweep) is marked
   *pre-stopped*. Then `pidfd_send_signal(SIGSTOP)` to each (the whole thread group). A delivered signal does not prove
   every thread stopped (the stop can be pending, a tracer can intercept it, someone can send `SIGCONT`), so a
   candidate counts as stopped only when **every task** in `task/*/stat` (read through its directory descriptor, Y5)
   shows state `T`. Within the sweep's bound the helper re-reads until that holds, and:
   - a task in `t` (stopped by a tracer) counts only if its tracer (`TracerPid` in that task's `status`) is itself a
     stopped candidate; otherwise the tracer could resume it: abort;
   - a task in `D` (uninterruptible) is waited for within the bound; **any task still in `D` at the bound: abort**,
     with no exception (Z1: `wchan` names a kernel function, not which child a `vfork` parent waits on, so the sweep
     does not guess; a `vfork` child normally `execve`s or exits within milliseconds, so this costs almost nothing);
   - a task found running again after it was confirmed stopped (an outside `SIGCONT`): abort.
   Confirmed groups go into the stopped set. Stopping ends nothing; an abort continues only what the sweep stopped
   (below).
6. **Repeat** from step 3 until a pass finds no candidate that is not already stopped (a clean pass). Processes a
   candidate forked before it was stopped are found as new candidates in the next pass. If no clean pass is reached
   within the bound (something keeps creating unconfined `wexsys` processes: a root daemon the inventory missed),
   **abort**.

**Ending them (X10).**

7. **Revalidate the whole stopped set** once more: cgroup, per-thread credentials **and every task still in `T`**
   (or a quiescent `t` as in step 5), each through its directory descriptor after confirming its pidfd
   alive (a stopped process cannot change its own credentials or cgroup). Any change or doubt: abort, nothing killed.
8. **Kill** each with `pidfd_send_signal(SIGKILL)` (the whole thread group).
9. **Confirm they ended**, rather than trusting the signal's success: wait on each pidfd (readable when the thread
   group has exited), and then check `/proc/<pid>/task` through the pidfd: no task may be in any state but zombie or
   dead. A **fully dead zombie** (every task gone, the leader waiting to be reaped by its parent) is done: it runs
   nothing and holds no credentials that can act. A **zombie leader with live threads** is not done: the sweep waits
   for those threads. Anything still alive after 5 seconds, **including a task in uninterruptible sleep (`D`) that
   has not exited**, is a failure: abort; it is never counted as success.
10. **One more clean pass** (step 3) must find no candidate at all; otherwise repeat from step 3 within the same
    bound, then abort.
11. **Report clean**: the helper releases its launch lock and tells the server; admission resumes.

**Logging.** Each kill at warning level: pid, executable, cgroup path, parent's pid and executable, the reason
"unplaced wexsys process"; each stop at info level; a summary line per sweep (passes, stopped, killed).

**Abort and the fail-safe (X11, Y3, Y4).** The sweep aborts on: a candidate that is in an allowed place or is the
server (step 4, step 7); a mixed thread group seen twice; quiescence not confirmed within the bound (step 5); no clean
pass within the bound; a task that does not exit within 5 seconds (step 9); **any unexplained failure** (`/proc`
unreadable for a process whose pidfd is alive, a pidfd that cannot be opened for a reason other than `ESRCH`, a signal
that fails for a reason other than the process having exited). Every abort then does all of the following:

- **Rollback (Y4, Z3):** the sweep records **every `SIGSTOP` it issues** at the moment it issues it, whether or not
  the group was later confirmed stopped (a stop can be pending or partial), and `SIGCONT` goes to every one of those,
  never to a *pre-stopped* one; a `SIGCONT` that fails for a reason other than the group having exited (`ESRCH`) is
  logged as an error and is itself an abort condition: with protection active it leads to the teardown below, never
  to a silent continuation;
  "nothing ended" means no sweep-issued `SIGKILL` was sent: before step 8 none was; after kills began (steps 8-10),
  what is dead stays dead (it was validated as a whole in step 7) and the rest of the sweep's stopped groups are
  continued.
- **The launch lock is released** and every queued request is answered, never left waiting (Y3).
- **An error is logged naming the cause (Z5)**, so an inventory gap can be closed at once: the failing check (for
  example "unplaced wexsys process still alive after SIGKILL", "traced by an unstopped tracer", "no clean pass within
  the bound", "SIGCONT failed"), and for the process that caused it, its pid, executable, **unit** (from its cgroup
  path), parent's pid and executable; an abort that no single process caused (a `/proc` read failure) names the
  operation and the error. Then:
  - **if no protected process is running** (session 0's start, or a helper restart before any admission): ordinary
    (unprotected) launches proceed as usual, queued ones included; **protected admission is refused** (queued
    protected requests fail with 577, as any protected request does while C13's conditions are unmet) until the next
    session 0 start;
  - **if protected processes are already running** (a helper restart while protection is active), refusing new
    admissions would not protect the running ones, so **session 0 is torn down, with a bound and escalation** (Y3,
    Z2): queued launch requests fail; the helper (root) **starts a real systemd job**, `RestartUnit` on
    `wex-session0.service` over the system bus (mode `replace`), so systemd's stop timeout applies, not only an
    internal request. The unit has **no `ExecStop=`**, `KillMode=control-group`, `KillSignal=SIGTERM` and
    `TimeoutStopSec=45`, so its stop has one phase. The timeline, from the moment the helper issues the job (t = 0):
    systemd sends `SIGTERM` to the server, which begins its orderly stop of its clients; at t = 30 s the helper writes
    `cgroup.kill` on its own subtree (every placed process); at t = 45 s systemd sends `SIGKILL` to everything left in
    the unit's cgroup (the server and what it started itself). So the whole teardown is bounded at about **45 seconds
    plus the kernel's time to finish exits**; systemd then starts the unit again, and the next start runs the sweep
    before any admission (M6 covers what a restart means for the users' sessions). A task that survives even
    `SIGKILL` (uninterruptible) is left to the kernel and logged; the next start's sweep aborts if it is still
    there.
- **No restart loop (Z5).** A teardown takes every session 0 service down; repeating it would take the system down
  over and over for a cause that is still there. So the helper records each abort that led to a teardown (time and
  cause) in a root-owned file under `/run/wineexplorer` (cleared at reboot). When a **second abort followed by a
  teardown** happens within the **loop window** (a setting, default 10 minutes, `/etc/wineexplorer/session0.conf`),
  the restart that follows brings session 0 back with **protected admission refused** for its whole lifetime: its
  ordinary services run unprotected, the sweep still runs and logs, and an error is logged once naming the cause of
  both aborts and saying that protection is off until a reset. No further teardown happens in that state (there is
  nothing protected to defend). This is still no false protection: nothing claims to be protected. **Protection comes
  back** at the next clean start after a reboot (the record is in `/run`) or after an administrator resets it
  (`wex-s0-run --server-control protection-reset`, root only, which clears the record and restarts session 0).

**The cost, plainly (Y6).** The sweep chooses **no false protection over availability**: repeated aborts (for example
an image where something keeps creating unconfined `wexsys` processes) mean **protected processes are never
admitted** on that machine until the cause is removed, and a failed sweep while protection is active **interrupts
every session 0 service**, protected or not, through the teardown. Both are logged as errors with the reason, so an
administrator can find the cause (the inventory script names the usual ones).

**When.** At session 0's start before any protected admission, and after every restart of the helper (with admission
gated for the whole of it, step 1). **Not the sweep's:** leftovers of an older session 0 epoch inside the helper's
subtree (placed processes of a server that has since restarted) are M6's to handle (epoch ends, as
`docs/SESSION0_CROSS_SERVER.md` describes).

**Tests.** An unplaced `wexsys` process started by root (an unconfined `dbus-daemon`, a `sleep`) is ended, with the
warning line; one that forks continuously (a fork loop) is stopped and ended with all its children within the bound;
a process whose worker thread alone has `wexsys`'s uid is found; a zombie leader with a live `wexsys` worker is not
counted done until the worker exits; a mixed thread group seen twice aborts; a hook that makes the set include the
server aborts before any signal, continues the stopped processes, and refuses admission; a helper restart with a
protected test service running and an unkillable candidate (a hook) tears session 0 down and the next start is clean;
the server and placed processes survive a helper restart and its sweep; launch requests during a sweep wait and then
succeed. Draft 13's additions: a candidate under `ptrace` by an unstopped tracer aborts; a task held in `D` past the bound
(a test hook) aborts, a `vfork` parent whose child `execve`s quickly is stopped normally; an outside `SIGCONT`
between steps 5 and 7 aborts; a candidate stopped before the sweep (pre-stopped) is not continued by a rollback;
after an abort with no protection active, queued ordinary launches complete and queued protected requests fail with
577; the protection-active teardown finishes within 45 seconds even with a client that ignores the orderly stop and
one that ignores `SIGTERM`. Draft 14's: the teardown appears as a systemd job (`systemctl list-jobs` shows the restart)
and ends within 45 seconds plus exit time from the job's start; a group that receives the sweep's `SIGSTOP` but
exits before confirmation is not continued twice and causes no error; a `SIGCONT` that fails (a test hook) aborts and,
with protection active, tears session 0 down; a process that disappears while its `task/` entries are read is counted
as exited (`ENOENT`). Z5's: each abort's error line names the failing check and the causing process's pid,
executable, unit, parent pid and executable; two aborts with teardown within the loop window (a test hook keeping an
unkillable candidate) are followed by a start with protected admission refused, ordinary services running, one error
line naming both causes and no third teardown; after `protection-reset` (or a reboot) and with the cause removed, the
next start admits protected processes again.

### Landlock signal scoping, measured (S1)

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

Still to measure (K4, K6), on a lab VM with Debian 13's 6.12 kernel where Yama can be set to 0 without touching
other machines: Landlock's `ptrace` restriction on its own, `process_vm_readv`, `/proc/<pid>/mem` and `pidfd_getfd`
across domains; `kill(-pgid)` and `F_SETOWN`/`SIGIO` across domains; the seccomp filter from 64-bit and `int 0x80`
32-bit code; io_uring and userfaultfd refused. These are the first `s0_protect` rows.

`ptrace`, `process_vm_readv` and `/proc/<pid>/mem` were refused in every row, including outside any domain, because
the host kernel runs Yama at `ptrace_scope` 1 (a global setting of the shared WSL kernel, not changed for the probe);
those rows therefore show Yama, not Landlock, and the design relies on non-dumpable for them. **Debian 13's own
kernel** (`linux-image-6.12.117+deb13-amd64`, its packaged config read without installing it) has
`CONFIG_SECURITY_LANDLOCK=y`, `landlock` first in `CONFIG_LSM`, `CONFIG_SECCOMP_FILTER=y` and Yama; the signal scope
is Landlock ABI 6, which Linux 6.12 introduced. The probe ran on WSL's 6.18, not on 6.12 itself: the suite's first
`s0_protect` row repeats it on the image's kernel.

### Placement, the launch contract and the launch invariant

**Placement (C8): every child goes through a placement rule.** A protected process's children inherit its domain,
so a child must be placed where it belongs:

- a protected child the creator dominates (`SAME` or a dominated level), or any child of the SCM it dominates
  (every unprotected service, PPL Windows, Antimalware and Lsa services): launched by the creator itself into a new
  nested domain (the SCM path, K8), or by the helper;
- a protected child the creator does not dominate, or any child of a less-protected creator: the helper, into a
  sibling domain;
- **an unprotected child of a protected process other than the SCM**, `CreateProcessAsUser` and protection
  downgrades included, and **a Unix program started by a protected process** (`fork_and_exec` of a non-PE file,
  K5): the helper, into a new unprotected domain with the filter. Draft 5 refused Unix launches from protected
  processes; draft 6 routes them through the helper instead, so a protected service can still run an ordinary Unix
  helper program.

**The helper launch contract (K5).** What the creator's `CreateProcess` gives the child must not change when the
helper, not the creator, is the Linux parent. Wine keeps most of it in the server already:

| Part | Where it lives in Wine | With the helper |
|---|---|---|
| Inherited Windows handles, `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` | the server copies them in `new_process` (`copy_handle_table`) | unchanged: server objects, no Unix descriptors |
| Standard handles (`STARTUPINFO` hStdInput/Output/Error) | handle values in the process parameters; console handles are server objects | unchanged |
| Unix standard streams and a Unix console/tty (for Unix-side output) | today the creator's fds 0-2 are inherited across fork (`dlls/ntdll/unix/process.c`, `spawn_process` near line 565) | the creator passes its fds 0-2 to the server with Wine's existing fd passing (`send_client_fd`), and the server hands them to the helper for the child; no other creator fd reaches the child |
| Current directory | the Windows directory in the process parameters; the Unix cwd set before exec | the server derives the Unix cwd from the Windows current directory (D1: never the creator's Unix cwd) |
| Environment | the Windows block in the process parameters | the Windows block passes as data; the Unix environment is built by the server (D1) |
| Token, session, job, priority class | the server, in `new_process` | unchanged |
| `CREATE_SUSPENDED`, debug flags | the server creates the first thread suspended | unchanged |
| Exit code, waits, `GetExitCodeProcess` | the server's process object; the client reports its exit | unchanged; the helper (the Linux parent) reaps the Unix process and tells the server if it died without reporting (as `process_poll_event` does today) |
| Failure before the child runs (`execve` error, missing loader) | `spawn_process` reports it through a pipe and `NtCreateUserProcess` returns the status | the helper reports the errno over its channel; the server fails the pending `new_process`, and `NtCreateUserProcess` returns the same status as today |
| Process group, controlling terminal | inherited from the creator | a new session per helper launch (`setsid`); Unix programs that need the creator's terminal get it as fds 0-2 above |

**Cost.** A helper launch is one extra round trip (creator → server → helper → fork/exec) compared with the creator's
own fork. It is not claimed to be free: section 6b lists it, and the suite times a service start, a `CreateProcess`
from a protected service and a Unix helper launch against today's numbers before anything is called acceptable.

**The SCM's own launches (K8).** The SCM dominates every unprotected service and every protected level below PPL
WinTcb except PP ones, so it launches those itself, without a helper round trip, under these conditions:

- **Post-fork safety in a multithreaded process:** everything the child needs (the filter program, the argument and
  environment vectors, the descriptor list) is built before `fork`; after `fork` the child makes only raw system calls
  (`setsid`, `prctl`, `landlock_create_ruleset`, `landlock_restrict_self`, `seccomp`, `close_range`, `dup3`,
  `execve`, `_exit`), no allocation, no locks, no library calls.
- **Descriptors:** `close_range` closes everything above the prepared set (the child's server socket and fds 0-2).
- **Admission:** every child of the SCM, protected or not, is admitted as section 2's admission describes: the SCM is
  a trusted launcher, registers the child's pidfd with its record, and the child connects with `SCM_CREDENTIALS`.
- **Cgroup placement (X1):** the child starts stopped; the helper moves it into its `launch-<n>` before the SCM
  releases it (section 2, "Who may write the cgroups"). This is one short helper message, not a helper launch; the
  benchmark below includes it.
- **Reaping:** the SCM reaps its Unix children with a pidfd per child in its existing wait loop; the server learns of
  unexpected deaths as above.
- **Benchmark first:** the reviewer expects this to save the helper round trip for service starts; the suite measures
  both paths before the SCM path is preferred.
- **Not equivalent to sibling placement** (Codex): the SCM keeps Linux signal authority over every nested child, which
  is right only because it dominates them; a child it does not dominate (PP Windows) goes through the helper.
- **Audit row (the reviewer):** session 0's `services.exe` never uses ntdll's `fork_and_exec`/`spawn_process`; its only
  launch paths are the SCM path above and the helper.

**The launch invariant (C10, D1, K4).** `execve` resets dumpability, and with a dynamically linked program `ld.so`
runs before the program's entry point. So the protected process's **first executed code is static**:

1. The server creates an **admission record** (section 3) and asks the helper (or, for a child it dominates, the SCM
   path) to launch.
2. Before `execve` the launcher, already `session0_user` through the credential transition of section 2 (groups,
   capability sets, `PR_SET_NO_NEW_PRIVS`, `setresuid`, in that order, each verified), calls `setsid`, creates the new
   Landlock domain and installs the seccomp filter, closes every descriptor except the prepared set, and `execve`s
   **Wine's preloader**, opened by the launcher and checked before it is run (X12: root-owned, not writable by group
   or others, **no set-user-id or set-group-id bit, no file capabilities** (`security.capability` extended attribute
   absent); `PR_SET_NO_NEW_PRIVS` would make such bits inert anyway, and a file with capabilities could fail to run
   under an empty bounding set), then run from that descriptor (`execveat` with `AT_EMPTY_PATH`, so the checked file
   is the file run), a statically linked executable with no interpreter (`PT_INTERP`) and no dynamic
   dependencies, with the server-built environment (D1). Between the launcher's `setresuid` and the `execve` the child
   runs only launcher code; it is outside any domain if the helper launched it, which no confined client can signal or
   trace (a domain cannot reach outside itself: measured for signals), and inside its new domain if the SCM did.
3. **The preloader's first two system calls**, before it reads its arguments or maps anything, are
   `open("/proc/self/mem", O_RDWR)` and then `prctl(PR_SET_DUMPABLE, 0)`; if either fails, the preloader exits with
   a status the launcher reports, and the launch fails (no fallback). From then on the process is non-dumpable.
   **The order is measured, not chosen (WO-0b, 2026-12-05, Debian 13's 6.12 kernel):** once a process is
   non-dumpable the kernel makes `/proc/<pid>/mem` (and `environ`, `fd`, `maps`, `status`, `cmdline`) root-owned,
   so an unprivileged process can no longer open its **own** `/proc/self/mem` (`EACCES`); a descriptor opened one
   system call earlier keeps working after the process becomes non-dumpable (the server's forced write through it
   into a read-only page succeeded and was seen by the process). The one system call during which the process is
   dumpable runs in its own new Landlock domain, which no other client shares; with Yama at 0, `ptrace`,
   `process_vm_readv`, `/proc/<pid>/mem` and `pidfd_getfd` from another domain were all refused (WO-0b), so only the
   server and the helper, outside every domain, could reach it in that instant.
4. **Admission and the server's memory authority, still in the preloader (W6, V3).** Before mapping anything, the
   preloader, with raw system calls only: connects to the server's master socket; sends the launch record's id with
   `SCM_CREDENTIALS`, and the `/proc/self/mem` descriptor it opened in step 3 with `SCM_RIGHTS` on the same
   connection; then closes its own copy. The server, before
   accepting: checks the identity (the credentials' pid against the launcher's pidfd, the uid, the record unused,
   section 2 admission); checks **`/proc/<pid>/mem` owned by root** (measured in WO-0b: the entries inside
   `/proc/<pid>` of a non-dumpable process are root-owned, but the `/proc/<pid>` directory itself keeps the process's
   uid, so the directory is not the thing to check); checks the descriptor: `fstatfs` reports procfs (`PROC_SUPER_MAGIC`), `fcntl(F_GETFL)` shows
   `O_RDWR`, and `/proc/self/fd/<n>` in the server reads `/proc/<pid>/mem` for the authenticated pid. Any failure kills
   the half-started process and fails the launch (no fallback, C13). The server keeps the descriptor for the process's
   lifetime and uses `pread`/`pwrite` on it wherever it reads or writes that process's memory today
   (`server/ptrace.c` near lines 363 and 398, the PEB debug flag at `server/process.c` near line 1454). Why it is
   needed: a non-dumpable process refuses `/proc/<pid>/mem` and `process_vm_readv` to the server too (an ordinary
   same-uid process; being outside Landlock does not bypass the dumpability check). Why it works: the kernel takes
   the address-space reference when the file is opened, so the descriptor keeps working after the process is
   non-dumpable; the process never `execve`s again, so the reference stays its own; Debian 13's 6.12 kernel is built
   with `CONFIG_PROC_MEM_ALWAYS_FORCE=y` (read from its packaged configuration), so writes through the descriptor reach
   private read-only pages too (a debugger's breakpoint in code, the PEB flag). The server still never uses `ptrace` on
   a protected process; thread context and suspension use its signals, which dumpability does not affect.
   `PR_SET_PTRACER` (ntdll `server.c` near line 1707) is for Yama and stays for unprotected clients. **The server
   closes the descriptor when the process object is destroyed and never passes it on** (to no other process, in no
   reply, over no link).
   **Before relying on forced writes (Codex's refinement on W6):** `CONFIG_PROC_MEM_ALWAYS_FORCE=y` is only the
   packaged default; the `proc_mem.force_override=` boot parameter can change it. So when session 0's server starts,
   it runs a self-test: the helper places a small test process, the server writes through its self-memory descriptor
   into one of its private read-only pages and reads the change back; if that fails, protected admission is refused
   for the server's lifetime (C13), with one log line.
5. The preloader then maps Wine's loader and the dynamic linker (as Wine's preloader does today) from Wine's root-owned
   installation; the dynamic linker resolves dependencies with an empty `LD_*` environment (D1), from the root-owned
   system library directories and Wine's own `$ORIGIN`-relative paths inside its root-owned tree; the loader then
   checks each `.so` it `dlopen`s (section 3). Nothing in a protected process `execve`s again, and no credential
   changes follow (a credential change would reset dumpability). ntdll's later server connection setup uses the
   connection the preloader opened (the session 0 inherited-socket path in ntdll, `dlls/ntdll/unix/server.c` near
   lines 1657-1662, is removed for session 0, and so is the server's unconditional process creation on a master-socket
   connection, `server/request.c` near line 698; B241 covers the latter).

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
configuration). **An eligible program loads no script host or interpreter** (the reviewer's criterion, standing in for
R3 at the builtin levels), takes no secret on its command line (section 2, `/proc` disclosure), and starts Unix
programs only through the helper. A new entry is a reviewed change. **The registered antimalware signers**,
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
- **Writable shared image sections (C5, K3).** On Windows every process that maps the same image shares its shared
  sections, protected or not, and any mapper can write their bytes; Wine does the same. What Linux adds is authority
  over the **backing file** beyond writing those bytes: Wine keeps the shared sections in a temporary backing file
  reused by source-file identity and hands each mapper a read/write handle to it (`server/mapping.c` near lines
  543-550, 660-727, and 1899, where `get_mapping_info` returns `shared_file` with `GENERIC_READ|GENERIC_WRITE`). A
  holder of that descriptor could truncate it (every other mapper then faults with `SIGBUS`), grow it, or keep writing
  after unmapping. Draft 6 keeps Windows' sharing and removes the Linux-only extras:
  - the backing is a `memfd` of exactly the shared sections' size, sealed with `F_SEAL_SHRINK | F_SEAL_GROW |
    F_SEAL_SEAL` when it is created, so nobody can truncate or resize it; writes stay possible, as on Windows;
  - the server hands the backing only to a process mapping that image's view, only for the duration of the map
    request (the client maps it and closes it; the server does not keep a second handle in the client's table), as
    a descriptor, not a `GENERIC_WRITE` file handle the client could reopen or pass on;
  - a retained descriptor lets its holder write the shared bytes, which every mapper of that image may do on
    Windows too; it gives nothing more (no size change, no other file);
  - for a native image the protected process maps the sealed snapshot (below), so its shared sections are shared with
    the processes that map that snapshot.
- **Other shared memory (K3 audit).** Session 0's server shares one session mapping with all its clients: window,
  class, desktop, queue and object state (`server/mapping.c` `create_session_mapping` near line 1583, set up in
  `server/directory.c`; win32u maps it, `dlls/win32u/winstation.c`). Clients open it with `SECTION_MAP_READ`, but the
  section is created with **no descriptor**, so any client could open it for `SECTION_MAP_WRITE` and corrupt the state
  every other process (protected ones included) and the server read. That is a pre-existing Wine difference from
  Windows, where the equivalent shared section is read-only to user mode; **the fix (B239, the orchestrator's, fixed separately before B238's implementation) is a prerequisite of this design
  for every process, protected or not**: the server refuses `SECTION_MAP_WRITE` (and `SECTION_EXTEND_SIZE`) on the
  session mapping for every client, and maps it read-only. Futexes: ntdll's futexes are `FUTEX_*_PRIVATE` on private
  memory (`dlls/ntdll/unix/sync.c`), and the session objects use seqlocks written only by the server, so once clients
  cannot write the session mapping, no client can corrupt or block server or protected-process state through Wine's
  shared memory. The implementation audit repeats this for every `create_mapping`/`alloc_shared_object` caller.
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
launch's identity, and the child's pidfd registered by the launcher. The child's first server connection presents
the record id with `SCM_CREDENTIALS`; the server checks the peer as in section 2's admission, binds the record to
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
| Trust-label ACE on protected services' keys (draft 4) | no trust label; Administrators or SYSTEM can write the key (measured) | **dropped**: Windows' descriptors | the owner's rule. **The restart limitation, plainly:** an administrator or SYSTEM can set a protected service's `LaunchProtected` to 0 (or change its `ImagePath`), and the service then starts unprotected at its next start, exactly as on Windows |
| Recipient check on same-access duplication and inheritance (draft 3, C1) | a handle keeps its access when passed on (handle model; the protected case unmeasured) | **relaxed to Windows' handle model, unmeasured**: checked only where access is granted (open, creation, duplication asking for more) | aligned by the owner's rule; the protected-target behaviour was not measured (the elevated probe did not run) |
| `DUPLICATE_MAKE_GLOBAL` refused for protected targets | no such feature | **kept** | a Wine extension: a handle with no holder would defeat the per-holder rule Windows enforces |
| No debug object ever (draft 3, C3) | debugging needs rights only a dominating process gets (measured); creation cases unmeasured | **aligned**: a debugger attaches only if it dominates; an inherited debugger is not attached to the protected child | Windows' access rule applied to Wine's attach paths |
| `get_process_debug_info` needing more than `QUERY_LIMITED` | `ProcessDebugObjectHandle` needs `PROCESS_QUERY_INFORMATION` | **aligned** for every process | a stock difference, fixed |
| Never in a job (draft 3, C4) | assignment needs `SET_QUOTA` and `TERMINATE` (measured per signer); members are terminated with the job | **relaxed to Windows' assignment rule, creation-time joins unmeasured**: every join path needs those rights; jobs then work as on Windows | Windows' rule applied to Wine's creation-time joins |
| Shared writable image sections refused (draft 3, C5) | shared among all mappers | **dropped**: shared as on Windows | aligned |
| Sealed, fixed-size shared-section backing handed out only for the map (K3) | the shared section's size is fixed; mappers write bytes, nothing more | **kept** | a Linux file descriptor would also allow truncation, growth and writes outside any view |
| The session mapping read-only to clients (K3; B239) | the shared window-manager state is read-only to user mode | **kept** (a stock fix for every process) | Wine creates it without a descriptor |
| Memory layout queries (`APC_VIRTUAL_QUERY`) with `QUERY_LIMITED` (K7) | `NtQueryVirtualMemory` and `VirtualQueryEx` on another process need only `QUERY_LIMITED` for the basic, mapped-file, image and region classes, **protected targets included** (measured on an unprotected target and on a PPL Antimalware target, 64- and 32-bit callers) | **as Windows**: no protected-target exception (draft 6's proposed restriction withdrawn) | Windows allows it |
| Every client connection bound to a server-authorised launch (K1) | the kernel creates every process | **kept** | a same-uid Linux process could otherwise connect to the server outside the sandbox |
| Seccomp filter in protected clients too (K2) | the kernel refuses cross-process scheduling changes without rights | **kept** | Linux allows them across Landlock domains |
| io_uring and userfaultfd refused in session 0 clients (K6) | no equivalent bypass | **kept** | io_uring is invisible to seccomp; userfaultfd can stall faults on shared mappings |
| Static preloader with non-dumpable first; helper launch contract; SCM launch path (K4, K5, K8) | the kernel starts a protected process from the image | **kept** | Linux `execve` resets dumpability and runs `ld.so` first |
| A protected process's command line readable in `/proc` (K6) | needs `VM_READ` | **accepted difference** (more visible than on Windows) | best effort: no secrets on eligible programs' command lines |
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
changes Linux-level signals and a few scheduling calls between session 0 processes, how session 0's processes are
started, and the account's home. Everything below must keep working, **unchanged except for the limitations stated
in its row** (io_uring and userfaultfd for native programs, `getpwuid()` writers, no controlling terminal through
`wex-s0-run`, a helper round trip per launch); section 8 has a suite row for each.

| Function | How Wine does it | Effect of this design |
|---|---|---|
| Start, stop, pause, continue, query, configure services | the SCM (now protected) over its pipe | control unchanged; **starts change**: the SCM launches the services it dominates itself (fork, nested domain, filter, exec: no helper round trip) and PP services through the helper; both timed against today's start before being accepted |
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
| Unix programs started by services (`start /unix`, helpers) | ntdll `fork_and_exec` | none for unprotected services (the child inherits their domain and filter); from a protected process, through the helper into an unprotected domain (one round trip, timed) |
| `CreateProcess` from a protected service | ntdll/server `new_process` | through the SCM path or the helper by placement, with the launch contract above (handles, std streams, cwd, environment, token, suspended start, exit codes, failure statuses as today); timed |
| Programs using io_uring or userfaultfd inside session 0 | Wine uses neither | **a compatibility limitation**: a native program a service runs that needs io_uring or userfaultfd gets `ENOSYS` (or `EPERM` for the device route); none is known among session 0's services, and the shipped helpers are checked by the inventory |
| Unix programs that write under the passwd home (`getpwuid()`) | the account's home was the machine root | **a compatibility limitation**: the passwd home is root-owned; `XDG_*` directories and `HOME` point at writable places, which most programs use |
| Interactive Unix programs through `wex-s0-run` | `runuser` kept the terminal | **a limitation**: no controlling terminal or job control; current users are non-interactive |
| `CreateProcess` by an ordinary service | the client forked the child | through the helper (placement and admission, section 2): one round trip per launch. **A gate, not just a measurement (the reviewer):** an installer-like burst of 200 `CreateProcess` calls from an unprotected session 0 service, timed through the helper route against today's direct fork; **threshold: 10%** (the owner, 2026-12-01): the burst through the helper route may take at most 10% longer than today's |
| Group Policy refresh, image build and update, the suite's session 0 helpers, the boot unit of session 0's SCM | `runuser` to session 0's account, then `wine` through the master socket | each calls `wex-s0-run` instead (one function per script); same exit codes and output; the suite runs them through it |
| A Unix script run by a service that calls `wine` itself | a fresh `wine` connecting to the master socket | served: its `wine` asks through the placed-launch capability and waits; the program runs placed, with the service's token and job (T1); unchanged for the script apart from the round trip |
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
   helper put every session 0 client in a signal-scoped domain under the seccomp filter (protected ones included);
   the launch-bound connections (K1) and the ABI check; the launch invariant with the static preloader (D1, K4), the
   helper launch contract (K5), placement (C8), the `/proc` ownership check; the session mapping read-only (K3).
5. **P4 SCM**: protected `services.exe`, its own launch path for children it dominates (K8),
   `SERVICE_CONFIG_LAUNCH_PROTECTED`, the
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
  a creator cwd set by the creator do not reach the protected child; its `/proc/<pid>/mem` is root-owned from its first
  server request; a client started without an authorised launch is refused at connection (K1); from an unprotected
  session 0 client, raw `kill`, `tgkill`,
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
- **Launch binding and bootstrap (K1, K4, K5)**: a process of `session0_user` started outside the launcher (by root
  in the test) connecting to the master socket → refused; a forged or reused launch record → refused; the
  preloader's non-dumpable state checked from its first server request (`/proc/<pid>/mem` owned by root) and, with a test
  hook, before its first library mapping; `LD_PRELOAD`, `LD_AUDIT`, `LD_LIBRARY_PATH` in the creator's environment
  without effect; a helper launch reproduces inherited handles, standard handles and Unix fds 0-2, the Windows current
  directory, the environment, `CREATE_SUSPENDED`, the exit code and an `execve` failure status exactly as a direct
  launch does; a protected service starting a Unix program through the helper.
- **Cross-domain edge cases (K2, K6)** on the Debian 13 lab VM with Yama at 0: from `wexci`'s domain against an Lsa or
  WinTcb process, `prlimit`, `sched_setaffinity`, `setpriority`, `ioprio_set`, `kill`, `kill(-pgid)`, `F_SETOWN`/
  `SIGIO`, `ptrace`, `process_vm_readv`, `/proc/<pid>/mem`, `pidfd_getfd` all fail and `pidfd_open` succeeds; the same
  from 32-bit code through `int 0x80`; `io_uring_setup` and `userfaultfd` return `ENOSYS`; `/proc/<pid>/cmdline` of a
  protected process is readable and `environ`, `maps`, `fd` are not.
- **Shared memory (K3)**: a client opening the session mapping for `SECTION_MAP_WRITE` → refused (for every process);
  a mapper of an image with a shared section cannot `ftruncate` or grow the backing descriptor; it can write the
  shared bytes (as Windows).
- **Server effects (K7)**: each request in the inventory sent directly to the server with a handle holding exactly the
  allowed set for the target's signer: permitted effects happen, the others fail at the handle; `VirtualQueryEx`
  with a `QUERY_LIMITED` handle on a protected process succeeds, as on Windows.
- **SCM launches (K8)**: services the SCM dominates start through its own path (nested domain: the service cannot
  signal the SCM or another service; the SCM can signal it), a PP service through the helper; the SCM never calls
  `fork_and_exec` (audit row); a service start timed through both paths and the helper.
- **Admission (V1, V2)**: a confined client passes its placed-launch descriptor by `SCM_RIGHTS` to (a) an unconfined
  process of `wexsys` started by root in the test and (b) a process of another uid; neither can connect to the server
  as a client (no record), and (a) can only obtain a placed, confined process with the issuer's token; duplicated
  descriptors and 20 concurrent requests through one descriptor each yield separately placed, separately admitted
  processes; a forged record id, a reused record, a record whose process has exited, and `SCM_CREDENTIALS` claiming
  another pid (refused by the kernel) are all refused; a process started by root as `wexsys` connecting to the master
  socket is refused.
- **T1**: a LocalService test service runs a Unix script that starts `wine whoami-probe`; the probe reports
  LocalService and its integrity level, and the service's job, never SYSTEM; the same from a SYSTEM service reports
  SYSTEM.
- **Server memory authority (V3)**, on the 6.12 lab VM: permitted operations work on a protected process (a
  dominating debugger reads and writes its memory through the server; the server sets the PEB's debug flag;
  `VirtualQueryEx`, which needs only `QUERY_LIMITED` from any caller) and on an unprotected one; denied operations
  fail as before; the self-memory descriptor keeps working after the process became non-dumpable.
- **Placed-launch lifetimes (W2)**: under `wex-s0-run`, a Unix script that runs `wine long.exe` (a placed payload);
  that payload's Windows child (`CreateProcess`); a `setsid` descendant of the payload; a payload that ignores
  `SIGTERM`. `timeout` on `wex-s0-run` ends all four (the TERM-ignoring one by `cgroup.kill` after 10 s); killing only
  the script's `wine` front end ends `long.exe` and its `setsid` descendant but not its Windows child, which ends with
  the invocation; a service the payload starts through the SCM survives the invocation.
- **Account home (W5, X8)**: first-run initialisation and a machine-root update through `wex-s0-run` with an empty
  `session0-state`: each program in section 2's table initialised (its state exists where the table says), a second
  run reuses that state, and no `EACCES` under the passwd home appears in their logs.
- **B239 (W1)**: the prohibited mutations listed with B239 in section 9, from a client through a read-write reopen,
  all fail (Codex's refinement: an in-range `fallocate` that changes neither content nor size may succeed and is not
  part of the test; hole punching and size-changing `fallocate` are).
- **Cgroup authority (X1)**: from a confined client, writing `cgroup.kill`, `cgroup.freeze`, `cgroup.procs` (its own
  pid into another launch, and into the helper's root), `cgroup.subtree_control` and a resource file, and `mkdir` in
  the subtree, all fail with `EACCES`/`EPERM`; a child placed through the SCM path is in its `launch-<n>` before its
  first instruction of its own (checked from a stopped child's `/proc/<pid>/cgroup` before release).
- **Normal completion (X2)**: `wex-s0-run wine parent.exe`, where `parent.exe` starts a worker and exits 0: the worker
  keeps running after `wex-s0-run` returns 0; the boot unit's `wex-s0-run wine wineboot.exe --init` leaves the SCM and
  its services running; with `--supervise`, `systemctl stop` of the unit ends the worker; the cancellation tests
  (timeout, `SIGKILL` of the wrapper before completion, a TERM-ignoring payload) still end everything.
- **Securebits and the preloader (X12)**: a helper started with a non-zero securebits mask (a test hook) refuses every
  launch at step 1; a preloader with a set-id bit or a `security.capability` attribute is refused before it runs.
- **Credential transition (X6)**: a launch child's `/proc/<pid>/status` shows the allow-list groups, `wexsys`'s ids
  three times, all capability sets zero and `NoNewPrivs: 1` before its payload's first instruction (checked from a
  stopped child); a test hook failing each of the five steps in turn makes the launch fail with the helper's status
  and no payload runs.
- **Server groups (X7)**: with `wexsys` given an extra group in NSS by hand, session 0's server refuses to start and
  logs why.
- **Groups and capabilities (X5)**: `/proc/<pid>/status` of the server, the helper's children, the SCM and
  representative services and Unix helpers shows exactly the allowed groups and all-zero capability sets; after
  adding a disallowed group to `wexsys` by hand, setup refuses it, and a session 0 restart is required for any group
  change to take effect.
- **Helper-route timing (the reviewer's gate)**: 200 `CreateProcess` calls in a burst from an unprotected service,
  through the helper route and through today's fork, on the same machine; **at most 10% slower** (the owner's
  threshold, 2026-12-01), as the median of 5 runs each, measured exclusively (no other timed run on the machine).
- **Server memory authority (W6)**: through the self-memory descriptor, a dominating debugger's write of a breakpoint
  into a private read-only code page of a protected process succeeds, and so does the server's PEB debug flag update;
  a descriptor that is not procfs, not `O_RDWR`, or names another pid is refused at admission; the server's startup
  self-test passes on the running kernel, and with `proc_mem.force_override=never` on the kernel command line (a lab
  boot) it fails and protected admission is refused.
- **`wex-s0-run` (V6, V7)**: `setup-machine-root.sh` builds a machine root through it with its temporary home and
  `WINELINKFAKEDLLS=1` and the result matches a build through `runuser`; `s0_wexpolicy()` gets exactly its narrow
  environment and its `PIPESTATUS[0]`; `timeout 5 wex-s0-run <a program that sleeps>` ends the payload (no process
  left); `kill -9` of the wrapper ends the payload within 10 s; `systemctl stop` of a unit running it ends the payload
  (the wrapper ends, its channel closes, and the helper cancels the invocation); exit by signal reports
  `128 + signal`; a non-root caller is refused.
- **Groups and home (Q2)**: `id -G wexsys` matches the allow-list; the passwd home is root-owned, mode 0555 and empty;
  `/dev/userfaultfd` is mode 0600 root and `USERFAULTFD_IOC_NEW` on a descriptor obtained by root in the test and
  passed to a client is refused by the filter.
- **Inventory (V5)**: `b238-route-inventory.sh` on the release image produces no line without a disposition.
- **Master socket users (Q1)**: `wex-gpupdate.sh` refreshes policy through `wex-s0-run` (a `gp_*` section);
  `setup-machine-root.sh` builds and updates the machine root through it; `s0_run` and `s0_wine` work through it; a
  `runuser -u <session 0 account> wine` started the old way is refused by session 0's server; `wex-s0-run` passes
  stdout, stderr and the exit code, and a non-root caller of `wex-s0-run` is refused; a Unix script started by a
  service runs `wine reg query` successfully through the placed-launch capability; a process started by root as
  `wexsys` connecting to the master socket directly is refused.
- **Routes to an unconfined process (Q2)**, from a confined client (a Unix program started by a session 0 service):
  `ssh -o BatchMode=yes <account>@localhost true`, `systemd-run --user true`, `systemd-run --uid=<account> true`,
  `loginctl enable-linger`, `crontab -l` and writing a crontab, `echo true | at now`, `pkexec true`, `su`, writing
  `~/.ssh/authorized_keys` and `~/.forward` in the account's home: each fails, and no new process of the account
  outside a domain appears (checked by the server's connection log and by a process listing comparing each process's
  ancestry with the launch records).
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

**Prerequisites, fixed separately before B238's implementation** (the orchestrator's general Wine bugs):

- **B239**, the session shared mapping is created without a descriptor, so a client could open it with
  `SECTION_MAP_WRITE` or `SECTION_EXTEND_SIZE` (section 3). **Its acceptance criteria cover the Linux backing (V4,
  W1):** the backing is **one fixed-size memfd** (the whole reserve, sized at creation); the server maps it read-write
  first and then seals it with `F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL`, before any client
  receives it; clients receive only `O_RDONLY` reopens of it, never the server's descriptor (today `mapping_get_fd()`
  returns the backing descriptor, `server/mapping.c` near lines 1360 and 1588); growth hands out more of the fixed
  reserve, never a resize. The requirement is stated as **a reopen cannot confer content, size or seal changes**, not
  that a reopen fails: a client that reopens `/proc/self/fd/<n>` read-write gets a descriptor through which writes,
  writable shared mappings (`F_SEAL_FUTURE_WRITE`), truncation, growth (`F_SEAL_SHRINK`, `F_SEAL_GROW`) and new seals
  (`F_SEAL_SEAL`) all fail, while the server's existing writable mapping keeps working. Tests: from a client, write,
  `mmap(PROT_WRITE, MAP_SHARED)`, `ftruncate` up and down, hole punching and size-changing `fallocate`, and
  `F_ADD_SEALS` through a read-write reopen all fail (an in-range `fallocate` that changes neither content nor size
  may succeed); the server still updates the mapping and hands out more of the reserve. The orchestrator's session fixing
  B239 implements this shape.
- **B240 is not a prerequisite** (corrected after the B239/B240 session's Windows measurement): Wine's
  `APC_VIRTUAL_QUERY` with `QUERY_LIMITED` already matched Windows for `VirtualQueryEx`; B240 now fixes the reverse
  (Wine was stricter than Windows for the mapped-file and image classes), which this design does not depend on.
- **B241**, every parentless session 0 connection gets LocalSystem (`server/process.c` near line 933); fixed with the
  same capability this note uses for T1 (section 2, admission).

Decided by the owner (2026-12-01): the single-uid Landlock sandbox with seccomp (C9/S1), and the protected SCM (C11),
with nothing beyond what Windows does (section 6a) and no interference with services (section 6b).

Settled with the reviewer on draft 5: R3 stays at Antimalware, with the eligibility criterion "an eligible program
loads no script host or interpreter"; the inherited-debugger choice stays marked unmeasured. Still unmeasured on
Windows (the elevated probe `ppalign.c` did not run; it can run whenever the owner is at the machine for the UAC
prompt): debugging at creation, job joins at creation, handle passing by duplication and inheritance. Still to
measure on Linux (the Debian 13 lab VM, section 2): the K4/K6 rows.

## After draft 8

| Item | Where answered |
|---|---|
| The B239/B240 session's Windows measurement: `NtQueryVirtualMemory` needs only `QUERY_LIMITED` for the basic, mapped-file, image and region classes | section 2 inventory and section 6a: memory layout queries stay as Windows; B240 dropped from the prerequisites (section 9); B239's design recorded |

## After draft 13 (draft 14)

| Item | Where answered |
|---|---|
| Z5 (the reviewer) name the cause; no restart loop | abort: the error line names the failing check and the process (pid, executable, unit, parent); a second abort with teardown within the loop window (default 10 minutes) brings session 0 back with protected admission refused instead of tearing down again; protection returns after a reboot or `protection-reset`; tests |
| Z1 the `vfork` exception guessed an identity | sweep step 5: any task in `D` at the bound aborts, no exception |
| Z2 the teardown needs a real systemd job and a stated bound | abort: the helper calls `RestartUnit`; the unit has no `ExecStop=`, so one 45 s phase: `SIGTERM` at 0, `cgroup.kill` on the helper's subtree at 30 s, `SIGKILL` of the unit's cgroup at 45 s; bounded at about 45 s plus exit time |
| Z3 rollback of every issued stop; failed `SIGCONT` | abort: every issued `SIGSTOP` recorded and continued; a failed `SIGCONT` is an abort, leading to teardown when protection is active |
| Z4 `ENOENT` | "Reading a process": `ENOENT` and `ESRCH` are ordinary exit races |

## After draft 12 (draft 13)

| Item | Where answered |
|---|---|
| Y1 confirmed quiescence | section 2, sweep step 5: every task in `T` before a group counts as stopped; traced tasks, `vfork` parents and outside `SIGCONT` handled or aborted; step 7 rechecks |
| Y2 the closed-creation invariant | section 2, "The closed-creation invariant": no other process becomes `wexsys`, no external migration, both disabled or serialised throughout sweeps and protected operation, the inventory as the gate, root out of scope, `CLONE_PARENT` noted |
| Y3 the abort exit | section 2, abort: the launch lock released and queued requests answered; ordinary launches resume and protected ones fail without protection; a bounded teardown with escalation (30 s orderly, `cgroup.kill`, `TimeoutStopSec=45`) with protection; uninterruptible survivors are failures |
| Y4 rollback | section 2: pre-stopped groups recorded and never continued; "nothing ended" means no sweep-issued kill |
| Y5 pidfds and `/proc` | section 2, "Reading a process": process pidfds, `/proc/<pid>` directory opened after the pidfd and confirmed by signal 0, reads through `openat` |
| Y6 the availability cost | section 2, "The cost, plainly" |

## After draft 11 (draft 12)

| Item | Where answered |
|---|---|
| X10 (Codex) the sweep as a protocol | section 2, "The start-up sweep": admission gated and launches serialised; discover with a pidfd first and per-thread credentials; stop, repeat until a clean pass within a bound; revalidate the whole set; kill the thread group and confirm every task ended (zombie leaders with live threads waited for); tests |
| X11 (Codex) the fail-safe | section 2, same: abort conditions including any unexplained failure; nothing ended before step 8; placement invariants stated; admission gated through a helper restart; session 0 torn down if cleanup fails while protected processes run |
| X12 (Codex) securebits and the preloader | section 2: securebits checked to be 0 and capability sets zeroed explicitly after `setresuid`; the preloader checked for set-id bits and file capabilities and run from the checked descriptor |
| X6-X8 | confirmed by Codex |

## After draft 10 (draft 11)

| Item | Where answered |
|---|---|
| X6 (Codex, blocking) the credential-drop order failed every launch | section 2, groups and capabilities: the launch child sets groups, clears ambient and inheritable and drops the bounding set while `CAP_SETPCAP` is still effective, sets NNP, then `setresuid` clears the rest; each step verified; tests per step |
| X7 (Codex) `SupplementaryGroups=` only adds | section 2: the server checks its actual groups at start-up and refuses to run with any outside the allow-list |
| X8 (Codex) the passwd-home check was negative | section 2 and section 8: positive first-run initialisation, persisted state reused by a second run |
| X9 (the reviewer) the sweep keyed on the helper's memory | section 2, "The start-up sweep": keyed on cgroup membership, pidfd before reading `/proc`, warning per kill, fail-safe refusing admission, at start and after helper restarts, old epochs left to M6 |
| Codex's acceptance gates | the status paragraph: image inventory, kernel enforcement, B239/B241, compatibility, the performance threshold (pending the owner) |

## After draft 9 (draft 10)

| Item | Where answered |
|---|---|
| X1 cgroup authority | section 2, "Who may write the cgroups": the helper as root, root-owned subtree and control files, migration needing write access to destination and common ancestor, nothing delegated to `wexsys`, `clone3`/`CLONE_INTO_CGROUP`, SCM children placed while stopped; tests of direct writes and migration |
| X2 normal completion vs cancellation | section 2, lifetimes: three endings (acknowledged completion, cancellation, loss of the requester), survivors after completion, `--supervise` for units that want stop semantics; tests of a successful parent exit and the boot unit |
| X3 cron/at absent-file case | section 2 inventory: allow exists / only deny exists / neither, preserving everyone else's effective permission; at's Debian default left absent; tests per case |
| X4 D-Bus reasoning | section 2 inventory (wexhost row): the invariant "no reachable unconfined bus or activation manager of `wexsys`", the start-up sweep, cross-uid refusal; environment omission only avoids accidental discovery; tests |
| X5 groups on running processes | section 2: groups and capabilities set at the helper's credential transition and in the server's unit, `/proc/<pid>/status` checks, restart on change |
| Codex's test refinements | W1: prohibited `fallocate` modes only; W6: a start-up self-test of forced writes on the running kernel |
| The reviewer: the memory descriptor; a timing gate | step 4: closed with the process object, never passed on; section 6b and section 8: a 200-call `CreateProcess` burst, threshold the owner's decision, pending |

## After draft 8 (draft 9)

| Item | Where answered |
|---|---|
| W1 V4's seals did not prevent reopening or growth | section 9, B239: one fixed-size memfd sealed `GROW|SHRINK|FUTURE_WRITE|SEAL` after the server maps it, `O_RDONLY` reopens, growth from the reserve; "a reopen cannot confer content, size or seal changes"; tests |
| W2 placed launches escape the wrapper's cancellation | section 2, `wex-s0-run`: invocations and launches as cgroups in the helper's delegated subtree; which descendants are cancelled and which survive (Windows children survive their creator, services survive the caller); `SIGTERM` then `cgroup.kill`; tests |
| W3 wexhost session activation, D-Bus search paths, udev, NetworkManager, the domain-join helper's other verbs | section 2 inventory: each made an explicit disposition with an acceptance test; the join helper's who-may-join question reported separately |
| W4 root-only cron/at allow files changed policy for every user | section 2 inventory: only `wexsys` excluded (removed from existing allow files, else deny files), its jobs removed |
| W5 the passwd home and `getpwuid()` | section 2: conditional compatibility, the shipped programs' writable places, first-run and update tests |
| W6 memory handoff ordering and checks | section 2, launch invariant step 4: in the preloader before any mapping; `fstatfs`, `F_GETFL`, closing the client's copy; `CONFIG_PROC_MEM_ALWAYS_FORCE=y` read from Debian's kernel; tests of writes to read-only code pages |
| 6b's "unchanged" | qualified with the stated limitations |
| Codex's implementation notes | `server/request.c:698` (B241) and `dlls/ntdll/unix/server.c:1657-1662` named in the launch invariant |

## Changes from draft 7

| Item | Where answered |
|---|---|
| V1 possession of the launch descriptor does not prove confinement | section 2, admission: trusted placement of every session 0 Windows process; the descriptor is a right to ask for a placed launch, never a right to connect |
| V2 `SO_PEERCRED` names the socketpair's creator; ntdll creates the socketpair | section 2, admission: no inherited socketpair in session 0; the child's own connection with `SCM_CREDENTIALS`, checked against the launcher's pidfd; four separate checks |
| V3 non-dumpable blocks the server's memory access | section 2, launch invariant step 6: a self-memory descriptor handed over at bootstrap; tests of permitted operations |
| V4 B239 must cover the Linux backing | section 9, B239's acceptance criteria (read-only descriptors, `F_SEAL_FUTURE_WRITE`, no reopen, no truncation, server growth) |
| V5 Q2 was a plan | section 2, the inventory from the repository's image sources with a disposition per entry; the `wexsys` home and groups fixed; `b238-route-inventory.sh` for what only a built image shows |
| V6 `wex-s0-run`'s environment | section 2: root-selected inputs (home, prefix, Wine binary, PATH, any variables), `s0_wexpolicy()`'s narrow set kept, `XDG_*` writable state |
| V7 timeout, cancellation, terminal, unit ownership | section 2: signal forwarding, disconnect cleanup with escalation, the wrapper's cgroup, no controlling terminal (a limitation) |
| V8 `/dev/userfaultfd` | section 2: device mode checked, the filter refuses the userfaultfd `ioctl` range |
| Codex: io_uring/userfaultfd affect native programs | section 6b: stated as compatibility limitations |
| Reviewer T1, groups, abstract-socket scope | section 2: token and job copied from the issuer (B241 the prerequisite); the group allow-list; the abstract-socket scope not adopted, with the reason |
| New from the inventory | `wex-domain-join.sh`'s `refresh_state()` started a Wine client as `wexsys` through `systemd-run` (moved to `wex-s0-run`); `wexsys`'s passwd home was the writable machine root |

## Changes from draft 6

| Item | Where answered |
|---|---|
| Q1: the master-socket refusal breaks real users | section 2, "Every connection is bound": the users listed (Group Policy refresh, image build, the suite's `s0_run`/`s0_wine`, the SCM's boot unit, `wineserver -k`, the account checks) with `wex-s0-run` as the one-function replacement; Unix scripts that call `wine` served through a descendant-launch capability; section 6b and section 8 rows |
| Q2: routes to an unconfined `session0_user` process | section 2, the new routes table (ssh, systemd user manager and linger, system units, D-Bus services, polkit and `pkexec`, cron and at, mail, PAM, setuid programs, the master socket, daemons) with each closure; a root-owned home for the account; section 8 row |
| Draft 6 prerequisites | B239 and B240 named (section 9); B240 later withdrawn as a prerequisite after the Windows measurement |

## Changes from draft 5

| Item | Where answered |
|---|---|
| K1 connection check forgeable (NoNewPrivs/Seccomp in `/proc`) | section 2, "Every connection is bound to an authorised launch": the `/proc` check dropped; `new_process` sockets and one-use master-socket records bound to reported pids |
| K2 seccomp only in unprotected clients | section 2: the filter in every session 0 client, protected included; tests from `wexci`'s domain |
| K3 writable shared backing; other shared mappings and futexes | section 3: sealed fixed-size backing handed out only for the map; the session mapping made read-only to clients (a pre-existing Wine gap, fixed for all); futexes private |
| K4 native bootstrap | section 2, launch invariant: static preloader, non-dumpable as its first system call, trusted dependency resolution, the pre-domain window, descriptors; Yama-off tests on a lab VM |
| K5 helper launch semantics; Unix helpers from protected services | section 2, the helper launch contract table; Unix launches routed through the helper instead of refused; costs timed, "none" withdrawn |
| K6 edge cases | section 2: both ABIs, argument widths, io_uring, userfaultfd, pidfds, process groups, SIGIO, SIGCHLD, parent death, `/proc` classified |
| K7 inventory of signal/stop/terminate/APC paths | section 2, the inventory table (draft 6 also proposed aligning `APC_VIRTUAL_QUERY` to `PROCESS_QUERY_INFORMATION`; withdrawn, Windows needs only `QUERY_LIMITED`) |
| K8 SCM launching children itself | section 2: for children it dominates, nested domains, post-fork rules, reaping, benchmark first; the helper for the rest |
| Codex's notes on draft-2 items 1, 4, 11 | section 6a: "relaxed to Windows, unmeasured" stated; the restart limitation stated |
| Reviewer: eligibility criterion; SCM fork path; audit row; inherited debugger unmeasured | section 3; section 2 (K8); section 2 (audit row); section 2 (Debugging) |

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
