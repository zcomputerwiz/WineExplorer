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

| X11 connection (`XOpenDisplay(NULL)`, per process and per thread) | client (winex11) | `dlls/winex11.drv/x11drv_main.c:653`, `:756` |
| Wayland connection (`wl_display_connect`, `$WAYLAND_DISPLAY`, default `wayland-0`) | client (winewayland) | `dlls/winewayland.drv/wayland.c:343`, `:355`, `:356` |
| PulseAudio/PipeWire (`pa_context_connect`) | client (winepulse) | `dlls/winepulse.drv/pulse.c:444`, `:843` |
| ALSA (`snd_pcm_open`, `snd_ctl_open`) | client (winealsa) | `dlls/winealsa.drv/alsa.c:240`, `:507`, `:591` |
| GPU: EGL display; VA-API opens `/dev/dri/card*` or `renderD*` | client (win32u, wined3d) | `dlls/win32u/opengl.c:1884`; `dlls/wined3d/va.c:158`, `:162` |
| Time zone (`/usr/share/zoneinfo`, `realpath("/etc/localtime")`, `stat`) | client | `ntdll/unix/system.c:326`, `:3111`, `:3151` |
| DNS (`getaddrinfo`, so libc's `/etc/resolv.conf`, `/etc/nsswitch.conf`, nss modules, a UDP socket made by libc) | **client** (ws2_32 and dnsapi Unix libraries) | `dlls/ws2_32/unixlib.c:753`; `dlls/dnsapi/libresolv.c:342` |
| Session bus (`dbus_bus_get_private(DBUS_BUS_SESSION)`) | client, only where `wexhost.dll` is loaded | WineExplorer `src/dlls/wexhost/unixlib.c:894`, `src/dlls/wexhost/tray.c:537`; callers `dlls/shell32/shlexec.c:484`, `dlls/windows.applicationmodel/appservice_link.c:197` |
| System bus (`DBUS_BUS_SYSTEM`) | `mountmgr.sys`, `winebth.sys` (services, not the confined process) | `dlls/mountmgr.sys/dbus.c:557`, `dlls/winebth.sys/dbus.c:1263` |
| Anonymous sections: `memfd_create`, else a `tmpmap-*` file in the **server** directory or the prefix | **server** | `server/mapping.c:403`, `:330`–`:341`, `:410`–`:424`; global sections `:373` |

`/dev/shm`: no `shm_open` and no `/dev/shm` path in `dlls/ntdll/unix` or `server` (grep for `shm_open|/dev/shm`
finds nothing), so Wine's own shared memory goes through server-made memfds or temp files that the client receives as
descriptors. Libraries can still use it (PulseAudio's client uses shared memory for audio; Mesa may) — not checked in
their source; the `strace` run in the "Uncertain" list decides. Whether Xlib tries the abstract `@/tmp/.X11-unix/X0`
before the pathname socket is libxtrans behaviour, not our code; both are closed by refusing `socket(AF_UNIX)`.
Shader caches (`~/.cache/mesa_shader_cache`) are written by Mesa, not by Wine: not line-checked.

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
  ([Landlock docs](https://docs.kernel.org/userspace-api/landlock.html)). `LANDLOCK_RESTRICT_SELF_TSYNC` (all
  threads at once) is **ABI 8 = Linux 7.0**; `LANDLOCK_ACCESS_FS_RESOLVE_UNIX` (connect to pathname Unix sockets)
  is ABI 9 = 7.1; UDP rights ABI 10 = 7.2; `LANDLOCK_RESTRICT_SELF_NO_NEW_PRIVS` ABI 11. ABI history:
  1 = 5.13 files, 2 = 5.19 `REFER`, 3 = 6.2 `TRUNCATE`, 4 = 6.7 TCP bind/connect, 5 = 6.10 `IOCTL_DEV`,
  6 = 6.12 signal and abstract-socket scopes, 7 = 6.15 audit logging flags. ABI meanings from the kernel docs'
  "Previous limitations" section; ABI-to-release mapping from the [rust-landlock `ABI` enum](https://docs.rs/landlock/latest/landlock/enum.ABI.html),
  which links each to its kernel commit. **Debian 13's 6.12 has ABI 6**: none of TSYNC, pathname sockets or UDP.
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
| IPC namespace | SysV IPC, POSIX message queues | `/dev/shm` files (a mount question) | small | Wine uses server-made memfds (`server/mapping.c:403`); harmless |
| Second uid via privileged helper | everything by Unix rights | — | helper at start | Needs root help; the server (unprivileged) could no longer `ptrace` or write `/proc/<pid>/mem` of the child; our `sysrun` group machinery would grow. Owner decision |
| AppArmor | paths, sockets, signals, by profile | per-process dynamic policy needs root to load | none | Only as a packaged, fixed profile; not the tool here |
| cgroups v2 | job limits: memory, CPU, pids, `cgroup.kill` (5.14) | UI limits | small | Via systemd's delegated user subtree; UI limits stay in win32u/server |
| `no_new_privs` | setuid gains | — | none | Required for unprivileged seccomp and Landlock |
| `PR_SET_DUMPABLE 0` | `ptrace` and `/proc/<pid>/{mem,fd,environ}` by same-uid processes (owned by root) | — | none | GATES finding: open `/proc/self/mem` first, then become non-dumpable |
| Yama `ptrace_scope` | ptrace of non-descendants | — | — | 0 on Debian; do not rely on it |

Note on Landlock and pathname sockets: `connect` to a pathname Unix socket is not a Landlock file right on 6.12
(`LANDLOCK_ACCESS_FS_RESOLVE_UNIX` arrives with ABI 9, Linux 7.1; from then on Landlock alone could close X11,
the bus and Pulse while still allowing a chosen socket, e.g. a filtered bus proxy). Therefore on 6.12
pathname sockets (X11's `/tmp/.X11-unix/X0`, the session bus, Pulse, Wayland) are closed in step 1 by **seccomp**:
`socket()` with family `AF_UNIX`, `AF_INET`, `AF_INET6`, `AF_NETLINK` is refused (the family is an integer argument,
which seccomp can see); `socketpair` stays allowed. Descriptors that exist before the confinement (the inherited
server socket) keep working, which is the point.

## 5. The holes beside files

| Hole | Today | Closed by | Note |
| --- | --- | --- | --- |
| X11 connection (screen read, `XSendEvent`, `XTest`) | open to every process | step 1: seccomp `socket(AF_UNIX)` refused, Landlock abstract scope for `@/tmp/.X11-unix` | A renderer needs no X11. A confined program *with* windows (Store app) cannot be protected on X11 at all: X has no per-client isolation (SECURITY extension is not used by toolkits). **Left on purpose on X11**; say so to the user |
| Wayland compositor | open | step 4: the compositor gives a confined client a socket created with `wp_security_context_v1` ([protocol](https://wayland.app/protocols/security-context-v1)), and refuses screen capture, virtual input and layer-shell for it | Needs the compositor to honour it (ours can); the client gets the descriptor before confinement |
| Session bus, `wexhost` | open (BAPPS-3) | step 1 for renderers (no `socket`); step 4 for Store apps: a filtering proxy (`xdg-dbus-proxy`, as Flatpak) or the starter reached through the wineserver | BAPPS-3's "another route" |
| Shell's pipes, named pipes | Windows objects in the server, token-checked | already server-side | The pipe's DACL must deny Low/AppContainer where Windows would; check on the shell's pipes (not done here) |
| wineserver protocol | a confined client can send any request | server-side token checks (exist for objects); step 2 adds files | The largest residual surface: a bug in any request handler is an escape. Equivalent to Windows' kernel attack surface, not worse in kind |
| New wineserver connection | open (master socket under `/tmp/.wine-<uid>`) | step 1: seccomp `socket`; Landlock denies the directory | Otherwise a confined process could start fresh with the user's full token |
| `ptrace`, signals, `/proc/<pid>/mem` of other user processes | open (Yama 0) | step 1: Landlock (scopes, ABI 1 ptrace rule, ABI 6 signals) | Measured in GATES. Outside processes can still ptrace the confined one; harmless (they are stronger) |
| `/proc/self/fd`, `/proc/<pid>` reading | readable | Landlock: allow `/proc/self` only via the read rule on `/proc`; other `/proc/<pid>` of outside domains are refused by the ptrace rule for `mem`, but `cmdline`, `status` stay readable | Information only; a PID namespace would hide it but breaks the pid protocol (part 4) |
| TCP/UDP to localhost and outside | open, sockets made by the server | step 2: server checks the token's capabilities in `sock.c` before `socket()` (`sock.c:1933`) and `connect` (`:2738`); seccomp blocks client-side sockets | Windows: AppContainer without `internetClient` gets no network; loopback blocked |
| Shared memory `/dev/shm`, memfd | open | Landlock: no write to `/dev/shm` | Wine's own sections are server-made memfds or `tmpmap-*` files in the server directory (`server/mapping.c:403`, `:410`–`:424`), received as descriptors, so denying the server directory to the client does not break them; libpulse/Mesa use of `/dev/shm` unverified |
| DNS in the client | open | step 1: refusing `socket(AF_INET*)` in the client also stops `getaddrinfo` (`ws2_32/unixlib.c:753`) | Right for renderers (Chromium resolves in its network service); a network-service profile (step 5) must allow it or resolve in the server |
| `/dev/dri` | open | Landlock: renderer gets no read/write; GPU process allowed, `IOCTL_DEV` (ABI 5) cannot be narrowed further | GPU drivers are a known escape surface; Chromium accepts it for the GPU process too |
| Clipboard, global atoms, hooks | server objects | job UI limits and UIPI in server/win32u (exist partly; not checked here) | On X11 the clipboard is also an X selection: same as the X11 row |

## 6. What others did

- **Chromium on Linux** ([design](https://chromium.googlesource.com/chromium/src/+/main/docs/linux/sandboxing.md)):
  layer 1 is a namespace sandbox (user, PID, network namespace, chroot to an empty directory) started from a
  *zygote* that is forked before any untrusted input; layer 2 is seccomp-bpf (allowlist per process type, in
  `sandbox/policy/linux/`). Files are reached through a **broker process** that checks a path allowlist and passes
  descriptors (`sandbox/linux/syscall_broker/`); seccomp traps `open` in the renderer into a `SIGSYS` handler that asks
  the broker. Learned: allowlists break with every glibc and driver update (a constant maintenance cost); the GPU
  process needs wide rights; the zygote exists because forking a warm, clean process is the only safe point to set
  per-process filters before threads appear.
- **Firefox** ([wiki](https://wiki.mozilla.org/Security/Sandbox)): content processes with seccomp (from 2015), a
  file broker in the parent (`security/sandbox/linux/broker/`), user/PID/network namespaces when available; levels
  raised step by step over years, each level breaking add-ons, fonts, printing, accessibility. Learned: ship
  levels, keep a pref to lower them (`security.sandbox.content.level`), raise them when telemetry is clean.
- **Flatpak / bubblewrap** ([bubblewrap](https://github.com/containers/bubblewrap)): user and mount namespaces,
  `--bind` only what the manifest asks, a seccomp denylist, `xdg-dbus-proxy` for the bus, portals for files the user
  picks. Learned: X11 access makes the sandbox leaky (Flatpak says so); the bus proxy and portals are the work, not the
  namespaces. A setuid bubblewrap was needed where user namespaces are off.
- **Steam pressure-vessel**: a bubblewrap container for runtime libraries, not for security; Proton (Wine) runs
  inside it unchanged. Shows Wine works under bubblewrap with the server directory and prefix bound in.
- **Wine / CrossOver**: I found no merged containment work in upstream Wine; WineHQ discussions treat Wine as
  "not a sandbox" ([WineHQ FAQ](https://gitlab.winehq.org/wine/wine/-/wikis/FAQ)). Chromium under Wine runs with
  `--no-sandbox` in many guides. CodeWeavers have not published a sandbox design that I could find. Not certain;
  a search of wine-devel for "landlock" and "seccomp" is the experiment.

## 7. The plan

Each step is useful alone. The probe program (`tests/sandbox_probe`, a Windows program built for i386 and
x86_64) starts children with each kind of token and lets each try a fixed list — read `C:\windows\system32\kernel32.dll`,
read and write `%USERPROFILE%\Documents\x`, write `LocalLow`, read `Z:\home\<user>\.ssh` via NT and via a raw
`openat` system call, connect to `/tmp/.X11-unix/X0`, to the session bus, a TCP connect to 127.0.0.1 and to an
outside address, `OpenProcess` of the parent, `kill` of a user process, `ptrace`, a fresh wineserver connection,
`int 0x80` — and prints yes/no per row. On Windows 10/11 the same binary gives the expected column; rows that
cannot exist there (raw Linux calls) are expected "no". Each step adds rows that must turn from yes to no; all other
rows must stay as they were, and the existing regression set (including a 32-bit program) must pass.

**Off switch, from step 1:** a registry value `HKLM\Software\Wine\Sandbox\Enable` (0 = off) and per-program
`HKCU\Software\Wine\AppDefaults\<exe>\Sandbox` (0 = off), read by the server; plus `WINE_NO_SANDBOX=1` for a
developer. Chromium's own `--no-sandbox` keeps working as on Windows (it then asks for no restricted token).

| Step | What it protects | May break | Files | Size |
| --- | --- | --- | --- | --- |
| **1. Kernel floor for locked-down children.** Server marks a new process "confined" when its primary token is NULL-restricted, Untrusted, or LPAC; the parent's ntdll after `fork` sets `no_new_privs`, a seccomp **denylist** (TSYNC not needed: one thread) and a Landlock domain: read+exec on `/usr`, `/lib*`, `/etc`, the Wine install, fonts and caches; read on the prefix's `windows\`; write nowhere except a private temp folder; scopes signal and abstract socket | Raw-syscall file access, X11, bus, Pulse, new server connection, ptrace/signals/`/proc/mem` of the user's processes, i386/x32 Linux calls | Renderers that open files by NT names still get them (step 2); a renderer that wants fontconfig's cache write; the client's own cache dir (`virtual.c:3390`) must point to the private folder | `server/process.c`, `server/token.c` (decide), `dlls/ntdll/unix/process.c:754` (apply), new `dlls/ntdll/unix/sandbox.c`, probe | ~300 lines, 5–7 days |
| **2. Server as file and socket broker for confined tokens.** In `create_file`: refuse Unix names outside the prefix and the Wine install (`openat2 RESOLVE_BENEATH`); `check_object_access` with the token against the made or stored descriptor; `mode_to_sd` adds `ALL APPLICATION PACKAGES` read/execute and the Low/Medium label for system folders; in `sock.c` refuse socket creation for tokens without network capability | NT file access by token, as on Windows; network for renderers and capability-less containers | Programs relying on the made descriptors; Low processes writing outside `LocalLow` (correct, but visible) | `server/file.c`, `server/fd.c`, `server/sock.c`, `server/token.c` | ~500 lines, 2–3 weeks |
| **3. Jobs as cgroups.** A job with limits gets a cgroup under the user's delegated systemd subtree; `cgroup.kill` for kill-on-close | Memory and process-count limits enforced by the kernel | Systems without delegation (fallback: server-side counting, as today) | `server/process.c` (job) | ~250 lines, 1 week |
| **4. Store applications in their container** (BXAML-96, after BAPPS-3's route). Landlock rules from the manifest (package folders write, capabilities to folders), Wayland `security-context-v1` socket, bus through a filtering proxy or the server | Store app's reach to user files, screen, bus | Store apps one by one; on X11 the screen stays open (say so) | `server/token.c`, the activation code, compositor, `wexhost` | ~600 lines, 3–4 weeks; **owner decision** on order and X11 |
| 5. GPU and network service processes | Their profiles (dri, DNS) | Drivers | as step 1 | ~150 lines each |

**Owner decisions:** step 1's list of what counts as "locked down" (I propose: NULL-restricted, Untrusted, LPAC; not
plain Low, which on Windows may still read everything); step 4's timing; a privileged helper (second uid): advise
**no**, because the unprivileged server would lose `ptrace` and `/proc/<pid>/mem` access to its own clients and the gain over
Landlock+seccomp is small.

**Do NOT:**
- an **allowlist** seccomp filter: Wine's, glibc's and Mesa's system calls change with every update (Chromium's cost);
  a denylist of dangerous calls plus Landlock gives most of the gain;
- a **PID namespace** before the server takes pids from `SO_PEERCRED`: it breaks process identity;
- confine **in the child after start** (in `server_init_process` or later): threads may already exist (Landlock is
  per thread on 6.12) and program code could race;
- trap `open` into a `SIGSYS` broker as Chromium does: we already have the server as broker; a second one doubles
  the surface;
- AppArmor profiles generated at run time: need root;
- claim containment for windowed programs on X11.

## 8. What stays impossible or not worth it

- **Windowed confined programs on X11** cannot be isolated from the screen and input of other clients. Only Wayland
  can.
- **The wineserver is a shared kernel**: a memory bug in any request handler is an escape to the user's full
  rights, as a Windows kernel bug is on Windows, but our server is far less hardened. Step 2 narrows what is
  reachable; it does not change this.
- **A lowered thread token** (`RevertToSelf` style lowering in a process not created confined, or impersonation)
  cannot be followed by the kernel; only server checks apply.
- **Exact LPAC semantics on files** depend on descriptors that Windows' setup writes to every system file; we make
  descriptors from Unix modes, so our answer will be close, not identical, row by row.
- **Per-handle rights** on descriptors already handed out: a Unix descriptor opened for read/write stays so; the
  server must open with no more access than granted (step 2), there is no later narrowing.

## Uncertain, and the experiment that decides

1. Settled: `LANDLOCK_RESTRICT_SELF_TSYNC` is ABI 8, Linux 7.0 (part 3). Does not change the 6.12 plan; on 7.0+
   it would allow confining a process that already has threads (e.g. after `LowerToken`), but the fork point stays
   simpler and needs no version check.
2. Whether another process can see Landlock membership on 6.12 (`/proc/<pid>/status`): one test in the GATES VM.
3. Wine's own opens are line-checked (part 2). Open: what the *libraries* do beneath them (Xlib/xtrans, libpulse
   shared memory, Mesa shader cache and `/dev/dri` choice, nss modules for DNS). Landlock's log mode is not on 6.12
   (audit is ABI 7, 6.15); instead run a renderer and a windowed program under
   `strace -f -e trace=%file,%network,memfd_create` once and list.
4. Whether Chromium's renderer under Wine starts at all with step 1 (fonts, shared memory): the first run of step 1.
5. Upstream Wine/CrossOver prior work: a mailing-list search.
