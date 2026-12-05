# Session 0's Unix programs: launch capabilities and wex-s0-run (B241)

Status: built, 2026-12-05 (Wine `claude/b241-s0-launch-cap-1173`, WineExplorer `claude/b241-s0-launch-cap-1173`). Design
agreed with the Session 0 reviewer; Codex's review points (a), (b), finding 6 and both admission sites are covered below.

## The bug

A program that connected to session 0's master socket without a parent became LocalSystem (server/process.c, the
`!parent && session0_server` branch). Any program running as session 0's Unix account could do that, so a LocalService
service whose Unix script ran `wine x` ran x as SYSTEM.

## The fix

Session 0's server admits a parentless program in one of two ways. Every other connection is refused and logged.

1. **Launch capability.** When a session 0 process starts a Unix program (ntdll's Unix spawn: `__wine_unix_spawnvp`,
   `fork_and_exec`), ntdll asks the server for a capability (`get_launch_capability`). The server makes a SEQPACKET
   socket pair with SO_PASSCRED and SO_PASSPIDFD set. It binds the pair, at issue time, to a copy of the issuer's
   primary token, its job and its session, then hands one end to the issuer. The child inherits that end, and
   `WINE_S0_LAUNCH_FD` names it.
   - The capability is multi-use, so scripts can run several Wine programs. It survives exec.
   - It fails closed: once every copy is closed, the variable leads nowhere. A missing fd is a fatal error, never a
     fallback to the master socket.
   - Protected processes' children (`wex_dialog_image`, `sysrun_protected`) and registry-channel clients get no
     capability.
   - A Unix program started with another token or another parent (CreateProcessAsUser, or
     PROC_THREAD_ATTRIBUTE_PARENT_PROCESS) gets no capability either, because a capability carries the issuer's own
     token. Its Wine programs are refused rather than run as the issuer (review R1). Binding the requested token
     instead can come later if something needs it.
   - Once the issuer's job (or a job above it) has been terminated, the capability admits nothing more. The attempt
     is logged as a refusal and the capability ends (review R2).
2. **Root, through `wex-s0-run`.** Root's tools ask over session 0's link socket for a one-use capability
   (`WEX_SESSION0_ROOT_LAUNCH`, link version 16). This is the only way to get LocalSystem from outside. Root links are
   accepted as untrusted links that can only make this request.

### Admission

A Wine process started with `WINE_S0_LAUNCH_FD` (ntdll server.c `server_init_process`) sets up the configuration
directory as `server_connect` does. It then makes a new SOCK_STREAM socket pair and sends one end over the capability
with SCM_RIGHTS.

The server checks the message:
- exactly one fd;
- the kernel's SCM_CREDENTIALS and SCM_PIDFD, never SO_PEERCRED (review point a);
- `pidfd_pid == cred.pid` and `cred.uid ==` the server's uid.

It then creates the process (`create_process` with `WEX_CREATE_LAUNCH_CAP`) with a fresh `token_duplicate` of the
capability's token. The process joins the issuer's job, and its parent id is the issuer. Each connection is its own
admission, with its own process object, token copy and job membership (review point b). Each admission is logged as
`session0: Unix program pid N admitted as process XXXX through the ... launch capability`.

### Refusal

Both admission sites refuse:
- the server's master socket accept (request.c), through `create_process`'s `!parent && session0_server` branch;
- ntdll's connect (server.c).

The refusal is logged as `session0: a program connected to the master socket without a launch capability (pid, uid):
refused`. The pid and uid come from SO_PEERCRED and are only logged; nothing is decided on them. A refused program
never gets a reduced token instead. Its connection closes before its first thread's fd arrives, so ntdll ends it with
"the wineserver refused this program's connection" and exit status 1, not stock Wine's quiet exit 0. Paths with
`S0_CLIENT=0` are unchanged.

**Development mode** (`WEX_SESSION0_DEV=1`, which already trusts any peer of session 0's uid) admits a master socket
connection as before: LocalSystem, protected as a system process. Each admission is logged as `session0: development
mode: pid N admitted without a launch capability`. The lab scripts (system-tier-t1, system-tier-perf) run their
session 0 as root in this mode, and wex-s0-run refuses a root payload (review R3). Production keeps refusing.

## wex-s0-run

```
wex-s0-run [--cwd DIR] [--home DIR] [--prefix DIR] [--wine PATH] [--wineserver PATH] [--path PATH] [--unix]
           [VAR=VALUE...] PROGRAM [ARGS...]
wex-s0-run --server-control -k|-w
```

- **Caller.** Root only. Others get EPERM and exit 126.
- **Account and paths.** It reads `machine_root`, `session0_user` and `session0_socket` from
  `/etc/wineexplorer/sysrun.conf`. `--wine` and `--wineserver` must be owned by root and not writable by group or
  others.
- **Payload.** The payload runs as session 0's account, after the wrapper checks that it cannot set its uid back to 0.
  It runs with `no_new_privs` (PR_SET_NO_NEW_PRIVS, review R4): setuid and setgid tools give session 0's account
  nothing, from a shell or a script as from a unit with NoNewPrivileges= (B238's inventory relies on it).
  - It gets fds 0–2 and an `env -i` environment: WINEPREFIX, HOME, PATH, plus each VAR=VALUE (a later one replaces an
    earlier one of the same name).
  - It runs in its own process group, with the terminal handed over.
  - The wrapper exits with the payload's status (128+signal), or 125 for its own errors.
- **Signals.** The wrapper forwards signals to the payload's group. If the wrapper dies, a guardian sends SIGTERM, then
  SIGKILL after 10 s. The payload stays in the wrapper's cgroup, so systemd units keep their accounting.
- **`--unix` (deviation from the one-use design).** It asks for a multi-use capability and runs a Unix PROGRAM (a
  script such as wex-domain-state.sh) that starts several Wine programs. Without it, the one capability is spent by
  the first Wine program. The capability still dies with the payload's last copy of the fd. A descendant that
  daemonises escapes the guardian's kill and keeps the capability, except under a systemd unit, whose cgroup kill
  covers it. The boundary is the uid (B238's Landlock work).

## Callers moved

All callers moved in the same change:
- `wex-session0-services.service`: root's `ExecStart`/`ExecStartPost` go through `/usr/local/sbin/wex-s0-run`.
- `wex-domain-join.sh` (refresh_state), `wex-gpupdate.sh` (s0_wexpolicy).
- `setup-machine-root.sh`: `--home "$S0_WINE_HOME"`, which keeps `S0_WINE_HOME` and `WINELINKFAKEDLLS=1` (finding 6).
- `package-wine.sh` installs the tool with mode 0700.
- `wex-components.py` (MachineWine) and its test.
- The AD guest tests and `guest-sysrole-user.sh`.

The lab dev-mode scripts (system-tier-t1, system-tier-perf) keep plain `wine`: development mode admits it (above).

The admission's pidfd stays on the process (`wex_pin_pidfd`, with the credentials' pid and uid), for B238's
admission records and the /proc/self/mem handoff; it closes with the process.

For B244 (stacked on B241, protocol 1013): an admission through a process's capability never becomes
`usd_sender`; only a root capability (issuer 0) or a plain first process may.

## Rows (scripts/test_sysrun_server.sh, section s0_launchcap)

| Row | Checks |
| --- | --- |
| lc_localservice_script_wine_is_localservice | a LocalService service's Unix script runs wine; whoami reports LocalService, session 0 and the service's integrity |
| lc_admission_logged | the admission is logged |
| lc_variable_unset_refused, lc_descriptor_closed_refused | without the variable or the fd, the connection is refused |
| lc_create_process_as_user_script_refused | the service starts the script through CreateProcessAsUser (a copy of its token): the script's wine is refused |
| lc_terminated_job_admits_nothing | the service starts the script from a job of its own, then terminates the job: the script's later wine is refused and logged |
| lc_wex_s0_run_is_system, lc_wex_s0_run_exit_status, lc_wex_s0_run_unix_every_wine | root gets SYSTEM, the exit status comes back, `--unix` covers every Wine program |
| lc_wex_s0_run_payload_no_new_privs | a `--unix` payload reads NoNewPrivs: 1 |
| lc_domain_state_refresh | the domain state tool runs through `--unix` |
| lc_wex_s0_run_not_root_eperm, lc_root_launch_request_refused_for_others | non-root callers are refused: the wrapper with EPERM; session 0's own account asking for a root launch gets 5, at accept, because its link is neither a trusted server nor root's |
| lc_master_socket_refused | a bare master socket connection is refused and logged |

The existing s0_* and gp_* sections must pass unchanged.
