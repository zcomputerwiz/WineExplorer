# B238 protected processes: gate measurements (WO-0)

Results of the measurement work orders in `docs/PROTECTED_PROCESSES_WORK_ORDERS.md` for the design in
`docs/PROTECTED_PROCESSES.md` (signed off by the owner 2026-12-01). Each section names the machine, the build and the
script, so a later run can be compared row by row.

| WO | What | State |
| --- | --- | --- |
| WO-0a | Release-image route inventory | **done 2026-12-05** on batch 1173 (BIOS and UEFI): 247 lines each, 0 unexplained, findings F1-F8 (`docs/PROTECTED_PROCESSES_INVENTORY.md`) |
| WO-0b | Kernel enforcement probe | **done 2026-12-05: 101/101 rows pass** on Debian 13's 6.12.117 kernel, and **101/101 on batch 1173's release kernel 6.12.118 with its boot parameters** |
| WO-0c | CreateProcess burst baseline (the 10% gate's reference) | **done 2026-12-05** on Wine `ca2accdb` |

## WO-0b: kernel enforcement probe

**Script:** `scripts/lab/b238-kernel-probe.sh` with `scripts/b238-kernel-probe.c` as `/init`. It boots the packaged
Debian kernel in QEMU/KVM (no disk, no network, 1 GiB, 2 CPUs) and prints one `ROW` line per check. Run as root on
an agent's runner (here wexgpo3), never on the shared `Debian` distribution.

**Kernel:** `linux-image-6.12.117+deb13-amd64` 6.12.117-1, booted with `console=ttyS0 rdinit=/init panic=-1
loglevel=3` (no extra parameters; tag `base`).

| Item | Value |
| --- | --- |
| `CONFIG_SECURITY_LANDLOCK`, `CONFIG_SECCOMP_FILTER`, `CONFIG_IA32_EMULATION`, `CONFIG_USERFAULTFD`, `CONFIG_SECURITY_YAMA` | `y` |
| `CONFIG_PROC_MEM_ALWAYS_FORCE` | `y` (the server's forced writes through `/proc/<pid>/mem` work) |
| `CONFIG_LSM` | `landlock,lockdown,yama,loadpin,safesetid,integrity,apparmor,selinux,smack,tomoyo,bpf,ipe` |
| LSMs active at run time | `lockdown,capability,landlock,yama,apparmor,tomoyo,bpf,ipe,ima,evm` |
| Landlock ABI | 6 (`LANDLOCK_SCOPE_SIGNAL` and `LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET` available) |
| Yama `ptrace_scope` | 0 (the scope results below do not lean on Yama) |

**Result:** 101 rows, 101 PASS, 0 FAIL. The full output is `docs/b238/wo0b-rows-6.12.117.txt`. Groups:

- **Credential transition (design section 4, X6/X12):** the specified order (securebits 0 → groups → clear ambient
  and inheritable, drop the bounding set → `PR_SET_NO_NEW_PRIVS` → `setresuid` → explicit `capset` zero → verify)
  ends with no capabilities; the wrong order fails closed (the bounding drop and `setresuid` are refused); non-zero
  securebits are refused at step 1; with `SECBIT_NO_SETUID_FIXUP` set the permitted set survives `setresuid`, which is
  why step 1 checks it.
- **Landlock signal scope, dumpable and non-dumpable targets:** from a sibling in another domain, and from a
  filtered client, `kill`, `tgkill`, `pidfd_send_signal`, `pidfd_getfd`, `ptrace` attach and `process_vm_readv` are
  refused (`EPERM`) and opening `/proc/<pid>/mem` is refused (`EACCES`); a domain process cannot reach a process
  outside every domain either. `pidfd_open` succeeds everywhere and grants nothing by itself. The server (outside
  every domain) can signal domain processes; once the target is non-dumpable, the unprivileged server's
  `pidfd_getfd`, `ptrace` and `process_vm_readv` are refused and it cannot open `/proc/<pid>/mem` itself, which is
  why the design has the process hand its own descriptor over.
- **Group and asynchronous signals:** `kill(-pgrp)` from another domain is refused and nothing is delivered;
  `F_SETOWN` succeeds but `SIGIO` is not delivered across domains.
- **seccomp filter (64-bit, `int 0x80` 32-bit, x32):** `sched_setaffinity`, `prlimit64` and `setpriority` on self
  allowed, on another process `EPERM`; `io_uring_setup` and `userfaultfd` `ENOSYS`; `ioctl` type `0xAA` (userfaultfd)
  `EPERM`; the same for the 32-bit entry; x32 system calls refused. `/dev/userfaultfd` is mode 600, owner root.
- **Self-memory descriptor handoff:** see the two findings below; with the descriptor opened before the process
  becomes non-dumpable, `fstatfs` shows procfs, the access mode is read-write, the link names the process's own
  `/proc/<pid>/mem`, and the server's forced write through it into a read-only page succeeded and was seen by the
  process.

### Findings that changed the design (applied in `docs/PROTECTED_PROCESSES.md`, commit 7190cfc5)

1. **A non-dumpable unprivileged process cannot open its own `/proc/self/mem`** (`EACCES`). The design had the
   preloader become non-dumpable first and open the descriptor in the next step. The launch invariant now opens
   `/proc/self/mem` and then calls `prctl(PR_SET_DUMPABLE, 0)` as its first two system calls; the one system call
   during which the process is dumpable runs in its own new Landlock domain, which the scope rows above show no other
   client can reach.
2. **The `/proc/<pid>` directory of a non-dumpable process keeps the process's uid**; the entries inside it (`mem`,
   `environ`, `fd`, `maps`, `status`, `cmdline`) become root-owned. The admission check "`/proc/<pid>` owned by root"
   would have refused every protected process; it is now "`/proc/<pid>/mem` owned by root".

### Rerun on the release kernel (batch 1173)

The kernel and config copied out of an overlay of batch 1173's installed disk (`vmlinuz-6.12.118+deb13-amd64`,
Debian 6.12.118-1 of 2026-11-20, SHA-256 `f080f76ab2012d27d408635dab803f4cda43f706639c8f98515702762df60b2d`), booted with the release image's own parameters
(`root=UUID=... ro quiet splash vt.global_cursor_default=0 plymouth.ignore-serial-consoles vintner.bootstorage=...
vintner.image=os-1`, after the probe's `console=ttyS0 rdinit=/init`): `B238_KERNEL=... B238_KCONFIG=...
scripts/lab/b238-kernel-probe.sh "<parameters>" rel1173`. Same config values and active LSMs as the base run,
Landlock ABI 6, Yama 0. **101 rows, 101 PASS.** Output: `docs/b238/wo0b-rows-6.12.118-rel1173.txt`. The installed
machines (WO-0a) report the same kernel, LSM list and sysctls.

### Note

- WO-0b ran in a bare guest. Under WSL the host kernel is Microsoft's and is shared by all distributions; WSL is a lab
  runner, not a product target, and its results are not used for these gates.

## WO-0c: CreateProcess burst baseline

**Scripts:** `scripts/lab/b238-createprocess-bench.sh` with `scripts/b238-createprocess-bench.c` (built with MinGW
for both architectures). One run is 200 sequential `CreateProcess` + wait of the benchmark itself in `child` mode;
a warm-up of 10 calls per architecture; then 5 runs per architecture, each started after the 1-minute load average
is below 3 and each under `flock -o /mnt/wsl/wex-timing.lock`. The wineserver is kept alive for all runs (`-p 60`),
as session 0's server is long-lived.

**Machine and build:** wexgpo3 (WSL2, 16 threads); WineExplorer master 023e5d92 assembled onto Wine development
`ca2accdb`, WoW64 build (`--enable-archs=i386,x86_64`, `--disable-tests`) through `scripts/lab/wex-make.sh`; plain
prefix (`WINEDEBUG=-all`, mscoree/mshtml disabled); no session 0.

| Arch | Run 1 | Run 2 | Run 3 | Run 4 | Run 5 | **Median** | Per call |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 64-bit | 4207.4 | 4620.0 | 6085.7 | 5078.1 | 5011.6 | **5011.6 ms** | 25.1 ms |
| 32-bit | 7255.4 | 7238.2 | 6287.0 | 6529.2 | 7201.9 | **7201.9 ms** | 36.0 ms |

No call failed (`failed=0` in all ten runs). Raw output: `/root/b238-wo0c/bench-20261205-110559.txt` on wexgpo3.

### The rule for measuring the 10% gate (orchestrator 2026-12-05; machine rule replaced after the reviewer's G1)

WO-4, WO-8 and WO-9 measure the 10% gate the same way:

1. **Machine and setup:** a **QEMU/KVM guest on the release kernel**, as WO-0b runs (WSL's kernel has no Landlock
   ABI 6, so the protected route cannot run there), with **pinned vCPUs**; both routes in session 0 in that guest,
   same build, same prefix, same long-lived server. The old route is the unprotected launch; the new one is the
   protected route (launcher, helper, admission).
2. **Interleaved A/B:** runs alternate (A, B, A, B, ...); they are not grouped by route.
3. **Run count:** **at least 11 runs per route and per architecture** (64-bit and 32-bit), each a 200-call burst of
   `scripts/b238-createprocess-bench.c`.
4. **Locking:** the guest's runs hold `flock -o /mnt/wsl/wex-timing.lock` on the host side for their whole series.
5. **Pass test:** compare the **medians** per architecture. The gate passes when the protected median is at most
   1.10 × the unprotected median. Report both medians, **each route's interquartile range**, the ratio, all run
   times, the guest's vCPU pinning, the kernel and the build.

The WO-0c numbers below are a reference only; they never stand in for the A route.

### Caveats for the 10% gate (WO-4)

- **Noise is larger than the gate.** The 64-bit runs spread from 4.2 s to 6.1 s (min to max about 45%), and the load
  average stayed near 3 throughout (other distributions share the WSL kernel; the exclusive timing lock serializes
  only timed runs that take it). A median of 5 on this machine cannot resolve a 10% difference reliably. WO-4 must
  therefore measure the old and new routes **interleaved** (A/B/A/B in one session, same server, same prefix), with
  more runs (at least 11 per route and architecture), and compare the medians, in a pinned QEMU/KVM guest (the rule
  above). The numbers above are a reference for orders of magnitude, not the gate's comparison partner.
- **This is today's direct-fork route in a plain prefix.** The gate compares the protected route (session 0's
  launcher, helper, admission) against the unprotected route **in session 0 on the same machine and build**; WO-4
  measures both. wexgpo3 has no session 0 set up.
- 32-bit is about 44% slower per call than 64-bit here (WoW64 start-up); the gate applies per architecture.
