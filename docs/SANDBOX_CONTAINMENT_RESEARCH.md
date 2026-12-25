# Real containment for sandboxed Windows programs: research (2026-12-25)

Design study, no code. Branch `copilot/sandbox-research`, batch 1272. Source references are to our Wine fork at the
same state (`wine-read`, paths below relative to it). Kernel facts are for Debian 13, kernel 6.12 (Landlock ABI 6),
as measured in `PROTECTED_PROCESSES_GATES.md`. Rows `BAPPS-3` and `BXAML-96` in `KNOWN_BUGS.md`; the older sketch is
`TOKEN_SECURITY.md` section 8, which this document replaces as the plan.

## For the reader who does not know the kernel (one page)

**Today.** When a Windows program asks to be confined (a Chromium renderer, a Store application), our wineserver
gives it the token it asks for and checks that token for *Windows objects*: events, pipes, registry keys, other
processes. **Files and the network are not protected.** The confined program's Linux process runs with all the rights
of the user. Worse than a direct system call: when it asks Wine to open a file, the wineserver opens the Unix path that
the program's own ntdll names (`dlls/ntdll/unix/file.c:4293` sends the Unix name, `server/file.c:216` opens it) and
checks only the Unix mode bits, never the token. A renderer that Windows would allow to open nothing can read
`~/.ssh`, write the user's documents, open network sockets (the wineserver makes them for it, `server/sock.c:1933`),
connect to the X server and read the screen, use the session bus, or connect to the wineserver anew.

**The first step** (small, no new rights, only taking away): when a process is created with a token that Windows
would treat as locked down, the creating process, between `fork` and `exec` (where only one thread exists), switches
on two kernel features that cannot be switched off again and are inherited by everything the child starts:
a **seccomp filter** (a list of forbidden system calls: no new sockets, no 32-bit Linux system calls, no `ptrace`,
nothing exotic) and **Landlock** (no writing anywhere, reading only system and Wine files, no signals or abstract
sockets outside). That closes the X server, the session bus, PulseAudio, a fresh wineserver connection and direct
file access by system call. It does **not** yet close files that the program asks the *wineserver* to open: that is
the second step, where the wineserver checks the token against the file's security descriptor, as Windows does.

**Cost.** At start: well under a millisecond (a few system calls). Per system call: a short filter run, tens of
nanoseconds. Size: step 1 about 300 lines and a week including the test program; step 2 about 500 lines and two to
three weeks.

**What you have to decide.**
1. Whether a program that stops working under the confinement is a bug of ours (fix it) or of the program (turn the
   confinement off for it). An off switch exists from day one (part 7).
2. Whether Store applications get containment before the first release (BXAML-96 says yes; it needs the session-bus
   route of BAPPS-3 first).
3. Whether we ever want a privileged helper (a second Unix uid per sandbox). I advise against for now (part 7).
4. Which Windows machine gives the expected answers for the probe program: the XP VM has no AppContainer and no
   integrity levels, so the reference must be a Windows 10 or 11 machine.

## 1. What Windows promises

Sources: [Mandatory Integrity Control](https://learn.microsoft.com/en-us/windows/win32/secauthz/mandatory-integrity-control),
[Restricted tokens](https://learn.microsoft.com/en-us/windows/win32/secauthz/restricted-tokens),
[AppContainer isolation](https://learn.microsoft.com/en-us/windows/win32/secauthz/appcontainer-isolation),
[AppContainer for legacy apps](https://learn.microsoft.com/en-us/windows/win32/secauthz/appcontainer-for-legacy-applications-),
[`PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY` (LPAC)](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute),
[Job objects](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects),
[`JOBOBJECT_BASIC_UI_RESTRICTIONS`](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_basic_ui_restrictions),
[Chromium sandbox design](https://chromium.googlesource.com/chromium/src/+/main/docs/design/sandbox.md).

| Kind | Read files / registry | Write | Network | Other processes (open, memory, signal = terminate) | UI |
| --- | --- | --- | --- | --- | --- |
| Restricted token, restricting SID = NULL (Chromium "lockdown") | Two access checks, the second only with the restricting SIDs: almost nothing opens. Inherited or duplicated handles keep working | Nothing | No (opening the AFD device fails); Chromium renderers have none | None | Depends on desktop and job |
| Low integrity | Everything the user can read (the default label is `NO_WRITE_UP` only) | Only objects labelled Low (`LocalLow`, `Temp\Low`, Low registry keys) | Yes | Cannot open higher processes for write or read memory (processes carry `NO_READ_UP`/`NO_WRITE_UP`) | UIPI: no messages, hooks, `SendInput` to higher windows |
| Untrusted integrity | As Low, but many system objects deny; in practice little | Almost nothing | Yes unless also restricted | As Low | As Low |
| AppContainer | Only objects whose DACL names the package SID, `ALL APPLICATION PACKAGES` or a granted capability; system files and most of HKLM carry `ALL APPLICATION PACKAGES` | Its own package folders and keys | Only with capabilities (`internetClient`, `privateNetworkClientServer`); loopback blocked unless exempted | None outside its container; own named-object namespace | Low integrity UIPI |
| LPAC (AppContainer without `ALL APPLICATION PACKAGES`) | Only objects naming the package, a capability or `ALL RESTRICTED APPLICATION PACKAGES`; much of system32 and HKLM is closed | As AppContainer | As AppContainer | As AppContainer | As AppContainer |
| Job limits | — | — | — | Process count, memory, CPU, kill-on-close, no breakaway | UI limits: clipboard, global atoms, handles of outside windows, desktop switch, `SystemParametersInfo` |
| Alternate desktop | — | — | — | — | Own window station / desktop: no hooks or messages to the user's desktop |

Chromium combines them: renderers get the NULL-restricted token, Untrusted (or Low) integrity, a job with UI
limits, an alternate desktop, and on newer versions an LPAC. Its GPU and network processes get weaker sets.

## 2. What our process needs to live

### Who opens what (file and line)

| Resource | Opened by | Where |
| --- | --- | --- |
| Server socket directory `/tmp/.wine-<uid>/server-…` | client | `dlls/ntdll/unix/server.c:1341` |
| Prefix (config dir), `chdir`, `dosdevices/c:` | client | `server.c:1354`, `:1358`, `:1394` |
| Server lock file | client | `server.c:1411` |
| New connection to the master socket (`socket`, `connect`) | client, first process only | `server.c:1445`, `:1495`, `:1503` |
| Inherited server socket (`WINESERVERSOCKET`) | client, child processes | `server.c:1690`, `:1693`, `:1706` |
| Per-thread request/reply pipes (`pipe`, sent to the server) | client | `server.c:1599` |
| NT file opens (`NtCreateFile` → `open_unix_file` → request `create_file`) | **server**, Unix name chosen by the client | `ntdll/unix/file.c:4512`, `:4293`; `server/file.c:216`, `:327`; `server/fd.c:2119`, `:2005` |
| NT name → Unix name, case-insensitive lookup, `opendir` | client | `ntdll/unix/file.c:3516`, `:2369` |
| Descriptor of a handle handed to the client | server → client (`SCM_RIGHTS`) | `server/fd.c:3496`, `:3509`; `server/request.c:584` |
| Built-in `.so` DLLs | client, `open` + `dlopen` | `ntdll/unix/loader.c:932`, `:1067`, `:1099` |
| NLS tables (`locale.nls`, `l_intl.nls`, code pages) | client | `ntdll/unix/env.c:119`, `:133`, `:2396` |
| Fonts, fontconfig (`/etc/fonts`, caches) | client (win32u) | `dlls/win32u/freetype.c:905`, `:1263`, `:1613` |
| `/proc/self/pagemap` | client | `ntdll/unix/virtual.c:421`, `:6646` |
| A cache directory with lock and temp files (`O_CREAT`) | client | `ntdll/unix/virtual.c:2941`, `:3365`–`:3426` |
| `/dev/urandom`, `/var/lib/dbus/machine-id`, `/sys/class/power_supply` | client | `ntdll/unix/system.c:1726`, `:2263`, `:4468` |
| Windows sockets (`socket`, `connect`, `bind`) | **server** | `server/sock.c:1933`, `:2738`, `:3119` |
| Child process start (`fork`, `fork`, `execv`) | client of the parent | `ntdll/unix/process.c:754`–`:785` |

Not line-checked here (named from general knowledge of Wine, to be confirmed by the probe of part 7): the X11
connection (winex11, Xlib, pathname `/tmp/.X11-unix/X0` or abstract `@/tmp/.X11-unix/X0`), the Wayland socket
(`$XDG_RUNTIME_DIR/wayland-0`), PulseAudio/PipeWire (`$XDG_RUNTIME_DIR/pulse/native`), ALSA (`/dev/snd`), GPU
(`/dev/dri/renderD*` by Mesa, shader cache under `~/.cache`), the session bus and `wexhost` (pathname socket under
`$XDG_RUNTIME_DIR/bus`), time zone (`/etc/localtime`, `/usr/share/zoneinfo` by libc), DNS (`getaddrinfo` in the
client's ws2_32 Unix library, `/etc/resolv.conf`, nss modules, possibly systemd-resolved's socket).

### What each kind needs

| | Renderer (no windows) | GPU process | Network service | Store application |
| --- | --- | --- | --- | --- |
| Inherited server socket and pipes | yes | yes | yes | yes |
| Read: Wine install, `/usr`, `/lib*`, NLS, fonts | yes | yes | yes | yes |
| Read: prefix `windows\`, `system32` | yes (via server) | yes | yes | yes |
| Write anywhere | no | shader cache (redirect to a private folder) | its cache folder (via server) | its package folders |
| New Unix sockets | no | no (X11 only if it presents itself) | DNS (client) — sockets themselves are made by the server | Wayland or X11, D-Bus via a filter |
| `/dev/dri` | no | yes (rw + ioctl) | no | yes if it draws with the GPU |
| Audio | no | no | no | yes (Pulse socket) if declared |

### Could the server be the broker?

Mostly it already is. Every NT file open goes to the server, which opens the file and later hands the descriptor
over (`fd.c:3496` → `request.c:584`); sections, sockets and pipes are made there too. What is missing:

1. **It does not check the token for files.** `create_file` (`server/file.c:216`) computes a Unix mode from a
   supplied descriptor (`sd_to_mode`, `file.c:520`) and calls `open_fd`; the open succeeds or fails by the Unix mode
   of the server's uid. The security descriptor of an existing file is *made from the mode* (`mode_to_sd`,
   `file.c:391`, used by `file_get_sd`, `file.c:469`) or read from the stored descriptor (session 0 only). The only
   place where a token is checked against a file's descriptor is `file_owner_rights` (`file.c:907`–`:925`), and
   only for `READ_CONTROL`/`WRITE_DAC`.
2. **It trusts the client's Unix name.** The client resolves NT to Unix (`ntdll/unix/file.c:3516`) and sends the
   Unix path (`file.c:4293`). A confined client can name `/home/user/.ssh/id_rsa` directly.
3. **Made descriptors carry no label.** `mode_to_sd` makes no integrity label and no ACE for `ALL APPLICATION
   PACKAGES`, so a correct check would let Low read everything and write nothing (right, as on Windows) and let an
   AppContainer open nothing, not even system32 (wrong): the made descriptor of the Wine install and of
   `windows\system32` must add `ALL APPLICATION PACKAGES` read/execute, as Windows' setup does.

For a confined token the server would have to: (a) refuse client Unix names outside a set of root directories
(`openat2` with `RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS`, Linux 5.6+, [openat2(2)](https://man7.org/linux/man-pages/man2/openat2.2.html));
(b) run `check_object_access` against the file's (made or stored) descriptor with the thread's token, including
the restricting-SID pass and the label, before `open_fd`; (c) open with no more Unix access than granted. Direct
client opens (DLL `.so`, NLS, fonts) stay in the client and are read-only system files: Landlock allows them.

## 3. When to confine

Chromium on Windows creates the target suspended with the *lockdown* token as primary and an *initial* token as
the main thread's impersonation token; `LowerToken()` (a `RevertToSelf`) drops it after warm-up
([sandbox design](https://chromium.googlesource.com/chromium/src/+/main/docs/design/sandbox.md)). So the final
token **is known at `CreateProcess`**: the primary token. Integrity level and AppContainer too.

Kernel facts:

- seccomp: `SECCOMP_FILTER_FLAG_TSYNC` applies a filter to all threads of the process, since **Linux 3.17**
  ([seccomp(2)](https://man7.org/linux/man-pages/man2/seccomp.2.html)); available on 6.12. Needs `no_new_privs` or
  `CAP_SYS_ADMIN`. Survives `execve`, inherited by children.
- Landlock: `landlock_restrict_self` restricts **only the calling thread**; threads created later inherit it
  ([Landlock docs](https://docs.kernel.org/userspace-api/landlock.html)). A flag to restrict all threads at once
  (`LANDLOCK_RESTRICT_SELF_TSYNC`) was proposed after 6.12; I could not confirm in which release it landed — **not
  on 6.12** in any case. ABI history: 1 = 5.13 files, 2 = 5.19 `REFER`, 3 = 6.2 `TRUNCATE`, 4 = 6.7 TCP bind/connect,
  5 = 6.10 `IOCTL_DEV`, 6 = 6.12 signal and abstract-socket scopes, 7 = 6.15 audit logging flags.
- **The answer for 6.12:** confine in the creating process **after `fork`, before `execv`** (`process.c:754`–`:785`):
  after `fork` only one thread exists, so no thread is missed, and both filters survive `execv`. No program code of
  the child has run yet, so the child cannot skip it.

Who decides: the **server** knows the new process's token (`token.c:152` integrity, `:155` AppContainer, restricting
SIDs). It should return a "confinement level" in the reply to the creation request, and the parent's ntdll applies
it. A malicious *parent* could skip it, but a parent can already do anything the child could. To catch a buggy or
foreign parent, the server can verify at the child's `init_process_done`: `/proc/<pid>/status` shows `NoNewPrivs: 1`
and `Seccomp: 2` (filter mode); if not, refuse the process. Landlock membership of another process is not visible
on 6.12 as far as I know (experiment: restrict a child, read its `/proc/<pid>/status` and `fdinfo`; if nothing shows,
the server relies on seccomp's visibility plus a filter that is only installed together with Landlock).

A thread token lowered later (`RevertToSelf` in a process that was not created confined) cannot be followed by the
kernel: such a process gets only the server-side checks of step 2. That matches Chromium, which always creates
renderers with the lockdown primary token.

## 4. The mechanisms

| Mechanism | Covers | Does not cover | Cost | With Wine |
| --- | --- | --- | --- | --- |
| Landlock fs (ABI 1–3, 5) | open for read/write/exec, readdir, create/remove/rename/link, truncate, device ioctl | `stat`, `chmod`, `chown`, xattrs, `utimes`; connect to **pathname** Unix sockets; descriptors already open or received | µs per rule at start; small per path walk | Fits: received descriptors from the server keep working; DLLs and NLS are read-only reads |
| Landlock TCP (ABI 4) | TCP `bind`/`connect` by port | UDP, other families; sockets made by the server | small | Little use: Winsock sockets are the server's (`sock.c:1933`) |
| Landlock scopes (ABI 6) | signals to and abstract Unix sockets outside the domain; also `ptrace`/`/proc/<pid>/mem` of outside processes (since ABI 1) | pathname sockets | none | Measured in GATES (signals, `ptrace`, `process_vm_readv`, `/proc/<pid>/mem` refused) |
| seccomp-bpf | any system call by number and integer arguments, per architecture: also Windows code doing `syscall` or `int 0x80` itself | pointer arguments (paths, socket addresses) | tens of ns per call | Our WoW64 has no 32-bit Unix code: **every i386 and x32 system call can be refused** (GATES measured the entry). Wine uses `socketpair`, `pipe`, `sendmsg`, `recvmsg`, `futex`, `mmap`; must stay allowed. A denylist is robust against new glibc; an allowlist hurts (Chromium's experience, part 6) |
| Syscall user dispatch ([docs](https://docs.kernel.org/admin-guide/syscall-user-dispatch.html), 5.11) | sends system calls from outside a code range to a signal handler | not a security boundary: the process can turn it off | per trapped call: a signal | For emulation, not containment |
| User + mount namespaces | hide paths, including pathname sockets (X11, bus, server directory) | nothing by itself | ~ms at start | Our server directory and the prefix must be bound in; unprivileged user namespaces are allowed on Debian 13 (not on Ubuntu 24.04 without an AppArmor profile) |
| PID namespace | hides other processes in `/proc` | — | small | **Breaks** today: the client tells the server its own `getpid()`; inside a PID namespace that number is wrong. The server would have to take the pid from `SO_PEERCRED` (translated by the kernel) |
| Network namespace | client-made sockets | server-made sockets (all Winsock) | ~ms | Little use, see Landlock TCP |
| IPC namespace | SysV IPC, POSIX message queues | `/dev/shm` files (a mount question) | small | Wine uses memfd and server sections (not line-checked); harmless |
| Second uid via privileged helper | everything by Unix rights | — | helper at start | Needs root help; the server (unprivileged) could no longer `ptrace` or write `/proc/<pid>/mem` of the child; our `sysrun` group machinery would grow. Owner decision |
| AppArmor | paths, sockets, signals, by profile | per-process dynamic policy needs root to load | none | Only as a packaged, fixed profile; not the tool here |
| cgroups v2 | job limits: memory, CPU, pids, `cgroup.kill` (5.14) | UI limits | small | Via systemd's delegated user subtree; UI limits stay in win32u/server |
| `no_new_privs` | setuid gains | — | none | Required for unprivileged seccomp and Landlock |
| `PR_SET_DUMPABLE 0` | `ptrace` and `/proc/<pid>/{mem,fd,environ}` by same-uid processes (owned by root) | — | none | GATES finding: open `/proc/self/mem` first, then become non-dumpable |
| Yama `ptrace_scope` | ptrace of non-descendants | — | — | 0 on Debian; do not rely on it |
