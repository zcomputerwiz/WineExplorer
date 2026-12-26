<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Shared checks: the second round (W5, W6, W9, W15)

Draft 2, 2026-12-26, with the Session 0 reviewer's answers to draft 1. LOCAL ONLY, for batch 1277. Read on batch 1275 (Wine e57106ee); nothing here is built yet.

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

**Agreed.** `wex_caller_identify()` stays the one function. There is one way through it:

1. **The identity is the opener's token** (`wex_pipe_opener_token()`), always. It is the only one of the three that the client can neither close nor change, and no process id
   that is used again touches it.
2. (As built.) The impersonated token (who wrote last) and the client process's own token are cross-checks, and both have to agree with it: user, session, package, and elevation. The
   process's token may be missing for one reason only, "access denied", and only when the opener's and the impersonated token are both of High integrity and nothing narrows them.
3. **What High means here** is what the token broker means by it: the integrity, in both tokens. Draft 2 asked for `TokenIsElevated` as well. That was wrong: where elevation is
   off, programs are of High integrity and `TokenIsElevated` says no, and the token broker's test has such a program with a closed token served. `TokenIsElevated` has to agree
   among the three tokens, and a server's "elevated" is that one, as before. A caller whose process token is missing has no package.
4. A pipe that one program opened and another one writes into, where one is elevated and the other not, is **refused**, in both directions. Nothing of ours hands such a pipe over.
5. It is called **for each request**, not once for the connection, since the impersonated token changes with each write. The process handle comes from the first call and
   is kept as long as the connection (a held process keeps its token after its end, so a program that ends right after its request is still known): `wex_caller_open_process()`, the token broker's `open_client()`, which refuses a process younger than the connection.
6. It says why it refuses with a code: another user or session, tokens that do not agree, not readable. What narrows a caller (container, restricted, below medium) is no refusal
   by itself, since three of the four servers have clients in containers: it stands in the caller's `kind`, also when he is refused. It comes from `wex_token_kind()` in
   `wex_pipe.h`; `wex_token_is_ordinary()` stays as its BOOL form. The token broker answers with a message for these three and drops the connection for the others, as today.
7. The token broker uses all this and loses `check_token()`, `open_client()`, `token_integrity()` and `check_caller()`.

**What the second token cannot see.** A client that opens with a quality of service and without dynamic tracking is seen as it was at the open, on Windows too, and
`wex_pipe_connect()` opens so. Whoever writes into such a pipe later passes for the opener. The check of 4 and 5 therefore finds a pipe that was handed over by mistake or by a
program that does not hide it; a program that wants to lend its own identity can, as it could by passing the message on. Nobody gets more than the opener has.

**A second limit.** The Wine server gives the token of the latest write, not the one of the message that was read last, as Windows does. With two writers on one pipe, a narrowed one
whose message is followed at once by an ordinary one's passes for the ordinary one. It needs the same lent connection. The place for the repair is the server, which already keeps
the writer of each message for the elevation broker (BXSRV-48).

What changes for programs: nothing for an ordinary or an elevated one. A caller whose token cannot be read is refused by the token broker too. The header stays in `src/include`:
every user of it is a program or DLL of ours, and assembled trees have it in `wine/include`.

**What stays outside, and why.** Three more places ask who is calling in their own words. `wexelevate` (`main.c`, `identify_caller` and `admit_caller`; `broker0.c`) binds the caller to a
frozen request through the server (`NtQueryWexPipeCallerBinding`), which is more than this function gives. `wexmsiserver` is a service of session 0 and asks for the caller's class
(`wex_caller_class_of_pipe()`), which only the server can tell there. `dwm.c` serves every program of the session, containers too, and needs only the user and the session. Each gets
a line that names this function and says why it does not use it.

**Tests.** brokertest, the start pipe's and the token broker's tests have to pass as they are. New: the handed-over pipe in both directions, refused; and a second write by another
program on a connection whose first request was good, refused at that request (brokertest, "handed over"). The token broker: a restricted thread's request on a connection that has
been served is refused, and the program's next one is served (web_core, `test_broker_second_writer`).

## W6: the WEXPROT file

**Today.** The server (`server/wex_protect.c`, `wexprot_find`) and the PAM module (`src/pam_wexprotect/wexprot.c`) each have a reader. They differ in one thing that matters: a
record may hold several "file" protectors. The server takes the first and fails when its check value is wrong; the module tries all. So a file that the module
opens can be closed to the server.

**Proposal.** `include/wine/wex_protect_file.h`, plain C, under the rule of `wex_accounts_map.h` (GPL, never for a DLL of Wine): the constants, and one reader that walks the file
and calls a function for each record and each protector, without allocating. The server's function takes the first "file" protector **whose check value is right**; the
module's fills its structures as now. When two records have the same id, the first counts, for both. The check value is computed for the record that is wanted, not
for every one. HMAC stays with each side (its own code there, libsodium here), since the check value is computed in that function. The two writers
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
2. The numbers of the modes are in a part of that header that PE code can use too (as `WEX_CALLER_CONSTANTS_ONLY` in `wex_caller.h`).
3. The broker and wineboot ask their server: a second field, `boot_mode`, at the end of the reply of `get_elevation_policy`. It fits into the padding of the reply, so its size
   and the protocol number stay. A server from before an update answers 0, normal, and that is true: nobody updates in Safe Mode.
   A request that fails counts as a normal start, so the prompt stays.

**Tests.** `test_safemode.py`, `c7_policy0`; new in the suite: the file owned by a user, or a link, does not take the prompt away.

## W15: clients that wait for ever

**Today.** `dlls/netapi32/wexaccounts.c` and `dlls/msi/syshost.c` read a service's answer without a limit. When the service hangs, so does the program. msi also still
asks for GENERIC_WRITE, which netapi32 no longer does; wexmsiserver's descriptor grants that without the right to make instances.

**Agreed.** Limits, with errors that say how far the call got:

1. netapi32 uses `wex_pipe_connect()` and a transaction with **one** deadline of 60 s for the write and the read together (`wex_pipe_transact()` has the limit for each; it gets a
   variant with a deadline). The helper has 15 s and the wait for the accounts map about 10.
2. `wex_pipe_connect()` waits only while the pipe is busy, and returns at once when it is not there. So the round of about three seconds that netapi32 has today stays around it, for
   a service that is just starting.
3. **1722** (`RPC_S_SERVER_UNAVAILABLE`) until the request is written: nobody was there. **1726** (`RPC_S_CALL_FAILED`) after that: the change may have been carried out. That goes for the
   deadline and for a read that fails, which answers 1722 today. Whoever compares with 1722 is looked at (nusrmgr, oobe, our scripts): after 1726 they read the list again
   and do not repeat the change.
4. In msi only the start gets a limit: 60 s for the answer to the request and 60 s for READY. The frames after it have none, because a custom action may take as long as it likes, and a
   host that dies ends the pipe. A host that becomes ready after the client has given up finds the pipe closed, ends, and runs nothing. How long the start took is logged.
5. OS-145 goes in here too: 15 s for session 0's services to come back before the failure is logged. An install waits once, and its rollback once: the actions after a first
   failure do not wait again.
6. msi goes on asking for GENERIC_WRITE. `wex_pipe_connect()` gives an overlapped handle, and msi's frames need a synchronous one; the service's descriptor grants
   GENERIC_WRITE without the right to make instances, so it does no harm.

The servers stay as they are.

**Tests.** A stand-in for the service that accepts and says nothing: netapi32 answers 1726 after its time, and 1722 when nobody is there. msi's action fails and the install is undone; a
host that comes too late runs nothing.

## Order

W9 and W15 first, since they are small and touch no secret. Then W6. W5 last and alone: it is the one where a mistake lets somebody in.
