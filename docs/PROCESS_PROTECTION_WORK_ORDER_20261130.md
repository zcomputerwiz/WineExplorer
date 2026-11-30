# Work order: protected process requests and extended process basic information (B206, B207)

Issued by session 0, 2026-11-30. Source: the Win8 service compatibility findings of the Codex session (its
addendum after Wine 7ec4caa0). Its changes are uncommitted on an old Wine branch (`codex/win8-rpc-interface-groups`)
and are not to be picked up from there: this work is done fresh on the current Wine development head.

Read first: `CLAUDE.md`, `docs/TOOLING.md` (runners, one run per distribution), `docs/STOCK_CHANGES.md` (how a stock
change is listed). Both items are stock Wine changes: keep them small and upstreamable, each with Wine tests.

## Base and branches

- Wine: a branch off `development` at `2f580fd1` (batch 1166) or later, for example `claude/b206-protected-process`
  and `claude/b207-extended-basic-info` (two branches, or one series with one commit per item).
- WineExplorer: a branch off `master` (`358c8ba5` or later) with the STOCK_CHANGES entries and the KNOWN_BUGS rows
  closed, pinning the Wine head.
- No server protocol change is expected. If one turns out to be needed, ask session 0 for the number first.

## B206: CREATE_PROTECTED_PROCESS is silently ignored

What happens now. `CreateProcessInternalW` (`dlls/kernelbase/process.c`, the `nt_flags` block near line 709) maps
only `CREATE_BREAKAWAY_FROM_JOB`, `DEBUG_ONLY_THIS_PROCESS`, `CREATE_SUSPENDED` and handle inheritance to
`PROCESS_CREATE_FLAGS_*`. `CREATE_PROTECTED_PROCESS` (0x00040000) is dropped, so the caller gets an ordinary,
unprotected process and is told it succeeded.

What to do. Fail closed, the way Windows answers an image it cannot verify:

1. kernelbase: pass `CREATE_PROTECTED_PROCESS` on as `PROCESS_CREATE_FLAGS_PROTECTED_PROCESS` (0x40).
2. ntdll (`NtCreateUserProcess`, `dlls/ntdll/unix/process.c`): refuse that flag with `STATUS_INVALID_IMAGE_HASH`
   (0xC0000428) before anything is created. Wine verifies no signatures, so every image is one it cannot verify;
   Windows 8 answered the unsigned test image with `ERROR_INVALID_IMAGE_HASH` (577), and programs that ask for a
   protected process are written to expect that answer and fall back. (The Codex prototype returned
   `STATUS_NOT_SUPPORTED`, error 50: do not copy that; 577 needs no `todo_wine` against Windows.)
3. Nothing is started: no process, no thread, no handles leak, `PROCESS_INFORMATION` untouched or zeroed as Windows
   leaves it (measure).
4. `PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL` in a `STARTUPINFOEX` attribute list: `UpdateProcThreadAttribute`
   (`dlls/kernelbase/process.c` near line 1914) does not list it today. Measure on Windows what
   `UpdateProcThreadAttribute` and then `CreateProcess` return for it with an unsigned image, and make Wine give the
   same answer, failing closed in either call. Do not accept the attribute and then ignore it.

Not in scope: implementing protected processes, protected process light, signature checks, or a process that runs
protected. A request for protection must never succeed without it.

Tests (`dlls/kernel32/tests/process.c`, a new `test_ProtectedProcess`): `CreateProcessW` of the test executable with
`CREATE_PROTECTED_PROCESS` (and with `CREATE_SUSPENDED` too) fails with 577 and creates nothing (check that no child
appeared, for example with a named event the child would set); the same call without the flag succeeds; the
attribute-list path as measured. Accept Windows' answer for a signed protection-eligible image only if you can measure
one; otherwise say it is unmeasured.

## B207: ProcessBasicInformation does not accept PROCESS_EXTENDED_BASIC_INFORMATION

What happens now. `NtQueryInformationProcess(ProcessBasicInformation)` (`dlls/ntdll/unix/process.c` near line 1119)
fills a `PROCESS_BASIC_INFORMATION` (48 bytes on x64) and returns `STATUS_INFO_LENGTH_MISMATCH` for any larger
buffer, with 48 as the length. Windows 8 x64 accepts the extended structure (64 bytes, its `Size` member set to 64)
and returns its flags. Programs probe it for the WoW64 and protection state of a process.

What to do.

1. Add `PROCESS_EXTENDED_BASIC_INFORMATION` to `include/winternl.h`: `SIZE_T Size; PROCESS_BASIC_INFORMATION
   BasicInfo;` then a ULONG of flags (IsProtectedProcess, IsWow64Process, IsProcessDeleting, IsCrossSessionCreate,
   IsFrozen, IsBackground, IsStronglyNamed, IsSecureProcess, IsSubsystemProcess, spare bits), as Microsoft's public
   documentation and SDK headers describe it. 64 bytes on x64, 32 on i386: check both with `C_ASSERT`s.
2. In the query: when the buffer is the extended size and its `Size` member says so, fill `BasicInfo` as now and set
   the flags Wine knows: IsWow64Process (from the process' machine, as `ProcessWow64Information` does),
   IsProcessDeleting (the process has exited), IsCrossSessionCreate if the information is at hand, everything else 0
   (no protected, frozen, background, secure or subsystem processes in Wine). Return the extended length.
3. Measure first and copy Windows exactly for: a `Size` that does not match the buffer, a buffer between the two sizes,
   the length returned in each case, and the 32-bit sizes (a 32-bit caller, and a WoW64 caller asking about a 64-bit
   process). Keep the plain 48-byte call exactly as it is.

Tests (`dlls/ntdll/tests/info.c` next to the ProcessBasicInformation tests near line 1859): the extended call on the
current process and on a child (64-bit and 32-bit test builds), the flags it gets (IsWow64Process true only for a
32-bit process on 64-bit Windows/Wine), IsProcessDeleting on an exited child, the size and `Size` mismatch cases as
measured.

## Measuring on Windows

Black-box only, with your own small probe programs (the standing rules: no disassembly, symbols or dumps; nothing from
Windows enters the repository). The Windows host can run unprivileged probes. The lab VM Copilot-Win10-B (Windows 10)
is handed out by session 0: ask before you use it, normal start and acpipowerbutton shutdown, one guest-control session
at a time at least 5 seconds apart, password by its file path only, leave no files behind. Windows 8 was the Codex
session's oracle; if a Windows 10 answer differs from the Windows 8 one quoted above, say so and match Windows 10
(the version WineExplorer reports to programs), noting the difference.

## Done means

- Wine branch(es) on `2f580fd1` or later, pushed, with the tests above; kernel32:process and ntdll:info pass with 0
  new failures in a WoW64 build, 64-bit and 32-bit, under Xvfb as the batches run them (compare with the base build
  and list any existing failures).
- The new tests pass on Windows (64-bit and 32-bit), run there before the review.
- WineExplorer branch: STOCK_CHANGES entries (what changed, why, what Windows does, why upstream would want it) and
  B206/B207 marked fixed, pinning the Wine head.
- Sent to the Session 0 reviewer with the measurements and results; session 0 batches it after the reviewer's GO.
