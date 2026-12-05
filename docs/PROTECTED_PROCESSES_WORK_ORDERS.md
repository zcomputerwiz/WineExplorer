# Protected processes (B238): implementation work orders

The design is `docs/PROTECTED_PROCESSES.md` (draft 14, signed off by the owner 2026-12-01: "Sign off, 10% limit").
This file turns it into ordered work orders. Each work order (WO) names its base, what it delivers, its tests, and
the **gate** it must pass before the next one that depends on it starts. Section numbers (§) refer to the design note.

Rules that apply to every WO:

- **Bases** (as of 2026-12-05): WineExplorer `master` 023e5d92; Wine `development` ca2accdb (protocol 1009 there).
  **Protocol numbers are not hard-coded:** 1010 is X0's (B216 step 2) and 1011 is B244's; each B238 change takes the
  next number free when it merges, asked of the orchestrator then. Each WO
  is a new branch off the current heads (`claude/b238-wo<N>-<topic>` in both repositories where both change); never on
  top of a branch already approved for a batch.
- **Read `docs/TOOLING.md`** before running any harness, VM or build script. Runs go on the agent's own runners
  (wexgpo2, wexgpo3), never the shared `Debian` distribution; timed runs take `/mnt/wsl/wex-timing.lock` exclusively.
- **Nothing becomes real protection before WO-9.** Until then protection exists only as simulated protection in
  dedicated test binaries (a lab `-D` flag, never in shipped builds), and B206's 577 stays for every real request
  (§2, C13). No `WINE_EXPERIMENTAL` shortcut.
- Stock changes are listed in `docs/STOCK_CHANGES.md`; new files get the GPL header; 32-bit programs are tested in
  every WO that touches process creation (WoW64 build).
- Each WO ends with its branch heads pushed, its suite rows passing on the runner, and a message to the orchestrator
  with the heads and results; the Session 0 reviewer reviews WO-2 onwards before batching.

## Order at a glance

| WO | What | Depends on | Gate |
|---|---|---|---|
| WO-0a | Release-image route inventory script and first run | none | every line has a disposition; findings filed |
| WO-0b | Kernel enforcement probe on Debian 13's 6.12 kernel | none | Landlock/seccomp/proc-mem rows as §2 expects, Yama off |
| WO-0c | `CreateProcess` burst benchmark, today's baseline | none | baseline recorded (median of 5) |
| WO-1 | Prerequisites merged: B239, B241 | orchestrator | both in master/development |
| WO-2 | P1 server core with simulated protection | WO-1 | conformance tests + simulated `s0_protect` rows |
| WO-3 | The native helper: credential transition, cgroups, Landlock + seccomp launch | WO-0b | helper launches pass §2's checks; existing s0 suites unchanged |
| WO-4 | Admission: launch records, kernel-verified identity, session 0 launches through the helper | WO-2, WO-3 | no session 0 client admitted without a record; benchmark within 10% |
| WO-5 | `wex-s0-run`, lifetimes, the script migrations (Q1), the placed-launch capability (T1) | WO-4 | scripts and suite helpers work through it; T1 rows |
| WO-6 | Account hygiene and the start-up sweep (Q2, X9-X11, Y, Z) | WO-4, WO-0a | sweep protocol tests; inventory clean |
| WO-7 | P2 image policy and protected admission (still simulated targets for signers without `wexci`) | WO-4 | image and loader rows |
| WO-8 | P3 `wexci` and P4 protected SCM | WO-7, WO-6 | real protected launches in the lab only |
| WO-9 | Enable: all gates rerun, protection on | all | every pre-enable gate passes on the release image |

## WO-0: the pre-enable gates (start now, independent of the code)

These three are gates protection must pass before it is enabled (WO-9). They are built first because they do not
depend on the implementation and their first results can change it.

### WO-0a: the release-image route inventory (§2, "Routes to an unconfined process", V5, W3)

- **Deliver:** `scripts/b238-route-inventory.sh` (read-only, run as root on an installed image), printing, one line per
  entry: setuid/setgid files; `id -G wexsys` against the allow-list; `wexsys`'s passwd entry and home ownership;
  existing processes, user managers, linger files and buses of `wexsys`; every system D-Bus activatable name resolved
  through every configured service directory to its `User=`/`SystemdService=` unit; every socket, timer and path unit
  with trigger and `User=`; every PAM stack in order (marking `pam_exec`, `pam_access`); cron/at presence, allow/deny
  files and spools; udev `RUN`/`PROGRAM`/`IMPORT{program}`/`SYSTEMD_WANTS` rules; NetworkManager dispatcher scripts
  with the data they read; CUPS backends; MTA presence; `/dev/userfaultfd`'s mode; device nodes `wexsys` can open;
  directories under `/sys/fs/cgroup` writable by `wexsys`.
- **Plus** `docs/PROTECTED_PROCESSES_INVENTORY.md`: the dispositions table, one row per line of the script's output,
  starting from §2's repository-based tables.
- **Run:** on the release image of batch 1173 (the orchestrator sends its path, or a wexbuild slot, once it ships).
- **Tests:** the script on a stock Debian 13 VM and on the release image; it exits non-zero if any line lacks a
  disposition in the table.
- **Gate:** no line without a disposition; every "fix before release" finding filed (known so far: `wexsys`'s home is
  the machine root; `wex-domain-join.sh`'s `refresh_state` starts a Wine client as `wexsys`; the join helper accepts
  any `wexsys` client).

### WO-0b: kernel enforcement on Debian 13's 6.12 kernel (§2 measured tables, K4, K6, W6)

- **Deliver:** `scripts/b238-kernel-probe.c` and a runner script, extending `llscope.c` (in the session group's
  `b238-probes/`): signal scoping between outside/sibling/nested/shared domains; `ptrace`, `process_vm_readv`,
  `/proc/<pid>/mem`, `pidfd_getfd` across domains **with Yama at 0**; `kill(-pgid)` and `F_SETOWN`/`SIGIO`; the seccomp
  filter from 64-bit code and from 32-bit code through `int 0x80`; io_uring and userfaultfd (syscall and device)
  refused; a self-opened `/proc/self/mem` descriptor handed to another process writing a private read-only page after
  the owner became non-dumpable; securebits and the credential-transition order of §2 (X6, X12).
- **Runner:** wexgpo3 (the agent's own; wexgpo2 is shared and keeps its one-suite-run rule). **Run:** in a QEMU guest
  with Debian 13's packaged kernel (`linux-image-6.12.117+deb13-amd64` or the image's), where
  Yama can be set without touching the shared WSL kernel (`scripts/vmtest.py`); also once on the release image's kernel
  with its real boot parameters (`proc_mem.force_override` as shipped).
- **Gate:** every row as §2 expects. A row that differs changes the design before WO-3 (report to the reviewer).

### WO-0c: the `CreateProcess` burst benchmark (the owner's 10% limit)

- **Deliver:** `scripts/b238-createprocess-bench.c` (a 64- and a 32-bit probe: 200 `CreateProcess` calls of a small
  console program in a burst, as an installer does, each waited for, timing the burst) and a suite helper that runs
  it from an unprotected session 0 service.
- **Run now:** today's direct-fork route on Wine ca2accdb, on wexgpo3, under `flock -o /mnt/wsl/wex-timing.lock`,
  median of 5 runs,
  64- and 32-bit; record machine, build and numbers in the inventory document's appendix.
- **Gate (applied in WO-4 and again in WO-9):** through the helper route, the median burst time is **at most 10%**
  above this baseline on the same machine and build family.

## WO-1: prerequisites (the orchestrator's)

- **B239**: the session mapping as one fixed-size memfd sealed `GROW|SHRINK|FUTURE_WRITE|SEAL`, `O_RDONLY` reopens for
  clients (§9). B239/B240 are in batch 1173 (Wine 19b3dba3). Protected admission later checks that
  the server did **not** take B239's fallback (§2: "sealed, with no fallback").
- **B241**: no parentless session 0 connection gets LocalSystem (`server/process.c` near line 933), with the placed-
  launch capability the T1 design uses. With X0 as of 2026-12-05.
- **Gate:** both merged into Wine `development` and pinned on WineExplorer `master`; their tests pass.

## WO-2: P1 server core, simulated protection (§1, §2, §4, §6a)

- **Base:** Wine `development` with WO-1; the next free protocol number at merge (the `get_process_info` protection
  field, debug/job rules' requests if any).
- **Deliver:** `PS_PROTECTION` on `struct process`; `protection_dominates()`; the measured allowed sets per signer;
  the creator record and creator rights; `protection_permits()` on every **granting** path (opens, creation, growth
  duplication, debug-event handles, X3 objects, launch/sysrun paths) with the SeDebugPrivilege shortcut feeding the
  mask; `DUPLICATE_MAKE_GLOBAL` refused for protected targets; the debug rules (dominating debugger only, inherited
  debugger not attached); the job rules (joins need `SET_QUOTA|TERMINATE`); `get_process_debug_info` needing
  `PROCESS_QUERY_INFORMATION`; `ProcessProtectionInformation`, extended basic information flags, PEB bits,
  `GetProcessInformation(ProcessProtectionLevelInfo)`; kernelbase and ntdll carrying the raw level (`SAME` resolved in
  the server); the implementation audit of §2 (every request that takes a process or thread, the K7 inventory).
  Simulated protection: a lab `-D` flag lets a test binary mark a process protected; never in shipped builds.
- **Tests:** `dlls/kernel32/tests/process.c` and `dlls/ntdll/tests/info.c` additions (§8 conformance), 64- and
  32-bit, also run on the Windows host; the simulated `s0_protect` access rows (every right per signer row,
  `MAXIMUM_ALLOWED`, generic rights, duplication, debug, jobs, the K7 requests sent directly); every existing `s0_*`
  section unchanged.
- **Gate:** the reviewer's review; conformance tests pass on Wine and Windows; no change for unprotected processes.
- **B245 first:** the review found that `new_thread` into another process had no access check (every build, not
  only protected processes). Its fix is WO-2's first commit, on its own so it can be cherry-picked: creating the
  initial thread needs `PROCESS_CREATE_THREAD`, except for the process's own creator.

## WO-3: the native helper, credentials, cgroups, sandbox (§2: X1, X5, X6, X12, S1, K2, K6, V8)

- **Base:** WineExplorer `master` (helper, units, polkit) and Wine `development` (ntdll's Unix launch, if touched).
- **Deliver:** the root helper's unit (`Delegate=yes`, its own leaf); the root-owned subtree with `inv-*/launch-*`;
  `clone3` with `CLONE_INTO_CGROUP`; the launch child's credential transition in the §2 order with every step
  verified (securebits 0, groups, ambient/inheritable/bounding, NNP, `setresuid`, explicit zeroing, verification);
  Landlock signal scope and the seccomp filter (both ABIs, the listed calls, io_uring and userfaultfd including the
  ioctl range); the preloader check and `execveat`; the server's start-up checks (its own groups, the Landlock ABI,
  the sealed session mapping); helper launches of **unprotected** session 0 programs only.
- **Tests:** §8 "Credential transition", "Securebits and the preloader", "Cgroup authority", "Groups and
  capabilities", "Cross-domain edge cases" (on the 6.12 VM from WO-0b), "Server groups".
- **Gate:** all those rows; the existing `s0_*` sections and the GPO lab pass with the helper in use for the launches
  it serves.

## WO-4: admission and placed launches for every session 0 client (§2: K1, V1, V2, V3, W6, B241)

- **Deliver:** launch records issued by the server to trusted launchers; the child's connection with
  `SCM_CREDENTIALS` checked against the launcher's pidfd; one-use consumption; removal, for session 0, of the
  `new_process` socketpair path, ntdll's inherited-socket acceptance (`dlls/ntdll/unix/server.c` near lines 1657-1662)
  and the server's unconditional process creation on a master-socket connection (`server/request.c` near line 698,
  with B241); session 0 `CreateProcess` through the helper; the master socket accepting only records and
  `--server-control`; the self-memory descriptor handoff and its checks, and the server's forced-write self-test
  (used later by protected processes, built and tested now).
- **Tests:** §8 "Admission", "Server memory authority", "Launch binding and bootstrap"; the WO-0c benchmark through
  the helper route.
- **Gate:** no session 0 client admitted without a record (direct tests); **the 200-call burst at most 10% slower
  than WO-0c's baseline**; existing sections unchanged.

## WO-5: `wex-s0-run`, lifetimes and the master socket's users (§2: Q1, V6, V7, W2, X2, T1)

- **Deliver:** `wex-s0-run` (root-only; root-selected inputs; fds 0-2; exit status; `--supervise`;
  `--server-control`; `--cgroup-limit`); invocations and launches with the three endings; the migration of
  `wex-gpupdate.sh` `s0_wexpolicy()`, `setup-machine-root.sh` `machine_wine()`, `test_sysrun_server.sh` `s0_run()`
  and `s0_wine()`, `wex-domain-join.sh` `refresh_state()`, and `wex-session0-services.service`; the placed-launch
  capability (`WINE_S0_LAUNCH_FD`) with the issuer's token and job (T1).
- **Tests:** §8 "`wex-s0-run`", "Placed-launch lifetimes", "Normal completion", "Master socket users", "T1"; a full
  `gp_*` run (GPO lab) and an image build through `setup-machine-root.sh`.
- **Gate:** all scripts and the suite work through `wex-s0-run`; the old `runuser`/`systemd-run` routes are refused by
  session 0's server.

## WO-6: account hygiene and the start-up sweep (§2: Q2, W4, W5, X3, X4, X8, X9-X11, Y1-Y6, Z1-Z5)

- **Deliver:** `wexsys`'s root-owned empty passwd home, `XDG_*`/`MESA_SHADER_CACHE_DIR`/`GNUPGHOME` writable places;
  the groups allow-list enforced by setup; sshd `DenyUsers`, the polkit default-deny rule for `wexsys`, masked
  `user@<uid>`, linger removal, `pam_access`; cron/at by the three cases; the start-up sweep protocol with its
  fail-safe, the systemd teardown (`RestartUnit`, one 45 s stop phase), the cause line and the no-restart-loop rule.
- **Tests:** §8 "Routes to an unconfined process", "Account home", the sweep tests (fork loop, worker-thread uid,
  zombie leader, traced, `D` past the bound, outside `SIGCONT`, pre-stopped, the fail-safe hooks, teardown timing,
  two aborts in the window).
- **Gate:** the WO-0a inventory script on the WO-6 image reports no unexplained line; all sweep rows.

## WO-7: P2 image policy and protected admission (§3)

- **Deliver:** builtin classification; the eligibility list with modes (`server`, `scm`, `elevated`) and the launch
  contracts; the sealed snapshot for native images; `map_image_view` enforcement; `map_builtin_view` refused in
  protected processes; Unix libraries from root-owned directories; Wine's own overrides ignored (D2); script engines
  refused in Antimalware processes; the preloader's non-dumpable first instruction and admission handshake; creation
  of protected processes (creator rules, 577/5 answers) for **eligible builtins** only, in the lab; the error answers
  outside session 0 (§6).
- **Tests:** §8 "Image", the conformance creation rows, the scope rows (user sessions refused).
- **Gate:** the reviewer's review; image rows pass; protected builtins run in the lab with every §2 access row
  enforced on a **real** protected process.

## WO-8: P3 `wexci` and P4 the protected SCM (§1, §3)

- **Deliver:** `wexci.exe` (PPL Windows, `scm` mode, registration by generation, request/reply binding, the server's
  native-level cap, fuzzing of its input path); the registered antimalware signer files; `services.exe` as the
  `server`-mode protected SCM with the SCM launch path (fork stopped, helper placement, nested domain);
  `SERVICE_CONFIG_LAUNCH_PROTECTED` with the protected-service restrictions.
- **Tests:** §8 "SCM", "SCM launches", "`wexci`", the positive rows (a lab antimalware test service at level 3, an
  `scm`-mode builtin at level 2), "Services keep working" (§6b) in full.
- **Gate:** the reviewer's review; every §6b row works with the protected SCM; the benchmark again within 10%.

## WO-9: enable protection

- **Settle WO-2's open review items first** (the reviewer's WO-2 review, 2026-12-05; details in
  `PROTECTED_PROCESSES_WO2.md`, "Review"). Each needs its measurement or fix, a test row, and the reviewer's sign-off
  before the switch below:
  - **D1, same-access duplication into an unrelated process.** WO-2 checks only growth of access when a handle to a
    protected target is duplicated. Measure on Windows (own probe, from `C:\Excluded`) whether duplicating such a
    handle with the same access into an unrelated process works; if Windows strips or refuses it, apply
    `protection_permits( obj, access, dst )` on every duplication of a protected target.
  - **D2, a sandboxed job's process escaping by asking for a protected level.** WO-2 skips the inherited job for a
    level that may not join one. It must fail closed (error 5) where the job chain would keep the process, and skip
    the job only where breakaway is allowed.
  - **D3, the debug object at creation.** Settled in WO-2 (Wine `claude/b238-wo2-server-core`, the D3 commit): the
    creator and the debug object (its creator's level) must both dominate the requested level, else error 5. Recheck it with the WO-3 probe
    mode (protected creators, inherited debugger).
- **Rerun every pre-enable gate on the release image:** WO-0a inventory (no unexplained line), WO-0b kernel rows and
  the server's forced-write self-test on the shipped kernel and boot parameters, the WO-0c benchmark (at most 10%),
  B239 sealed (no fallback taken), B241, the full `s0_protect` section, every existing `s0_*` section and the GPO lab
  unchanged, script and service compatibility (§6b).
- **Deliver:** the switch that ends B206's blanket 577 for session 0 (real protected admission when every C13
  condition holds); `STOCK_CHANGES.md` and `KNOWN_BUGS.md` (B206/B207 superseded, B238 fixed).
- **Gate:** the orchestrator's batch with all of the above green; the owner informed before the batch ships.

## Not in these work orders

- The Windows alignment probe (`ppalign.c`: debugging at creation, creation-time job joins, handle passing) needs
  the owner at the machine for UAC; its rows stay "unmeasured" in the design until it runs. If it runs and differs,
  the affected WO-2 rule is revisited.
- The domain-join helper's authorisation (any `wexsys` client may ask to join or leave) is a separate, pre-existing
  question reported to the orchestrator.
