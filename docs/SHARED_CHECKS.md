<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Shared checks: the second round (W5, W6, W9, W15)

Draft 1, 2026-12-26, for the Session 0 reviewer. LOCAL ONLY. Read on batch 1275 (Wine e57106ee); nothing here is measured or built yet.

The first round (W1, W7, W8, W10) is in the pair for 1276. Batch 1275 already has two things that this round needed: `wex_pipe_user_sddl()` for the descriptor
of a user's broker, and `wex_revert_to_self()`, which ends the process when an impersonation cannot be ended. All callers named below use them. `wexmsiserver`'s
descriptor is right too, so nothing of S3 is urgent any more.

## W5 with S2: who is at the other end of a broker's pipe

**Today.** Two checks for one question. `wex_caller_identify()` (`src/include/wexcaller.h`) serves the shell's start and notification pipes and the app-service
broker. `check_caller()` in `src/programs/tokenbroker/main.c` is the token broker's own. Each lacks something that the other has:

| | `wex_caller_identify` | token broker |
| --- | --- | --- |
| An elevated client, whose process token is closed to the broker | taken by the impersonated token alone: that of who wrote **last** | asks for the token of who **opened** the pipe, and wants High in both |
| A query about restriction or AppContainer that fails | refused (`wex_token_is_ordinary`) | passes |
| A process id that was used again | both tokens must agree | holds the process, and refuses one that is younger than the connection |
| The session | compared | not compared |

**Proposal.** `wex_caller_identify()` stays the one function, with every row's stricter side:

1. For an elevated client it takes `wex_pipe_opener_token()` in place of the process token, and wants both that one and the impersonated one elevated, ordinary, and of
   the same user and session.
2. It gets the process handle once (`wex_caller_open_process()`, the token broker's `open_client()`, moved), with the time of the connection. The caller keeps the handle
   as long as the connection.
3. It says why it refuses as a code, not only as a text: another user or session, restricted, below medium, container, not readable. The token broker answers each request
   with a message for three of them, and drops the connection for the others, as today.
4. The token broker uses it and loses `check_token()`, `open_client()`, `token_integrity()` and `check_caller()`.

What changes for programs: nothing for an ordinary or an elevated one. A caller whose token cannot be read is refused by the token broker too. The header stays in `src/include`:
every user of it is a program or DLL of ours, and assembled trees have it in `wine/include`.

**Tests.** brokertest, the start pipe's and the token broker's tests have to pass as they are. New: a client that opens the pipe unelevated and hands it to an elevated program
that writes into it; it must count as what opened it.

## W6: the WEXPROT file

**Today.** The server (`server/wex_protect.c`, `wexprot_find`) and the PAM module (`src/pam_wexprotect/wexprot.c`) each have a reader. They differ in one thing that matters: a
record may hold several "file" protectors. The server takes the first and fails when its check value is wrong; the module tries all. So a file that the module
opens can be closed to the server.

**Proposal.** `include/wine/wex_protect_file.h`, plain C, under the rule of `wex_accounts_map.h` (GPL, never for a DLL of Wine): the constants, and one reader that walks the file
and calls a function for each record and each protector, without allocating. The server's function takes the first "file" protector **whose check value is right**; the
module's fills its structures as now. HMAC stays with each side (its own code there, libsodium here), since the check value is computed in that function. The two writers
stay apart: the server writes one kind of file only, a new one with one record. Rules for the folder and for the temporary file are left for later.

**Tests.** `make check` of the module; `s0_dpapi` and `s0_dpapi_logon`; new: a file with a wrong "file" protector before the right one, opened by both; and every
truncation of a good file refused by both.

## W9: is this a Safe Mode start?

**Today.** Four readers of `/run/wineexplorer/bootmode`. The server and the launcher check that root owns the folder and the file, that nobody else may write them, and
that the file is no link. The broker, which then approves every elevation of an administrator **without a prompt**, and wineboot check nothing. That is harmless as long as
`/run/wineexplorer` is root's, which it is on every machine we set up.

**Proposal.**

1. `include/wine/wex_bootmode.h`, native: one function that gives normal, safe, safenet or safecmd, with the server's checks. The server and the launcher use it. The
   launcher goes on leaving safecmd out; that is its own decision and stays in its code.
2. The broker and wineboot ask their server: a second field, `boot_mode`, at the end of the reply of `get_elevation_policy`. It fits into the padding of the reply, so its size
   and the protocol number stay. A server from before an update answers 0, normal, and that is true: nobody updates in Safe Mode.

**Tests.** `test_safemode.py`, `c7_policy0`; new in the suite: the file owned by a user, or a link, does not take the prompt away.

## W15: clients that wait for ever

**Today.** `dlls/netapi32/wexaccounts.c` and `dlls/msi/syshost.c` read a service's answer without a limit. When the service hangs, so does the program. msi also still
asks for GENERIC_WRITE, which netapi32 no longer does; wexmsiserver's descriptor grants that without the right to make instances.

**Proposal.** Use `wex_pipe_connect()` and `wex_pipe_transact()` in netapi32, with 60 s for the answer: the helper has 15 s and the wait for the accounts map about 10. After
that the caller gets 1722, as for a service that is not there. In msi only the start gets a limit (connection, answer to the request, READY: 60 s each); the frames
after it have none, because a custom action may take as long as it likes, and a host that dies ends the pipe. OS-145 (15 s for session 0's services to come back) goes in
here too, before the failure is logged. The servers stay as they are.

**Tests.** A stand-in for the service that accepts and says nothing: netapi32 answers 1722 after its time; msi's action fails and the install is undone.

## Order

W9 and W15 first, since they are small and touch no secret. Then W6. W5 last and alone: it is the one where a mistake lets somebody in.

## Questions for the reviewer

1. W5: is it right that the opener's token replaces the process token only for elevated clients? One could ask for it always; then the process token would be the cross-check.
2. W9: is the field in `get_elevation_policy` acceptable, or do you prefer a request of its own?
3. W15: 1722 after 60 s for a change that the service may still carry out: is that acceptable for NetUserAdd, or should it be an error of its own ("not known")?
