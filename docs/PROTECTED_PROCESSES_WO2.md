# B238 WO-2: the P1 server core with simulated protection

Work order WO-2 of `docs/PROTECTED_PROCESSES_WORK_ORDERS.md` (design `docs/PROTECTED_PROCESSES.md`, sections 1, 2,
4 and 6a). Wine branch `claude/b238-wo2-server-core` on development 39b0b2b0 (batch 1174; written and first tested on
19b3dba3); this repository's branch
`claude/b238-wo2-probe` holds the probe and this note.

**Nothing here protects a real process.** A shipped build answers every protection request as B206 does (577,
`STATUS_INVALID_IMAGE_HASH`). Only a server compiled with `-DWEX_B238_PP_LAB_TEST` grants the requested level, so
that the rules below can be tested. The rules themselves (handle checks, debug, jobs, the creator's rights) are in
every build, and with no protected process they change nothing.

## What the change does

| Part | Where | What |
|---|---|---|
| The protection byte | `server/process.h`, `process.c` | `struct process` gets `protection` (the `PS_PROTECTION` byte, 0 = unprotected) and `pp_creator` (the creating process, retained) |
| Rules | `server/protection.c` (new) | dominance (type and signer; App only with App), the measured allowed sets per signer, the creator's `TERMINATE`, `protection_permits()`, the creator's narrowed handles, admission |
| Admission | `protection_for_new_process()` | no attribute: unprotected; the flag alone or a type-0 byte with the flag: 577; `PROTECTION_LEVEL_SAME` resolved from the creator in the server (unprotected creator: an ordinary process, measured); a byte with the CodeGen, WinTcb or WinSystem signer: 577 (levels 0, 5, 6, measured); other bytes: 87 if malformed; then 577 in shipped builds, the level in the lab build (a protected creator must dominate the level it asks for) |
| Granting paths | `handle.c` | `alloc_handle()` (every open and every checked allocation), the growth path of `duplicate_handle()` (for the caller and the destination), `DUPLICATE_MAKE_GLOBAL` refused for protected targets; since D1 every duplication is judged for the destination (`protection_duplicate_access()` in `duplicate_handle()`: same access narrowed, an explicit mask judged whole, a dominating destination keeps the mask), and so are inherited handles (`narrow_inherited_handles()`, called by `new_process` once the protection is set) |
| Creation | `process.c`, `thread.c` | the creator's process and first-thread handles narrowed to the allowed set plus `TERMINATE` unless it dominates (`0x103901`/`0x101c03` on the base row; since 2026-12-13 clamped to Windows 8's creation mask, `0x101801`/`0x100c02`: "Protected-process rights as measured"); only the creator may create a protected process's initial thread |
| Debug | `debugger.c`, `process.c` | a debug object records its creator's protection; `debug_process` attaches only when the caller and the object both dominate; an explicit debug object at creation must dominate; an inherited debugger is not attached to a protected child it does not dominate; `get_process_debug_info` needs `PROCESS_QUERY_INFORMATION` |
| Jobs | `process.c` | an explicit job list needs `SET_QUOTA \| TERMINATE` on the new process for the creator (else the creation fails); since D2 so does an inherited job that would keep the process (the creation fails with 5); where breakaway lets it leave, nothing is joined |
| Resume | `thread.c` | `resume_thread` accepts `THREAD_RESUME` alone, as Windows does: it is the right the base row's creator gets instead of `THREAD_SUSPEND_RESUME` |
| X3 | `session0_xproc.c` | `xproc_open` refuses a mask the predicate refuses (the proxy then never holds it) |
| Drivers | `device.c` | `get_kernel_object_handle` gets no more than its process's own rights (drivers run in a user process here) |
| Queries | `protocol.def`; ntdll `process.c`, `server.c`; wow64 `process.c` | `get_process_info` and `init_first_thread` return the byte; `ProcessProtectionInformation` (class 61; a larger buffer is accepted, size 0 leaves the length alone, measured); `IsProtectedProcess` in the extended basic information; the PEB's `IsProtectedProcess` and `IsProtectedProcessLight` (also in the 32-bit PEB) |
| Requests | kernelbase `process.c`, ntdll `process.c` | kernelbase sends `PS_ATTRIBUTE_PROTECTION_LEVEL` with the level's byte (`SAME` as it is) and no longer drops the flag for `SAME`; ntdll forwards it to the server instead of refusing it itself; `GetProcessInformation(ProcessProtectionLevelInfo)` (ERROR_BAD_LENGTH for any other size, measured) |

Protocol 1014: `new_process` gains `protection`, `get_process_info` and `init_first_thread` gain a reply byte. Since
B216 step 2 filled `new_process` to the 88-byte limit, `protection` is an `unsigned short` in the padding after
`machine`: the `PS_PROTECTION` byte, or `NEW_PROCESS_PROTECTION_SAME` (0xffff), `_NONE` (0xfffe, no attribute) or
`_INVALID` (0xfffd, any other value the caller passed; the server answers `STATUS_INVALID_PARAMETER`). ntdll maps
the attribute's 32-bit value to these; the server maps them back before deciding.

## The implementation audit (C15, K7)

Every server request that takes a process or thread handle or object, and the check it gets. "Open" means the right
is checked where the handle is granted (`alloc_handle()` and duplication growth); the request then checks only that
the handle holds the right, as on Windows.

### Requests through a handle

| Request | Right | Reachable by a non-dominating holder of a protected target? |
|---|---|---|
| `terminate_process` | `PROCESS_TERMINATE` | Windows, App, Authenticode rows and the creator (measured) |
| `suspend_process`, `resume_process` | `PROCESS_SUSPEND_RESUME` | yes, every row (measured on Windows) |
| `get_process_info`, `get_process_image_name`, `get_process_vm_counters`, `get_process_io_counters`, `get_process_command_line` (via `QUERY_LIMITED`), `open_token` (query), mapping image queries (`mapping.c` ~2179, ~2225) | `PROCESS_QUERY_LIMITED_INFORMATION` | yes, as Windows |
| `get_process_debug_info` (changed), `get_process_handle_table`, `process_in_job`, `get_next_thread`'s process | `PROCESS_QUERY_INFORMATION` | no |
| `set_process_info` | `PROCESS_SET_INFORMATION` (`SET_LIMITED` classes go through the client's limited mask) | `SET_LIMITED` only |
| `read_process_memory`, `write_process_memory` | `PROCESS_VM_READ`, `PROCESS_VM_WRITE` | no |
| `queue_apc` system APCs: virtual alloc/free/protect/flush/lock/unlock/unmap, create thread, dup handle, WineExplorer's registry key | `VM_OPERATION`, `CREATE_THREAD`, `DUP_HANDLE` | no |
| `queue_apc` `APC_VIRTUAL_QUERY` | `PROCESS_QUERY_LIMITED_INFORMATION` | yes, **as Windows** (measured on a PPL Antimalware target; design section 2) |
| `dup_handle` from or into it | `PROCESS_DUP_HANDLE` | no |
| `new_process` with it as parent | `PROCESS_CREATE_PROCESS` | no |
| `assign_job` | `PROCESS_SET_QUOTA \| PROCESS_TERMINATE` | Windows and App rows only (they hold both) |
| `debug_process` | `VM_READ \| VM_WRITE \| SUSPEND_RESUME` plus dominance (changed) | no |
| `make_process_system`, `grant_process_admin_token` (Wine/WineExplorer private) | `PROCESS_SET_INFORMATION` | no |
| `new_thread` into another process | the initial thread only, and only by the creator for a protected process (changed) | no |
| `terminate_thread` | `THREAD_TERMINATE` | creator only (its first thread) |
| `suspend_thread` | `THREAD_SUSPEND_RESUME` | Windows, App, Authenticode rows |
| `resume_thread` | `THREAD_SUSPEND_RESUME` or `THREAD_RESUME` (changed) | yes |
| `get_thread_info`, `get_thread_times`, `get_thread_page_priority`, `get_thread_io_priority`, `open_token` on a thread (query) | `THREAD_QUERY_LIMITED_INFORMATION` | yes |
| `set_thread_page_priority`, `set_thread_io_priority` | `THREAD_SET_LIMITED_INFORMATION` | yes |
| `set_thread_info` | `THREAD_SET_INFORMATION` (or the limited mask for limited classes) | limited only |
| `get_thread_context`, `set_thread_context`, user APCs | `THREAD_GET_CONTEXT`, `THREAD_SET_CONTEXT` | no |
| `impersonate` (token.c ~1293) | `THREAD_IMPERSONATE` | no |
| `cancel_async` on a thread (async.c ~898) | `THREAD_TERMINATE` | creator only |
| `get_next_process`, `get_next_thread` | none on the last one; the new handle goes through `alloc_handle()` | the new handle is checked |
| `set_security_object`, `get_security_object` | `WRITE_DAC`/`WRITE_OWNER`, `READ_CONTROL` | no |

### Handles allocated without the access check

| Site | Object | Check now |
|---|---|---|
| `new_process` reply (`process.c`) | the new process | `protection_creator_access()` |
| `new_thread` reply (`thread.c`) | the new thread | `protection_creator_access()` |
| `duplicate_handle` growth (`handle.c`) | any | `protection_permits()` for caller and destination; same-access copies pass, as on Windows |
| `get_kernel_object_handle` (`device.c`) | a process or thread a driver refers to | `protection_permits()` (changed) |
| X3 `rproc` replies (`session0_xproc.c` ~915) | a proxy whose mask `xproc_open` checked | checked at `xproc_open` (changed) |
| `create_object_with_name`, ALPC, named pipes, tokens, sections, sync results, sockets, desktops, IRPs, registry keys | never a process or thread | not applicable |
| debug event handles (`debugger.c` ~199-211) | process and thread for the debugger | `alloc_handle()` (checked); the debugger dominates or is not attached |

### Paths by id, not by handle

| Path | Effect | Why it is not a hole |
|---|---|---|
| `continue_debug_event`, `queue_exception_event` | resumes a debuggee | needs the attached debug object; only a dominating one attaches |
| `session0_xproc` lookup by pid (~83) | X3 open | `xproc_open` check (above) |
| hooks (`hook.c`), window messages, `attach_thread_input` (`queue.c`), console | user32 behaviour | as on Windows: no process right is involved; hook DLLs are judged at the map (design section 3, later work orders) |
| `request.c` thread lookup (~537) | the server's own fd transfer | the caller's own connection |
| `open_process`, `open_thread` by id | a new handle | through `alloc_handle()`: checked |
| `get_process_image_name` by pid | the image name only | as Windows allows by pid (no handle right) |
| ALPC's `sync_tid` lookup (`alpc.c` ~614) | whether the thread is alive | liveness only, no effect on it |
| queue, window and winstation lookups by thread id (`queue.c`, `window.c`, `winstation.c`) | user32 state | as on Windows: no process right involved |

## Review (Session 0 reviewer, 2026-12-05): GO as the lab-only server core

Accepted: the four extra changes (creator-only initial thread, `THREAD_RESUME`, levels as bytes, class 61 buffer
rules). Open items, owed before WO-9 enables protection (D1, D2) or settled since (D3); D4 is a general bug:

- **D1 (measure first):** duplication with the same access checks neither destination nor caller; the predicate
  runs only on growth. Measure on Windows whether a holder's handle duplicated into an unrelated process is stripped
  or refused; if so, apply `protection_permits(obj, access, dst)` to every duplication of a protected target. Part of
  the next probe mode (the probe so far duplicated into itself, which does not tell the cases apart).
- **D2 (fix):** an inherited job is skipped silently when the creator may not hold `SET_QUOTA|TERMINATE`
  (Antimalware, Lsa, Authenticode rows), so a process in a job that forbids breakaway escapes it by asking for a
  protected level. Fail the creation with 5 where the job chain would have kept the process; skip the job only where
  breakaway is allowed anyway (or follow a Windows measurement with such a job).
- **D3 (done on the branch):** the explicit debug object at creation now needs the creator to dominate too, as
  `debug_process` does.
- **D4 (pre-existing, every build):** `new_thread` into another process takes any handle (access 0) to a process
  with no running threads; Windows needs `PROCESS_CREATE_THREAD`. Became **B245**, fixed in WO-2's first commit
  (orchestrator's decision): creating the initial thread needs `PROCESS_CREATE_THREAD` on the handle, except for the
  process's own creator (recorded by `new_process`, released once the initial thread exists), checked before the
  running-threads and terminating checks. The protected rule (only `pp_creator`) stays on top of it.

D1 to D3 are tracked in the WO-9 section of `PROTECTED_PROCESSES_WORK_ORDERS.md` (branch
`claude/b238-protected-design`).

The next probe mode (protected creators, exact-mask K7 requests, inherited debugger and job, D1's measurement) is
needed before WO-3.

**Assumption, not a measurement:** `protection_dominates()` orders signers by number. Public descriptions of
Windows' dominance table suggest that not every pair is numeric (Lsa against Antimalware, for example). No Wine
image pairs those signers today; the order is to be measured or taken from documentation before a pair is used.

### Server-internal effects (K7)

Unchanged and reached only through the rows above: `kill_process` on a process's own protocol errors or sysrun's
refusal; `kill_console_processes` (a protected process from a less-protected creator has no shared console);
`detach_debugged_processes` (dominating debugger only); `terminate_job` (members joined under the assignment rule);
`kill_all_processes` at shutdown; `thread_queue_apc` for a process's own I/O and timers.

### `check_object_access()` order (C15, verified in the source)

`token.c` ~2304: with `sysrun_active` and SeDebugPrivilege enabled, a process or thread open returns the whole mask
(`MAXIMUM_ALLOWED` becomes `GENERIC_ALL` mapped) before the descriptor is read. `protection_permits()` runs after it
in `alloc_handle()`, so SeDebugPrivilege feeds the mask and the predicate then judges it as a whole: a non-dominating
caller asking `MAXIMUM_ALLOWED` fails with 5 instead of being narrowed. That is what Windows does (measured: the
allowed sets did not change with SeDebugPrivilege; `MAXIMUM_ALLOWED` and generic rights fail as a whole).

### Linux side

The same Linux account can still `ptrace`, read `/proc/<pid>/mem`, signal and `prlimit` a simulated protected
process. That is WO-3's and WO-9's work (native helper, Landlock signal scoping, non-dumpable); WO-2 is the server
model only.

## Tests

- `dlls/kernel32/tests/process.c` (`test_ProtectedProcess`): `GetProcessInformation(ProcessProtectionLevelInfo)` on
  the caller (`PROTECTION_LEVEL_NONE`; any other size `ERROR_BAD_LENGTH`), besides B206's refusal rows.
- `dlls/ntdll/tests/info.c` (`test_query_process_protection`): class 61 (byte 0, length 1; a 4-byte buffer accepted;
  size 0 `STATUS_INFO_LENGTH_MISMATCH` with the length untouched); extended basic information not protected.
- `scripts/b238-pp-probe.c` (64- and 32-bit): `query`, `create LEVEL`, `open PID TID`, `child` rows. On the Windows host
  it is the baseline (577 for every level but `SAME`, the query rows above); in a lab server it prints the simulated
  rows: the creator's handles, duplication, a job, every process and thread right alone, `MAXIMUM_ALLOWED`, the
  generic rights, a non-dominating debugger, resuming, and the child's own PEB and query rows.

## Results (2026-12-05)

Build: WE ef777236 + Wine `claude/b238-wo2-server-core` ded486b3, WoW64 (`--enable-archs=i386,x86_64`), wexgpo3,
`/root/b238-wo2`; no compiler warning in the touched files. The lab server is the same tree with
`server/protection.o` rebuilt with `-DWEX_B238_PP_LAB_TEST` (the normal object restored afterwards).

| Run | 64-bit | 32-bit |
|---|---|---|
| `ntdll:info`, normal build | 3123 tests, 0 failures | 3062 tests, 0 failures |
| `kernel32:process`, normal build, headless | 3432 tests, 50 failures | 3415 tests, 50 failures |
| `kernel32:process` under a pseudo-terminal | 3427 tests, 2 failures (console rendering made the lines unreadable) | not run |
| `ntdll:info` on the Windows host | 2 failures, both `ProcessHandleTable` (line 2534-2535, not this change); the new function passes | same |
| `kernel32:process` on the Windows host | 0 failures in `test_ProtectedProcess`; the file's other failures are lines 4637 (attribute-list layout) and 5935 (job-kill child), not this change. (Defender had quarantined the 64-bit `kernel32_test.exe` as a false positive; the owner restored it for this run) | 0 failures in `test_ProtectedProcess`; the other functions' failures are the host's (child start-up and environment) |
| probe, Windows host (`docs/b238/wo2-host-probe.txt`) | baseline rows | baseline rows |
| probe, normal build (`docs/b238/wo2-normal-probe.txt`) | **identical to the host** | **identical to the host** |
| probe, lab server (`docs/b238/wo2-lab-probe-64.txt`, `-32.txt`) | 547 rows, all as measured | 547 rows, all as measured |

The headless `kernel32:process` failures are all in `test_Console` (lines 1648-1742) and the standard-handle
inheritance cases (3715-3724): there is no terminal there. Under a pseudo-terminal they drop to 2. None is in
`test_ProtectedProcess`, the job tests or the debug tests.

**Normal build = Windows:** `SAME` creates an ordinary process; the flag alone and every level 0-8 give 577; the
caller reads byte 0, length 1 (a 4-byte buffer accepted, size 0 `c0000004` with the length untouched), extended
flags 0, `PROTECTION_LEVEL_NONE`, `ERROR_BAD_LENGTH` (24) for an 8-byte `GetProcessInformation` buffer.

**Lab server** (each level from an unprotected creator, both architectures the same):

| Level | Byte | Creator's process / thread handle | Job | Non-creator: process rights that open alone | Thread rights that open alone | PEB (protected, light) |
|---|---|---|---|---|---|---|
| 0, 5, 6 | | 577 (as Windows) | | | | |
| 1 Windows | 52 | `0x103901` / `0x101c03` | ok | TERMINATE, SET_QUOTA, SUSPEND_RESUME, QUERY_LIMITED, SET_LIMITED, SYNCHRONIZE | SUSPEND_RESUME, SET_LIMITED, QUERY_LIMITED, RESUME, SYNCHRONIZE | 1, 0 |
| 2 Windows light | 51 | `0x103901` / `0x101c03` | ok | as level 1 | as level 1 | 1, 1 |
| 3 Antimalware light | 31 | `0x103801` / `0x101c01` | 5 | SUSPEND_RESUME, QUERY_LIMITED, SET_LIMITED, SYNCHRONIZE | SET_LIMITED, QUERY_LIMITED, RESUME, SYNCHRONIZE | 1, 1 |
| 4 Lsa light | 41 | `0x103801` / `0x101c01` | 5 | as level 3 | as level 3 | 1, 1 |
| 7 Authenticode | 12 | `0x103801` / `0x101c03` | 5 | TERMINATE, SUSPEND_RESUME, QUERY_LIMITED, SET_LIMITED, SYNCHRONIZE | as level 1 | 1, 0 |
| 8 App light | 81 | `0x103901` / `0x101c03` | ok | as level 1 | as level 1 | 1, 1 |

Every other single right, `MAXIMUM_ALLOWED`, the four generic rights and `*_ALL_ACCESS` fail with 5, never narrowed.
A non-dominating debugger (`DebugActiveProcess`) fails with 5. Duplication: same access passes, a grown mask
(`VM_READ`, `GET_CONTEXT`) fails with 5, a narrower allowed mask (`QUERY_LIMITED`) passes. The creator resumes the
child at every level (Antimalware and Lsa through `THREAD_RESUME` alone). The child reads its own byte, level,
extended flag and PEB bits as listed. These are the allowed sets measured on Windows 11 (design section 2).

Not covered yet: a protected creator (dominance between two protected levels and `SAME` from a protected process),
the K7 requests sent directly with an exact-mask handle, and an inherited debugger or job. The lab flag lets a
protected probe create further children; that is the next probe mode.

## B245, the exited-process crash, and the rebase onto batch 1174 (2026-12-05)

Wine `claude/b238-wo2-server-core` on development 39b0b2b0, protocol 1014, in this order:

1. **B245** (every build): `new_thread` into another process needs `PROCESS_CREATE_THREAD` on the handle, except for
   the process's own creator (`initial_creator`, recorded by `new_process`, released once the initial thread
   exists). On Windows the creator's initial thread is made inside `NtCreateUserProcess` whatever access it asked
   for; anyone else needs the right (`CreateRemoteThread`).
2. **B247, the exited-process crash** (every build, found with B245's rows): `new_thread` into a process whose last thread
   has exited fails with `STATUS_PROCESS_IS_TERMINATING`. Before, the server created the thread in the dead process
   (its handle table, views and desktop already gone) and crashed: reproduced on plain 19b3dba3 with a
   `QUERY_LIMITED | SYNCHRONIZE` handle by pid to an exited child, server in the foreground: "wineserver crashed".
3. **WO-2**, then **D3**. The WO-2 commit also turns two kernel32 todos into passes: `get_process_debug_info` now
   needs `PROCESS_QUERY_INFORMATION`, so `ProcessDebugPort` and `ProcessDebugFlags` through a limited handle give
   `STATUS_ACCESS_DENIED` as on Windows (`todo_wine_if(i == ProcessExecuteFlags)` remains for the third class).

`new_process` was full (B216 step 2), so `protection` moved into the padding after `machine` as an `unsigned short`
(the protocol paragraph above).

Results, WE master 0c250807 + Wine c83913a2, WoW64, wexgpo3, headless (`env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR`):

- `b238-pp-probe.c b245` (built with `-DB245_REQ_NEW_THREAD` from the build's `server_protocol.h`: 8 after B216,
  2 before), 64- and 32-bit: a `QUERY_LIMITED | SYNCHRONIZE` handle by pid gets 0xC0000022 for a suspended and for an
  exited child; a `PROCESS_CREATE_THREAD` handle gets 0xC0000022 for the suspended child (it has its thread) and
  0xC000010A for the exited one, as does the creator's own handle; normal, `CREATE_SUSPENDED` and other-architecture
  children start and exit 0 (64 → 32 and 32 → 64).
- Windows 11 host (build 26300, unelevated, `C:\Excluded\b238`), the same mode's `NtCreateThreadEx` rows ("api"),
  suspended then exited child:

  | Handle | Windows 64 | Wine 64 | Windows 32 (WoW64) | Wine 32 |
  |---|---|---|---|---|
  | `QUERY_LIMITED \| SYNCHRONIZE`, suspended | C0000022 | C0000022 | C0000022 | C0000022 |
  | `PROCESS_CREATE_THREAD` alone, suspended | 0 (created) | 0 | C0000022 | C0000022 |
  | `QUERY_LIMITED \| SYNCHRONIZE`, exited | C0000022 | C0000022 | C0000022 | C0000022 |
  | `PROCESS_CREATE_THREAD` alone, exited | C000010A | C000010A | C0000022 | C0000022 |
  | creator's handle (`0x1fffff`), exited | C000010A | C000010A | C0000022 | C000010A |

  So on Windows `PROCESS_CREATE_THREAD` is the right that matters (B245) and an exited target answers
  `STATUS_PROCESS_IS_TERMINATING` (the crash fix). A WoW64 caller needs more than `PROCESS_CREATE_THREAD`; the one
  difference (last row, 32-bit) is Wine's WoW64 layer, unchanged by these commits. On Wine a thread created in
  another process through the API goes to that process as an APC; the raw rows test the server request itself.
- Lab probe (`-DWEX_B238_PP_LAB_TEST`): 547 rows each width, identical to the run on 19b3dba3.
- `ntdll:info`: 0 failures, 64- and 32-bit.
- `kernel32:process` against plain development 19b3dba3 (assembled base build, same machine and environment):
  48 failures each width in both. The 43 `process.c:N: Test failed` lines that match are identical, with identical
  messages, and all lie in `test_Console` (lines 1648-1742) and `test_StdHandleInheritance` (3715-3724), the
  headless console and standard-handle cases that need a terminal; the summary's other 5 do not match the line
  pattern in either build. 0 new failures, no "succeeded inside todo".

## WO-3 prerequisites (2026-12-06, after batch 1175)

Wine `claude/b238-wo3-prereq` on development 33562177, WE `claude/b238-wo3-prereq-probe` on master 888d953b. New
probe modes in `scripts/b238-pp-probe.c`: `exited`, `pcreate`, `d1`, `d2`, `d3`. Rows: `docs/b238/wo3-host-probe.txt`
(Windows 11 build 26300, unelevated, `C:\Excluded\b238`), `wo3-normal-64.txt`/`-32.txt` (normal build),
`wo3-lab-64.txt`/`-32.txt` (lab server). The lab rows are identical at both widths.

**Normal build = Windows:** the 108 host rows of each width (exited, d2, d1, pcreate, d3; most protected rows are
577 on both) are identical in the normal build after the commits below. Two differed before them.

Wine commits, each on its own:

1. **B247 nit:** `create_thread` refuses an exited process (`end_time`) next to `is_terminating`.
2. **B247's WoW64 row:** Windows answers `ProcessWow64Information` of an exited 32-bit process with 0 (live:
   nonzero), from 64- and 32-bit callers alike. Wine's WoW64 `NtCreateThreadEx` refuses with 0xC0000022 when that
   query says "not WoW64", which is what Windows returns to a 32-bit caller for the creator's handle to an exited
   child. ntdll now answers 0 for an exited process; the `exited` rows match the host at both widths
   (`api dead creator`: 0xC000010A at 64 bits, 0xC0000022 at 32). Test: `ntdll:info` (`test_query_process_wow64`).
3. **Order:** in a job without breakaway, a protection level with `CREATE_BREAKAWAY_FROM_JOB` fails with 5 on
   Windows, before the image's 577. `new_process` now decides the protection after the breakaway refusal.
4. **`IsProcessInJob` access (every build, pre-existing):** a `PROCESS_QUERY_LIMITED_INFORMATION` handle is enough
   (documented; measured). Wine asked for `PROCESS_QUERY_INFORMATION`. Test: `kernel32:process`
   (`test_IsProcessInJob`). Found because the creator's handle to a protected child is limited.
5. **D2 fix:** an inherited job that would keep a protected child the creator may not assign
   (`SET_QUOTA | TERMINATE` not allowed: Antimalware, Lsa, Authenticode from an unprotected creator) fails the
   creation with 5. Where breakaway lets the child leave (silent breakaway, or `CREATE_BREAKAWAY_FROM_JOB` with
   `BREAKAWAY_OK`), nothing is joined, as before.

Results (WoW64 build, wexgpo3, headless): `ntdll:info` 0 failures and `kernel32:process` (xvfb-run) 0 failures, 64-
and 32-bit.

### What could not be measured on Windows

Every protection level gives 577 on the host for this unsigned probe and for Microsoft-signed system programs
(`cmd.exe`, `whoami.exe` tried at levels 1, 2, 8), so D1, D2 and D3 with a protected process are lab rows only. The
host gives the unprotected baselines (job membership and breakaway with `SAME`, duplication of an unprotected
child's handles into an unrelated process) and the ordering row above.

### Lab rows

- **Protected creators (`pcreate OUTER INNER`):** creation follows dominance: 1→`same`, 1→2, 4→3 and 8→8 succeed
  with a full creator handle (`0x1fffff`) and full duplication; 2→1, 8→2, 7→1 and 3→4 fail with 5. 4→3 (Lsa light
  over Antimalware light) succeeds only because `protection_dominates()` orders signers by number; the assumption
  noted in the review still stands.
- **D3 (`d3 OUTER TARGET`):** with OUTER 1 and TARGET 2, only "both dominate" creates the child; "neither",
  "creator dominates, debugger not" and "debugger dominates, creator not" each fail with 5. OUTER 2 / TARGET 1:
  every row fails. OUTER 8 / TARGET 8: as 1/2.
- **D2 (`d2 KIND LEVEL`, after the fix):**

  | Job | Levels 1, 2, 8 (creator may assign) | Levels 3, 4, 7 (creator may not) |
  |---|---|---|
  | no breakaway, plain | in the job | 5 |
  | no breakaway, `CREATE_BREAKAWAY_FROM_JOB` | 5 | 5 |
  | `BREAKAWAY_OK`, plain | in the job | 5 |
  | `BREAKAWAY_OK`, `CREATE_BREAKAWAY_FROM_JOB` | not in the job | not in the job |
  | `SILENT_BREAKAWAY_OK` | not in the job | not in the job |

  Before the fix, levels 3, 4, 7 were created outside a job that forbids breakaway.
- **D1 (`d1 HOLDER TARGET`), fixed (commit 6 below):** before the fix, a dominating holder (1 over 2, 1 over 3,
  8 over 8) duplicated its full handle (`0x1fffff`) into an unrelated unprotected process, which then held the full
  mask; a mask within the source's (`VM_READ`, `GET_CONTEXT`) passed too, since only a grown mask was checked
  against the destination.

### D1: duplication is checked against the destination

6. **D1 fix** (orchestrator's decision, 2026-12-06): a duplicate of a handle to a protected process or thread gets
   what the destination may hold. A destination that dominates the target keeps the mask; otherwise
   `DUPLICATE_SAME_ACCESS` is narrowed to the destination's allowed set, and an explicit mask is judged whole, as a
   direct open by the destination would be (5 if anything is outside the set). Global duplicates of protected
   targets stay refused. `server/protection.c` `protection_duplicate_access()`, called from `duplicate_handle()`.

**Source, not a measurement:** Windows' process and thread open procedure also runs for a duplication and checks
the destination process (documented behaviour). It cannot be measured on the host: no protected holder can be made
there (577 at every level for this probe and for Microsoft-signed programs).

Lab rows (`d1 HOLDER TARGET`; each duplicate is read back from the destination without closing it):

| Holder → target | Destination | Same access | `PROCESS_ALL_ACCESS` | `QUERY_LIMITED` | `VM_READ` / `GET_CONTEXT` |
|---|---|---|---|---|---|
| unprotected → 1, 2 | unprotected | `0x103901` (process), `0x101c02` (thread: the creator-only `THREAD_TERMINATE` dropped) | 5 | `0x1000` | 5 |
| unprotected → 3 | unprotected | `0x103800` / `0x101c00` (creator-only terminate dropped) | 5 | `0x1000` | 5 |
| 1 → 2, 1 → 3, 8 → 8 | unprotected | narrowed to the allowed set: `0x103901` / `0x101c02` (2, 8), `0x103800` / `0x101c00` (3) | 5 | `0x1000` | 5 |
| 1 → 2, 1 → 3, 8 → 8 | protected at the holder's level (dominates) | `0x1fffff` | `0x1fffff` | `0x1000` | `0x10` / `0x8` |

The exact masks of every row are in `docs/b238/wo3-lab-64.txt` (`=== d1` sections); the normal build and the host
give full access everywhere, as no target is protected.

**Known limit (lab only, fails safe):** on Wine, `DuplicateHandle` from another process with
`DUPLICATE_CLOSE_SOURCE` runs as an APC in the source process, and the server first duplicates the destination
process handle into it. When the destination is protected and the source process does not dominate it, that
handle is now narrowed and lacks `PROCESS_DUP_HANDLE`, so the call fails with 5 (rows `... close-source`). Windows
does this in the caller's context and succeeds. Before D1 the same path handed the unprotected source process a
full handle to the protected caller. Doing it without the APC is a WO-9 item.

### Inheritance (Session 0 reviewer's gap, branch `claude/b238-wo3-inherit`)

The D1 commit left inheritance out: `copy_handle_table()` and `inherit_handle()` copied the access unchanged. Windows'
open procedure also runs when a handle is inherited, so the same rule now applies: once `new_process` has set the
new process's protection, and before it runs, `narrow_inherited_handles()` narrows its inherited handles to
protected targets it does not dominate to its allowed set (`protection_duplicate_access()` with same access). Not
measured, for the same reason as D1.

Lab rows (`inherit HOLDER TARGET`: the holder creates the target, then an unprotected child and a child at the
holder's level inherit its process and thread handles):

| Holder → target | Holder's handles | Unprotected child | Same-level child |
|---|---|---|---|
| unprotected → 1 | `0x103901` / `0x101c03` | `0x103901` / `0x101c02` | same |
| unprotected → 3 (case a) | `0x103801` / `0x101c01` | `0x103800` / `0x101c00`: the creator-only terminate rights are gone | same |
| unprotected → 7 | `0x103801` / `0x101c03` | `0x103801` / `0x101c02` (terminate is in level 7's set for processes) | same |
| 1 → 2 (case b), 8 → 8 | `0x1fffff` / `0x1fffff` | `0x103901` / `0x101c02` | `0x1fffff` / `0x1fffff` |
| 1 → 3 | `0x1fffff` / `0x1fffff` | `0x103800` / `0x101c00` | `0x1fffff` / `0x1fffff` |

Normal build and host: `inherit - same` gives full access everywhere; every protected level is 577.

### Open for WO-9

- **Signer dominance (4 over 3):** `protection_dominates()` orders signers by number, so Lsa light creates and
  dominates Antimalware light (`pcreate 4 3` succeeds, `3 4` fails with 5). That is an assumption, not a
  measurement; public descriptions of Windows' table suggest such pairs are not ordered by number. No dominance
  table is built until it can be measured; no Wine image pairs those signers today.
- **`DUPLICATE_CLOSE_SOURCE` from another process into a protected destination:** the APC path above.

## WO-D: the lab smoke matrix and PS_PROTECTION validation (2026-12-12, BWO-4)

SPP reviewer's WO-D (`docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md`), with the Orchestrator's scope: every
type and signer the lab server admits, PP and PPL, in session 0 (`wex-s0-run`, LocalSystem), 64- and 32-bit.
Probe: `scripts/b238-pp-probe.c` (`create LEVEL` through `CreateProcess` with `PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL`;
`ntcreate BYTE` through `NtCreateUserProcess` with a raw `PS_ATTRIBUTE_PROTECTION_LEVEL` byte). Machine: the fresh
image b1214b (Wine 3d083d95) in a throwaway overlay on wexgpo3; the server was swapped for each run and the shipped
one put back (never an image). Servers: WE 57a73510 + Wine `claude/wo-bd-fixes` 4bb6ed1d, normal and with
`server/protection.o` built with `-DWEX_B238_PP_LAB_TEST`.

Rows: `docs/b238/wod-host-{64,32}.txt` (Windows 11 26300), `wod-shipped-b1214b-s0-*` (the image's own server),
`wod-fixed-s0-*` (normal server with the fix), `wod-lab-s0-*` (lab server). 64- and 32-bit rows are identical in every
set apart from the `arch` line.

### The validation fix

Windows refuses a `PS_PROTECTION` byte that is not one of the ten `PROTECTION_LEVEL_*` bytes with 87
(`STATUS_INVALID_PARAMETER`) before any image check; the shipped server answered 577 for the six type/signer pairs in
range that are not levels (0x11, 0x22, 0x32, 0x42, 0x71, 0x82). `protection_for_new_process()` now checks the byte
against the ten values first, in shipped and lab builds alike.

| Byte | Windows | Shipped b1214b | Fixed, normal | Fixed, lab |
|---|---|---|---|---|
| 0x12, 0x31, 0x41, 0x51, 0x52, 0x81 | 577 | 577 | 577 | granted |
| 0x21, 0x61, 0x62, 0x72 (CodeGen, WinTcb, WinSystem) | 577 | 577 | 577 | 577 |
| 0x11, 0x22, 0x32, 0x42, 0x71, 0x82 | **87** | 577 | **87** | **87** |
| 0x01, 0x13, 0x93 | 87 | 87 | 87 | 87 |

`CreateProcess` with `PROTECTION_LEVEL_*` 0-8: 577 for all on Windows, shipped and fixed; `PROTECTION_LEVEL_SAME` from
an unprotected caller succeeds unprotected everywhere. The fixed normal server's rows equal the host's except two
thread rows of the unprotected child (`OpenThread(THREAD_SUSPEND_RESUME)` 0x2 where Windows grants 0x1002, and
`GENERIC_WRITE` 0x20437 against 0x21437: Windows adds `THREAD_RESUME`); the shipped server has the same two, so they are
older than this work and not about protection.

### The lab matrix

Child rows are the child's own view; open rows are the unprotected session-0 parent's `OpenProcess` on the child.

| Level | Byte | PEB protected / light | Class 61 | `ProcessProtectionLevelInfo` | VM_READ | QUERY_LIMITED | TERMINATE |
|---|---|---|---|---|---|---|---|
| 0 (PPL WinTcb) | 0x61 | 577 | | | | | |
| 1 (PP Windows) | 0x52 | 1 / 0 | 0x52 | 1 | 5 | 0x1000 | 0x1 |
| 2 (PPL Windows) | 0x51 | 1 / 1 | 0x51 | 2 | 5 | 0x1000 | 0x1 |
| 3 (PPL Antimalware) | 0x31 | 1 / 1 | 0x31 | 3 | 5 | 0x1000 | 5 |
| 4 (PPL Lsa) | 0x41 | 1 / 1 | 0x41 | 4 | 5 | 0x1000 | 5 |
| 5 (PP WinTcb) | 0x62 | 577 | | | | | |
| 6 (PPL CodeGen) | 0x21 | 577 | | | | | |
| 7 (PP Authenticode) | 0x12 | 1 / 0 | 0x12 | 7 | 5 | 0x1000 | 0x1 |
| 8 (PPL App) | 0x81 | 1 / 1 | 0x81 | 8 | 5 | 0x1000 | 0x1 |
| SAME (unprotected caller) | | 0 / 0 | 0x00 | 0xfffffffe | 0x10 | 0x1000 | 0x1 |

The same eight bytes through `ntcreate` give the same child rows and the same parent rights. Class 61 is
`NtQueryInformationProcess(ProcessProtectionInformation)` (one byte; size 0 gives `STATUS_INFO_LENGTH_MISMATCH`);
`GetProcessInformation(ProcessProtectionLevelInfo)` with a size of 8 gives 24 (`ERROR_BAD_LENGTH`) everywhere. The full
rows (every process and thread right, duplicates, job assignment, debug) are in the files.

### The Windows 8 gate (2026-12-13)

The reviewer's answer narrows WO-D. Windows 8 (build 9200) has one yes/no protected-process flag and no type or signer,
and the gate reads only the PEB's `IsProtectedProcess` bit (byte 3, bit 0x02). Image admission needs a catalog signature
only, no embedded one (WO-8). So one lab admission is enough: `PROTECTION_LEVEL_WINDOWS` (PP Windows, byte 0x52). It is
the protected-process level that leaves the light bit (0x40), a Windows 8.1 concept, clear. The type/signer levels
above stay in the lab build, but this gate does not test them.

Run: session 0 (`wex-s0-run`, LocalSystem), 64- and 32-bit, through `CreateProcess` (`create 1`) and
`NtCreateUserProcess` (`ntcreate 0x52`). Lab overlay of b1214b on wexgpo3 (never an image), with the server from Wine
`claude/wo-stored-sd` 148e0319 (the batch 1219 server) built with `-DWEX_B238_PP_LAB_TEST`. The image's own server
was used for the shipped rows and put back afterwards. Rows: `docs/b238/wod-win8gate-s0-20261213.txt`.

The gate (accepted by the reviewer, 2026-12-13):

| Check | Shipped server | Lab server, 64-bit | Lab server, 32-bit |
|---|---|---|---|
| Creation | 577 (`STATUS_INVALID_IMAGE_HASH` from `ntcreate`) | ok | ok |
| Child PEB byte 3: 0x02 protected / 0x40 light | | 1 / 0 | 1 / 0 |

Lab-only data, not part of the Windows 8 gate (build 9200 has no class 61, no `ProcessProtectionLevelInfo` and no
protected flag in the extended basic information):

| Query | Lab server, 64-bit | Lab server, 32-bit |
|---|---|---|
| Class 61, from the child and from its creator | 0x52, length 1 | 0x52, length 1 |
| `GetProcessInformation(ProcessProtectionLevelInfo)` | 1 | 1 |
| Extended basic information `IsProtectedProcess` | 1 | 1 |

Rights at the time of the gate (batch 1219 server; superseded by the next section):

| Parent's `OpenProcess` | Lab server, 64-bit | Lab server, 32-bit |
|---|---|---|
| VM_READ / QUERY_LIMITED / TERMINATE | 5 / 0x1000 / 0x1 | 5 / 0x1000 / 0x1 |

Both creation paths give the same rows. The rights that opened alone were TERMINATE, SET_QUOTA, SUSPEND_RESUME,
QUERY_LIMITED, SET_LIMITED and SYNCHRONIZE, and `MAXIMUM_ALLOWED` and the generic rights failed with 5; that was level
1's set in the matrix above. The 32-bit child reads its own 32-bit PEB. Nothing else changed: no default, no image, no
code. This proves the signalling only, not kernel protection.

### Protected-process rights as measured (2026-12-13)

The SPP reviewer compared the lab's rights with Windows. In short: open-path rights from another process match the
Windows 10+ measured set; creator handle clamp matches Windows 8
(0x101801 / 0x100c02). Corrected below: the open masks are per signer, and Windows 8 does mask ("Per signer, and
Windows 8").

- **Opens by another process.** On the elevated Windows 11 host every protected process (smss, csrss, services,
  wininit, MsMpEng) opens with SUSPEND_RESUME, QUERY_LIMITED, SET_LIMITED and SYNCHRONIZE only, with and without
  SeDebugPrivilege; System (PP WinSystem) with QUERY_LIMITED and SYNCHRONIZE (rows:
  `docs/probe-results/host-win11-pp-rights-elevated-20261213.txt` on `claude/wo-rpc-attrs-descriptors`). The lab
  allowed TERMINATE and SET_QUOTA as well at the Windows, App and Authenticode signers; they are dropped (corrected per signer below: the Windows signer keeps them). Windows 8 masks its
  protected processes too (below). The default is the Windows 10+ set; there is no compatibility-mode switch.
- **The creator's handles.** A creator below the new process's level gets at most TERMINATE, SUSPEND_RESUME,
  QUERY_LIMITED and SYNCHRONIZE on the process (0x101801) and SUSPEND_RESUME, SET_LIMITED, QUERY_LIMITED and
  SYNCHRONIZE on the first thread (0x100c02): Windows 8's mask for MAXIMUM_ALLOWED. Wine's `CreateProcess` asks for
  `*_ALL_ACCESS` where Windows asks for MAXIMUM_ALLOWED, so the clamp applies to every request. The light levels whose
  thread set lacks THREAD_SUSPEND_RESUME (Antimalware, Lsa; no Windows 8 counterpart) keep THREAD_RESUME
  (0x101c00), the only right their creator can resume the thread with. The creator's later opens keep TERMINATE.
- **Threads opened by another process**: unchanged (not measured again).

Wine `claude/wo-d-creatormask` ee19a649 (`server/protection.c`). Rows, session 0, both widths, `create 0`..`8` and
`ntcreate 0x52` on the lab overlay: `docs/b238/wod-rights-r15-s0-20261213.txt` (before; and the clamp alone),
`docs/b238/wod-rights-r16-s0-20261213.txt` (final). Every other row is unchanged:

| Row (levels 1, 2, 7, 8, ntcreate 0x52 / levels 3, 4; as of BWO-7, see "Per signer" below) | Before | Final |
|---|---|---|
| Creator's process handle (and its same-access duplicate) | `0x103901` (1, 2, 8, 0x52), `0x103801` (3, 4, 7) | `0x101801` |
| Creator's thread handle (and its same-access duplicate) | `0x101c03` / `0x101c01` | `0x100c02` / `0x101c00` |
| `AssignProcessToJobObject` with the creator's handle | ok (1, 2, 8, 0x52), 5 (3, 4, 7) | 5 |
| Another process's `OpenProcess(TERMINATE)` | `0x1` (1, 2, 7, 8, 0x52), 5 (3, 4) | 5 |
| Another process's `OpenProcess(SET_QUOTA)` | `0x100` (1, 2, 8, 0x52), 5 (3, 4, 7) | 5 |
| The creator resumes the child; the child's PEB bits | ok; as before | ok; as before |

A job given at creation now fails with 5 at every level (it needs SET_QUOTA, as before at levels 3, 4 and 7). Nothing
in the suites, cleanup or teardown opens a protected process: only a `-DWEX_B238_PP_LAB_TEST` server creates one, and
only the probe uses it; the probe ends its children through the creator's handle.

Normal build of ee19a649 on WE master 13316516 (wexgpo2, `wex-run.sh normal`, `WEX_SUITE_ONLY=s0_xproc`, partial):
`s0_xproc` passes (64- and 32-bit, X4, the system role). `kernel32:process`, `ntdll:info`, `ntdll:thread` and
`ntdll:om`: 0 failures at both widths (64-bit 3430 / 2945 / 71 / 8026 tests, 32-bit 3413 / 2880 / 71 / 5336).

### Per signer, and Windows 8 (2026-12-13, BWO-9's branch `claude/bwo9-signer-masks`)

A later host survey per signer (an elevated caller with SeDebugPrivilege, Windows 11) showed that the open masks
depend on the target's signer, and that the single set above was too strict for the Windows signer, the one the
lab's licensing service runs at (0x52). The lab now follows it; the masks follow the Windows 11 host measurements per signer; the mechanism is not confirmed (provisional); unmeasured signers are not modelled.

| Signer (lab levels) | Process | Thread | Token |
|---|---|---|---|
| Windows, PP and PPL (1, 2; 0x52, 0x51) | 0x103901 | 0x100c02 | QUERY |
| WinTcb (0, 5; 0x61) | 0x103800 | 0x100c00 | QUERY, QUERY_SOURCE, DUPLICATE, IMPERSONATE, READ_CONTROL |
| Antimalware (3; 0x31) | 0x103800 | 0x100c00 | QUERY (majority) |
| WinSystem (0x72) | 0x101000 | 0x100800 | READ_CONTROL (System) |
| App, Authenticode, Lsa, CodeGen: not measured | earlier set | earlier set | READ_CONTROL (fail closed) |

The signer alone does not decide the token mask (host survey, 26100, reviewer's correction 2026-12-14): of six
Antimalware processes, four open their token with QUERY (0x8) and two with 0x2001e; at WinSystem, System's token
opens with READ_CONTROL (0x20000) and the Registry and Secure System processes' with 0x2001e. The lab uses the
majority value per signer; what selects the other value is unknown.

The creator clamp stays 0x101801 / 0x100c02 (0x101c00 on the thread where the level's thread set lacks
THREAD_SUSPEND_RESUME, so the creator can resume it). Lab round 26, session 0, both widths, BWO-7's server before
and the signer masks after: PP/PPL Windows open 0x103901 / 0x100c02 / token 0x8, PPL Antimalware 0x103800 /
0x100c00 / 0x8, PPL Lsa and PPL App their earlier sets with token READ_CONTROL; creator rows unchanged and every
level resumes. The lab creates no WinTcb or WinSystem process (577), so their rows are code only
(`docs/b238/bwo9-signer-r26-s0-20261213.txt`).

**Windows 8 (9200), measured on the reviewer's VM.** Windows 8 masks exactly its protected processes (the licensing
service and System) with one set, the same constant as the creator clamp: 0x101801 on the process and 0x100c02 on
the thread; the token opens with QUERY (the service) or READ_CONTROL (System). Every other process opens fully.
The cap is a mask applied in the open path, not System's security descriptor: SeDebugPrivilege opens an ordinary
child with an empty DACL at 0x1fffff, yet System still refuses ALL_ACCESS, MAXIMUM_ALLOWED and DUP_HANDLE with 5, and
a request outside 0x101801 is refused, not trimmed (reviewer's rows, 2026-12-14).
Not modelled: the Windows 10+ per-signer values are the default. A Windows 8 mode is added only when a service or
program set to Windows 8 compatibility breaks under the Windows 10+ values (the owner's rule); these are the values
it would use.
