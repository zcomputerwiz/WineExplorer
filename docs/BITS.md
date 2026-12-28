<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# BITS: jobs that belong to their caller and survive a restart (design, 2026-12-27)

Status: design, reviewed on 2026-12-27. Steps 0, 2 and 3 are written (Wine branches `claude/bits-step0`, `claude/bits-step2`, `claude/bits-step3`,
`STOCK_CHANGES.md`); 2 and 3 ship together. Step 1 waits for X0's note, step 4 is open. The reviewer has agreed to steps 1 to 3, within
"What comes from X0's note". Module: Wine's `dlls/qmgr` (the BITS service), Wine base 98168a1a until batch 1276 is out.

**Sources.** Microsoft's public documentation of BITS, and measurements from outside: one test program of ours that uses only the
documented interfaces, run as an ordinary user on Windows 11 (its BITS calls itself 7.8) and in a plain prefix of our Wine, with a small
web server on the same machine that logs the requests. Nothing here comes from looking into `qmgr.dll` or into Windows' job files, and
the published research on those was not used. "Documented" and "measured" below say which of the two a statement rests on.

**Not part of this.** How a service sees the drive C: of a user's session when each session has its own server (the two-servers design)
is another row and another owner. This document is about identity and place as stock Wine has them, and is tested in a plain prefix.

## What comes from X0's note

X0 writes one design for how the programs of a user's session reach the services of session 0 (Schedule, BITS, MSIServer), and with whose rights. This
document has no mechanism of its own for the following three; where it needs one, it says "from X0's note". What stands here about them is what BITS needs and
what was measured, not a decision.

| Needed | For | Where |
|---|---|---|
| Who the caller is, and a way to do something with that caller's rights, now and after a restart | the job's owner; who may change a job; every file operation in a user's folder; the callback | step 1; step 2, "as the owner"; step 3, "After a start" |
| How a program of a session reaches the service | nothing in the code of `qmgr`; it decides whose calls arrive | step 1 |
| Whether the service runs once for the machine or once for each session | which store it has, whose jobs are in it, when the service starts | step 3, "One store" and "The start type" |

What does not wait: the temporary file beside the target, the folder's identity, the store's files and their reader, the transfer with ranges and retries, and
the callbacks. Their file operations go through one function, which does them as the service until X0's note says how to do them as the owner.

## What was wrong before step 0

These lose a user's data and did not wait for the rest (B424):

* **Cancel deletes the target.** `Cancel` deletes the local name of every file, also a file that was there before the job. Measured: a
  job that never ran, cancelled, takes the user's old file with it. On Windows the old file stays.
* **An error page is a success.** A status that `hresult_from_http_response` does not know counts as S_OK. Measured with 500: the job is
  TRANSFERRED, and `Complete` puts an empty file in the place of the target.
* **A part of a file is a success.** When the connection ends in the middle, the part that has arrived is the file. Measured with 1000000 of 3000000
  bytes. The same holds for a 206 that names a part, though no range was asked for.

The others:

* The service does everything as itself. `GetOwner` is a stub, everybody sees and changes everybody's jobs.
* The temporary file is in the service's temp folder, so `Complete` copies between file systems and the disk that fills is another one.
* Jobs exist in memory only.
* One thread runs all jobs, one after the other, and a job's files in the reverse order.
* `JobError` is never called, and `Suspend` is not implemented.

## Windows and ours

D: documented. M: measured. The steps are below.

| Subject | Windows | Ours before step 0 | Step |
|---|---|---|---|
| Cancel, a target that existed | stays (M) | deleted (M) | 0 |
| Status codes other than 200 and the nine known ones | error or retry, see "HTTP" (M) | success (M) | 0 |
| A connection that ends before the size | see "HTTP" (M) | success (M) | 0 |
| 206, though no range was asked for | good when `Content-Range` is the whole file; else 0x8020001b, without one 0x80200013 (M) | success (M) | 0 |
| Order of the files in a job | as added (D, M) | reversed (M) | 0 |
| A state after `Cancel`, then `Complete` | stays CANCELLED (M) | becomes ACKNOWLEDGED (M) | 0 |
| `GetOwner` | the owner's SID as text (D, M) | E_NOTIMPL | 1 |
| `GetOwnerIntegrityLevel`, `GetOwnerElevationState` | from the owner's token (D, M) | E_NOTIMPL | 1 |
| Who does the file operations | the job's owner (D) | the service (M, by a pipe as the source) | 1 |
| Who calls the callbacks | the job's owner, for identification only (M) | the service (M) | 1 |
| `AddFile`, no right to write in the folder; a target that is read-only | E_ACCESSDENIED at once (D, M) | S_OK | 2 |
| `AddFile`, folder missing | 0x8007010b at once (M) | S_OK | 2 |
| `AddFile`, relative local name, unknown protocol, empty name | E_INVALIDARG (D, M) | S_OK | 2 |
| `AddFile`, target open in any program, whatever it shares | 0x80070020 (M) | S_OK | 2 |
| `AddFileSet` with one bad file | nothing is added (M) | the files before it | 2 |
| `AddFile` to a job that is TRANSFERRED | the job goes on by itself (M) | nothing happens | 2 |
| Attributes of a local source | the target has them (M) | the same, by the copy | 2 |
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
| `JobError` | called (D, M) | never | 0 |
| `BG_NOTIFY_DISABLE` | no call at all (D, M) | ignored | 0 |
| `JobModification`, `FileTransferred` | called (D, M) | never | 4 |
| Priority; several foreground jobs at once | yes (D) | accepted and ignored | 4 |
| Default retry delay, no-progress timeout | 600 s, 1209600 s (D, M) | says 30 s, 900 s | 4 |
| Notify command line, proxy, times, error count, error text | yes (D, M) | stubs | 4 |

## Step 0: the losses of data (done)

`Cancel` deletes only temporary files; every status that is not the file is an error, and so is a transfer that ends before the size; files run in
the order in which they were added; `Complete` changes the state only of a job that may still be completed; every failure has its error, and `JobError`
tells the client. Each has a test that failed before and
passes on Windows 11. What Windows tries again by itself (TRANSIENT_ERROR) ends in ERROR until step 3; the tests mark that as to do.

## Step 1: the job belongs to its caller (the mechanism: from X0's note)

**Getting the identity.** `CoImpersonateClient` is the documented way, and it does not work for this: it fails with RPC_E_CALL_COMPLETE
(measured), because Wine's combase makes no server security object for a call. `RpcImpersonateClient(NULL)` works (measured): the thread
that runs the call is the one that received it, since the service is in the multithreaded apartment. The token has the caller's user and
integrity level, not the service's: a caller of low integrity is seen as such. So qmgr uses that, and combase stays as it is. A server
security object in combase would help other services too, but it is a change of its own.

**What is kept.** At `CreateJob` the caller's token is duplicated, and the job keeps it with the values read from it: the SID, the
integrity level and whether it is elevated; and a fourth, the SID of the AppContainer, when there is one. If any of this fails, `CreateJob` fails. A job never exists without an owner, and nothing falls
back to the service's identity.

On Windows a caller that allows identification only is enough (documented, measured). Our COM sends no quality of service, so the service
always gets an impersonation token. `CreateJob` checks the token's level all the same, and fails with a token that cannot open files.

**Using it.** One small function in a file of its own, `owner.c`, does something as the job's owner: it sets the thread's token, calls what it was
given, and removes the token. All these go through it: making, writing, renaming and deleting the temporary file, reading a local source, the check of the folder at `AddFile`, and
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
* The function in `owner.c` is proved by itself: the test builds that file and calls it with a pipe of its own, whose server sees who opens it.
* In the running service the callback shows it: the client asks who calls. On Windows that is the owner (measured); today it is the service at high
  integrity, also for a job of a low-integrity program.
* The proof with the rights of files comes later, in the test with two users.

**Decided:** `\\.\pipe\...` as a remote name is refused with E_INVALIDARG, as on Windows (measured).

**The folder.** `AddFile` keeps the identity of the target's folder (volume and file id). `Complete` opens the folder, refuses when it is another one, and
renames below that open handle, not by the path a second time. Whether our `NtSetInformationFile` renames below a handle is to be checked before the code.

## Step 2: the temporary file beside the target (written, Wine branch `claude/bits-step2`)

`AddFile` makes it with `GetTempFileNameW(folder, L"BIT", 0, ...)` as the owner, and hides it. That gives Windows' errors for a missing
folder and for one that may not be written, without a check of our own. When the size is known, the file gets it, so that a full disk is
found at the start and not at the end. The end sets the server's time and removes the attribute.

`Complete` is then a rename within one folder. If one fails, its error is returned, the job stays TRANSFERRED, and the files that are
done are marked, so that a second `Complete` goes on with the others.

One consequence to know: a program that adds files and never calls `Cancel` or `Complete` leaves hidden files in the user's folder. So it is
on Windows. With step 3 the job is still there to be cancelled; until then, the service deletes the temporary files of its jobs when it stops.
Therefore steps 2 and 3 ship together. Another reason is a crash: only with the store are the temporary files known afterwards. An empty hidden file that
stays after a crash in the middle of `AddFile` is accepted.

**As it was written.** All of it is in `local.c`, and every access to a file of a job goes through one function there, `as_owner()`, which does it as
the service until X0's note says how to do it as the owner. The rename is `NtSetInformationFile` with the handle of the folder, which works in our Wine.
A folder that the Unix user may not write is refused at `AddFile`; this was tried by hand, as an ordinary user.

* The worker begins a file only with the lock of the job, and `Cancel` and `Complete` hold that lock while they work on the files. This was
  tried with a load test: six threads that cancel, complete, resume and add at any moment, some 5900 jobs, with the client in both widths, and with clients that
  are killed. No error, no file left over, except those of the dead clients' jobs, which `net stop` removes.
* A full disk is found by the free space, because the size alone takes no room on a Unix disk.
* A stop of the service ends the transfer at once and does not wait for the file. Without a store it cancels all jobs.
* `%20` in a `file:` address stays as it is, as on Windows (measured).
* `Complete` finds the folder by its identity, but our server renames by the name that it kept of the open folder. A folder that a Linux program
  moves in that very moment is not covered. Accepted.
* The temporary file is known by its file id, too. Windows goes by the name alone: a file of somebody else that has the name now is written to, given out
  as the target and deleted (measured). There we do not follow: that file stays as it is. Before the transfer a new temporary file is made;
  after it `Complete` answers 0x80070002.
* `Cancel` and `Complete` at the same moment: one of them finishes the job, the other one gets BG_E_INVALID_STATE.
* Our `SetFileTime` takes away the attributes of a file (B429), so qmgr sets both together. That goes when B429 is cured.

## Step 3: jobs that survive (written, Wine branch `claude/bits-step3`)

"As it was written" at the end of this step says where the code differs from the design here.

**To take along from step 2 and its review:**

* A temporary file that cannot be made is TRANSIENT_ERROR, 0x80070003, when the folder is gone, and ERROR, 0x80070005, when the folder may not be
  written; both after four quick attempts (measured).
* A source that is in use is TRANSIENT_ERROR, 0x80070020, after four; a folder as the source is ERROR, 0x80070005 (measured).
* After a cancel WinHTTP's thread stays in its read until content comes, the server closes, or its own limit ends it. Many cancelled jobs on
  slow servers hold as many threads. The same would hold for `Suspend`.
* The stop must then keep the jobs, and no longer cancel them.
* A job and its files hold references to each other, so a finished job is never freed. That is stock Wine's; with jobs that outlive the service it counts.
* A server without ranges: Windows refuses a file of 3 GB with BG_E_INSUFFICIENT_RANGE_SUPPORT and takes one of 1 GB (measured; the limit between
  them is not).
* How the jobs are divided between two instances of the service, if there are two, is not decided: by the owner alone is not enough, the
  folder of the target counts too (the reviewer). From X0's note; the store must not rule it out.

**One store for one instance of the service**, never one folder for several. One function names the folder:

* in a plain prefix `%ALLUSERSPROFILE%\Microsoft\Network\Downloader\wine-jobs`;
* in a user's session a folder below that user's own profile.

A lock file is held while the service runs, so that a second instance never loads the store. An instance that finds the lock taken runs without a store and
says so in the log: its jobs work, and are lost when it ends. The lock guards the files of the store only; whether there is a second instance at all
is from X0's note.

**Whose jobs a session's store keeps.** Only those of an owner who is not elevated, at medium integrity or below. A file that claims more is set aside at
loading. Jobs of elevated owners and of SYSTEM are lost at a restart, as today, until they live in the machine's own instance.

**The files.** One for each job, `{job id}.job`. One file for each job, because then a damaged one costs one job, and a change of one job does not write all of them.

* In a plain prefix the folder's descriptor names SYSTEM and the user that the service runs as. Both are needed: with SYSTEM alone the folder gets no Unix
  permissions at all in a plain prefix, and the service itself is locked out (measured).
* Our format: a mark, a version, a length, a checksum, then records of a type, a length and data. A reader skips types that it does not
  know. Every length is checked against the rest of the file, and names against the limits of the interface.
* A file is written under another name, flushed, and renamed over the old one. After a crash there is the old or the new state.
* A file that cannot be read is set aside with a message, and the other jobs load.

**What is in it.** Name, description, type, id, times, state, priority, flags, delays, proxy, command line, the last error and the error
count. The owner's four values. For each file: the identity of the target's folder, remote name, local name, temporary file, size, Last-Modified, and how many bytes are
safely on the disk. Not in it: the callback (documented: Windows does not keep it either) and the token, which cannot be kept.

Headers and credentials are kept too, encrypted with `CryptProtectData` (`DPAPI_SECRETS.md`) as the service's user. Windows encrypts headers
on the disk (documented). The folder's permissions keep other users out; the encryption is for copies of the file, such as a backup.

**When it is written.** At each change of a property or of the state. During a transfer every 10 seconds: first the data is flushed, then
the count is written. The count on the disk is thus never larger than what is there, and a crash costs at most 10 seconds of transfer. The data is
flushed before TRANSFERRED is written, too.

Only the count tells how much of a temporary file is good, not the size of the file, which is the whole size from the start. The reader of the store says so, too.

**`Complete` and `Cancel` in the store.**

* Before its first rename `Complete` writes "completing", with the identity (file id and size) of each temporary file. After a crash each file is judged
  by itself: the temporary file is there: it is renamed; it is gone and the target has that identity: done; anything else: an error for that file.
* `Cancel` writes the state first, then deletes the temporary files, then the job's file. A job that is loaded as cancelled goes on being removed.

**After a start.** The jobs load as they were; CONNECTING and TRANSFERRING become QUEUED. A job runs only with a token of its owner (from
X0's note; this is what BITS needs of it):

1. When the owner's four values are the service's own, its own token is used. In a plain prefix this is the usual case
   (measured: the same user and the same integrity level).
2. Otherwise the job waits in QUEUED until a caller with the same four values calls any method of the service, whose token it then takes.
   This is Windows' rule for an owner who is not logged on (documented), only that we notice the owner later.
3. `WTSQueryUserToken` could give it at the logon already. In this Wine that belongs to the two-servers design, so it is left as a named
   place in the code.

A job must never run with a token that has more rights than the one it was made with. That is why all four values are compared, and not the SID alone.

* The owner is logged off: the job waits.
* The owner has lost rights since: the job runs with the new token, so with today's rights.
* The owner is gone: the job is cancelled after a time without activity, 90 days as on Windows (documented), with the same policy to change it.

**The start type.** With jobs in the store the service is set to start with the system, without jobs on demand (documented for Windows).
**Decided:** in a plain prefix as on Windows, back to demand when the last job is gone.

**A later step:** in a user's session the start type is not one value for everybody. There the start of the session looks into that session's store.

**HTTP.** As measured, for each job:

1. HEAD for every file, which gives the sizes. Then GET, file by file, with `If-Unmodified-Since` set to the Last-Modified that HEAD gave.
2. After an interruption the same GET with `Range: bytes=N-LAST`. When N is the size already, the file is finished and nothing is asked for: such a range
   would be answered with 416. A file whose server gave no Last-Modified has nothing to check a continuation with, and starts again. The answer must be 206 with a `Content-Range` that starts at N and names the
   same total; everything else starts the file again.
3. A server that answers a range with 200: Windows drops the answer and gets the whole file (measured). Ours takes the 200 as the new
   start of the file, which saves one request.
4. 412, the file has changed: the file starts again from the beginning.
5. No Content-Length in the answer to HEAD: Windows asks with GET and `Range: bytes=0-2147483646` and takes the size from that answer. When that one doesn't
   tell it either (chunked, or no length at all), it asks five times and ends in ERROR, 0x80200011 (measured again on 2026-12-28; an earlier version of this line had another code).

| Answer | Windows' state (measured; error context: remote file) |
|---|---|
| 400, 401, 402, 403, 404, 405, 406, 407, 410, 411, 413, 414, 415, 417, 429, 505 | ERROR, code 0x80190000 + status |
| 416 | ERROR, 0x8020001b |
| 201, 204, 304, 408, 409, 500, 501, 502, 503, 504, 599 | TRANSIENT_ERROR, code 0x80190000 + status |
| 412, six times in a row | TRANSIENT_ERROR, 0x80200024, error context: local file |
| connection ended too early, or fewer chunks than the Content-Length says | TRANSIENT_ERROR, 0x8020002e |
| host not found; connection refused | TRANSIENT_ERROR, 0x80072ee7; 0x80072efd |
| a local source that is not there | TRANSIENT_ERROR, 0x80070002, error context: local file |

A server that refuses HEAD with 405 is an ERROR on Windows, although GET would work.

**Decided:** today our service downloads from servers without Content-Length or without HEAD. It will fail as Windows does, with the same codes, since
programs react to them and get the file in another way. **A later step:** `BITS_JOB_PROPERTY_DYNAMIC_CONTENT` of Windows 10, for a program that wants such a file.

TRANSIENT_ERROR needs the retry delay, so that property comes with this step and not with the next.

**As it was written.** The store is `store.c`, the rest is in `job.c`, `file.c`, `qmgr.c` and `service.c`.

*The transfer (measured on Windows 11, then written; ours is the same unless it says otherwise):*

* The retry delay is 600 seconds, and at least 5; the no-progress timeout is 14 days. A new delay counts for a wait that has begun. With a timeout of 0
  the first transient error is final. When the timeout is over, the job goes to ERROR without another attempt.
* `Suspend` works in every state but the final ones and clears the error; `Resume` keeps an old error until the job has succeeded. A job that was TRANSFERRED is
  so again after `Suspend` and `Resume`, with a second `JobTransferred`. The bytes that have arrived count on.
* A GET that brings nothing is tried four times at once, then once after each delay. A HEAD that fails is tried once.
* `BG_FILE_PROGRESS.Completed` is FALSE until `Complete`. The error count goes on over the life of the job.
* Different on purpose: without a Last-Modified Windows goes on with a range, ours starts the file again, since nothing tells whether it is the same file. A wrong
  range is an ERROR on Windows; ours starts again. A file that changes all the time is given up after 4 requests, on Windows after 6.

*The store:*

* The folder is `%ALLUSERSPROFILE%\Microsoft\Network\Downloader\wine-jobs`, for every instance; a session's own folder is from X0's note. One function names it.
* **Who made the folder counts.** `ProgramData` is open to every user. A job that somebody plants in the store would run with the rights of the service, so every
  folder below `ProgramData` on the way must belong to the service's user, SYSTEM or the Administrators. Otherwise there is no store, with a message in the log. On an
  installed system setup makes `ProgramData\Microsoft` and gives it to `wexadmins`, which is the Administrators here (by reading, not tried). To check there: a machine
  root whose setup had no `wexadmins` account leaves that folder to root, whom our server does not tell from a stranger, and then jobs are not kept.
* The folders on the way stay open, without the right to rename or delete them, as long as the store is used. Each is opened below the handle of the one before
  it, and every file of the store below the handle of `wine-jobs` (the reviewer's S1).
* A `wine-jobs` that lets others in gets its rights again. One that does not is left alone: a new folder is made with the umask, which takes the right to write from the
  Unix group, and setting the same descriptor later gives it back (seen: 750 became 770). The owner of each job's file is checked like that of the folders, for
  what somebody has put there while the folder was open.
* The lock is a range lock, which our server makes with a lock of Unix. It holds between two servers that share the folder; a share mode does not. Tried with two prefixes.
* Folder and files are for the service's user. Our server gives its Unix group the same rights to read as the user, as with every private file. Such a group can read
  names and addresses; headers and credentials are encrypted. That is right for the machine's store, whose group is that of the elevated administrators. **A store in a
  user's profile (X0's note) needs a folder for the user alone** (the reviewer's D2): others may share the group, and an address can carry a key. When they cannot be encrypted, the job is stored without them, with a message.
* **Step 1 must raise `STORE_VERSION` and must not run files of version 1** (the reviewer's D1). In version 1 every job has the identity of the service as its owner,
  since the service does everything as itself. Read as the caller's identity it would make them jobs of SYSTEM.
* A job of another owner, one that cannot be read, and a file of a later version stay where they are, with a message; they are not set aside. Only a damaged file becomes `.bad`. Such a job
  is not visible until its owner's identity is the service's; the waiting in QUEUED needs X0's note.
* A target's folder that has another identity after the start is taken as it is now: not every file system keeps its numbers. The temporary file must still be the
  one with the known id, else the file starts from the beginning.
* The count on the disk never belongs to another version of the source: it goes to 0 before a new size or time is noted.
* A finished file is noted at most once a second, so that a job of a thousand small files does not write the store a thousand times.
* A job without activity is given up after 90 days, or `JobInactivityTimeout` of the policy; looked at each hour. That goes by the
  clock: a computer that starts with a date far in the past and then gets the right one gives up the jobs that it made or changed in between.
* `CreateJob` takes downloads only. Every other type is E_NOTIMPL, which is Windows' answer to a type that it does not know (measured); Windows takes the two
  types of upload.
* The start type goes back to "on demand" one minute after the last job, for programs that make one job after the other.
* When the service stops, its class object is taken back first, so that a new client starts the service again. For a service that was killed nobody does
  that: rpcss gave the dead object to every client from then on, and BITS could not be used until rpcss ended. Changed in rpcss (`STOCK_CHANGES.md`).

*What was tried*, beside the module tests (which stop and kill the service in the middle of a transfer):

| Test | Result |
|---|---|
| Service killed (SIGKILL) in `Complete` between two renames, 22 times, jobs of 250 to 300 files | each time all targets complete and right, no temporary file, no job |
| Killed in the middle of `Cancel`, 22 times | nothing left |
| Killed four times during each of 22 transfers | every file complete and right |
| Killed while jobs are made, 32 times | at most one empty temporary file stays each time: the crash in the middle of `AddFile` that step 2 accepts |
| 18000 damaged store files, most with a right checksum, so that they reach the reader | no crash; every case with a known answer right |
| Stop, then a client at once, 25 times | always served |
| Stop and three clients in the same moment, 25 times | 11 of 75 get an error of RPC or COM. Not solved: they had the old service, or asked while it was ending |
| 1000 jobs in the store | the service starts in 0.24 seconds |
| Cost | 2.5 ms for each `AddFile`; nothing measurable for the transfer and for `Complete` |

| HTTPS, a public server with a good certificate | downloaded, the same content as with curl, 64 and 32 bit |
| HTTPS, a certificate that nobody knows | refused: ERROR, 0x80072f7d. With `claude/winhttp-certificate-reason` (B432) and `claude/bits-certificate-reason` 0x80072f0d, as on Windows |
| HTTPS, ten other faults of a certificate or of the handshake, with these two branches | the error and the state (ERROR or another attempt later) are Windows' |

**Not tried:** a computer that loses its power (only the order was looked at: the content is flushed before the store tells of it), an installed image, a real program that
updates itself, and how Windows behaves over a restart of its service, which needs administrator rights.

**`SetSecurityFlags`** (Wine branch `claude/bits-security-flags`, measured on Windows 11, 26300): the flags of a job allow a fault of the certificate, ask whether
it is revoked, and say what happens with redirects.

* The first reason in this order is the error of the job: unknown issuer (0x80072f0d), name (0x80072f06), date (0x80072f05), revoked (0x80072f8a), not known whether it is
  revoked (0x80072f19), usage. This is not the order of the `WinHttpRequest` object, which has the usage first.
* A certificate whose only fault is the usage ends in an error here. On Windows such a job stayed QUEUED or CONNECTING without an error for as long as we watched (110 seconds).
* Who asks for revoked certificates and allows an unknown issuer gets 0x80072f19, unless the certificate signed itself: nobody trustworthy could say it.
* Redirects are followed, except from `https:` to `http:`, which is an error (0x8019012e for a 302) that is tried again later. A job that refuses all redirects ends with the same code at once.
  Too many of them: 0x80072f7c, tried again later.
* A job that wants to be told of redirects has the new address as its `RemoteName`, also when the server there answers with an error or not at all.
  **Meant difference, on the strict side:** only for a job with this flag Windows notes the address also when it has just refused to go from `https:` to `http:`. The job is in the state of an error that passes (0x8019012e), and its next attempt, by itself after the retry delay or by `Resume`, takes the file from the `http:` address, without the flag that allows this step (measured; without the flag for the notice every attempt asks the `https:` address and fails). We keep the old address, because by Microsoft's documentation the program has to allow the step. So a job that asks to be told of redirects, doesn't allow `http:` and is sent there anyway gets its file on Windows with the second attempt, and here not before the server stops doing that.
* Flags that an earlier version stored without looking at them are dropped when a job is loaded, and headers and credentials can be changed while the job connects.
* Flags that Windows does not know are refused with E_NOTIMPL, and a finished job with BG_E_INVALID_STATE.
* Of several kinds of credentials Windows takes the first in the server's order that the job has, ours takes the strongest.

**A server that does not tell the size in its answer to HEAD** (B436, seen with example.com; measured on Windows 11, then written). The job asks for the file all the same, with
`Range: bytes=0-2147483646`, and with `If-Unmodified-Since` when HEAD gave a time:

| Answer to GET | The job |
| --- | --- |
| 200 with a Content-Length, or 206 with the size in its `Content-Range` | has its file |
| 206 with an unknown size (`*`), or with less than was asked for | ERROR, 0x8020001b |
| chunked, no length at all, or 416 | ERROR, 0x80200011 |
| another status, such as 404 | the error of that status |

A file of 2 GiB or more is asked for again when its size is known. Windows asks four or five times before one of these errors, we ask once. A status other than 200 for HEAD itself
is still the job's error, on Windows and here.

### On an installed machine

**What to expect first.** `services.exe` runs BITS in every session, as the session's user (`default_session_service`). That user may not make
folders in `ProgramData\Microsoft` (on batch 1276 it belongs to the account of the administrators' files, mode 2775), so in a user's session jobs are not kept over the end
of the service yet; X0's note decides where theirs go. Only
the BITS of session 0 can have the machine's store. So the first test below is for session 0. As a user its `start` should end with "The service has no store".

`scripts/bits_image_probe.c` (its head says how to build it) and `scripts/bits-image-server.py`. The server runs on another machine, here HOST. FOLDER is a folder that
session 0's account may write, on a disk that keeps its content.

*A power cut in the middle of a job:*

1. On HOST: `python3 bits-image-server.py 8393`. It shows every request.
2. In the machine, as root: `wex-s0-run bits_image_probe.exe start http://HOST:8393/file 'FOLDER'`. After 25 seconds it says "CUT THE POWER NOW"; there are 90 seconds for that.
   Take the power away, no shutdown.
3. After the start, as root: `wex-s0-run bits_image_probe.exe after`.

Expected: the job is there; the server shows `GET /file?1 Range: bytes=N-39999999`, with N at most some 10 million below the count that `start` showed last; then `?2` and `?3`
without a range; three files "right", `PASS`, exit code 0. Without the range the program still passes, but the store has lost the position: please tell. With
"FAIL: the job is gone", the names in `C:\ProgramData\Microsoft\Network\Downloader\wine-jobs` and session 0's log are what is needed. The files `bits-image-1.bin` to
`-3.bin` can be deleted then.

*HTTPS, as an ordinary user and in session 0:* `bits_image_probe.exe get https://deb.debian.org/debian/dists/stable/Release 'FOLDER\Release'`. Expected: TRANSFERRED within
seconds, `PASS`, and the file is the same as `curl` gets. With `bits-image-server.py 8394 --cert CERT --key KEY` and a certificate that the machine does not know:
ERROR, 0x80072f7d or, with the two branches of B432, 0x80072f0d, and no file.

Both were tried in a plain prefix, 64 and 32 bit; in the place of the power everything of Wine was killed at once. The range began at 18501632, with 23097344 bytes there before.

## Step 4: the stubs

In the order in which programs need them:

1. `JobModification`, `FileTransferred`, and a callback that is set after the event (measured: it is called at once).
2. More than one job at a time, by priority and then by age, and the callbacks apart from the transfers: today one thread does it all, and takes the newest
   job first (OS-176). Priority with checks (above 3: E_NOTIMPL). Foreground jobs run beside each other, up to four of ours at a time, and one background job.
3. Done with step 3: the no-progress timeout, the error count and `GetTimes`. Open: a user agent (measured: Windows sends "Microsoft BITS/7.8", ours none).
4. The command line, run as the user who set it, with a zero exit code as success and otherwise again after the retry delay (documented). Not for
   the service accounts (documented).
5. Proxy settings: the service's connection uses those of the owner by default, or the job's.
6. Error texts. Ours, not Windows' wording: from the system's message table where there is one, and short sentences for BITS' own codes. An
   unknown code gives an error (measured: 0x8007013d).
7. Names and limits: `SetDisplayName`, 256 characters, NULL; 60 jobs for each user, 300 for the machine, 200 files for each job (documented; administrators
   are exempt from the limits for users).

Left out, and still E_NOTIMPL: uploads, peer caching, client certificates, helper tokens. A stub that returns S_OK and does nothing is
worse than an error, so `ReplaceRemotePrefix` changes from S_OK to E_NOTIMPL until it works. `AddFileWithRanges` works since B440:

### Ranges of a file (B440, measured on Windows 11, then written)

`IBackgroundCopyJob3::AddFileWithRanges` said S_OK and added nothing, so `Resume` found an empty job.

* The local file has the ranges one behind the other, in the order in which the program gave them, not in that of the remote file.
* Checked in this order: a range whose end does not fit into 64 bits (0x8020002b), ranges that overlap (0x8020002c), then the names. A local source is
  E_INVALIDARG. No range at all is S_OK, and nothing is added. An empty range is good, but not inside another one; so is nothing behind a range up to the end of the file.
* `GetFileRanges` gives them back as they were given; for a file without ranges it is S_FALSE, with none.
* `BytesTotal` is the sum of the ranges from the beginning, or unknown until the size of the file is known when one goes up to the end.
* HEAD comes first, as for a whole file. One range that is the whole file is asked for without `Range`.

| The server | The job |
| --- | --- |
| a range begins or ends behind the end of the file | ERROR, 0x8020002b |
| the size is unknown, and a range up to the end begins behind it | ERROR, 0x80200011 |
| answers with 200 and the whole file | good when that is what was wanted, else ERROR, 0x80200013 |
| 206 without a `Content-Range` | ERROR, 0x80200013 |
| 206 with another range, or a shorter one | ERROR, 0x8020001b |

Different from Windows, with the same result for the program: Windows asks for all ranges in one request first, and for one after the other when the server doesn't
do that; ours always asks for one after the other, and takes neighbours together. The ranges are in the store as a record of their own, so a stopped service goes on
in the middle of a range. A version of the service from before B440 skips that record and would get the whole file: do not go back to one with such jobs in the store.

## Tests

In `dlls/qmgr/tests`, 64 and 32 bit, valid on Windows too wherever Windows can show the same:

* `job.c`: the old target after `Cancel`; the order of the files; the owner; the table of errors of `AddFile`; `Complete` with the target in use, then again.
* `local.c`, new: the names, the temporary file, the target in use, `Complete` again, and a folder that is changed under the job.
* `http.c`, new: a web server in the test itself, a thread on 127.0.0.1. All status codes of the table, an interruption with and without ranges,
  a changed file, no length, the order of the requests.
* `identity.c`, new: the test starts itself with a low-integrity token. `owner.c` with a pipe, the callback, the changes of another's job.
* Restart: the test stops and starts the service in the middle of a transfer and compares the file and the ranges that the server saw. Only where the
  test may do that; on Windows it is skipped without administrator rights.
* A crash in `Complete` and in `Cancel`: the reader gets a store and files in each of the states between, made by the test. And once for real: the
  service is killed between two renames.
* The store: damaged, cut and empty files, one of an unknown version, and one with a length that is too large. Those run against the
  reading function with files that the test makes.

**Not measured**, and therefore from the documentation only: everything about a restart on Windows (it needs administrator rights), jobs of several
users, elevated jobs, HTTPS, authentication and proxies. Where a step depends on one of these, it is measured first or marked in the code.

## Size and order

Each step is a commit series of its own with its tests, and each can ship alone, except that 2 and 3 ship together. Changes are in
`dlls/qmgr`, and for step 3 a small one in `programs/rpcss`: the service sets its start type itself. Each step gets its entry in `STOCK_CHANGES.md`.
