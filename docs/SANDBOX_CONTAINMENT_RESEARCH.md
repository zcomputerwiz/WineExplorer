# Real containment for sandboxed Windows programs: research (2026-12-25)

Design study, no code. Branch `copilot/sandbox-research`, batch 1272. Source references are to our Wine fork at the
same state (`wine-read`, paths below relative to it). Kernel facts are for Debian 13, kernel 6.12 (Landlock ABI 6),
as measured in `PROTECTED_PROCESSES_GATES.md`. Rows `BAPPS-3` and `BXAML-96` in `KNOWN_BUGS.md`; the older sketch is
`TOKEN_SECURITY.md` section 8, which this document replaces as the plan.

## For the reader who does not know the kernel (one page)

**Today.** A browser renderer can ask Wine to take away its Windows permissions. Wine checks those permissions
on some things it manages, such as pipes and registry keys, but not generally on ordinary file opens or new
network connections (§2). An ordinary Windows file call still lets the Wine server write on the renderer's
behalf; the renderer can also ask Linux directly. Starting successfully is not the same as being contained.

**What to do first.** Measure what Windows actually allows. Then make the Wine server check the restricted
program's permissions before opening, creating, changing or deleting files for it, and refuse new network
connections for the most restricted programs. This addresses ordinary Windows calls first, without changing
how ordinary programs open files. Next, for that narrow group, ask Linux itself to limit which files the
program can reach and which operating-system requests it can make. **Do not call it contained until both are
in place and verified.** The shared Wine server and explicitly handed-in handles remain trusted.

**Cost.** These are planning estimates, not measurements. The first checks apply only to restricted callers;
the Linux restrictions add work at launch and on requests made directly to Linux. Expect compatibility work
around startup, fonts and caches. Store apps also need their own permission rules and safer desktop access.
If Linux lacks a needed feature, Wine starts the program with the protections it can apply and logs the gap.
An administrator can require all protections or opt out explicitly.

**Three decisions**
1. Is real containment wanted now, alongside Store applications, or after the feature-complete milestone?
   Advice: start the Windows comparison and Wine-server checks (a and b) now, follow with Linux enforcement
   (c), and do the broader permissions and desktop work (d) with Store applications.
2. For the shared X11 display, may we say plainly that a program with windows cannot be shut in there?
3. Should each sandbox run as a second Unix user? Advice: no; it adds a privileged helper and complicates
   ordinary Wine process management.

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
| AppContainer | Both the user/group and the container side must grant access: package SID, capability, or `ALL APPLICATION PACKAGES` on the container side | Only where both sides and integrity allow; package data/registry virtualization | [Capability-specific](https://learn.microsoft.com/en-us/windows/apps/develop/networking/networking-basics); test loopback separately from Internet/LAN | Container isolation; test individual process and named-object rights rather than assuming nothing is visible | Window isolation in addition to Low integrity |
| LPAC (AppContainer without `ALL APPLICATION PACKAGES` grants) | Ordinary package-wide grants no longer suffice; rights need a package, capability or applicable restricted-package grant | Same dual test, with narrower grants | Capability-specific | As AppContainer, with narrower grants | As AppContainer |
| Job limits | — | — | — | Process count, memory, CPU, kill-on-close, no breakaway | UI limits: clipboard, global atoms, handles of outside windows, desktop switch, `SystemParametersInfo` |
| Alternate desktop | — | — | — | — | Own window station / desktop: no hooks or messages to the user's desktop |

Chromium combines these controls; renderer, GPU and network policy are not interchangeable (source in §3).
This table describes documented rules, not an inventory of actual file ACLs or a prediction of every error code.
The Windows probe in step a supplies those answers. With [`WRITE_RESTRICTED`](https://learn.microsoft.com/en-us/windows/win32/api/securitybaseapi/nf-securitybaseapi-createrestrictedtoken),
only write rights require the restricting-SID check. The ordinary SID check, including deny-only handling,
still applies to every right.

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
| NT name → Unix name, case-insensitive lookup, `opendir`; query attributes by name | client (`NtQueryFullAttributesFile` uses `get_file_info`) | `dlls/ntdll/unix/file.c:3516`, `:2369`, `:4755–4790` |
| Rename/hard link (`FileRenameInformation[Ex]`, `FileLinkInformation[Ex]`) | client resolves destination, **server** mutates it | `dlls/ntdll/unix/file.c:5250–5330`; `server/fd.c:3647` (`set_fd_name_info`), `:3189–3306` (`set_fd_name`) |
| Delete and delete-on-close | **server** queues disposition or unlinks on close; `NtDeleteFile` opens with `DELETE` and delete-on-close | `dlls/ntdll/unix/file.c:4731–4748`, `:5220`, `:5239`; `server/fd.c:3636` (`set_fd_disp_info`), `:3112–3183`, `:1058–1071`; open-time flag at `:2130`, `:2330` |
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
- **Write-restricted tokens:** `include/winnt.h:4592` defines `WRITE_RESTRICTED`, but `server/token.c:2891–2927`
  ignores it, `filter_token` records only the restriction state/list (`:3004–3085`), and the second DACL pass
  currently applies to all requested rights (`:2174–2239`). Fix the common evaluator before adding file checks:
  otherwise callers that should keep ordinary read access can lose it on files as they already can on objects.
- **Names are not authority (C3, C6):** use the descriptor of the actual object (and pinned parent directories
  for namespace changes), not the spelling sent by the client. The installed split prefix links out to the
  machine tree (WineExplorer `scripts/migrate-prefix-split.sh:96`) and shipped fonts can be links out of that tree
  (`scripts/setup-machine-root.sh:482`). A prefix-wide [`RESOLVE_BENEATH`](https://man7.org/linux/man-pages/man2/openat2.2.html)
  gate breaks legitimate lookup. A fully NULL-restricted token fails the second ACL check on ordinary made
  descriptors; no folder list is needed for that decision. Check all mutation paths in step b, not just open.

## 3. When to confine

**Chromium on Windows (C8/C9).** In [`sandbox/policy/win/sandbox_win.cc:218`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/policy/win/sandbox_win.cc#L218),
`AddDefaultConfigForSandboxedProcess` sets Low at creation, delayed Untrusted, and `USER_RESTRICTED_SAME_ACCESS`
then `USER_LOCKDOWN`. [`PolicyBase::MakeTokens`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/sandbox_policy_base.cc#L561)
makes the lockdown primary; [`CreateRestrictedToken`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/restricted_token_utils.cc#L126)
puts the NULL SID in its restricting list. [`CreateSandboxProcess`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/broker_services.cc#L264)
starts suspended with that primary and sets the stronger initial thread token.
[`TargetServicesBase::LowerToken`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/target_services.cc#L127)
lowers process integrity **then** calls `RevertToSelf`. The primary's restricting SID is known at creation; the
final integrity is not. Rights already granted to handles opened with the stronger thread token survive lowering
unless the program closes them, as on Windows. The file check must use the effective token at the time of access.

The checked upstream revision does **not** show both GPU and network running as LPACs:

- [`NetworkInitializeConfig`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/content/browser/service_host/utility_sandbox_delegate_win.cc#L78)
  calls its policy LPAC in a comment and selects unrestricted token levels. But the
  [`kNetwork` branch of `SetupAppContainerProfile`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/policy/win/sandbox_win.cc#L426)
  grants Internet/private-network capabilities and does not enable LPAC; the
  [`AppContainerBase` constructor](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/app_container_base.cc#L256)
  defaults to regular AppContainer. [`StartupInformationHelper`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/sandbox/win/src/startup_information_helper.cc#L188)
  uses that flag for the package opt-out.
- The GPU delegate's [`InitializeConfig`](https://github.com/chromium/chromium/blob/6766db36552b83a374f19a9cf57c6ff7db0399c3/content/browser/gpu/gpu_process_host.cc#L414)
  selects `USER_LIMITED`; `IsAppContainerEnabledForSandbox` (`sandbox_win.cc:808`) does not select `kGpu`. The renderer's
  `AddAppContainerPolicy` is a separate feature-gated lowbox path, not evidence that all renderers are LPAC.

### Measured WebView2 159 child tokens

Source: `sandbox-measured-tokens.md`, Office session, **2026-12-25 12:43**. Running **in our Wine**, sandbox on,
plain prefix; this is not the Windows comparison in step a.

| Child | Restricting SIDs | User | Integrity while running |
| --- | --- | --- | --- |
| Renderer | NULL SID only | deny-only | Untrusted (S-1-16-0) |
| Storage service | NULL SID only | deny-only | Untrusted |
| GPU process | Users, Everyone, RESTRICTED, the logon session, one random SID (S-1-0-a-b-c-d) | enabled | Low (S-1-16-4096) |
| Network service | none (the browser's full token) | enabled | as the browser |

Restricting SIDs and the deny-only user are set when the token is made (`server/token.c:882`, `:3032–3085`).
The running measurement does not show initial integrity, who lowers it, `WRITE_RESTRICTED` or AppContainer/LPAC.
Edge and Electron may differ. Step b covers the GPU, renderer and storage service, not the network token. For the GPU,
`mode_to_sd` grants Everyone `FILE_GENERIC_READ | FILE_GENERIC_EXECUTE` when `S_IROTH` is set (`server/file.c:459–463`):
the restricting side can read installation/system files with that grant, but not files made readable only to
the user. As on Windows, a user-only grant does not pass a full second check; do not assume the same ACLs.
Step c selects headless children with **full NULL restriction on the primary** that b covers: the renderer
and storage service are candidates, not the GPU or network service. The storage service must receive authorized
file handles from the browser, not a wider path policy. AppContainer/LPAC alone is not a trigger; DNS and
graphics access can be legitimate.

### Linux launch point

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
- **The answer for 6.12 (C4):** install in the single-threaded grandchild in `spawn_process`
  (`dlls/ntdll/unix/process.c:467`, `:486–488`), before the loader runs. `:754–785` is `fork_and_exec` for native
  Unix programs. Only for profiled launches, prepare the ruleset, filter, loader paths, arguments, environment
  and fd allowlist before fork. Leave the ordinary path alone: [glibc's `fork`](https://sourceware.org/git/?p=glibc.git;a=blob;f=posix/fork.c;hb=refs/tags/glibc-2.41#l68)
  releases its malloc locks in the child, so `putenv`/`build_argv` (`process.c:507–523`) are not by themselves
  an ordinary-path defect. Keep the profiled child path allocation-free. At the existing `sysrun_prepare_child`
  site (`:515`), drop the system group, set `no_new_privs`, apply supported Landlock rights/scopes, install
  seccomp last, then exec. If applying a supported layer fails, report the fault and `_exit` (§7).

**Decision and admission (C5).** In `server/process.c:new_process` (`:1587`, reply near `:1981–1990`) decide from the
child's actual primary token and the actual spawner's confinement state. Bind the decision to that launch and its
server socket. The ntdll making the request (`dlls/ntdll/unix/process.c:1019`, `:1069`, `:1150`) consumes the reply.
Only where a profile is expected, enable per-message `SCM_CREDENTIALS` and `SCM_PIDFD` on the server end.
On 6.12 require both and a matching live sender on bootstrap transfers; bind it to the startup pipe ends.
Reuse protected dialogs' strict receive pattern (`server/process.c:144–169`; `server/request.c:377–439`, `:460–474`).
The similar ordinary code is test-guarded (`request.c:484–524`); keep ordinary launches as they are.
Gate `init_first_thread` at entry (`server/thread.c:1948`), before `init_thread` installs the startup pipes
or any reply/device is sent. Never trust the claimed Unix PID (`:1969`). On a socketpair `SO_PEERCRED` identifies the
maker, not the eventual sender ([unix(7)](https://man7.org/linux/man-pages/man7/unix.7.html)).

For the pinned live sender check [`/proc/<pid>/status`](https://man7.org/linux/man-pages/man5/proc_pid_status.5.html):
expect `NoNewPrivs: 1` and `Seccomp: 2` where planned. `Seccomp: 2` means **some** filter, possibly Flatpak's or
systemd's. Neither field proves our filter or Landlock. On older kernels run the supported admission checks;
log missing identity support as a missing layer, not an excuse to trust a claimed PID. These are sanity checks;
the boundary relies on the trusted spawner and the server's own authorization.

### Other launch routes and combinations

- **Elevated parent:** `new_process` already replies with `keep_group` (`server/process.c:1986`).
  `token_keeps_system_group` excludes narrowing tokens (`server/token.c:1616–1644`); `sysrun_prepare_child`
  drops effective and saved group (`dlls/ntdll/unix/sysrun.c:203–217`). Preserve that order and verify the group
  is gone before either sandbox runs.
- **Launcher / session 0:** when a launch is handed to the session launcher, the first requester does not spawn
  (`server/process.c:1806–1814`; `dlls/ntdll/unix/process.c:1082–1085`). The launcher submits its own `new_process`
  with `WEX_LAUNCH_SESSION_CHILD` (`process.c:1019–1041`; validated by `server/session0_xlaunch.c:165`); its reply
  reaches the real spawner. Test this separately from an ordinary launch and from direct service bootstrap:
  `wex-s0-run` itself execs (`src/wex-s0-run/wex-s0-run.c:294`, `:352`) and its launch-capability route is not a
  `new_process` reply (`dlls/ntdll/unix/server.c:1646–1719`).
- **Protected processes:** use one preparation/apply helper at this same pre-exec point for both designs;
  B238 has server protection metadata (`server/process.c:1873`), not proof of this kernel policy. Coordinate
  with WO-5's separate `wex-s0-run` entry point ([inventory](PROTECTED_PROCESSES_INVENTORY.md#L46)). Where both
  profiles apply, intersect allowed rights or stack only the additional restrictions; neither can grant back
  what the other denies. Test the combined profile.
- **Descendants:** a real Unix child inherits its parent's restrictions whatever Windows token it gets.
  Record the inherited profile from the actual spawner, not a nominated Windows parent. A confined spawner
  cannot report kernel support missing for its children or drop inherited layers. Don't stack the same
  policy again in an already confined child (Landlock allows [16 layers](https://docs.kernel.org/userspace-api/landlock.html#ruleset-layers)).
  A launch delegated to another spawner must carry the required restriction or be refused; inheritance alone
  cannot cover that case.

## 4. The mechanisms

| Mechanism | Covers | Does not cover | Cost | With Wine |
| --- | --- | --- | --- | --- |
| Landlock fs (ABI 1–3, 5) | open for read/write/exec, readdir, create/remove/rename/link, truncate, device ioctl | `stat`, `chmod`, `chown`, xattrs, `utimes`; pathname Unix sockets on 6.12; descriptors already open or received | ruleset build at start; checks at path walks/open, not ordinary reads/writes | Wine DLLs and NLS need direct reads; the server must still limit the fds it gives out |
| Landlock TCP (ABI 4) | TCP `bind`/`connect` by port | UDP, other families; sockets made by the server | small | Little use: Winsock sockets are the server's (`sock.c:1933`) |
| Landlock scopes (ABI 6) | signals to and abstract Unix sockets outside the domain; also `ptrace`/`/proc/<pid>/mem` of outside processes (since ABI 1) | pathname sockets | none | Measured in GATES (signals, `ptrace`, `process_vm_readv`, `/proc/<pid>/mem` refused) |
| seccomp-bpf | calls by number and scalar arguments; also direct syscalls from Windows code, including alternate syscall ABIs | pointer arguments, per-operation policy on `io_uring` submissions | filter setup at start; evaluated on syscall entry; measure on release kernel | WoW64 uses native 64-bit Unix code; reject i386/x32 **Linux entries**, not 32-bit Windows applications (GATES) |
| Syscall user dispatch ([docs](https://docs.kernel.org/admin-guide/syscall-user-dispatch.html), 5.11) | redirects syscalls to a signal handler based on code range and process-controlled selector | not a security boundary | per trapped call: a signal | For emulation, not containment |
| User + mount namespaces | hide paths, including pathname sockets (X11, bus, server directory) | nothing by itself | ~ms at start | Our server directory and the prefix must be bound in; unprivileged user namespaces are allowed on Debian 13 (not on Ubuntu 24.04 without an AppArmor profile) |
| PID namespace ([man page](https://man7.org/linux/man-pages/man7/pid_namespaces.7.html)) | hides outside processes when paired with the right `/proc` mount | shared fds, server objects | namespace and `/proc` setup at start | Would break the self-reported PID/TID (`dlls/ntdll/unix/server.c:1781`; `server/thread.c:1969–1970`). Use receiver-namespace per-message credentials and a pidfd, **not** pair-maker `SO_PEERCRED`; review thread IDs too |
| [Network namespace](https://man7.org/linux/man-pages/man7/network_namespaces.7.html) | separate interfaces, IP stack and abstract Unix-socket namespace | pathname sockets, already-passed fds, server-made Winsock sockets | setup at launch | Does not replace the server's socket policy |
| [IPC namespace](https://man7.org/linux/man-pages/man7/ipc_namespaces.7.html) | SysV IPC, POSIX message queues | `/dev/shm` files (a mount question), passed fds | setup at launch | Preserve Wine's server-made memfds (`server/mapping.c:403`) |
| Second uid via privileged helper | everything by Unix rights | — | helper at start | Needs root help; the server (unprivileged) could no longer `ptrace` or write `/proc/<pid>/mem` of the child; our `sysrun` group machinery would grow. Owner decision |
| AppArmor | paths, sockets, signals, by profile | per-process dynamic policy needs root to load | none | Only as a packaged, fixed profile; not the tool here |
| [cgroups v2](https://docs.kernel.org/admin-guide/cgroup-v2.html) | job limits: memory, CPU, pids, `cgroup.kill` (5.14) | UI limits | setup/attach per job; per-controller accounting | Via systemd's delegated user subtree; UI limits stay in win32u/server |
| [`no_new_privs`](https://man7.org/linux/man-pages/man2/PR_SET_NO_NEW_PRIVS.2const.html) | privilege gains across `execve` | privileges already held | one call at launch | Required for unprivileged seccomp and Landlock on 6.12 |
| [`PR_SET_DUMPABLE 0`](https://man7.org/linux/man-pages/man2/PR_SET_DUMPABLE.2const.html) | Same-UID attach and ptrace-gated `/proc/<pid>/{mem,fd,environ}` | already-open fds, privileged readers, ordinary signals | one call; subsequent ptrace permission check | GATES finding: open `/proc/self/mem` first, then become non-dumpable; validate server access |
| [Yama `ptrace_scope`](https://docs.kernel.org/admin-guide/LSM/Yama.html) | can restrict ptrace beyond usual permissions | not signal or filesystem policy | ptrace permission check | 0 on measured Debian; do not rely on it |

### Proposed first filter (step c, x86-64 host only)

This denylist is for headless, fully NULL-restricted children, **not** a complete syscall audit or a GPU,
network or Store profile. See [seccomp(2)](https://man7.org/linux/man-pages/man2/seccomp.2.html),
[io_uring(7)](https://man7.org/linux/man-pages/man7/io_uring.7.html), [Landlock 6.12](https://docs.kernel.org/6.12/userspace-api/landlock.html).
“None found” refers to direct calls in ntdll Unix, win32u and drivers, not libc or plugins.

| Linux call / condition | Answer | Reason | Wine caller today |
| --- | --- | --- | --- |
| Non-native audit arch (including i386); x32 syscall numbers on x86-64 | Kill process | No alternate Linux syscall ABI in this profile | No legitimate caller on this WoW64 setup; GATES documents both entries |
| `socket` (all families); `socketpair` except Unix stream/seqpacket (ordinary fd flags) | `EPERM` | No new external endpoints; 6.12 Landlock does not mediate pathname sockets | `ntdll/unix/server.c:1495` fresh connection; `virtual.c:3085`, `:3171` PE service; allowed `socketpair` in `process.c:999`, `server.c:1661` |
| `io_uring_setup`, `io_uring_enter`, `io_uring_register` | `EPERM` | Ring operations, including socket work, are not individually checked by syscall seccomp; do not inherit rings either | No direct call found |
| `clone3` | `ENOSYS` | Flags are behind a pointer; let libc fall back to legacy `clone` | No direct call; `pthread_create` in `ntdll/unix/thread.c:1365`, and `fork` in `process.c:486–488` |
| `clone` with namespace flags; `unshare`, `setns` | `EPERM` | No new namespace privileges or joins; allow ordinary thread/process creation | No direct namespace call found; thread/fork callers as above |
| `userfaultfd`; `bpf` | `EPERM` | Reduce kernel surface; deny `/dev/userfaultfd` too | `userfaultfd` failure leaves page-protection write tracking on (`ntdll/unix/virtual.c:407–412`, `:1827–1839`); no direct `bpf` found |
| `ptrace`, `process_vm_readv`, `process_vm_writev`, `pidfd_getfd` | `EPERM` | No cross-process inspection, injection or fd import from the client | No client call found; leave wineserver's own operations outside the filter |
| [`keyctl`, `add_key`, `request_key`](https://man7.org/linux/man-pages/man7/keyrings.7.html) | `EPERM` | File rules do not cover kernel keyrings, including shared per-user rings | None found |
| `prlimit64`, `sched_set*`, `setpriority`, `ioprio_set` | `EPERM` except self selectors | Protect other processes; allow PID 0, and for priority calls require the process selector too (not user/group) | None found; [GATES](PROTECTED_PROCESSES_GATES.md#L47) measured self/other for `prlimit64`, `sched_setaffinity`, `setpriority` |
| [`perf_event_open`](https://man7.org/linux/man-pages/man2/perf_event_open.2.html), [`mq_open`](https://man7.org/linux/man-pages/man3/mq_open.3.html) | `EPERM` | No kernel performance monitoring or new POSIX message-queue handles outside file policy | None found |
| `mount`, `umount2`, `pivot_root`; `fsopen`, `fsconfig`, `fsmount`, `fspick`, `open_tree`, `move_mount`, `mount_setattr` | `EPERM` | No mount changes or mount handles via the [new mount API](https://docs.kernel.org/filesystems/mount_api.html) either | None found |
| `ioctl` requests [`TIOCSTI`](https://man7.org/linux/man-pages/man2/TIOCSTI.2const.html) and [`TIOCLINUX`](https://man7.org/linux/man-pages/man2/TIOCLINUX.2const.html) | `EPERM` | No terminal input injection or console control if a terminal fd was inherited | No direct use found; console fds may be inherited (`ntdll/unix/process.c:478–499`) |
| File metadata setters (`chmod`/`chown` variants, xattr setters/removers, `utime` family); SysV IPC | `EPERM` unless a reviewed rule is needed | Landlock does not constrain these host changes / IPC on 6.12 | `fsetxattr` in `ntdll/unix/file.c:408`, `fchmod` at `:1453`; check affected NT operations. No direct SysV IPC call found in the searched paths |
| `pipe`, permitted `socketpair`, `sendmsg`/`recvmsg` on approved fds, normal memory/sync calls | Allow | Inherited connection, thread startup, shared memory and synchronization still need them | `ntdll/unix/server.c:1001`, `:1035`, `:1322`; `process.c:999`; audit received fds, don't infer safety from the syscall alone |

On 7.1+ a Landlock pathname-socket rule can select a filtered endpoint. On 6.12 deny arbitrary connections
and don't pass unreviewed X11, bus, audio, terminal, device or network fds. Accept metadata visibility:
[inotify](https://man7.org/linux/man-pages/man7/inotify.7.html) can expose names and `stat` can reveal sizes
outside the profile where ordinary permissions allow. Neither grants file contents. `winebus.sys/bus_udev.c:1533–1553`
uses inotify; do not claim name secrecy from blocking directory reads.

## 5. The holes beside files

| Hole | Today | Closed by | Note |
| --- | --- | --- | --- |
| X11 connection (screen and input access) | ordinary clients can connect to the shared display | c denies new sockets for headless clients; don't hand them a display fd | **No containment claim for a windowed app on the shared X11 display.** See [Flatpak's permissions guidance](https://docs.flatpak.org/en/latest/sandbox-permissions.html) |
| Wayland compositor | ordinary connection (§2) | d: require a tagged socket via [`security-context-v1`](https://wayland.app/protocols/security-context-v1); policy denies capture, virtual input and privileged shell roles | A label alone does not enforce policy; verify our compositor's registry globals and denied requests |
| Session bus, `wexhost` | open (BAPPS-3) | c denies new sockets; d uses a filtering proxy (`xdg-dbus-proxy`) or a narrow starter reached through the server | Don't pass the unrestricted bus |
| Shell's pipes, named pipes | Windows objects in the server | existing checks where applied; d adds the container-side check | Audit shell pipe ACLs and passed fds; no parity claim yet |
| wineserver protocol | required connection | leave the bound channel; b adds file and socket decisions; c checks bootstrap | The server remains trusted. Audit other fd producers and privileged request handlers before claiming coverage |
| New wineserver connection | ordinary connection (§2) | c denies socket creation; don't inherit unbound launch channels | Keep only the already-bound server channel |
| `ptrace`, signals, `/proc/<pid>/{mem,fd}` of other user processes | same-UID access subject to DAC, dumpability and Yama | c: Landlock's ptrace domain rule and ABI 6 signal scope, with seccomp in depth | See GATES. The trusted outside server must still be able to manage the child |
| Other `/proc` information | some process metadata visible | c: no blanket `/proc` read rule; grant only specific self-files if needed | `stat` and similar metadata can still reveal information. A PID namespace is separate work (§4) |
| TCP/UDP to localhost and outside | open, sockets made by the server (§2) | b: deny new Winsock sockets to the fully NULL-restricted token; c denies client sockets; d adds per-capability policy | A deliberately authorized fd is different from a new connection |
| Shared memory `/dev/shm`, memfd | open | Landlock: no write to `/dev/shm` | Wine's own sections are server-made memfds or `tmpmap-*` files in the server directory (`server/mapping.c:403`, `:410`–`:424`), received as descriptors, so denying the server directory to the client does not break them; libpulse/Mesa use of `/dev/shm` unverified |
| DNS in the client | open | c denies new sockets; network-backed lookups fail (`dlls/ws2_32/unixlib.c:753`) | Local resolution without a socket can still work; later network profile must preserve authorized resolution |
| `/dev/dri` | open | Landlock: renderer gets no read/write; GPU process allowed, `IOCTL_DEV` (ABI 5) cannot be narrowed further | GPU drivers are a known escape surface; Chromium accepts it for the GPU process too |
| Clipboard, global atoms, hooks | current Wine parity unverified | check job UI limits and UIPI separately from Linux resource groups | On X11 the clipboard is also an X selection: same as the X11 row |

## 6. What others did

- **Chromium on Linux** ([design](https://github.com/chromium/chromium/blob/main/sandbox/linux/README.md)):
  namespace isolation and seccomp are separate layers. It uses a [zygote](https://github.com/chromium/chromium/blob/main/docs/linux/zygote.md)
  to fork children and has a [syscall broker](https://github.com/chromium/chromium/tree/main/sandbox/linux/syscall_broker)
  for restricted filesystem operations. Its README explicitly calls out the testing cost of syscall allowlists,
  including calls made by dependencies. Use Wine's existing broker rather than duplicating it.
- **Firefox** ([wiki](https://wiki.mozilla.org/Security/Sandbox), [platform notes](https://wiki.mozilla.org/Security/Sandbox/Specifics)):
  [`SetContentProcessSandbox`](https://github.com/mozilla/gecko-dev/blob/master/security/sandbox/linux/Sandbox.cpp)
  installs seccomp and uses a broker fd; [`SandboxLaunch.cpp`](https://github.com/mozilla/gecko-dev/blob/master/security/sandbox/linux/launch/SandboxLaunch.cpp)
  chooses namespaces by process type, availability and level. The wiki's levels describe staged rollout, not a
  current version guarantee. The launcher records concrete compatibility limits (VirtualGL uses SysV shared
  memory; Intel media driver constrains IPC isolation). We can stage policies without silently dropping a layer.
- **Flatpak / bubblewrap** ([bubblewrap](https://github.com/containers/bubblewrap)): user and mount namespaces,
  `--bind` only what the manifest asks, a seccomp denylist, `xdg-dbus-proxy` for the bus, portals for files the user
  picks. X11 access weakens the boundary; proxies and portals are part of the policy, not replaced by namespaces.
  Bubblewrap's README notes that the old setuid fallback was removed.
- **Steam pressure-vessel**: Valve's [runtime documentation](https://github.com/ValveSoftware/steam-runtime)
  describes a namespace container for library compatibility used by Proton. This is evidence for running a Wine
  stack in a container, not for confining one token inside a shared Wine server. Exact bind mounts unverified.
- **Wine / CrossOver**: unverified prior work. The [WineHQ FAQ](https://gitlab.winehq.org/wine/wine/-/wikis/FAQ)
  is a lead, not evidence that nobody has attempted this. Search wine-devel, the Wine tracker and public
  CodeWeavers materials for token-keyed OS containment before making a novelty claim.

## 7. The plan

**Order: a → b → c → d.** Do b before c: a Linux-only restriction still leaves the ordinary Windows file API
able to ask the unrestricted server to write on the child's behalf. An attack written for Windows need not use
Linux-specific calls. Neither b nor c alone is containment; reserve that label for a verified combined profile.

| Step | Deliverable | Rough implementation size / developer time (guesses, not measured) |
| --- | --- | --- |
| **a. Probe and reference** | Same 32- and 64-bit Windows test program; record Windows 10/11 answers and the Wine baseline. Windows measurement is separate work in progress | 200–400 lines, 3–5 days |
| **b. Server first** | `WRITE_RESTRICTED` parity, restricted file authorization and no new Winsock sockets for fully NULL-restricted callers | 600–1,100 lines, 2–5 weeks |
| **c. Linux restrictions** | Headless, fully NULL-restricted launches covered by b; Landlock, seccomp and early admission | 500–900 lines, 2–3 weeks, excluding a new PE fd route |
| **d1. Low and AppContainer** | File integrity defaults and the separate container-side check across object classes, including LPAC; only then provision system and package grants (§2) | 800–1,500+ lines, 4–6+ weeks |
| **d2. Store apps** | BXAML-96 after BAPPS-3: activation, package files, Wayland, and filtered IPC; capability-specific device/network integration | 600–1,200+ lines, 3–6+ weeks |
| **d3. Jobs** | Add kernel resource groups for memory/CPU/process limits to `server/process.c:create_job` (`:2639`); prototype delegated cgroup v2 and `cgroup.kill`, not Windows UI rules | 250–500 lines, 1–2 weeks |

**a. Measurement.** Use disposable file/directory, pipe, process and network fixtures. Record requested rights,
success/failure and exact NTSTATUS or Winsock error. Include ordinary and deny-only user tokens, restricting
SIDs (including NULL) with and without `WRITE_RESTRICTED`, Low/Untrusted labels, AppContainer/LPAC with and
without explicit grants, an already granted handle and a stronger first thread. Measure mixed-case and linked
names. Linux-only rows are **N/A** on Windows. Compare both bitnesses; XP cannot supply the newer reference rows.

**b. Files and sockets in the server.**

Before b ships, store `WRITE_RESTRICTED` when filtering and carry it through token creation, duplication and
impersonation (`server/token.c:715`, `:841–945`, `:2891`, `:3004`). In `token_access_check` (`:1969`, `:2117–2239`),
map generic rights and apply the restricting pass only to write rights for these tokens, including the write
portion of mixed requests and `MAXIMUM_ALLOWED`. Use rights defined for the object type (including delete and
security changes); don't treat shared rights such as `SYNCHRONIZE` as writes merely because they appear in a
generic-write mask. Cover registry (`server/registry.c:1120`) and other objects (`server/handle.c:280`) through
this same evaluator. Probe the exact rights and re-filtering rules; a duplicate must not lose the flag or
downgrade a full restriction. Version the session 0 description (`wex_token_desc`, `token_describe` and
`token_create_described`, `token.c:3645`, `:3684`, `:4124`; `server/session0.c:1624`, `:2908`). Carry and validate
the flag and preserve the deny-only user too: the current description sends the user SID and restricting list,
but neither flag. Keep the existing binding to the peer's user/session.

1. At `server/file.c:create_file` (`:216`, request at `:1025`, reopen at `:953`) and `server/fd.c:open_fd`
   (`:2119`), branch early on the **effective** token (thread token if present, else primary, as in
   `server/token.c:2434`). Enable the new file path for restricting SIDs or a deny-only user. Low by itself
   is not an entry criterion; defer implicit labels and AppContainer profiles to d1, including combined
   container cases. The unrestricted path adds only a cheap predicate: no new lookups, IPC, descriptor
   construction or policy denials. Retain existing privilege and managed-profile checks.
2. **Existing object:** pin without `O_CREAT`, truncation or device side effects. Derive its effective descriptor
   from the pin (`fstat` and `mode_to_sd` for ordinary files), use the file access mapping and shared evaluator
   (`server/token.c:2426`, `:2524`), and keep the granted mask, including for `MAXIMUM_ALLOWED`. Check requested,
   disposition and sharing rights; then reopen the **same inode** for no more Unix access than authorized.
   Reuse the pinned `/proc/self/fd` pattern only where supported (`server/fd.c:2016–2047`); don't reopen by name.
   Truncate only through that checked fd, after successful reopen (`:2315`, `:2340`). A supersede that replaces
   an entry also needs parent/replacement authorization. **New object:** check the pinned parent for the
   required creation rights, then create relative to it with `O_CREAT | O_EXCL` (or `mkdirat` for directories).
   If another writer wins, restart at lookup with the original disposition; `FILE_CREATE` still reports a
   name collision. Current `FILE_OPEN_IF`/`FILE_OVERWRITE_IF`/`FILE_SUPERSEDE` can use bare `O_CREAT`
   (`:2205–2212`). A proposed new descriptor is not authority to create in its parent. Return
   `STATUS_ACCESS_DENIED` for denied access before any mutation; preserve unrelated lookup/sharing errors.
3. In `set_fd_name_info`/`set_fd_name` (`server/fd.c:3647`, `:3189`), enforce source-handle rights **in the server**
   and authorize the destination parent and any replaced entry before link, rename or unlink. The existing
   handler gets the source with access `0` (`:3670`); it cannot substitute for the new checks. In
   `set_fd_disp_info` (`:3636`), keep its existing `DELETE` requirement, then enforce the needed entry/parent
   checks before queuing or committing deletion. Cover direct delete-on-close too (`:2130`, `:2330`,
   `unlink_closed_fd` at `:1058`). Preserve the Windows distinction between already-granted handle rights and
   authority over a **new** name. Pin source/destination parent dirfds and authorize the relevant entries.
   Compare each expected leaf's device/inode without following links, immediately before the dirfd-relative
   [`renameat`](https://man7.org/linux/man-pages/man2/rename.2.html) or [`unlinkat`](https://man7.org/linux/man-pages/man2/unlink.2.html);
   neither follows the leaf. If it changed, don't act on the stale authorization. Apply the same check to
   name-based hard links and their replacement targets; don't silently replace a new destination that was
   expected absent. Save the authorized parent/entry at delete-on-close and recheck at removal. The current
   `unlink_closed_fd` (`:1058–1071`) does a path-based, link-following `stat` in its ordinary branch.
   Linux has no rename/unlink by inode; a small check-to-use window remains. That wineserver dispatches
   requests serially (`fd.c:540–588`, `request.c:275–290`), so its other requests cannot swap the leaf between
   check and syscall. An independent directory writer still can: before c (or in degraded mode) this may
   be the child itself; after full c it must already have an independent way to change the directory.
4. Cover by-name metadata: for restricted clients route `NtQueryFullAttributesFile` (`dlls/ntdll/unix/file.c:4755`)
   through the checked path with an explicit attribute-read check, not access `0` or a client `stat` result.
   The local case-insensitive lookup (`:2369`, `:3516`)
   still supplies names, not authorization. Its directory permissions are part of c. Audit fd grants and
   alternative reopen paths, so a restricted NT handle does not carry extra Unix access.
5. On b's non-container path, deny new sockets for the effective fully NULL-restricted token at
   `IOCTL_AFD_WINE_CREATE` (`server/sock.c:2529`),
   before `init_socket` (`:1904`, `:1933`). Return `STATUS_ACCESS_DENIED` at the NT interface; verify the Winsock
   result against a (`dlls/ws2_32/socket.c:4174–4188` maps status to last error and returns `INVALID_SOCKET`);
   match the measured result, expected `WSAEACCES`, rather than assume the mapping. Existing authorized handles
   keep their rights; do not claim general AppContainer network filtering here.

**b acceptance.** First record the old Wine outcomes. For fixtures that lack a restricting-SID grant, the
checked NT paths must change from allowed to denied, without created files, shortened contents or changed
directory entries. Check allowed and denied create/overwrite, rename/link replacement, delete and metadata,
including linked paths and an allowed source handle with a denied destination. For `WRITE_RESTRICTED`, compare
read-only, write-only, mixed and maximum-access grants on files, registry keys and other objects, also after
duplication and across session 0. Try the GPU with a browser installed under the user's profile and with a
strict umask (`077`): contrast Everyone-readable and owner-only file modes. Test storage-service IO on a browser-granted
handle and refusal by name after lowering. Verify socket denial and the unchanged startup-thread, ordinary
file and ordinary socket paths in both bitnesses. Direct Linux access is still outside b.

**c. Pre-exec Linux floor.** Implement §3's launch sequence in `dlls/ntdll/unix/process.c:467–524` and
`:1019–1151`, with preparation in `loader.c:447–517`/`sysrun.c:203` or a shared helper; extend `new_process`
reply and `init_first_thread` gating (`server/process.c:1587`, `:1986`; `server/request.c:377–474`;
`server/thread.c:1948`). Use the §4 filter, and Landlock with the ABI 6 scopes. Grant directory listing for
case-insensitive resolution in the executable's own directory as well as required system/prefix directories
(`dlls/ntdll/unix/file.c:2369`); listing is not file-content access. Grant direct file reads only for the
necessary native libraries and data in §2. Do not grant broad prefix writes or a writable shared PE cache.
If allowing cache hits, skip touches, rebuilds and pruning (`virtual.c:3365–3426`, `:3502`); a private cache
would cost disk and cold rebuild time.

**PE fallback and memory.** Add `EPERM` to the **socket creation** unavailable errors in `open_prefetch_image`
(`virtual.c:3171–3175`, not the `connect` list at `:3187`), so denial falls back once, not on every image.
A usable service image bypasses the browser's local cache build (`:3639–3653`); don't count on warm local
hits in a confined renderer. Without a service fd or cache hit, unaligned file sections become private
copies (`:3731–3748`, `:2261–2295`). If most bytes of a large browser DLL take that path, cost can approach
its size per renderer; the source does not establish which sections do or how much stays resident. Before
finalizing c, compare private resident memory and proportional set size for one and several renderers,
with a cold local cache and service access on/off. If copies dominate, pass authorized, read-only flat-image
fds from the trusted spawner or wineserver; don't reopen arbitrary sockets or let the child publish images.

**Missing support is not setup failure.** The trusted spawner determines support before fork (Landlock ABI,
seccomp and admission capabilities), binds the expected layers to the launch with the server, and applies
every supported layer or right. A permission or policy error is not evidence of absence. In default mode,
start even if a required feature is absent and log once
per program with the missing layers named. Do not call it contained. Report pre-exec application failures on
the prebuilt close-on-exec status channel and `_exit`; the server reports admission failures through startup
status. Neither fault permits application code to run or a retry without the layer. Proposed NT results:
`STATUS_ACCESS_DENIED` for setup/admission failure, `STATUS_NOT_SUPPORTED` for missing support in strict mode;
preserve unrelated fork/loader errors (`dlls/ntdll/unix/process.c:1159–1170`).

**Admin switch.** Server-read `HKLM\Software\Wine\Sandbox\Enable`: `0` opts out, `1` (default) uses available
layers, `2` refuses without all layers. Keep trusted per-program exceptions and outside session 0 only allow
developer `WINE_NO_SANDBOX=1` from the trusted host launcher, not the child's environment; neither overrides
strict mode or inherited/protected-process restrictions. Server logs each program with a policy-disabled or
unsupported layer and names it. A confined descendant cannot claim a new kernel-support exception.

**c acceptance.** Use release Debian in QEMU or on installed hardware; WSL lacks ABI 6 ([GATES](PROTECTED_PROCESSES_GATES.md#L104)).
Verify the direct Linux file, socket and cross-process rows change from allowed to denied with b+c, while
intentional metadata observations still work. Exercise the filter, inherited handles (including storage IO),
32-bit thread creation, images/fonts, case folding, caches and descendants. Check elevated, session-launcher
and combined profiles. Separately verify missing support starts with logging in mode 1 and refuses in mode 2,
while injected application of a layer or admission failure never runs child code. Verify ordinary launches
still skip preparation/admission changes; compare cold/warm launch, open latency and renderer memory.

**Do not** add a general root/path allowlist for Windows file authorization, rely on post-start self-restriction,
add PID namespaces on the current identity protocol, or introduce a second file broker or privileged UID helper
for the first profile. A short denylist is tractable for c but not a substitute for reviewing every resource route.

## 8. What stays impossible or not worth it

- **Windowed apps on the shared X11 display** do not get a containment claim. Wayland isolation requires a
  compositor policy in addition to a tagged connection.
- **The shared wineserver remains trusted.** The new checks narrow its authorized operations, not the consequence
  of a defect in the server. Audit unexpected fd grants and other broker routes before promising a boundary.
- **Changing Windows credentials after launch is not a Linux confinement transition.** Impersonation and
  reverting change the server's effective token. Replacing the primary with `ProcessAccessToken` even while
  the first Windows thread is suspended (`dlls/ntdll/unix/process.c:2022–2035`; `server/process.c:2467–2495`)
  happens after pre-exec setup. That gives server checks only, not new Linux restrictions. An already confined
  process does not gain back any Linux rights through a token replacement.
- **Exact LPAC file parity** requires matching Windows' object policy, not just synthesizing Unix-mode-derived
  descriptors. **Unix fd rights cannot be narrowed retroactively**; grant the minimum at each new handoff.

## Uncertain, and the experiment that decides

1. **File semantics:** compare Windows rights and status for parent/object delete, replacement and
   `WRITE_RESTRICTED`. Validate pinned reopen and leaf checks with concurrent fixture changes; do not treat
   the leaf check as atomic with rename or removal.
2. **Launch and profile:** check what admission can actually observe on 6.12; validate the sender binding and
   injected failures in a guest. Trace library I/O on headless and windowed launches, with warm/cold PE and
   font caches, to settle the unverified library details in §2. Test the actual renderer after b and c.
3. **Windows products:** verify actual token attributes, grants and error codes on the target Windows products;
   Chromium source alone does not establish an Edge, WebView2 or Electron policy. Prior Wine/CrossOver work
   and pressure-vessel's exact mount policy remain unverified (§6).
