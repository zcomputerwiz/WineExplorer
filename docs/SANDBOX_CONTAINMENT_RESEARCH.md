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
[Launch an AppContainer or LPAC (including the package-policy attribute)](https://learn.microsoft.com/en-us/windows/win32/secauthz/implementing-an-appcontainer),
[Job objects](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects),
[`JOBOBJECT_BASIC_UI_RESTRICTIONS`](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_basic_ui_restrictions),
[Chromium sandbox design](https://github.com/chromium/chromium/blob/main/docs/design/sandbox.md).

| Kind | Read files / registry | Write | Network | Other processes (open, memory, signal = terminate) | UI |
| --- | --- | --- | --- | --- | --- |
| Restricted token, restricting SID = NULL (Chromium "lockdown") | Both the ordinary SID check and the restricting SID check must grant access; nearly all ordinary protected objects fail | Same two checks | Chromium's locked-down renderer does not get direct networking; exact socket result to measure | Opening a new process handle follows its access list; query, memory access and termination are separate rights | Depends on integrity, desktop and job |
| Low integrity | The ordinary access list still applies. Default `NO_WRITE_UP` does not deny reads; an explicit `NO_READ_UP` label can | Unlabeled objects count as Medium on Windows; writes to higher objects are denied by default | Not a general network restriction | Higher targets with `NO_WRITE_UP` deny write-like rights; read and query depend on object policy and requested rights | [UIPI](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendinput) restricts interaction with higher windows |
| Untrusted integrity | Same rules as Low, with a lower threshold for explicit `NO_READ_UP` | A Low label is now higher too | Not a general network restriction | Same rule, lower integrity | Same rule, lower integrity |
| AppContainer | Both the user/group and the container side must grant access: package SID, capability, or `ALL APPLICATION PACKAGES` on the container side | Only where both sides and integrity allow; package data/registry virtualization | Capability-specific (e.g. `internetClient`, `privateNetworkClientServer`); see [loopback rules](https://learn.microsoft.com/en-us/windows/uwp/communication/interprocess-communication) | Container isolation; test individual process and named-object rights rather than assuming nothing is visible | Window isolation in addition to Low integrity |
| LPAC (AppContainer without `ALL APPLICATION PACKAGES` grants) | Ordinary package-wide grants no longer suffice; rights need a package, capability or applicable restricted-package grant | Same dual test, with narrower grants | Capability-specific | As AppContainer, with narrower grants | As AppContainer |
| Job limits | — | — | — | Process count, memory, CPU, kill-on-close, no breakaway | UI limits: clipboard, global atoms, handles of outside windows, desktop switch, `SystemParametersInfo` |
| Alternate desktop | — | — | — | — | Own window station / desktop: no hooks or messages to the user's desktop |

Chromium combines these controls; renderer, GPU and network policy are not interchangeable (source in §3).
This table describes documented rules, not an inventory of actual file ACLs or a prediction of every error code.
The Windows probe in step a supplies those answers.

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
| NT file opens (`NtCreateFile` → `open_unix_file` → request `create_file`) | **server**, Unix name chosen by the client | `dlls/ntdll/unix/file.c:4512`, `:4293`; `server/file.c:1025`, `:216`, `:327`; `server/fd.c:2119`, `:2005` |
| NT name → Unix name, case-insensitive lookup, `opendir` | client | `dlls/ntdll/unix/file.c:3516`, `:2369` |
| Rename/hard link (`FileRenameInformation[Ex]`, `FileLinkInformation[Ex]`) | client resolves destination, **server** mutates it | `dlls/ntdll/unix/file.c:5250–5330`; `server/fd.c:3647` (`set_fd_name_info`), `:3185–3306` (`set_fd_name`) |
| Delete and delete-on-close | **server** queues disposition or unlinks on close | `dlls/ntdll/unix/file.c:5220`, `:5239`; `server/fd.c:3636` (`set_fd_disp_info`), `:3112–3183`, `:1058–1071`; open-time flag at `:2130`, `:2330` |
| Descriptor of a handle handed to the client | server → client (`SCM_RIGHTS`) | `server/fd.c:3496`, `:3509`; `server/request.c:584` |
| Built-in `.so` DLLs | client, `open` + `dlopen` | `ntdll/unix/loader.c:932`, `:1067`, `:1099` |
| NLS tables (`locale.nls`, `l_intl.nls`, code pages) | client | `ntdll/unix/env.c:119`, `:133`, `:2396` |
| Fonts, fontconfig (`/etc/fonts`, caches) | client (win32u) | `dlls/win32u/freetype.c:905`, `:1263`, `:1613` |
| `/proc/self/pagemap` | client | `ntdll/unix/virtual.c:421`, `:6646` |
| Prefix-wide PE image cache: lookup, lock, temporary write, publication and pruning | client | `dlls/ntdll/unix/virtual.c:3344`, `:3365–3426`, `:3502–3507`, `:2941` |
| `/dev/urandom`, `/var/lib/dbus/machine-id`, `/sys/class/power_supply` | client | `ntdll/unix/system.c:1726`, `:2263`, `:4468` |
| Windows sockets (`socket`, `connect`, `bind`) | **server** | `server/sock.c:1933`, `:2738`, `:3119` |
| Windows child process start (double `fork`, loader exec) | actual spawning client | `dlls/ntdll/unix/process.c:467–524`, `:1150`; `:726–785` is the separate Unix-program path |
| X11 connection (`XOpenDisplay(NULL)`, per process and per thread) | client (winex11) | `dlls/winex11.drv/x11drv_main.c:653`, `:756` |
| Wayland connection (`wl_display_connect`, `$WAYLAND_DISPLAY`, default `wayland-0`) | client (winewayland) | `dlls/winewayland.drv/wayland.c:343`, `:355`, `:356` |
| PulseAudio/PipeWire (`pa_context_connect`) | client (winepulse) | `dlls/winepulse.drv/pulse.c:444`, `:843` |
| ALSA (`snd_pcm_open`, `snd_ctl_open`) | client (winealsa) | `dlls/winealsa.drv/alsa.c:240`, `:507`, `:591` |
| GPU: EGL display; VA-API opens `/dev/dri/card*` or `renderD*` | client (win32u, wined3d) | `dlls/win32u/opengl.c:1884`; `dlls/wined3d/va.c:158`, `:162` |
| Time zone (`/usr/share/zoneinfo`, `realpath("/etc/localtime")`, `stat`) | client | `ntdll/unix/system.c:326`, `:3111`, `:3151` |
| DNS (`getaddrinfo`; resolver files, modules and sockets depend on host NSS configuration) | **client** (ws2_32 and dnsapi Unix libraries) | `dlls/ws2_32/unixlib.c:753`; `dlls/dnsapi/libresolv.c:342` |
| Session bus (`dbus_bus_get_private(DBUS_BUS_SESSION)`) | client, only where `wexhost.dll` is loaded | WineExplorer `src/dlls/wexhost/unixlib.c:894`, `src/dlls/wexhost/tray.c:537`; callers `dlls/shell32/shlexec.c:484`, `dlls/windows.applicationmodel/appservice_link.c:197` |
| System bus (`DBUS_BUS_SYSTEM`) | `mountmgr.sys`, `winebth.sys` (services, not the confined process) | `dlls/mountmgr.sys/dbus.c:557`, `dlls/winebth.sys/dbus.c:1263` |
| Anonymous sections: `memfd_create`, else a `tmpmap-*` file in the **server** directory or the prefix | **server** | `server/mapping.c:403`, `:330`–`:341`, `:410`–`:424`; global sections `:373` |

`/dev/shm`: no `shm_open` and no `/dev/shm` path in `dlls/ntdll/unix` or `server` (grep for `shm_open|/dev/shm`
finds nothing), so Wine's own shared memory goes through server-made memfds or temp files that the client receives as
descriptors. **Unverified library details:** libpulse or Mesa use of `/dev/shm`, Xlib's choice of pathname versus
abstract socket, Mesa shader-cache paths and the host resolver's exact I/O. Trace them on the installed system (§8).

### What each kind needs

| | Renderer (no windows) | GPU process | Network service | Store application |
| --- | --- | --- | --- | --- |
| Inherited server socket and pipes | yes | yes | yes | yes |
| Read: Wine install, `/usr`, `/lib*`, NLS, fonts | yes | yes | yes | yes |
| PE file contents in prefix / machine root | via server or already-granted handles | via server | via server | via server |
| Directory listing for case folding | system dirs and its own install directory as needed | own install directory | own install directory | package/system dirs |
| Write anywhere | no | shader cache (redirect to a private folder) | its cache folder (via server) | its package folders |
| New Unix sockets | no | no (X11 only if it presents itself) | DNS (client) — sockets themselves are made by the server | Wayland or X11, D-Bus via a filter |
| `/dev/dri` | no | yes (rw + ioctl) | no | yes if it draws with the GPU |
| Audio | no | no | no | yes (Pulse socket) if declared |

### Could the server be the broker?

Mostly. `create_file` turns a supplied descriptor into a Unix mode (`server/file.c:216`, `:520`), and `open_fd`
does the Unix open before `alloc_handle` (`file.c:1055–1060`). File descriptors are passed to clients
(`server/fd.c:3496–3509`, `server/request.c:584`). **There are existing exceptions to "only Unix mode bits":**
the managed profile path checks parent and inode (`fd.c:2163`, `:2259`), sysrun has its own machine-root rules,
and `file_owner_rights` is a narrow owner-rights path (`file.c:907–925`). `file_get_sd` distinguishes registered
profile descriptors, stored descriptors returned for queries, and the mode-derived descriptor used for ordinary
checks (`file.c:469–506`). None is a general pre-operation check for the requesting restricted file token.

- **Labels (C1):** `mode_to_sd` sets `sacl_len = 0` (`file.c:391–414`); `token_access_check` looks for an
  applicable label in the SACL (`server/token.c:2003–2043`). Simply invoking it would not stop a Low token from
  writing an unlabeled file that its discretionary rights let it write. In step d, explicitly treat a missing
  effective file label as Medium with `NO_WRITE_UP`, including directory changes and delete rights.
- **AppContainer (C2):** `token_sid_present` still matches the user and enabled groups and additionally matches
  the package SID, `ALL APPLICATION PACKAGES` and capabilities (`token.c:1929–1962`). The second DACL pass is for
  restricting SIDs, not container membership (`:2117`, `:2174–2239`). User-only grants can therefore still grant
  access. First implement the container-side access check across **all** affected object classes; intersect its
  grants with the user/group result and honor LPAC's opt-out. Only then add narrowly scoped package read/execute
  entries to appropriate system descriptors. That is separate work, not a file ACL tweak.
- **Names are not authority (C3, C6):** use the descriptor of the actual object (and pinned parent directories
  for namespace changes), not the spelling sent by the client. The installed split prefix links out to the
  machine tree (WineExplorer `scripts/migrate-prefix-split.sh:96`) and shipped fonts can be links out of that tree
  (`scripts/setup-machine-root.sh:482`). A prefix-wide [`RESOLVE_BENEATH`](https://man7.org/linux/man-pages/man2/openat2.2.html)
  gate breaks legitimate lookup. A NULL-restricted token already fails the second ACL check on ordinary made
  descriptors; no folder list is needed for that decision. Check all mutation paths in step b, not just open.

## 3. When to confine

**Chromium on Windows (C8/C9).** In [`sandbox/policy/win/sandbox_win.cc`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/policy/win/sandbox_win.cc),
`AddDefaultConfigForSandboxedProcess` sets Low at creation, delayed Untrusted, and `USER_RESTRICTED_SAME_ACCESS`
then `USER_LOCKDOWN`. [`PolicyBase::MakeTokens`](https://github.com/chromium/chromium/blob/main/sandbox/win/src/sandbox_policy_base.cc)
makes the lockdown primary; [`CreateRestrictedToken`](https://github.com/chromium/chromium/blob/main/sandbox/win/src/restricted_token_utils.cc)
puts the NULL SID in its restricting list. [`CreateSandboxProcess`](https://github.com/chromium/chromium/blob/main/sandbox/win/src/broker_services.cc)
starts suspended with that primary and sets the stronger initial thread token.
[`TargetServicesBase::LowerToken`](https://github.com/chromium/chromium/blob/main/sandbox/win/src/target_services.cc)
lowers process integrity **then** calls `RevertToSelf`. The primary's restricting SID is known at creation; the
final integrity is not. Rights already granted to handles opened with the stronger thread token survive lowering
unless the program closes them, as on Windows. The file check must use the effective token at the time of access.

The checked upstream revision does **not** show both GPU and network running as LPACs:

- [`NetworkInitializeConfig`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/content/browser/service_host/utility_sandbox_delegate_win.cc)
  calls its policy LPAC in a comment and selects unrestricted token levels. But `SetupAppContainerProfile`'s
  `kNetwork` branch grants Internet/private-network capabilities and does not enable LPAC; the
  [`AppContainerBase` constructor](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/app_container_base.cc)
  starts the opt-out flag at false. That path is AppContainer, not proven LPAC by the comment.
- The GPU delegate's [`InitializeConfig`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/content/browser/gpu/gpu_process_host.cc)
  selects `USER_LIMITED`; `IsAppContainerEnabledForSandbox` does not select `kGpu`. The renderer's
  `AddAppContainerPolicy` is a separate feature-gated lowbox path, not evidence that all renderers are LPAC.

Those are upstream source facts, not measured Edge/WebView2/Electron policies. Inspect the actual product tokens
on Windows for those. Step c is **NULL-restricted primary only**, not all Low/Untrusted or all AppContainer/LPAC:
an AppContainer profile can legitimately need DNS or graphics device access.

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
