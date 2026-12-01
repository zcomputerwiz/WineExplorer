# Protected processes (PP and PPL) in session 0 (B238 design note, draft 3)

Status: **draft 3, 2026-11-30, for the Session 0 reviewer and Codex after their reviews of draft 2. Design only, no
code.** Nothing here is implemented; B206's blanket refusal (577) stays until this note is signed off and built.

Draft 3 folds in Codex's review of draft 2 (items C1-C15) and the Session 0 reviewer's D1-D3 on top of draft 2's
R1-R5 and the elevated host measurements. Two of Codex's items are design choices; this draft **proposes** an answer
for each, marked "Proposal" (C9 accounts per protection value, section 2; C11 a protected SCM, section 1); the
orchestrator takes them to the owner if they change the scope. "Changes from draft 2" at the end lists every item and
where it is answered.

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
  through Windows APIs (Win32, native calls, Wine's server requests made directly). **Out of scope**: root, a
  compromised Linux system, a Linux user who can act as one of session 0's Linux accounts by Linux means, kernel
  bugs, and hardware. A route from Windows APIs into one of those accounts **is** in scope (C8).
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
- No disassembly, symbols, kernel debugging or tracing of Windows internals, no debugger attach, no drivers, no
  system settings changed. The lab VMs were not used.
- **Still unmeasured**: a protected **caller** (dominance between protected processes), PP WinTcb and PPL CodeGen
  targets, `ChangeServiceConfig2` setting a level, job membership and job termination of a protected process, whether
  the creator's extra rights go to the creator or to an attribute-named parent (a probe for it is written,
  `ppparent.c`; its elevated run was not approved at the UAC prompt, so it did not run), inheritance of handles to a
  protected process, a debugged parent creating a protected child.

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
| `PROTECTION_LEVEL_WINTCB` | 5 | 0x62 PP WinTcb | not implemented | 577 | refused, 87 |
| `PROTECTION_LEVEL_CODEGEN_LIGHT` | 6 | 0x21 PPL CodeGen | not implemented | 577 | refused, 87 |
| `PROTECTION_LEVEL_AUTHENTICODE` | 7 | 0x12 PP Authenticode (measured) | not implemented | created | refused, 87 |
| `PROTECTION_LEVEL_PPL_APP` | 8 | 0x81 PPL App (measured) | third-party apps | created | refused, 87 (no Store apps in session 0) |
| `PROTECTION_LEVEL_SAME` | 0xffffffff | the caller's | the only documented attribute value | | resolved by the server from the creating process |
| `PROTECTION_LEVEL_NONE` | 0xfffffffe | 0 | query result only | | 87 as a request (measured) |

"Refused, 87" applies only to a caller who may create protection at all (below); any other caller gets 577 or 5 as
Windows gives it. Levels 5-8 refused and PP Windows for eligible builtins only: the orchestrator's position.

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

**Proposal for C11: session 0's SCM runs protected, PPL WinTcb, as on Windows.** Codex showed that an unprotected SCM
cannot keep the protected-service rules: code injected by an administrator could skip the caller checks, rewrite a
service's launch configuration, or restart it unprotected. The alternatives compared:

| | Protected SCM (proposed) | Protected launch authority beside an unprotected SCM |
|---|---|---|
| What changes | `services.exe` in session 0 becomes an eligible builtin program at WinTcb-light, mode `server`, under its own account (section 2) | a new protected component owns launch levels, image bindings and the protected-service restrictions; the SCM asks it |
| Windows parity | yes (the host's `services.exe` is 0x61) | no |
| Cost | administrators can no longer debug session 0's SCM (as on Windows); all its DLLs are builtins already | a new component and protocol; every SCM path that touches a protected service has to be split |
| Residual | a bug in the SCM itself | a bug in either, plus the split's seams |

This **replaces draft 2's position (2)** ("the SCM stays unprotected"), so the orchestrator may want the owner's view.
With a protected SCM:

- **Launch:** the SCM is started by session 0's server at its start through the admission path (section 3) as
  `scm`-mode eligible program; it **registers once per server lifetime**, and only the process whose admission record
  says "SCM" may register (R1, C12). An SCM that ends is not replaced: session 0 restarts (M6).
- **Stored launch state (C11):** a protected service's `LaunchProtected` value, `ImagePath`, `ServiceDll` and the
  service key's descriptor under `HKLM\System\CurrentControlSet\Services\<name>` are **writable only by the SCM**
  while the level is non-zero: a server registry rule refuses other writers (`STATUS_ACCESS_DENIED`), whatever their
  token (registry writes already go through session 0, owner 2026-11-14). Lowering the level is the SCM's
  `ChangeServiceConfig2` path, allowed only to the service itself (Microsoft: the service marks itself unprotected)
  or a caller that dominates it.
- `ChangeServiceConfig2(SERVICE_CONFIG_LAUNCH_PROTECTED)`: values 0-3, others 87. Setting 1 or 2 needs an eligible
  builtin service program with mode `scm`; setting 3 needs the image to verify against a registered antimalware
  signer; otherwise **577 (unmeasured on Windows; the orchestrator's position)**.
- The protected-service restrictions are enforced in the (now protected) SCM against the caller's protection, read
  from the server through the pipe client's process.
- In a user session the SCM is the forwarder to session 0 (T5.3), so the rule is session 0's.
- **Residual risk**, narrowed: an administrator can no longer inject into the SCM; what remains is a bug in the SCM's
  own request handling, and the documented limits of section 3 (trusted code that verified).

If the owner prefers the unprotected SCM, draft 2's position returns with C11's consequence written down: the
protected-service restrictions then hold only against callers that cannot inject into the SCM, which excludes
administrators with SeDebugPrivilege.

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

### One recipient rule over every transfer path (C1, C2)

Draft 2 put the rule in `check_object_access()`. Codex showed that handles also reach processes without that
function: inheritance copies entries (`server/handle.c` `copy_handle_table`, `inherit_handle`, lines 353-411), and
same-access duplication allocates entries directly. Draft 3 defines **one predicate** and applies it everywhere:

`protection_permits( target, access, recipient )`, where `target` is the protected process (or the process owning a
protected thread), `access` the **final mapped mask** the new handle entry will carry, and `recipient` the process
that will own the entry: true if `target` is unprotected, or `recipient` dominates `target`, or `access` lies within
`target`'s allowed set plus, when `recipient` is `target`'s recorded creator, `PROCESS_TERMINATE` / `THREAD_TERMINATE`.

Applied, with `STATUS_ACCESS_DENIED` when false:

- **Opens**: `check_object_access()` for the caller (`current->process`, never the impersonated token's owner), after
  the descriptor and the SeDebugPrivilege shortcut have produced the mask. The shortcut feeds the mask, the predicate
  judges it.
- **Every handle allocation** that can carry a process or thread object: `alloc_handle`, `alloc_handle_no_access_check`
  and the entry-level allocator used by same-access duplication, so no caller is exempt by taking another path.
- **`DuplicateHandle`, every branch** (growth, same access, `DUPLICATE_CLOSE_SOURCE` reuse): the predicate is
  evaluated for the **destination** process with the final mask, and for growth also for the caller. A creator
  cannot hand its creator-only `TERMINATE` handles to another process: that recipient is not the creator.
- **Inheritance** (both implementations: all inheritable handles, and the `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` list)
  and standard-handle transfers: an entry failing the predicate for the child is **not inherited** (the slot stays
  empty, as Wine already does for a protected dialog's objects at line 411). Windows' behaviour is unmeasured; this
  is a conservative Wine rule.
- **`DUPLICATE_MAKE_GLOBAL`** (no destination process): refused for any process or thread handle whose target is
  protected (C2).
- **Debug-event handles, X3 remote objects, the launch and sysrun paths**: the same predicate for the process that
  receives the handle.

The destination rule is **a conservative Wine rule, not measured Windows behaviour** (Codex's answer to question 1).

### Debugging (C3)

- A protected process **never has a debug object**. At creation, the effective debugger is checked: an explicit
  `DEBUG_PROCESS`/`DEBUG_ONLY_THIS_PROCESS` request, a debug port attribute, **and the inherited one**
  (`parent->debug_obj` with `parent->debug_children`, `server/process.c` near lines 1754-1763). If any would attach,
  the creation fails with `STATUS_ACCESS_DENIED` (error 5) before the process is published (unmeasured on Windows).
- `DebugActiveProcess` / `NtDebugActiveProcess` on a protected process: refused unless the caller dominates.
- `get_process_debug_info` (near line 1965) on a protected target: refused unless the caller dominates (it would
  otherwise hand out a debug object for a `QUERY_LIMITED` handle).
- Debug events from a process a protected process debugs carry handles through the recipient rule.

### Jobs (C4)

Creation joins jobs without opening the child (inherited and listed jobs, `server/process.c` near lines 1595-1603
and 1704-1722), and a kill-on-close job's last close calls `terminate_job()` directly (near line 2477). A check in
`TerminateJobObject` cannot cover those. **Wine rule (unmeasured on Windows): a protected process is never in a job.**

- Creation: an inherited job is left (as if `CREATE_BREAKAWAY_FROM_JOB` were given, whatever the job's breakaway
  limits); an explicit job list (`PROC_THREAD_ATTRIBUTE_JOB_LIST`) naming any job fails the creation with 5.
- `AssignProcessToJobObject` on a protected process: 5 (the allowed sets lack `SET_QUOTA` for most signers; for the
  Windows rows the rule refuses it explicitly).
- So kill-on-close, `TerminateJobObject`, job limits and job notifications never reach a protected process.

### Memory, context, injection and the rest

All of these need a right a non-dominating caller never gets (measured: `ReadProcessMemory` through limited handles,
the creator's included, fails with 5; `ProcessDebugPort` gives `STATUS_ACCESS_DENIED`). Each server request re-checks
because Wine has extra paths:

| Operation | Needs | Wine path to check |
|---|---|---|
| `ReadProcessMemory` / `WriteProcessMemory` / `VirtualQueryEx` / `VirtualAllocEx` / `VirtualProtectEx` | `VM_READ` / `VM_WRITE` / `VM_OPERATION` / `QUERY_INFORMATION` | `read_process_memory`, `write_process_memory`, the APC-based remote virtual calls |
| `CreateRemoteThread(Ex)`, `NtCreateThreadEx` into it, `QueueUserAPC` | `CREATE_THREAD`, `THREAD_SET_CONTEXT` | `new_thread` with a remote process, `queue_apc` |
| `Get/SetThreadContext` | `THREAD_GET_CONTEXT` / `SET_CONTEXT` | `get_thread_context`, `set_thread_context` |
| Hooks, AppInit DLLs | | no UI in protected processes; win32u loads no global hook DLL into one; AppInit ignored (D2, section 3) |
| `NtSetInformationProcess` | `SET_INFORMATION` or `SET_LIMITED` | `set_process_info`: only the limited classes with a limited handle |
| `TerminateProcess` / `TerminateThread`, `SuspendThread`, `NtSuspendProcess` | per set | `terminate_process`, `terminate_thread`, `suspend_thread`, process suspend |
| Console control events | none (conhost injects) | a protected process gets no console from an unprotected one |
| Creation with a protected **parent** attribute | `PROCESS_CREATE_PROCESS` on the parent | refused at the handle |
| `NtQuerySystemInformation` process lists, toolhelp | none | protected processes stay visible (measured) |

**The implementation audit (C15)**: before P1 lands, list every server request that takes a process or thread
handle or object (`server/process.c`, `thread.c`, `debugger.c`, `handle.c`, `token.c`, the X3/X4 and sysrun files)
and every Unix loader path in ntdll, with the check each one gets; the list goes into the code review and a suite
row checks a sample of each class. The actual ordering of the SeDebugPrivilege shortcut and `MAXIMUM_ALLOWED` in
`check_object_access()` is verified there against the source, not assumed.

### Linux backing: accounts, placement and the launch invariant

The server's rule is only as good as the Linux boundary under it. A Linux account can `ptrace`, read
`/proc/<pid>/mem` and `fd`, send signals, `prlimit` and `sched_setaffinity` any process of the same uid (signals need
nothing more than the same uid: Codex C9), and write files the process maps.

**Proposal for C9: one Linux account per protection value Wine uses**, so that no process shares a uid with one it
does not dominate:

| Account | Runs | Byte |
|---|---|---|
| `wexsys-tcb` | the SCM (and any later WinTcb-light builtin) | 0x61 |
| `wexsys-pp` | PP Windows builtins | 0x52 |
| `wexsys-win` | PPL Windows builtins, `wexci` | 0x51 |
| `wexsys-lsa` | Lsa-light builtins | 0x41 |
| `wexsys-am` | third-party Antimalware processes and their `SAME` children | 0x31 |

Processes of the same value dominate each other (equal type and signer), so sharing a uid inside a row grants nothing
the server would not; two antimalware vendors may reach each other, as on Windows. The alternative, a kernel
mechanism (seccomp filters on `kill`/`tgkill`/`pidfd_send_signal`/`prlimit`/`sched_setaffinity`/`ptrace`, or
Landlock's signal scoping, `LANDLOCK_SCOPE_SIGNAL`, Linux 6.12 and later), keeps one or two accounts but covers only
the calls it lists and depends on the kernel version; accounts cover every same-uid power at once and need no kernel
feature. **Accounts are proposed**, with a Landlock signal scope as an added layer where the kernel has it. Five
accounts instead of two changes R5 (which the orchestrator accepted), so it may go to the owner.

**Account placement (C8): every child goes through a placement rule.** A process in a protected account never
creates a process in its own account except a protected one of the same value:

- protected child (`SAME` or a dominated level): the account of the child's value;
- **unprotected child** of a protected process, `CreateProcessAsUser` and protection downgrades included: launched by
  the native helper under `session0_user` (session 0's ordinary account), with no inherited descriptors beyond the
  Windows handles the server passes, no saved credentials, no supplementary groups of the protected account;
- ntdll's direct `fork`/`exec` paths (`fork_and_exec`, Unix programs started from Windows code) are refused in a
  protected process; every launch is the helper's.

**The launch invariant (C10, D1).** Non-dumpability set late by ntdll is not enough: `execve` resets it, and native
loader code runs before any Windows code (`server/process.c` notes this near line 1400). So:

1. The server creates an **admission record** (section 3) and asks the native helper to launch.
2. The helper forks, drops to the target account (`setresgid`, `setgroups` to exactly the account's groups,
   `setresuid`), sets `PR_SET_NO_NEW_PRIVS`, closes every descriptor except the server connection it was given, and
   `execve`s **Wine's root-owned loader** with a **server-built environment**: none of `LD_*`, `WINEDLLPATH`,
   `WINEDLLOVERRIDES`, `WINELOADER`, `WINEPREFIX` from the creator, no creator cwd; only the Windows command line and
   the Windows environment block pass, as data (D1).
3. The loader's first action, before mapping ntdll or any library, is `prctl(PR_SET_DUMPABLE, 0)`; nothing in a
   protected process `execve`s again (Wine's preloader re-exec happens before step 3 or not at all; the design picks
   the order in P2 and the suite checks it).
4. At its server connection the server checks the peer: uid of the account the record names, a pidfd pin, and
   **`/proc/<pid>` owned by root** (the kernel makes a non-dumpable process's `/proc` entries root-owned), before it
   accepts the connection as the admitted process. A failure kills the half-started process; there is no fallback to
   an unprotected or shared-account launch (C13).
5. Protected processes never change credentials afterwards.

Because each account holds only processes of one value (C9) and unprotected children leave it (C8), the window before
step 3 is not reachable by another process of the same uid; step 3 is defence in depth.

**Files.** The sealed snapshot (section 3) means files writable by `session0_user` do not matter for native images;
builtins and the loader are root-owned.

**Ordering (R4, C13).** No real protected admission exists until the accounts, the helper's launch invariant and the
image policy with `wexci` are all in place, **including in `WINE_EXPERIMENTAL` builds**: the environment gate limits
availability, it does not supply the boundary. Before that, protection exists only as P1's simulated protection in
dedicated test binaries (a lab `-D` flag, never in shipped builds).

**What stays open, by the owner's scope:** root, anyone who can become one of these accounts by Linux means, the
native helper's own bugs, and a session 0 server bug that lets a program steer it.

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

**The script engines are refused at every protected level** (R3) by **identity**, not file name (C14): Wine's
builtin `jscript`, `jscript9`, `vbscript`, `scrobj` and `scrrun` modules are refused wherever they load from (their
builtin identity is the server-known module of Wine's library directory, so a copy or a rename is not builtin and
fails as unsigned); a native module whose signer is registered but whose export directory names one of the five is
refused too.

**Loader overrides are ignored in protected processes (D2):** Image File Execution Options (`Debugger`,
`GlobalFlag`, `VerifierDlls` and the rest), `AppInit_DLLs`, `DllOverrides` and code-loading `AppDefaults`, shims and
`WINEDLLOVERRIDES` (also stripped by D1). Search order, KnownDLLs and any override that survives can only choose
**which** file is mapped; every mapped file is still judged at the map (below), so an override pointing at an
unsigned DLL fails regardless of search order (C6).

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
- **Ordinary (non-image) section views** with execute access in a protected process: allowed only for anonymous
  memory and for sections the process created itself (Windows allows dynamic code in PPL; Wine does the same, and the
  documented limitation above covers it). Mapping an executable view of a file-backed non-image section is refused.
- **Writable shared image sections (C5).** Wine keeps a PE's shared writable sections in a separate temporary backing
  file reused by source-file identity and exposed through a writable fd (`server/mapping.c` near lines 543-550,
  660-727, 1899). A protected process **refuses images with any shared writable section**
  (`IMAGE_SCN_MEM_SHARED` with `IMAGE_SCN_MEM_WRITE`): `STATUS_INVALID_IMAGE_HASH`. No Wine builtin on the
  eligibility list has one; a test builds an image that does.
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
resolved `PS_PROTECTION` (`SAME` resolved from the creator), the recorded creator, the target account, the helper
launch's identity, and a one-time cookie passed to the helper with the server connection. The child's first server
connection presents the cookie; the server checks the peer as in section 2's launch invariant, binds the record to
that process, **consumes it once**, and at `init_process_done` requires that the main image the process mapped is
that exact mapping object. Any mismatch kills the process and fails the creation (577). Neither a client-reported
verification nor a path name is trusted.

### `wexci`: the code-integrity service (R2, C12)

- An eligible builtin, **PPL Windows** (R2), mode `scm` (D3: started only as a service), under `wexsys-win`,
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
  execution in `wexci`. Running at PPL Windows, in its own account row, under the server's cap, such a compromise can
  mislabel native images up to Antimalware and nothing more; it cannot reach Lsa or WinTcb processes (different
  account, not dominated). Mitigations: one request at a time, restart every N requests, answers logged with the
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
| The SCM starting a service with `SERVICE_CONFIG_LAUNCH_PROTECTED` 3 and a registered signer | (no such config) | PPL Antimalware under `wexsys-am` |
| The SCM starting an `scm`-mode builtin service at level 1, 2 or 4 | (no such config) | PP / PPL Windows or PPL Lsa in its account |
| A protected process, `SAME`, or a dominated level | 577 | runs at that level, in that level's account |
| Image that does not reach the level, a non-listed builtin program, a mode that does not allow the caller | 577 | 577 |
| A debugged creator, an explicit job list | 577 | 5 (Wine rules, unmeasured) |
| Entitled caller, levels 5-8 | 577 | 87 |
| `SAME` from an unprotected caller | ordinary process | unchanged (measured; resolved in the server) |
| Attribute without the flag, unknown level, `NONE` | 87 | unchanged (measured) |
| Any request before accounts, launch invariant and `wexci` are in place (C13) | 577 | 577 (no real admission; experimental builds included) |

## 6. Error answers outside session 0

Measured: a caller who may not create protection gets 577 for an image Windows cannot verify at the level and 5 for
an embedded-signed one; image errors come first; nothing is started; `PROCESS_INFORMATION` is zeroed. In a user
session no caller may create protection, so Wine answers **5 when the image has a certificate directory
(`IMAGE_DIRECTORY_ENTRY_SECURITY` present and non-empty), 577 otherwise, with no verification outside session 0**.
This is **approximate**: an embedded signature that would not verify, or not reach the level, gets 5 where Windows
might give 577. It only chooses an error code.

## 7. Implementation outline (for after sign-off)

1. **P1 server core**: `PS_PROTECTION` on `struct process`, the dominance function, the measured sets, the creator
   record, the recipient predicate on every transfer path, `DUPLICATE_MAKE_GLOBAL`, debug and job rules, the query
   classes, PEB bits, `GetProcessInformation`, kernelbase/ntdll carrying the raw level. The implementation audit
   (C15). Protection only simulated, in dedicated test binaries (lab `-D` flag).
2. **P2 image policy and admission**: builtin classification, eligibility list and modes, sealed snapshot,
   `map_image_view` enforcement, `map_builtin_view` refusal, shared-section refusal, D2 overrides, the admission
   record, error answers.
3. **P3 `wexci`** (PPL Windows), registration generations, the server's cap, the signer files, fuzzing.
4. **P5 accounts and launch**: the five accounts, the native helper's launch invariant (D1), placement of
   unprotected children (C8), the `/proc` ownership check.
5. **P4 SCM**: protected `services.exe`, `SERVICE_CONFIG_LAUNCH_PROTECTED`, the stored-state registry rule, the
   protected-service restrictions.

**No real protected admission before P2, P3 and P5 are all in** (C13); P4 after P5 (R4). STOCK_CHANGES lists the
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
  protected under `wexsys-am`; its `SAME` child likewise; an `scm`-mode builtin test service at level 2 under
  `wexsys-win`; an `elevated`-mode builtin test program created by an elevated administrator; the SCM itself reads
  0x61 under `wexsys-tcb`; the creator holds `PROCESS_TERMINATE` and `THREAD_TERMINATE`; queries through limited
  handles.
- **Access, from a separate unprotected session 0 process as SYSTEM with SeDebugPrivilege and as an elevated
  administrator, for each signer row Wine uses**: every right alone, `MAXIMUM_ALLOWED`, generic rights;
  `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`, `CreateRemoteThread`, `QueueUserAPC`,
  `Get/SetThreadContext`, `DebugActiveProcess`, `get_process_debug_info`, `TerminateProcess` (by row),
  `SuspendThread` (by row); an impersonating caller.
- **Transfer paths (C1, C2)**: the creator duplicates its `TERMINATE` handle to another process (same access, growth,
  close-source) → refused; a child inheriting the creator's handles (all-inheritable and handle-list) gets no entry
  for the protected process; standard handles; `DUPLICATE_MAKE_GLOBAL` → refused; out of and into the protected
  process.
- **Debug and jobs (C3, C4)**: a debugged parent with `debug_children` creating a protected child → 5; an explicit
  debug creation → 5; the creator in a kill-on-close job: the protected child is not in the job and survives the
  job's last close; an explicit job list → 5; `AssignProcessToJobObject` → 5.
- **Image (C5, C6, R3, D2)**: unsigned exe (577); an unregistered signer at level 3 (577); a registered exe loading an
  unsigned DLL; each script engine at a builtin level and at Antimalware, and a renamed copy; a non-listed builtin
  program; an `scm`-mode program created by an administrator (577); an image with a shared writable section; a
  `map_builtin_view` request from a protected process; an executable view of a file-backed non-image section; IFEO
  `Debugger` and `VerifierDlls`, `AppInit_DLLs`, a `DllOverrides` entry naming an unsigned DLL (all without effect);
  the exe rewritten on disk after start; a builtin copied to a `session0_user`-writable path.
- **Admission (C7, C12)**: a forged admission cookie, a second connection with a consumed cookie, a process mapping a
  different main image than admitted → killed, 577; a second SCM registration, a `wexci` registration from a process
  not admitted as code integrity, a stale-generation reply, a reply claiming a builtin-only level for a native image
  → refused/capped.
- **Launch and accounts (C8, C9, C10, D1)**: `LD_PRELOAD`, `LD_LIBRARY_PATH`, `WINEDLLPATH`, `WINEDLLOVERRIDES` and a
  creator cwd set by the creator do not reach the protected child; its `/proc/<pid>` is root-owned from its first
  server request; as `session0_user`, `ptrace` and `/proc/<pid>/mem` fail and `kill -STOP` fails for each protected
  account; from `wexsys-win` (`wexci`'s account) `kill` of `wexsys-lsa` and `wexsys-tcb` processes fails; an
  unprotected child of a protected process runs as `session0_user`; a helper failure refuses the creation (no
  fallback).
- **SCM (C11)**: registry writes to a protected service's `LaunchProtected`, `ImagePath`, `ServiceDll` and key
  descriptor from SYSTEM and administrators → refused; `ChangeServiceConfig(2)`, `ControlService` stop,
  `DeleteService`, `SetServiceObjectSecurity` → refused; the service lowering its own level → allowed.
- **Scope**: user session processes asking for every level and `SAME` (577 / 5, nothing started), a session's system
  role, B216's launch with protection, a user's server opening session 0's protected process, the setup account and
  a plain prefix.
- **`wexci`**: malformed signatures give 577 and leave it running; a killed `wexci` makes pending checks time out with
  577 and is replaced under a new generation.
- **Restart**: session 0 restarted with a protected service running: it comes back protected (M6).

Each failure case asserts that nothing changed (the process still runs, its memory marker unchanged).

## 9. Open questions for the owner

1. **C9 (proposal)**: five Linux accounts, one per protection value, instead of R5's two, with Landlock signal
   scoping as an added layer where available?
2. **C11 (proposal)**: session 0's SCM runs protected (PPL WinTcb, as on Windows), replacing the earlier "SCM stays
   unprotected" position?

## Changes from draft 2

| Item | Where answered |
|---|---|
| C1 recipient check on every transfer path | section 2, "One recipient rule" |
| C2 `DUPLICATE_MAKE_GLOBAL` | section 2, same |
| C3 inherited debugging, `get_process_debug_info` | section 2, "Debugging" |
| C4 jobs at creation and kill-on-close | section 2, "Jobs" |
| C5 shared writable section backing | section 3, "complete mediation" |
| C6 `map_builtin_view`, Unix libraries, overrides | section 3, same, and D2 |
| C7 admission binding, kernelbase dropping the attribute and `SAME` | section 1 (request intact), section 3 "Admission" |
| C8 unprotected children leave protected accounts | section 2, placement |
| C9 accounts within `wexsys-pp` | section 2, **proposal**: one account per protection value |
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
`map_builtin_view`), `server/sysrun.c` (`sysrun_process_is_tcb_system`), `dlls/kernelbase/process.c` (attribute and
flag mapping, `GetProcessInformation`), `dlls/ntdll/unix/process.c` (the B206 refusal, the B207 extended
information).
