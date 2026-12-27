<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# BITS: jobs that belong to their caller and survive a restart (design, 2026-12-27)

Status: design, for review. No code yet. Module: Wine's `dlls/qmgr` (the BITS service), Wine base 98168a1a until batch 1276 is out.

**Sources.** Microsoft's public documentation of BITS, and measurements from outside: one test program of ours that uses only the
documented interfaces, run as an ordinary user on Windows 11 (its BITS calls itself 7.8) and in a plain prefix of our Wine, with a small
web server on the same machine that logs the requests. Nothing here comes from looking into `qmgr.dll` or into Windows' job files, and
the published research on those was not used. "Documented" and "measured" below say which of the two a statement rests on.

**Not part of this.** How a service sees the drive C: of a user's session when each session has its own server (the two-servers design)
is another row and another owner. This document is about identity and place as stock Wine has them, and is tested in a plain prefix.

## What is wrong today

Two of these lose a user's data and should not wait for the rest:

* **Cancel deletes the target.** `Cancel` deletes the local name of every file, also a file that was there before the job. Measured: a
  job that never ran, cancelled, takes the user's old file with it. On Windows the old file stays.
* **An error page is a success.** A status that `hresult_from_http_response` does not know counts as S_OK. Measured with 500: the job is
  TRANSFERRED, and `Complete` puts an empty file in the place of the target.

The others:

* The service does everything as itself. `GetOwner` is a stub, everybody sees and changes everybody's jobs.
* The temporary file is in the service's temp folder, so `Complete` copies between file systems and the disk that fills is another one.
* Jobs exist in memory only.
* One thread runs all jobs, one after the other, and a job's files in the reverse order.
* `JobError` is never called, and `Suspend` is not implemented.

## Windows and ours

D: documented. M: measured. The steps are below.

| Subject | Windows | Ours today | Step |
|---|---|---|---|
| Cancel, a target that existed | stays (M) | deleted (M) | 0 |
| Status codes other than 200 and the nine known ones | error or retry, see "HTTP" (M) | success (M) | 0 |
| Order of the files in a job | as added (D, M) | reversed (M) | 0 |
| A state after `Cancel`, then `Complete` | stays CANCELLED (M) | becomes ACKNOWLEDGED (M) | 0 |
| `GetOwner` | the owner's SID as text (D, M) | E_NOTIMPL | 1 |
| `GetOwnerIntegrityLevel`, `GetOwnerElevationState` | from the owner's token (D, M) | E_NOTIMPL | 1 |
| Who does the file operations | the job's owner (D) | the service (M, by a pipe as the source) | 1 |
| Who calls the callbacks | the job's owner, for identification only (M) | the service (M) | 1 |
| `AddFile`, no right to write in the folder | E_ACCESSDENIED at once (D, M) | S_OK | 1 |
| `AddFile`, folder missing | 0x8007010b at once (M) | S_OK | 1 |
| `AddFile`, relative local name, unknown protocol, empty name | E_INVALIDARG (D, M) | S_OK | 1 |
| Another user's job, or one of a higher integrity level | may not be changed: E_ACCESSDENIED (D, M) | anybody may | 1 |
| `EnumJobs(BG_JOB_ENUM_ALL_USERS)` without administrator rights | E_ACCESSDENIED (D, M) | all jobs | 1 |
| Temporary file: place | beside the target (M) | the service's temp folder | 2 |
| Temporary file: made when | at `AddFile`, empty (M) | when the transfer starts | 2 |
| Temporary file: name, attributes | `BIT*.tmp`, hidden (M) | `BIT*.tmp`, plain | 2 |
| Temporary file: size | the whole size when the transfer starts (M) | grows | 2 |
| Time of the finished file | the server's Last-Modified (M) | now | 2 |
| `Complete` that cannot rename | the error; the job stays TRANSFERRED and `Complete` can be called again (D, M) | BG_S_PARTIAL_COMPLETE, and the job is gone | 2 |
| `Suspend` | stops; `Resume` goes on by a range (D, M) | E_NOTIMPL | 3 |
| An interrupted transfer | TRANSIENT_ERROR, then on from the same byte (M) | ERROR, from the start | 3 |
| Restart of the service or the computer | the jobs go on when the owner is logged on (D) | the jobs are lost | 3 |
| Start type of the service | delayed automatic with jobs, on demand without (D) | on demand | 3 |
| `JobError`, `JobModification`, `FileTransferred` | called (D, M) | only `JobTransferred` | 4 |
| Priority; several foreground jobs at once | yes (D) | accepted and ignored | 4 |
| Default retry delay, no-progress timeout | 600 s, 1209600 s (D, M) | says 30 s, 900 s | 4 |
| Notify command line, proxy, times, error count, error text | yes (D, M) | stubs | 4 |

## Step 0: the two losses of data

Small, apart from the rest, and possible at once: `Cancel` deletes only temporary files; an unknown status is an error; files run in the
order in which they were added; `Complete` changes the state only of a job that may still be completed. Each with a test that fails today.

## Step 1: the job belongs to its caller

**Getting the identity.** `CoImpersonateClient` is the documented way, and it does not work for this: it fails with RPC_E_CALL_COMPLETE
(measured), because Wine's combase makes no server security object for a call. `RpcImpersonateClient(NULL)` works (measured): the thread
that runs the call is the one that received it, since the service is in the multithreaded apartment. The token has the caller's user and
integrity level, not the service's: a caller of low integrity is seen as such. So qmgr uses that, and combase stays as it is. A server
security object in combase would help other services too, but it is a change of its own.

**What is kept.** At `CreateJob` the caller's token is duplicated, and the job keeps it with three values read from it: the SID, the
integrity level and whether it is elevated. If any of this fails, `CreateJob` fails. A job never exists without an owner, and nothing falls
back to the service's identity.

On Windows a caller that allows identification only is enough (documented, measured). Our COM sends no quality of service, so the service
always gets an impersonation token. If that changes one day, `CreateJob` must fail rather than keep a token that cannot open files.

**Using it.** One pair of functions, `job_begin_as_owner` and `job_end_as_owner`, sets and removes the thread's token. All these run
between them: making, writing, renaming and deleting the temporary file, reading a local source, the check of the folder at `AddFile`, and
the calls of the client's callback. If the token cannot be set, the operation fails with that error.

A caller whose token has restricting SIDs cannot create jobs (documented), so `CreateJob` refuses it with E_ACCESSDENIED. Which code Windows
gives is to be measured first.

The network connection itself stays the service's. The proxy settings of the owner come in step 4.

`Complete` renames as the caller, who then owns the file: documented, and it differs from the owner only when an administrator completes
somebody's job. `Cancel` deletes as the owner.

**Who may do what.** Every method that changes a job, and `GetJob`, looks at its caller first:

1. a caller of a lower integrity level than the job's: E_ACCESSDENIED;
2. the same SID: allowed, unless the job was made elevated and the caller is not;
3. an elevated administrator: allowed;
4. everybody else: E_ACCESSDENIED.

One exception, as measured: `GetJob` of one's own job works from a lower integrity level, and only the changes fail. `TakeOwnership`
replaces the token and removes credentials, headers and the command line (documented).

**What a plain prefix can show, and what not.** Wine's server does not check a file against the caller's token there: the Unix
permissions of the one Unix user decide. Measured with five kinds of restricted tokens: all of them may do exactly what the user may. So:

* A job whose target the Unix user may not write fails, with E_ACCESSDENIED, and the test for that is worth having. It does not prove
  the impersonation, because the service would fail in the same way.
* The proof is a source that is a named pipe of the test: its server sees who opens it. Today that is the service at high integrity, even
  for a job of a low-integrity program. After this step it must be the job's owner.
* The callback is the second proof: the client asks who calls it. On Windows that is the owner (measured).

**Open question 1.** Windows refuses `\\.\pipe\...` as a remote name with E_INVALIDARG, and takes `\\localhost\pipe\...`, which our Wine
does not reach. If we refuse the first form too, the proof above is gone. Proposal: accept it, with a comment that says why. After this
step it gives nobody anything: the caller could open the same pipe itself.

## Step 2: the temporary file beside the target

`AddFile` makes it with `GetTempFileNameW(folder, L"BIT", 0, ...)` as the owner, and hides it. That gives Windows' errors for a missing
folder and for one that may not be written, without a check of our own. When the size is known, the file gets it, so that a full disk is
found at the start and not at the end. The end sets the server's time and removes the attribute.

`Complete` is then a rename within one folder. If one fails, its error is returned, the job stays TRANSFERRED, and the files that are
done are marked, so that a second `Complete` goes on with the others.

One consequence to know: a program that adds files and never calls `Cancel` or `Complete` leaves hidden files in the user's folder. So it is
on Windows. With step 3 the job is still there to be cancelled; until then, the service deletes the temporary files of its jobs when it stops.
Therefore step 2 should not ship long before step 3.

## Step 3: jobs that survive

**The store.** A folder of our own, `%ALLUSERSPROFILE%\Microsoft\Network\Downloader\wine-jobs`, with one file for each job, `{job id}.job`.
One file for each job, because then a damaged one costs one job, and a change of one job does not write all of them.

* The folder's descriptor names SYSTEM and the user that the service runs as. Both are needed: with SYSTEM alone the folder gets no Unix
  permissions at all in a plain prefix, and the service itself is locked out (measured).
* Our format: a mark, a version, a length, a checksum, then records of a type, a length and data. A reader skips types that it does not
  know. Every length is checked against the rest of the file, and names against the limits of the interface.
* A file is written under another name, flushed, and renamed over the old one. After a crash there is the old or the new state.
* A file that cannot be read is set aside with a message, and the other jobs load.

**What is in it.** Name, description, type, id, times, state, priority, flags, delays, proxy, command line, the last error and the error
count. The owner's SID, integrity level and elevation. For each file: remote name, local name, temporary file, size, Last-Modified, and how many bytes are
safely on the disk. Not in it: the callback (documented: Windows does not keep it either) and the token, which cannot be kept.

Headers and credentials are kept too, encrypted with `CryptProtectData` (`DPAPI_SECRETS.md`) as the service's user. Windows encrypts headers
on the disk (documented). The folder's permissions keep other users out; the encryption is for copies of the file, such as a backup.

**When it is written.** At each change of a property or of the state. During a transfer every 10 seconds: first the data is flushed, then
the count is written. The count on the disk is thus never larger than what is there, and a crash costs at most 10 seconds of transfer.

**After a start.** The jobs load as they were; CONNECTING and TRANSFERRING become QUEUED. A job runs only with a token of its owner:

1. When the owner's three values are the service's own, its own token is used. In a plain prefix this is the usual case
   (measured: the same user and the same integrity level).
2. Otherwise the job waits in QUEUED until a caller with the same three values calls any method of the service, whose token it then takes.
   This is Windows' rule for an owner who is not logged on (documented), only that we notice the owner later.
3. `WTSQueryUserToken` could give it at the logon already. In this Wine that belongs to the two-servers design, so it is left as a named
   place in the code.

A job must never run with a token that has more rights than the one it was made with. That is why the integrity level and the elevation
are compared too, and not the SID alone.

**The start type.** With jobs in the store the service is set to start with the system, without jobs on demand (documented for Windows).
**Open question 2:** this costs one more process at the start of a machine with an unfinished job, and nothing otherwise. Is that wanted?

**HTTP.** As measured, for each job:

1. HEAD for every file, which gives the sizes. Then GET, file by file, with `If-Unmodified-Since` set to the Last-Modified that HEAD gave.
2. After an interruption the same GET with `Range: bytes=N-LAST`. The answer must be 206 with a `Content-Range` that starts at N and names the
   same total; everything else starts the file again.
3. A server that answers a range with 200: Windows drops the answer and gets the whole file (measured). Ours takes the 200 as the new
   start of the file, which saves one request.
4. 412, the file has changed: the file starts again from the beginning.
5. No Content-Length: Windows tries five times and ends in ERROR, 0x80200013 (measured, and documented as a requirement).

| Answer | Windows' state (measured; error context: remote file) |
|---|---|
| 400, 401, 402, 403, 404, 405, 406, 407, 410, 411, 413, 414, 415, 417, 429, 505 | ERROR, code 0x80190000 + status |
| 416 | ERROR, 0x8020001b |
| 201, 204, 304, 408, 409, 500, 501, 502, 503, 504, 599 | TRANSIENT_ERROR, code 0x80190000 + status |
| 412, six times in a row | TRANSIENT_ERROR, 0x80200024, error context: local file |
| connection ended too early | TRANSIENT_ERROR, 0x8020002e |
| host not found; connection refused | TRANSIENT_ERROR, 0x80072ee7; 0x80072efd |

A server that refuses HEAD with 405 is an ERROR on Windows, although GET would work.

**Open question 3.** Today our service downloads from servers without Content-Length or without HEAD, and Windows does not. Parity says to
fail in the same way. A program written for Windows cannot depend on the difference, so the proposal is parity.

TRANSIENT_ERROR needs the retry delay, so that property comes with this step and not with the next.

## Step 4: the stubs

In the order in which programs need them:

1. `JobError`, `JobModification`, `FileTransferred`, and a callback that is set after the event (measured: it is called at once).
2. Priority with checks (above 3: E_NOTIMPL). Foreground jobs run beside each other, up to four of ours at a time, and one background job.
3. The no-progress timeout, the error count (measured: it also counts retries and is not reset) and `GetTimes`.
4. The command line, run as the user who set it, with a zero exit code as success and otherwise again after the retry delay (documented). Not for
   the service accounts (documented).
5. Proxy settings: the service's connection uses those of the owner by default, or the job's.
6. Error texts. Ours, not Windows' wording: from the system's message table where there is one, and short sentences for BITS' own codes. An
   unknown code gives an error (measured: 0x8007013d).
7. Names and limits: `SetDisplayName`, 256 characters, NULL; 60 jobs for each user, 300 for the machine, 200 files for each job (documented; administrators
   are exempt from the limits for users).

Left out, and still E_NOTIMPL: uploads, peer caching, file ranges, client certificates, helper tokens. A stub that returns S_OK and does nothing is
worse than an error, so `AddFileWithRanges` and `ReplaceRemotePrefix` change from S_OK to E_NOTIMPL until they work.

## Tests

In `dlls/qmgr/tests`, 64 and 32 bit, valid on Windows too wherever Windows can show the same:

* `job.c`: the old target after `Cancel`; the order of the files; the owner; the table of errors of `AddFile`; `Complete` with the target in use, then again.
* `http.c`, new: a web server in the test itself, a thread on 127.0.0.1. All status codes of the table, an interruption with and without ranges,
  a changed file, no length, the order of the requests.
* `identity.c`, new: the test starts itself with a low-integrity token. The pipe, the callback, the changes of another's job.
* Restart: the test stops and starts the service in the middle of a transfer and compares the file and the ranges that the server saw. Only where the
  test may do that; on Windows it is skipped without administrator rights.
* The store: damaged, cut and empty files, one of an unknown version, and one with a length that is too large. Those run against the
  reading function with files that the test makes.

**Not measured**, and therefore from the documentation only: everything about a restart on Windows (it needs administrator rights), jobs of several
users, elevated jobs, HTTPS, authentication and proxies. Where a step depends on one of these, it is measured first or marked in the code.

## Size and order

Each step is a commit series of its own with its tests, and each can ship alone, except that 2 and 3 belong close together. Changes are in
`dlls/qmgr` only: the service sets its start type itself. Each step gets its entry in `STOCK_CHANGES.md`.
