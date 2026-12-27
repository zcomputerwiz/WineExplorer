<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# One secret per user and one per machine for CryptProtectData (BXSRV-12 design note)

Status: **shipped in batch 1273**, 2026-12-25 (WE 3328c4095, Wine f0ba712a), all steps of 4.9.8 together (O7). The owner chose O1 (b),
password binding, O5 (c), recovery through the domain's backup key, and O6 (a). The design and each step have the Session 0
reviewer's GO; the review history is at the end. Sections that say "today", "plan" or "before the review" are from their time. What is
left: the old machine key sets (BXSRV-43), the password dialog of User Accounts (4.8.5), and a child domain, which was not
tried (4.9.12, M6). The design was written on Wine development 8a4efed1 and WE master 2788fb9e.
Facts about our system are cited from our own docs and code; Windows behaviour is from Microsoft's public
documentation and from our own probe's black-box measurements on test data it made itself (section 8).

## 1. Before batch 1273

`dlls/crypt32/protectdata.c` (`load_encryption_key`, development line 705) hashes `GetUserNameA`, a constant string in
the source, the 16-byte salt stored in the blob and the caller's optional entropy, and derives a 3DES key from it.
Everything but the name is in the blob or in the source, so anyone who can read a blob can decrypt it.
`CRYPTPROTECT_LOCAL_MACHINE` is ignored: data that an administrator protects "for the machine" (rsaenh's machine key
sets, `rsaenh.c:1209-1215`) is keyed to that administrator's name, so SYSTEM gets `NTE_BAD_DATA` (the row's
measurement).

## 2. What Windows gives (the target, no stricter)

| Case | Windows | Source |
|---|---|---|
| User scope | only the same user on the same computer decrypts | `CryptProtectData`, `CryptProtectData` example program |
| `CRYPTPROTECT_LOCAL_MACHINE` | **any user on that computer** decrypts | `CryptProtectData` remarks |
| Service impersonating a user | works only with the user's profile loaded (the master keys are in the profile) | .NET `ProtectedData` remarks |
| User changes own password | data stays readable (keys re-wrapped) | `CryptUpdateProtectedState`, DPAPI backup docs |
| Administrator resets a local password | the user's older keys can no longer be opened (data lost) | `CryptUpdateProtectedState` remarks |
| Account deleted and re-created | new SID, old data not readable | (SID-keyed master keys) |
| Another user's blob | fails with `NTE_BAD_KEY_STATE` (0x8009000B), also from B's Low and AppContainer processes; SYSTEM without impersonation gets `ERROR_PATH_NOT_FOUND` instead (measured, run 4) | measurements 1, 2 |
| Low integrity, AppContainer caller of the same user | works both ways: blobs made at Low or in an AppContainer (no capabilities) open at medium and the reverse, user and machine scope (measured, run 4) | measurement 3 |
| Old blob that should be re-protected | `CRYPTPROTECT_VERIFY_PROTECTION` returns TRUE with `CRYPT_I_NEW_PROTECTION_REQUIRED` | `CryptUnprotectData` |
| Caller with an identification or anonymous impersonation token | protect fails with `ERROR_ENCRYPTION_FAILED` (6000), unprotect with `ERROR_ACCESS_DENIED` (measured, run 4; not `ERROR_BAD_IMPERSONATION_LEVEL` as expected) | measurement 6 |
| User-scope blob of SYSTEM, opened by SYSTEM elsewhere on the computer | opens (one SYSTEM) | |

**Deliberate difference:** a user-scope blob that a SYSTEM token protects inside a user's session (that user's uid)
never opens for session 0's SYSTEM, and the other way round. On Windows both are one SYSTEM; here, handing a user's uid
session 0's SYSTEM key would expose every service's data. The machine scope is the way across.

The owner decided O1 (2026-12-21): a user's secret is bound to the logon password, as Windows binds the master keys
(section 4.8). What that protects is stated plainly in 4.8.7.

## 3. Our identities (what decides who can reach a secret)

- One Unix uid per account (`E1_S4_ACCOUNTS_MAP.md:28-30`). The user's prefix is `~/.wine`, owned by the user, in a
  0700 home (B215).
- The Windows token never changes the uid. Elevated programs, filtered and full tokens, Low and AppContainer
  processes all keep the uid of their server (`ELEVATION.md:178`, `SYSTEM_TIER_DESIGN.md:45, 97, 168`). "The boundary
  is the uid" (`SESSION0_LAUNCH_CAPABILITY.md:94`); same-uid native code can read everything that uid can
  (`E1_S_STANDARD_USERS.md:120`, `STORED_FILE_DESCRIPTORS.md:114-117`).
- Session 0's server and every process it runs (SYSTEM, LocalService, NetworkService, the broker's decision part) run
  as `wexsys`, not root (`wex-session0.service:25-29`, `SYSTEM_TIER_DESIGN.md:93`). `wexsys` cannot open a user's home
  (B215: error 5).
- Over-the-shoulder elevation (E1-S): Alice's Windows token runs in Bob's uid, Bob's prefix and Bob's server
  (`E1_S_STANDARD_USERS.md:106-113`).
- A SYSTEM token inside a user's session runs under the user's uid and is mapped back to the user's account when it
  reaches session 0 (`SESSION0_CROSS_SERVER.md:1036-1045`).
- The server already has SHA-256/HMAC and a 0600 key file pattern (`server/stored_sd.c`: `wexsd.key`, lines 68-212).

## 4. The design

### 4.1 Where each secret lives

| Secret | File | Owner, mode | Created by, when |
|---|---|---|---|
| a user's (wrapped, 4.8) | `~/.local/share/wineexplorer/protect/<SID>` (per account, not per prefix) | the user's uid, 0600 in a 0700 folder | the logon step at a password logon, or the user's server with a file protector (4.8.2) |
| SYSTEM, LocalService, NetworkService (their user scope) | `<machine prefix>/wex/protect/<SID>` | `wexsys`, 0600 in 0700 | session 0's server, at first use |
| the machine (`CRYPTPROTECT_LOCAL_MACHINE`) | `<machine prefix>/wex/protect/machine` | `wexsys`, 0600 in 0700 | session 0's server, at first use |
| another SID in a user's server (SYSTEM and the service accounts of that session, over-the-shoulder Alice) | `$WINEPREFIX/wex/protect/<SID>` in that user's prefix | the user's uid, 0600 | that server, at first use |
| no session 0 configured (plain Wine, tests) | the same names in the one prefix, the user's own SID included: `$WINEPREFIX/wex/protect/<SID>` (48 bytes: id and secret), never the home `WEXPROT` file, which only a server that uses session 0 reads and writes | the prefix's owner | that prefix's server |

One rule in every server: **the effective SID selects `protect/<SID>` in that server's own prefix**, plus
`protect/machine` in session 0's (or, with no session 0 configured, the one) prefix. No identity mapping step.

Each file holds 32 random bytes (`getrandom`) and a 16-byte random id. **Creation is atomic (C4):** `mkstemp` in the
same folder, write, `fsync`, then `linkat` (or `renameat2` with `RENAME_NOREPLACE`) onto the name; an existing name is
never replaced, and a lost race reads the winner's file. A crash leaves at most a temporary file, never an empty
secret. The folders are walked without following links. A file that is not a regular file owned by the server's uid
with mode 0600 and the expected size is refused. `stored_sd.c:264-283` (`wexsd.key`) has the same window and moves
to the same helper (section 5). The files are outside `drive_c`, so copying a profile folder does not carry them (as
on Windows, where a profile copied to another account does not decrypt).

**Fallback by configuration, never by reachability (C3):** the layout follows how the server is configured
(`session0_client` from `sysrun.conf`, `server/session0.c:1382-1413`), not whether session 0 answers. If session 0 is
configured but does not answer, the machine and service scopes fail; a user's server never creates a local `machine`
file, which would split the machine secret and leave blobs made during the outage unreadable afterwards.

Who can reach what:
- The files in a user's prefix and the user's protector file: that user's processes of any token (medium, elevated,
  Low, AppContainer: the uid) and root. A `password` protector opens only with the password (at logon); `S` itself is
  then in the uid's user keyring until logoff. Not other users, not `wexsys`.
- Machine and session 0 service secrets: session 0's server and root only. Users never read them; they ask session 0
  (4.3).

### 4.2 Where the key is made: the server, never the secret in a process

A new request `get_protect_key` (scope: user or machine; in: the blob's salt and secret id, or "new"; out: a 32-byte
key, the secret id and, for "new", the salt). The server answers with
`HMAC-SHA256(secret, "WineDPAPI1" || scope || salt)`, the scope a fixed-width 32-bit field and the salt exactly 16
bytes; any other length is refused. **For "new" the server draws the salt itself** (`getrandom`) and returns it with
the key, so every `CryptProtectData` call gets a fresh salt from a CSPRNG in one place; a salt is never derived or
reused. This is what makes every encryption key single-use, which the zero IV of 4.4 requires. When the
secret id in the request is not the current file's (another user's blob, a re-created account, a deleted secret), the
server returns the error, not a key (N3), so crypt32 reports the Windows error rather than a misleading
`NTE_BAD_DATA`.

Why in the server (review answer 1): it is **not** a secrecy boundary for the user scope, since the uid can read its
own 0600 file. It gives one path for all scopes (the machine scope and impersonation need the servers anyway, so an
in-process file read would be a second path), 32-bit and 64-bit share the key by construction, and PE code does no file
handling. That a process sees derived keys and not the secret is hygiene only. Transport: a private ntdll export
called through `wine_server_call` from PE, as `NtLookupWexAccountSid` (`dlls/ntdll/sec.c`), which needs no WoW64
thunk.

Which secret: the **effective token's user** (the thread's impersonation token, else the process token), as Windows
uses the impersonated user, by the one rule of 4.1:
- **Impersonation level first (C2):** an impersonation token at `SecurityAnonymous` or `SecurityIdentification` is
  refused in every server, and in session 0 before anything is forwarded; otherwise a service holding only an
  identification token would get the user's keys. The errors are Windows' (measured, run 4): protect
  `ERROR_ENCRYPTION_FAILED`, unprotect `ERROR_ACCESS_DENIED`.
- In a user's server: for the user's own SID, `S` from the user keyring or a `file` protector (4.8); for any other
  SID, that SID's file in the user's prefix (SYSTEM and the service accounts of that session, over-the-shoulder
  Alice). So a medium program cannot open what SYSTEM protected in user scope there,
  with the same error as another user's blob, as on Windows. A user's uid never gets session 0's SYSTEM key
  (section 2, deliberate difference).
- In session 0: its own tokens get the service files in its prefix. A thread impersonating a user is forwarded **by
  SID through the accounts map to that SID's own server**, never to a server that only holds an O2 copy for the SID,
  over the authenticated reverse channel (`SESSION0_REVERSE_PIPES.md`); the receiving server answers on that channel
  only, and for its own SID only. If the user's server is not running, the call fails as Windows fails without a loaded
  profile: a protect gets `ERROR_ACCESS_DENIED`, an unprotect `NTE_BAD_KEY_STATE` (measurements 4, 8).

### 4.3 The machine scope

A user's server forwards a machine-scope request to session 0 (the routing of `SESSION0_CROSS_SERVER.md`). The
request carries only the scope, the salt and the secret id, and gets back only the key; no caller identity is needed,
since any user on the computer decrypts, as on Windows. With no session 0 configured, the prefix's own `machine` file
is used; with session 0 configured and not answering, the call fails (C3). rsaenh's machine key sets (`HKLM\Software\Wine\Crypto\RSA2`, session 0's
registry; 4.6 says why not `RSA`) then open for SYSTEM and for every administrator alike, which is what the BXSRV-12 measurement lacked.

### 4.4 crypt32

- New blobs: `info0` becomes `"Wine Crypt32 v2"`, `info1` carries the scope and the 16-byte secret id, the cipher is
  AES-256-CBC (`CALG_AES_256`, `MS_ENH_RSA_AES_PROV`), as Windows 7 and later use AES-256 and SHA-512.
- **Keys (C1), exactly:** with `K` the server's 32-byte key and `E` the optional entropy (empty if none),
  `K_enc = HMAC-SHA-512(K, "enc" || E)` truncated to 32 bytes, is the AES-256 key (given to
  bcrypt as is, no `CryptDeriveKey`). **Requirement:** a `K_enc` encrypts exactly one message; it is new for
  every blob because the server's salt is (4.2). Under that requirement an explicit all-zero CBC IV is safe (an IV
  needs to be unique per key only), and the MAC is checked before decrypting, so padding errors leak nothing. And `K_mac = HMAC-SHA-512(K, "mac" || E)`, 64 bytes. The entropy never
  leaves the process.
- **MAC (C1): encrypt-then-MAC.** `HMAC-SHA-512(K_mac, every serialized byte from count0/info0 to the end of the
  ciphertext)`, covering info0, info1 (scope and secret id), the description, the algorithm ids and lengths, the salt
  and the ciphertext; stored as the blob's last field; checked with a constant-time compare **before** decrypting.
  Today's "fingerprint" (`protectdata.c:877-917`, an unkeyed SHA-1 of the plaintext, stored in clear) is gone from
  v2: it lets anyone with a blob test guesses of a short secret offline.
- Primitives through bcrypt, which crypt32 already imports: HMAC-SHA-512 with `BCRYPT_ALG_HANDLE_HMAC_FLAG` and the
  key given to `BCryptCreateHash`, AES-256-CBC with `BCryptEncrypt`/`BCryptDecrypt` and an explicit all-zero IV
  argument (rsaenh has no HMAC key import for a 64-byte key, and its IV is implicit). `CALG_AES_256` and
  `CALG_SHA_512` stay in the blob as labels.
- `CRYPTPROTECT_LOCAL_MACHINE` selects the machine scope; `CRYPTPROTECT_UI_FORBIDDEN` and `CRYPTPROTECT_AUDIT` stay
  ignored as today.
- Errors (measured, run 4): a blob whose secret id is not among the caller's records (another user, a re-created
  account, a deleted secret) fails with `NTE_BAD_KEY_STATE`; a caller that has no secret file at all fails with
  `ERROR_PATH_NOT_FOUND`, as SYSTEM did on Windows for a user's blob (its key folder has no such key); a blob that
  fails its MAC gets `ERROR_INVALID_DATA`, as a wrong entropy does on Windows (crypt32's own tests, which run on
  Windows, expect it; draft 2 said `NTE_BAD_DATA`).

### 4.5 32-bit and 64-bit

The key comes from the server, so both architectures of one prefix share it; no file is per architecture. Only
`HKLM\...\Crypto\RSA2` may land under `Wow6432Node` for 32-bit callers (registry redirection, untested; a separate
question for rsaenh, not this note).

### 4.6 The old format is not read; our own later formats are

The owner's decision (4.10.7): no existing Wine install is upgraded in place, data from one may be imported.
- **crypt32 does not read the old format at all.** A blob with `info0` = `"Wine Crypt32 ok"` fails with
  `ERROR_INVALID_DATA`, as any data that is not ours. No switch turns it on again: old blobs need no key, so while any
  running program accepts them, anyone who can write its data can forge one (N1).
- **What that loses:** a lab prefix kept from before step 1 cannot open what it saved in the old format (saved
  passwords, rsaenh key sets). It is imported or made anew.
- **What stays, for updates between our own versions:** the version in the blob's `info0` (`"Wine Crypt32 v2"`), the
  version in the `WEXPROT` header, protector types and states that a reader skips when it does not know them, and
  protectors that can be added or replaced without changing `S` (4.8.2). If a later version of ours replaces v2, it
  reads v2 blobs and answers `CRYPTPROTECT_VERIFY_PROTECTION` on them with `CRYPT_I_NEW_PROTECTION_REQUIRED`. Until
  then no blob gets that code.

**While users are logged on during the update that brings v2.** The protocol number (1024) and the session link's (18) stay
as they were. The change only adds at the end of both; a raised number would make the new session 0 refuse the users'
servers, whose sessions then end about a minute later with all that is open in them, and no program could start in them
until then. The rule: a number rises when something that exists changes its meaning. A pure addition keeps it, if the
older side answers with an error and the caller takes that for "not now" (`scripts/lab/protocol-check.py` checks the first
half in every batch).
- **New programs in an old session** get `ERROR_SERVICE_NOT_ACTIVE` from `CryptProtectData` and `CryptUnprotectData`, and one
  line in the log: the server does not know the request. Nothing is made, changed or written in the old format. A key set in
  the new format counts as closed (`NTE_BAD_KEY_STATE`). This lasts until the user's **old server has ended**: a second
  logon beside a session that is still open joins the old server. The other way round, with a session 0 that has not been
  restarted, the machine scope fails the same way until it is; a log off does not help there, a restart of the computer does.
  Such a session 0 does not know `RSA2` and `DSS2` as places of key sets either. A program of SYSTEM or an administrator that
  asks for a new machine key set then gets no key, but an empty set stays, with the machine's default rights instead of its
  maker's and SYSTEM's alone: a key made in it later is readable by all administrators. So nothing in the update may make key
  sets before session 0 has restarted. A standard user is refused there.
- **Old programs that keep running** hold the old `crypt32` and `rsaenh`. What they protect in that time is in the old format
  and is not readable later. That is why an update should ask for a log off.
- **They cannot touch the machine's new key sets.** An old `rsaenh` cannot read a v2 key pair, takes its key set for empty,
  and could store another key in it or delete it. So the machine's key sets have places of their own, `Crypto\RSA2` and
  `Crypto\DSS2`, with the same rules as `RSA` and `DSS` (`key_is_keyset_dir`; none are virtualized). The old places are not
  read: a machine key set from before the update answers `NTE_BAD_KEYSET`, and programs make a new one. **A certificate in the
  machine's store that names such a key set has lost its private key and must be requested again.** The old sets stay in the
  registry, in the old weak format and with their old rights, until a later batch removes them (BXSRV-43). A user's
  key sets stay where they are: while the user's old server runs, nobody can make a v2 blob of that user.

**What an import would need** (not part of BXSRV-12, no tool now). The old derivation lives in the import tool, not in
crypt32. The tool runs once, started by the user or an administrator, on a prefix they name. It decrypts each old blob
with the old user name (part of the old key) and protects it again through `CryptProtectData` as the account that will
own it. It has to know where blobs are kept: rsaenh's key sets in the registry can be found, a program's own files only
program by program. A blob made with extra entropy opens only with that program's entropy, so such data cannot be
imported in general.

### 4.7 Password change, blank password, profiles, no session 0

- Password change, reset, blank password: section 4.8.
- Profile folder copied to another account: its blobs fail (the secret is per SID, in the prefix). Prefix copied as a
  whole: works, as a profile with its `Protect` folder and the same password does on Windows.
- Account deleted: its tombstone keeps the SID unused (`E1_S4_ACCOUNTS_MAP.md:36-38`); a new account has a new SID
  and a new file; its prefix, with the old file, stays unless removed (`LOCAL_USERS_DESIGN.md:95`).
- A user's own secret is per account (in the home, bound to the password), so all of one user's prefixes share it;
  the other files of 4.1 (SYSTEM and Alice inside a user's session) are per prefix, so those blobs do not move between
  one user's prefixes, as they do not move between computers (N2).
- No session 0 configured (plain Wine, the module tests): everything lives in the one prefix and the one server; user
  and machine scopes have separate files, so the behaviour of the scopes stays testable.

### 4.8 A user's secret bound to the logon password (O1, the owner's decision)

Windows wraps a user's DPAPI master keys with a key derived from the logon password; LSA holds the unwrapped keys for
the logon session; a password change by the user re-wraps them (and keeps a password history so older keys still
open); an administrator's reset leaves the older keys closed. We do the same with one per-account secret `S` (32
random bytes, never re-encrypted) held in **protectors**.

#### 4.8.1 The password-derived key: our own PAM module, not the Secret Service

| | Secret Service (gnome-keyring, `pam_gnome_keyring`) | Our PAM module `pam_wexprotect.so` |
|---|---|---|
| Prior art | unlocks the login keyring at logon, re-wraps in the password stack | same pattern; also `pam_fscrypt` (Debian `libpam-fscrypt`): login-password protectors over a fixed key, in the kernel keyring |
| Needs | a session D-Bus and a running keyring daemon | nothing at run time but the kernel keyring |
| `passwd` in a terminal, no graphical session | the keyring daemon is not running, the keyring is **not** re-wrapped; the next logon cannot open it (data lost where Windows keeps it) | handled in the password stack directly |
| ssh, cron, session 0 forwarding | no session bus: not reachable | the user keyring is per uid: reachable by the user's server from any session |
| A password-handling component | existing, but GNOME's, outside our control | new, small, ours: accepted in principle by the reviewer (draft 3) |

**Our own module**, written to `pam_fscrypt`'s and `pam_gnome_keyring`'s pattern (design only, no code taken):
- **Where it runs (P1 a, b).** Only in an allowlist of services: the greeter, `login` and `sshd` (password path) for
  `auth` and `session`, and `common-password` for `password`; never in `sudo`, `su`, `pkexec`, polkit or a screen
  locker. `common-auth` and `common-session` are included by `sudo`, `su` and the lockers too, so **the allowlist is
  the module's own check of `PAM_SERVICE`** (compiled in), whatever `pam-auth-update` writes; in any other service
  every entry point returns `PAM_IGNORE` before doing anything (N2). In `auth` it sits right after `pam_unix` (or `pam_sss`/`pam_winbind`) with `[success=ok default=ignore]`
  placement, so it is reached only when the password was accepted, and it acts only when `PAM_USER` is the user the
  stack authenticated (`PAM_RUSER` empty or equal) and the authtok is a password (not an OTP, PIN or empty token: an
  empty authtok, or a stack that sets `wexprotect=no_password`, makes it do nothing).
- **`auth`** (always `PAM_IGNORE`): stashes the authtok only, in `sodium_malloc` memory (locked, guarded) held as PAM
  data with a wiping cleanup, as `pam_gnome_keyring` does. No file work, no KDF here (P2).
- **`open_session`** (always `PAM_IGNORE`): with nothing stashed (an `sshd` key or keyboard-interactive logon, whose
  `auth` may run in another process), it ends at once: nothing loaded, no failure, no log above debug (N3).
  Otherwise it forks a child that drops to the user's uid (`setresgid`, `setgroups`, `setresuid`), under the
  parent's deadline (8 s, enforced by the parent; 4.9.4 gives the split). Its `session` entry comes after
  `pam_systemd`, so `/run/user/<uid>` exists at a first session (I4). The child reads the protector file without
  following links and **without the folder lock** (writers replace it atomically, so a read sees one whole version),
  derives the KEK of the current record (Argon2id, `crypto_pwhash` with explicit limits: opslimit 3, memlimit
  64 MiB), unwraps `S`, and only if that fails tries the history records (at most 4, newest first). The `flock` is
  taken only afterwards, for a change of the file, and never around a KDF (4.10.1). Each record that opens is added to the uid's **user keyring**, one key
  per record (4.8.2). **Key permissions (N1):** a key made with `add_key` is readable by its possessor only, and a
  process whose session keyring does not link the user keyring (an ssh key logon, a systemd user service, the
  user's server reached through session 0) would get "permission denied" with the same uid (`pam_fscrypt` met
  this). So each key gets `keyctl_setperm` with view, read and search for the owning uid as well as the possessor,
  and the tests read it from each of those three places. The parent wipes and frees the stashed authtok at the end of `open_session` whatever the outcome (some
  greeters keep the PAM handle for the whole session).
- **Revocation (P4):** not in `close_session` (a new logon's `add_key` updates the same key serial, which a closing
  session would then revoke). The keys are revoked by one place that knows the uid's last session has gone:
  `ExecStopPost` of `user@.service`, which also runs when logind stops the user manager after the last session.
- **`chauthtok`**: 4.8.3.
- A failure of any kind (no file, wrong format, timeout, lock busy) is logged without key material and returns
  `PAM_IGNORE`: **this module can never make a logon fail or hang longer than its deadline.**
- libsodium (ISC, packaged in Debian) is used by the module only; **wineserver links no crypto library**: it reads
  `S` from the keyring or a `file` protector.

The user's server reads `S` from the user keyring (`keyctl` system call, no library) for each request and does not
keep it beyond the request (P4), so revocation takes effect at once; session 0's forwards (4.2) reach it through that
server. Wine processes never see the password or the KEK.

#### 4.8.2 Protectors and the file format

`~/.local/share/wineexplorer/protect/<SID>`, the user's uid, 0600 in 0700, written atomically (C4) under `flock` on
the folder (P3):
- header: magic `WEXPROT`, version 1, the account's SID;
- one or more **secret records**, the current one first, older ones as history: secret id (16 bytes), creation time,
  a check value `kcv = HMAC-SHA256(S, "wex-kcv")[0..15]` (so a recovered or unwrapped `S` is verified before use),
  and its **protectors**, each: type, state (`active` or `pending`), KDF id and limits, salt (16), nonce (24), the
  shadow entry's stamp when the protector last opened (local accounts, P1 c, 4.10.4), and `AEAD(KEK, S, aad = header
  || SID || secret id || type)` (XChaCha20-Poly1305; N1).
- Protector types: 1 `password` (Argon2id KEK); 2 `file` (no KEK: `S` as is, protected by the file's permissions
  alone); 3 `domain-backup` (an MS-BKRP client-side-wrapped secret for the account's domain, 4.9). Adding or removing
  a protector never changes `S`, so no data is re-encrypted.
- The server picks the record by the blob's secret id (a "new" request uses the current record), reads its `S` from
  the keyring (`wex:protect:<SID>:<secret id hex>`, one key per record, P4) or from a `file` protector; otherwise the
  call fails at once with `ERROR_ACCESS_DENIED`, as Windows fails when the keys cannot be opened (measurement 4). No DPAPI call waits for the network or for a logon.

#### 4.8.3 Password changes

- **By the user, old password known** (our tools, `passwd` in a terminal, the greeter's expired-password dialog,
  anything through PAM's password stack): `chauthtok` acts only on `PAM_UPDATE_AUTHTOK`, never on `PAM_PRELIM_CHECK`,
  and does its work in the uid-dropped child, the KDFs first and the folder lock only for the write (P3, 4.10.1): it
  unwraps `S` with the old password, adds a
  `password` protector for the new one and keeps the old one, marked `pending`. The old one is dropped at the first
  logon that opens with the new password (the same rule as for a `file` protector, D3: a protector goes only after
  its successor has opened `S` at a later logon, `kcv` checked). If `pam_unix`'s update fails after our step, or the stack runs us first,
  nothing is lost. A new blank password adds a `file` protector instead (never Argon2 of an empty string).
- **No old password** (root's `passwd user`, `chpasswd`, `usermod -p`, our user tool's reset): nothing is re-wrapped
  at the time. **Rotation only on an explicit signal (P1 c):** at the next password logon, if the current record
  does not open, the module rotates only when the shadow entry has changed since the current record's protectors last
  opened (the entry's stamp now differs from the stamp of **every** `password` protector of the current record, the
  `active` and a `pending` one alike, 4.10.4; a reset on the same day counts, which a day count such as `sp_lstchg`
  would miss). Rotation **keeps the old record untouched** (moved to the history) and creates a new `S'` (new id) with a
  protector for the new password; blobs made before the reset fail, new ones work, as on Windows (measurements 8,
  10). Without such a signal (a password PAM accepted that is not the protector's: a stack we did not
  foresee) it logs and does nothing: the user's blobs fail this session, nothing is rotated.
  **The limit:** where root cannot read the shadow entry, no reset ever shows, so nothing rotates: after a reset such an
  account's keys stay closed, also for new blobs, until the old password is set again. The log says so in a message of its own.
  No local account of ours is like that, and domain accounts go through 4.9.
  **The keys that are already loaded go first.** As soon as a logon sees the reset, it takes every `wex:protect:` key of the account out of the
  user keyring, and then adds what its password opens (4.10.3). Without that a reset had no effect for a user who logged on again within
  ten seconds of the last logoff, beside another session of theirs, or with linger on.
- **Old password back** (the administrator sets it again): the next logon tries the history records too; any record
  that opens is loaded, so the older blobs open again, and the one made after the reset does not, as on Windows
  (measurement 9). The current record (the reset's) does not open and the shadow entry has changed, so the logon
  also rotates: new blobs get a record this password opens, and the reset's record stays in the history.
- **Domain accounts** have no local shadow entry; their reset and changed-elsewhere cases go through the domain's
  backup key (4.9), never through rotation by inference.
- **Our user-management tool** warns before a reset, in our own words: the user's protected data (saved passwords,
  certificates' private keys) can no longer be opened unless the old password is set again.

#### 4.8.4 Domain accounts: recognising them

By the SID, not by the PAM stack that authenticated the user. The module (root, before it forks) looks the uid up in
the accounts map (`/etc/wineexplorer/accounts.map`, root:wexsys 0640): a SID under the computer's own account domain
(`S-1-5-21-<machine>`) is local; any other `S-1-5-21-` SID is a domain account of the domain the map names for it
(its DNS name, needed to find a controller, 4.9). An account missing from the map (not yet synced) gets nothing at
this logon: no protector is made, and the first DPAPI call makes a `file` protector as in 4.8.5. Joining, leaving,
a move to another domain and a changed backup key: 4.9.5.

#### 4.8.5 Logons that supply no password

| Logon | Windows | Ours |
|---|---|---|
| Automatic logon | the password is stored as an LSA secret (`DefaultPassword`), so the keys open | the account keeps a `file` protector in the "kept" state, on every record that is open and not only the current one (4.10.4), which is as strong as Windows' stored password. Our setting adds it only while `S` is open (the keyring holds it), so turning automatic logon on needs a running password session or the password once (N2) |
| Blank password | the key is derived from the empty password: no real protection | a `file` protector on every record that is open (no KEK from an empty string; 4.10.4); console only, as now |
| ssh with a key | no password: DPAPI cannot open the keys unless they are already open (measured with S4U: protect fails, `ERROR_ACCESS_DENIED`) | works while the user has a password session (the user keyring holds `S`); otherwise fails as Windows does |
| Service or scheduled task as the user, stored password | the stored password logs on: keys open | we have no stored-password logons yet; when they come, they must run the same unwrap. Until then: works only with the token of the user's running session while the keyring holds `S` (4.10.2), else fails (a difference only where Windows has a stored password) |
| Task "do not store password" (S4U) | keys do not open (local resources only); measured: `ERROR_ACCESS_DENIED` (measurement 4) | refused: session 0 forwards only for a token that came over a user's link, never for one it made itself (4.10.2); `ERROR_ACCESS_DENIED` |
| `sudo -u bob`, `su`, pkexec | the target's keys open only if the target is logged on | not in the allowlist: nothing happens; bob's programs work while bob's keyring holds `S` (P1) |
| Over-the-shoulder elevation (Alice in Bob's uid) | Alice's password: her keys open | Alice's token uses the Alice-in-Bob file (O2), a `file` protector in Bob's prefix; her own secret is never opened in Bob's uid |
| A new account (every account's path) | keys made at the first logon | a local account's first password logon finds no protector file and creates it with one record and two protectors, `password` and `file` (4.10.1, step 3); the `file` one goes by D3 at the next logon whose password opens `S`, so binding holds from the second logon, and a password the protector does not take (a stack we did not foresee) still leaves a working `file` protector. A first DPAPI call before any password logon (automatic logon, a service as the user) makes the record with a `file` protector only, which then goes as in the next row |
| A session already running when our own update brings this (lab machines), or automatic logon before any password logon | n/a | the first call finds no secret and makes `S` with a `file` protector; the next password logon adds a `password` protector (for a domain account only once an `active` backup record exists, 4.9.2). The `file` protector is dropped **only at a later logon at which that `password` protector has opened `S` (`kcv` checked), never in the step that wrote it** (D3; with one exception, a password that has just opened an older record, below: "A password taken away without the old one"): for a local account it is the only net if the password the greeter hands PAM next time is not byte for byte the one we wrapped with. No program fails meanwhile |
| Fingerprint, smart card at the greeter | Windows Hello and smart cards have their own key paths | not offered by our greeter today; the module ignores their empty or PIN authtok (P1); if added, each needs a protector type of its own |

None of these makes a logon fail: the module only ever returns `PAM_IGNORE`, and no program fails at start where
Windows works (a missing key fails only the DPAPI call, as on Windows).

**A password taken away without the old one** (an administrator, `passwd -d`; found at the logon tests, 2026-12-23). The account then logs on without a password, so nothing opens the current record, whose only
protector is the old password's. Until this was found the module did nothing there, and the account could not even protect **new** data (`ERROR_ACCESS_DENIED`); on Windows it can (measurement 10). An empty shadow field
is a fact, as a changed one is, so it counts as a reset: at the logon the module takes the loaded keys back (4.10.3) and makes a new record with a `file` protector (`protect_blank_logon`). The old record stays in the history with its
`password` protector: that password opens it again when it is set back. At that logon the new record's `file` protector goes at once, in the write that links the old record to it: with the net (D3) for one more
logon, the old record would have opened without the password meanwhile, by its link. The password has just opened what another logon sealed, so the net is not needed (found on an installed machine, 2026-12-24). Not touched: a locked field (`!`, `*`), an automatic logon of an account that has a password, and an account whose user has made the change itself (its record has
the `file` protector from `chauthtok`).
A **kept** protector (automatic logon) does not count as a way in here, and goes in the same write: if the record stayed in use through it, the next password would look like a reset of it, and everything protected while the account was
blank would be lost (review, C1). So there is one rule: whoever changes a password without giving the old one closes the older data, blank or not, with automatic logon or without, as on Windows.
**A small limit:** an account that is cleared and expired at once (`passwd -d` and `chage -d 0`) sets its password at the logon, with none kept from `auth`: that one session can protect nothing, and the next logon makes it good.

**Open: the own password removed in User Accounts.** The dialog checks the old password and then has an empty one set by the accounts helper, without PAM's password stack: for the module that is the case above, and the older data
is closed although its password was known. Planned (Session 0 reviewer, 2026-12-23), after this step and together with User Accounts:
- A mode of the module's helper that runs as the user, reads the old password from stdin and calls `protect_change` with an empty new one. No setuid bit, not as root, not dumpable while it holds the password; it answers yes or no.
- One call in `wexhost` for the dialog: check the password, change the protector, set the empty password, and take the `file` protector back if that fails (only when the old password opens the record).
- If the dialog ends in between, the `file` protector stays beside a valid password until the module removes it at a later password logon: the data can be read without the password meanwhile, by whoever can read the user's own closed folder.
- **The helper is built (2026-12-24):** `wex-protect-blank SID`, the old password on standard input; exit 0 done, 1 this password does not open the data and nothing was changed, 2 nothing is protected yet, 3 it did not work. `--undo` for the case that the empty password
  was not set after all: the password that opens the record is active again, and the `file` protectors stay as **kept** ones until the next logon with the password, which knows whether the
  account is logged on automatically (the helper does not, and the change had made the kept ones plain). It runs as the user, without a setuid bit, not dumpable, and takes no path. **Still open:** the call in `wexhost`
  and the dialog, which are not on master yet; they come with the merge of step 5. The order there: check the password, `wex-protect-blank`, the accounts helper's empty password, and `--undo` **only when it is certain** that the empty password was not set (the accounts helper refused before it touched anything; its state afterwards proves nothing, since
  the group that marks the account follows later). So the accounts helper answers "busy" to every failure after the password was changed, also when polkit denies the start of what keeps that group. Else the `file` protector stays (an undo after a change that did happen makes the next blank logon look like a reset). Exit 2 goes on silently; after 1 and 3 (3: one more try first) the dialog says that saved passwords and keys will be closed, and the user decides.
  - **Nothing slow between the helper and the empty password** (review, W4). A logon with the password in that gap binds the data again, and the empty password then looks like a reset. So all that waits for the user comes first: the check of the old
    password, the question about administrator rights, every confirmation. Then the helper, and the empty password at once.
  - **Bound again by itself** (review, H1): a `pending` password that opens the record at a logon becomes `active` when there is no active one. So neither a dialog that ended in between nor the same password set again leaves the data open for good.
  - Without the shadow entry (the helper has none) a kept protector does not make up for a password that opens nothing: it may have been reset (H3).
- Until then the dialog warns that saved passwords and keys can be lost. The helper has to be there before an image with the new User Accounts goes to people, because the older data also closes with automatic logon on.

#### 4.8.6 Machine scope and SYSTEM

Unchanged: the machine secret and session 0's service secrets have no password (4.1); Windows does the same with
its DPAPI_SYSTEM secret.

#### 4.8.7 What it really protects

- **Root can still take the key while the user is logged on**: from the user keyring, from the server's memory, or by
  replacing the PAM module to catch the next password. So can the account's own uid. The same holds on Windows for an
  administrator and for LSA.
- With logind's **linger** on for a user, the user manager and so the keyring outlive the last logoff: `S` stays
  loaded until the manager stops. A Wine running in another user namespace (bubblewrap, flatpak) does not see the
  user keyring and fails as without a key.
- The gain is for **data at rest and logged-off users**: a stolen disk or a backup of the home, or root while the
  user is logged off (until the user's next logon), no longer opens a user's protected data without the password.
  Accounts with a `file` protector (automatic logon, blank password, a domain account before its backup record
  exists) keep today's protection: Unix permissions.
- A domain's backup key can open every domain user's `S` (4.9): whoever controls the domain controllers can read
  domain users' protected data, as on Windows ([MS-BKRP] 5.1).
- **What recovery cannot cover, on Windows either:** the domain loses the private half of an old backup key (its
  records no longer restore), or the account's SID changes (the controller returns a secret only to the SID in the
  record). After a password change elsewhere, such a user's older protected data stays closed, as on Windows.

### 4.9 Recovery through the domain's backup key (MS-BKRP; O5 (c), the owner's decision)

The owner chose to build recovery first: binding to the password ships for local and domain accounts together with
it, not before (O5). Windows uses the BackupKey Remote Protocol ([MS-BKRP], public specification, revision 27.0) to
keep a copy of each domain user's DPAPI master key that only a domain controller can unwrap, for the user who made it
([MS-BKRP] 4, the DPAPI example). We keep the same copy of `S`.

#### 4.9.1 Which variant

- **ClientWrap only** ([MS-BKRP] 1.3.1.2, 3.2.4.1): the client fetches the domain's public key once
  (`BACKUPKEY_RETRIEVE_BACKUP_KEY_GUID`, 3.1.4.1.3), wraps locally, and needs the controller only to unwrap
  (`BACKUPKEY_RESTORE_GUID`, 3.1.4.1.4).
- **No ServerWrap** (`BACKUPKEY_BACKUP_GUID` / `RESTORE_GUID_WIN2K`, RC4 and HMAC-SHA1 on the server's symmetric key):
  Windows no longer falls back to it by default ([MS-BKRP] 7, note 19, CVE-2022-21925), and the client may support
  one variant only (3.2.4).
- **Version 3** of the client-side-wrapped secret (AES-256 payload, SHA-512 access check; 2.2.2.2, 2.2.2.4) when the
  controller restores it, else version 2 (3DES, SHA-1), which every controller since Windows Server 2003 restores
  (7, note 12). Which one Samba's DC restores is a lab measurement (4.9.7); the record notes the version. The 32-byte
  `S` fits both (cbSecret must be 51 or 75 bytes shorter than the 256-byte modulus, 3.2.4.1).
- The wrapped structure carries the user's SID in its access check; the controller returns the secret only to a
  caller authenticated as that SID (3.1.4.1.4, step 8: `ERROR_INVALID_ACCESS`). That is the recovery's access rule:
  the user, with their current domain credentials.

#### 4.9.2 When the backup record is made

- The `domain-backup` protector is added whenever `S` of a domain account is open (loaded from the keyring or a
  `file` protector) and the domain's public key is cached (4.9.3) and no protector for the current preferred key
  exists yet. Only the user's recovery service makes it and does its first restore (4.9.4, D4); the logon path does
  neither. The service is started for this by the same flag as recovery, which the logon child leaves when it loaded
  `S` of a domain account that has no `active` `domain-backup` protector for the preferred key.
- **A record counts only after one successful restore of it** (a round trip through a controller, as the user):
  until then it is stored with state `pending`. This proves the controller can unwrap what we wrapped (version,
  format, key) before anything depends on it.
- **A domain account gets a `password` protector only when an `active` `domain-backup` protector exists.** Until
  then it keeps its `file` protector. So no state exists in which a password change elsewhere could lose data: either
  `S` is still readable with file permissions alone, or the controller can give it back.
- Windows makes the master key and its backup at the same time and, when no controller answers, tries the backup
  again later (the Learn article on master-key backup failures); we wait with the binding instead, which loses no
  data and costs only the binding's protection until a controller is reached.

#### 4.9.3 The domain's public key: fetched, checked, cached

- **Fetched by root with the computer's credentials** (the machine account's keytab, as written by `realm join`,
  sssd or winbind), by a small system service `wex-bkrp-key.service` started after joining, at boot when the network
  is online, and once a day by a timer. Any authenticated domain principal may call `RETRIEVE_BACKUP_KEY_GUID`
  (3.1.4.1.3), and the key is public, so no user's credentials are needed for it.
- **Checked for format** as [MS-BKRP] 2.2.1 and 3.2.4.1 require: a size limit, a DER X.509 certificate that parses,
  an `rsaEncryption` 2,048-bit key, a 16-byte `subjectUniqueID` (the key's GUID), the subject CN equal to the
  domain's DNS name and a valid self-signature. A key that fails any check is discarded and logged. These are format
  checks only (N7): a fake controller can produce all of them. The trust in the key comes from where it was fetched
  (4.9.4, D1) and from the delay before a changed key is adopted.
- **The unit is confined (N4):** `wex-bkrp-key.service` runs a network client as root with the computer's keytab, so
  it gets `NoNewPrivileges=yes`, `ProtectSystem=strict`, `ReadWritePaths=` the cache folder only, an empty
  `CapabilityBoundingSet=`, `PrivateTmp=yes`, `ProtectHome=yes`, and `RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6`.
- **Cached** at `/var/lib/wineexplorer/bkrp/<domain SID>/<GUID>.cer` (root, 0644: public), with a `preferred` link
  to the GUID adopted last (a new one only after the delay of 4.9.4). Older keys stay in the cache; the controller keeps their private halves
  too (`G$BCKUPKEY_<GUID>`, 3.1.4.1.4 restores by the record's `guidKey`), so old records stay restorable.
- We never fetch or touch the private backup key (`G$BCKUPKEY_*` LSA secrets): only the two operations above.

#### 4.9.4 Recovery, and who talks to the controller

- **Restore runs as the user, with the user's Kerberos credentials**, because the controller checks that the caller
  is the SID in the record. It uses only the ticket cache the PAM stack already made (`pam_sss`, or `pam_winbind`
  with `krb5_auth`: `KRB5CCNAME` from the PAM environment) or, later, the one the session keeps. **No `kinit` of our
  own** (D4): the module links no libkrb5, and the password is used once, for the KEK only. No cache means offline:
  the recovery service does it later. (If the lab shows an online stack that leaves no cache, that comes back to the
  review.) Our join is a Winbind join and enables Debian's `winbind` PAM profile (`pam-auth-update --enable winbind`
  in `wex-domain-join.sh`), whose auth line is `pam_winbind.so krb5_auth krb5_ccache_type=FILE cached_login`: a
  ticket cache is made at every online logon and `KRB5CCNAME` is put in the PAM environment. The join keeps that
  profile; a lab test checks the variable at `open_session`. Our module is an `Additional` auth entry of
  `pam-auth-update`, so it runs after the primary block's success jump, as `pam_gnome_keyring` does.
- **Who calls the helper:** the user's recovery service `wex-protect-recover.service` (systemd user unit) does all
  routine work: making the backup record when `S` is in the keyring, the first restore that makes it `active`
  (4.9.2), and recovery after a change elsewhere. The logon child calls the helper for one thing only: the emergency
  restore below, the fast path.
- **At logon after a password change elsewhere:** no `password` protector opens; the account is a domain account,
  so instead of rotating (4.8.3) the child derives the KEK for the new password **once** (fresh salt) and puts it in
  the user keyring as `wex:protect-pending:<SID>` (same permissions and lifetime as `S`'s keys; it opens nothing `S`
  does not) (D2). The key's payload carries the KEK with its KDF id, limits and salt, so the service can write the
  protector from it alone (I2). For a domain account it is derived **right after the current record fails, before
  the history attempts**: if the 3 s run out, the history attempts not yet made are the ones given up, never the
  pending key. Then, within the deadline, it tries the emergency restore of the current record's `domain-backup`
  protector; when that returns an `S` whose `kcv` matches, it loads `S`, writes the `password` protector with the
  pending KEK, removes that key and marks the old protector `pending`.
- **Offline, or the deadline ran out:** the old records stay untouched; `S` is not loaded; DPAPI calls of that user
  fail at once with the "keys cannot be opened" error (measurement 4's), never wait. The child leaves the flag
  `/run/user/<uid>/wexprotect/recover`; a `.path` unit of the user manager (`PathExists=`, so a flag made before the
  manager started still triggers) starts the recovery service on it, and the
  user's server touches the same flag when a DPAPI call finds no `S` for a domain account (N6; neither waits for the
  service). The service tries when the network comes up and every 15 minutes while the session lasts, with the
  session's tickets. When it gets `S`, it loads it and, **if `wex:protect-pending:<SID>` exists, writes the
  `password` protector with that KEK and removes the key** (D2). So the service can always finish without a new
  logon: a laptop whose password changed elsewhere and whose logons happen before the VPN is up still gets its
  protector at the first moment a controller answers.
- A cached-credentials logon normally uses the password the cache knows. If sssd learned a new password online
  while ours still wraps the old one, that is the D2 case above.
- **The deadline (D4):** 8 s from the start of `open_session`, enforced by the **parent** with its own monotonic
  wait (`waitpid` with `WNOHANG` in a `ppoll` loop on `CLOCK_MONOTONIC`). Past it, the parent kills the child's
  whole process group (the child is a group leader; the helper is in that group). `PR_SET_PDEATHSIG` is set by the
  C child between `fork` and `exec` of the helper (it survives the exec), not by the Python program, whose start-up
  would otherwise be a gap (I3).
  The module reaps its own child by pid and copes with a host program that ignores `SIGCHLD`, as `pam_unix`'s
  helper call does (it restores the disposition it found). The split: Argon2id attempts (current record, then at
  most 4 history records, about 0.3 s each at 64 MiB) and the new-password KEK take at most 3 s; the emergency
  restore gets what is left, at most 5 s, of which 2 s to find and reach a controller.
- **The helper is started** by absolute path (`/usr/local/libexec/wineexplorer/wex-bkrp`) as `python3 -I`, with a
  fixed environment (`PATH`, `LANG=C`, and `KRB5CCNAME` only; the lab checks that Samba's bindings find the
  domain's Kerberos configuration with only these, and any variable it needs is named here, the list stays closed,
  I6), all descriptors but its pipe closed, cwd `/`. The
  password never reaches it in any form; it gets the record (or nothing, for a key fetch) and returns `S` or the
  certificate.
- **Windows:** DPAPI recovers through the controller when it first needs the master key after the change
  ([MS-BKRP] 4); without a controller it cannot open the key and the call fails until one is reached. We recover at
  logon and in the background instead of inside the first `CryptUnprotectData`, so no DPAPI call ever waits for the
  network (a deliberate difference; the results match once a controller has answered).
- **The connection** is RPC over SMB named pipe `\pipe\protected_storage` (2.1) with SPNEGO restricted to
  **Kerberos with mutual authentication** and the packet privacy level (3.2.4). NTLM, which has no mutual
  authentication (7, note 17), is not allowed; a refusal for that reason (no ticket, clock skew, no KDC) is logged as
  its own reason, and recovery simply waits: the records stay. This is stricter than Windows and loses no data.
- **Kerberos alone does not prove the peer is a controller (D1).** Mutual authentication proves only that the peer
  holds the key of the service name we asked for. Every domain member holds the key of `cifs/<its own name>`, and a
  domain user can usually create a computer account (`ms-DS-MachineAccountQuota`). A member reached through a spoofed
  DNS answer passes such a check. On a restore that only fails (it cannot unwrap, and the `kcv` catches anything
  else); on the key fetch it could hand out its own public key, and every domain user's `S` on this computer would
  then be wrapped for it. So the controller must be proved, not just authenticated:
  - **The Kerberos service name proves it: `ldap/<host>/<domain DNS name>`**, in the security context that seals the calls (review of step 3, C1; built). Only a controller has such a
    name ([MS-DRSR] 2.2.4.2). Measured in the lab: a computer's own account cannot register it for itself (refused, 19), and the KDC has no ticket for it. It has to be `ldap`: a name with `cifs` is
    mapped to `host`, and the third part gets lost on the way. The helper asks for this ticket **before** it connects, so nothing is sent to a host that is not proved. The SMB connection
    around the calls keeps `cifs/<host>` and proves nothing: whoever only passes it on sees sealed data.
  - **winbind's name is only a hint** (`wbinfo --ping-dc`). An earlier version of this section took it for proved, because the Netlogon channel is authenticated. That was wrong: the channel shows that a
    controller is at the far end, but the name comes from an answer that nobody signed. For the same reason a join with sssd can use the helper as soon as something names a controller there.
  - **A read-only controller has that name too (O1, settled 2026-12-24, 4.9.10 point 13).** So the calls are sealed for another name of the controller, `E3514235-4B06-11D1-AB04-00C04FC2DCD2/<DSA GUID>/<domain DNS name>`,
    under which controllers replicate from it: every writable controller MUST have it and a read-only one must not ([MS-DRSR] 2.2.3.2). The ticket for `ldap/<host>/<domain>` stays as the first step, before anything is sent to the host.
  - To look at before step 5: a child domain, whose DNS name differs from the forest's.
  - **A changed preferred key is not adopted at first sight**: the new GUID must be returned by two fetches at least
    24 hours apart (each from a proved controller; winbind names one controller, so there is no
    two-controller alternative, I5) before `preferred` moves; the change is logged at warning level.
    The old protector stays meanwhile, so waiting loses nothing.
  - **Writable controllers only (N5):** read-only controllers do not hold the backup key; the locator asks for a
    writable one (`DS_WRITABLE_REQUIRED`; the LDAP ping's `DS_WRITABLE_FLAG`).
  A restored `S` is checked against the record's `kcv`; a mismatch is discarded and logged.

#### 4.9.5 Joining, leaving, another domain, a new backup key

- **Joining:** `wex-bkrp-key.service` fetches the key; domain accounts start on `file` protectors (4.9.2); local
  accounts are unchanged.
- **Leaving:** domain accounts can no longer log on (sssd/winbind's cached logons aside). Their protector files and
  the cached public keys stay; nothing is deleted or re-wrapped. A `password` protector still opens with the password
  the cache knows.
- **Rejoining the same domain:** the same SIDs find their files; the key is fetched again (same GUID unless the domain
  changed it).
- **A computer moved to another domain:** the old domain's accounts are as after leaving; the new domain's accounts
  are new SIDs with new files; the cache holds one directory per domain SID ([MS-BKRP] 3.2.1: one key per domain).
- **A changed backup key on the domain** (a new `G$BCKUPKEY_PREFERRED`): the daily fetch sees a new GUID and, after
  the delay of 4.9.4 (two fetches at least a day apart), moves `preferred`; at the next time `S` is open, a new `domain-backup` protector is made for it (pending until one
  restore), and the old protector is kept: the controller still restores by the old GUID. If a domain administrator
  ever deletes an old key, the newer protector covers the record.

#### 4.9.6 What is reused, and the licence question (O6)

- **Wine's rpcrt4:** not usable for this. The client runs as a native Linux process at logon, outside any Wine
  prefix, and Wine has no SMB client for a remote `\\dc\pipe\...` (ncacn_np to another host).
- **Our existing AD parts:** the accounts map and its domain names (4.8.4), sssd/winbind's Kerberos tickets and
  keytab, `realm join` (`wex-domain-admit-pam.sh` and the GPO lab's join recipe). These find the controller and give
  the credentials.
- **The protocol client, two ways:**
  - (a) A small helper program `wex-bkrp` (Python) on Samba's client bindings (`python3-samba`, its `backupkey`
    RPC client with Kerberos and sealing). Samba is GPL-3.0-or-later, so **the helper is GPL-3.0-or-later**. It is
    a separate program that the PAM child and the services run with `execve` and talk to over a pipe (the
    certificate or record in, `S` or the certificate out); the PAM module, the services' C parts and Wine stay
    GPL-2.0-or-later. Smallest and quickest; adds `python3-samba` (and its libraries) to the image.
  - (b) Our own C client: SMB2 with Kerberos (libsmb2, LGPL-2.1) plus a DCE/RPC bind with Kerberos packet privacy
    (MIT krb5 GSSAPI) and the one `BackuprKey` call. GPL-2.0-or-later, no new licence, but several times the code
    and the riskiest part (RPC sealing) is ours.
  **Decided (a)** (O6). Conditions (the orchestrator's, from the owner's 2026-12-09 rule that GPL-3.0 code may be
  reused, preferably in a standalone program):
  - `wex-bkrp` is a program of its own, run with `execve` and a pipe; nothing imports it, and it holds no
    GPL-2.0-only code.
  - It carries a GPL-3.0-or-later header, has an entry in `LICENSE.md`, and the GPL-3.0 text ships with it.
  - It and `python3-samba` are needed only on joined computers. Our join (`wex-domain-join.sh`) is a Winbind join
    and already requires `samba`, which only *recommends* `python3-samba` (Debian 13 backports, 4.24.7; `winbind`,
    `sssd`, `realmd`, `adcli` do not pull it in). So `python3-samba` is added to the join's package list (installed
    with the join's packages, not in the base image), and `wex-bkrp` ships in the same optional package as the join
    tools.
  - The part run by root only fetches the public key (`RETRIEVE_BACKUP_KEY_GUID`): it takes no input from any user
    (the domain and the controller come from the join's own state), and what the controller returns is checked
    strictly (4.9.3: a size limit, DER parse, key type and size, GUID, CN, self-signature) before anything is
    written; nothing a user wrote is read by it.
  - **The pipe protocol is the fixed interface** (written down with step 3, versioned): requests `fetch` (no
    input; returns the DER certificate) and `restore` (the record's `domain-backup` blob in; `S` out), plus `wrap`
    (certificate GUID and `S` in; blob out), each a length-prefixed message with a status code. Anything that
    speaks it can replace the helper, so (b) stays possible later without changing the file format or the module.
  - `python3-samba`'s bindings are not a stable API: the helper is pinned to the Debian release's version, and lab
    test 2 runs on each new one.
- The wrap itself (RSA PKCS#1 v1.5 with the cached key, AES or 3DES of the access check, SHA-512 or SHA-1) is local
  and runs in the same helper.

#### 4.9.7 Tests in a lab (throwaway accounts and data only)

A Samba AD DC of our own on wexgpo3 (a container or network namespace there, off the network the other labs use,
not the GPO session's lab, not wexgpo; throwaway domain, names and accounts; the timing lock taken as a shared user),
one or two client prefixes joined to it. The same lab also runs the suite's `dom_logon` against B302 (domain
accounts get their `ProfileList` entry only from `wex-domain-admit-pam.sh`):
1. the public key fetched, checked and cached; a self-made certificate with a wrong CN or key size refused;
2. a backup record made, pending until its first restore, then active; which version Samba restores (2, 3);
3. a domain user's password changed on another computer (`samba-tool user password` from a second client): the next
   logon here restores `S`, the blobs open, the new password protector is added, the old one pending then dropped;
4. an administrator's reset of a domain user: as 3 (Windows recovers through the backup key in this case too,
   [MS-BKRP] 4);
5. the controller offline during the change and at the next logon: no data lost, DPAPI calls fail at once, the logon
   is not delayed past the deadline, the recovery service succeeds once the controller is back;
6. a computer that leaves and rejoins; a second domain;
7. a new backup key on the domain (`samba-tool domain backupkey` if available, else a lab DC re-provisioned with the
   same SIDs is out of scope): new protector made, old records restore;
8. a fake controller: (a) a second Samba with the same domain name but not the real keys, or a DNS answer pointing
   elsewhere: refused by Kerberos mutual authentication, nothing written; (b) **a real member of the domain that is
   not a controller** (a computer account made by a domain user, answering as a controller through a spoofed DNS
   answer): refused before anything is sent to it, by the `ldap/<host>/<domain>` name; and a changed preferred key from one fetch only is not adopted (D1);
9. `sudo -u` with the module in its stack does not rotate (N4), and the local cases of 4.8.3;
10. **the laptop case (D2):** a password changed on another computer, the cache learns it online, then logons with
    the controller unreachable: each logon leaves the pending KEK, nothing opens; when the controller is back the
    recovery service loads `S` and writes the `password` protector without a new logon; the next logon opens with it
    and only then is the old protector dropped (D3);
11. the deadline: a controller that accepts the connection and never answers; the logon goes on at 8 s, the helper and
    the child are gone (process group killed), from a host program that ignores `SIGCHLD` too (D4);
12. keyring reads (N1) from an ssh key logon, from the recovery service and from the user's server reached through
    session 0; `sshd` password and keyboard-interactive logons (N3): the first loads `S`, the second loads nothing
    and fails nothing;
13. a read-only controller is not used (N5).
Never read a real domain's keys.

#### 4.9.8 Order of work (everything ships together, O7)

The owner decided that the new format, domain recovery and password binding reach users in one release, for local
and domain accounts (O7). The steps below are built, reviewed and tested one at a time on branches; none goes into a
shipping batch, onto master or development, or behind a default-off switch, until all are ready and tested together.
1. **The v2 blob format and the server request** (4.1-4.7), already in the final layout so no later step migrates
   anything: a user's secret in `~/.local/share/wineexplorer/protect/<SID>` in the 4.8.2 format (`WEXPROT` header
   with the SID, records with id and `kcv`, a type-2 `file` protector), the server's final lookup order (the keyring
   key, then a `file` protector of the record the blob names, else fail at once), and a parser that skips protector
   types and states it does not know.
2. **The PAM module for local accounts** (`password` protectors, `chauthtok`, history, rotation on a signal, the
   keyring, the revocation unit, the user tool's warning).
3. **The lab and `wex-bkrp`** (fetch, check and cache the key with the computer's credentials; wrap; restore as the
   user), against our own Samba DC only.
4. **The `domain-backup` protector in the module** (made when `S` is open, pending until a restore, recovery at
   logon, the user's recovery service, key change, join and leave), lab tests 1-9.
5. **All together:** the PAM lines installed, image tests for local and domain accounts, then one batch.
All five steps shipped in batch 1273 (2026-12-25), which closes the hole of section 1.

#### 4.9.9 Step 3, measured in the lab (2026-12-24)

The lab domain `BXLAB` runs on wexgpo3 (`scripts/lab/bxdom.sh`): a Samba controller and a member, each a small Debian 13 of its own with samba 4.25.4 from
backports, the version that a joined computer gets now. The two have a network of their own without a way out. Accounts and passwords are throwaway, the passwords
random and never shown; tickets come from key tables of the lab's own controller.

- **`python3-samba` has no module for this protocol** (`samba.dcerpc.backupkey`), neither 4.25.4 from backports nor Debian 13's own 4.22.11. So 4.9.6's
  "its `backupkey` RPC client" does not exist for us; the helper packs the one operation itself.
- **Samba's general RPC connection crashes** in the Python bindings (`samba.dcerpc.base.ClientConnection`, 4.25.4, SIGSEGV) as soon as it is to authenticate, for every interface.
  Not used. The helper is made of the parts below it: the SMB client (`libsmb_samba_internal`), the security context (`gensec`, Kerberos type 16, packet privacy) and the packet
  formats. O6 (a) stands: the same package, the same licence, less that can change under us.
- **`BACKUPKEY_RETRIEVE_BACKUP_KEY_GUID` works** with the computer account's ticket: 732 bytes, an X.509 v3 certificate, RSA 2,048 bits, the same one twice. Only a ticket for
  `cifs/<controller>` is needed. Without a ticket the SMB connection already fails.
- **The subject's CN is the domain's DNS name in capitals** (`CN=BXLAB.TEST`): 4.9.3's check compares without regard to case.
- **`BACKUPKEY_RESTORE_GUID` works with both formats** for a user's own record, with the user's ticket. So we write **format 3** (AES-256, SHA-512). The specification lets a client use 3 when it is told to; format 2
  stays in the helper for a controller that refuses 3 (the first restore of a record, 4.9.2, shows it).
- What the controller refuses: a record with another account's SID with error 12 (`ERROR_INVALID_ACCESS`), an unknown key GUID or a changed access check with 13, a changed secret with 87. The specification names
  other numbers for some of these, so the caller must not go by the number. **A refusal never deletes or retires a record:** an `active` one is tried again later, as after "unreachable"; a `pending` one
  of format 3 is made once more in format 2.
- **`subjectUniqueID`** has the 16 bytes that name the key. The cryptography module does not give the field; the helper reads it from the DER itself. The certificate is signed by its own key.
- **The controller of the secure channel:** `wbinfo --ping-dc` answers `checking the NETLOGON for domain[BXLAB] dc connection to "dc.bxlab.test" succeeded`: a hint, not a proof (4.9.4).
- **The three-part service name** (4.9.4): Samba's security context asks for it when the service is set to `ldap/<host>` and the host name to `<domain>`; the other way round it does not work.
- Without a ticket the helper answers "unreachable" after 0.1 s. A controller that takes the connection and never answers: "unreachable" after 20 s, Samba's own limit (test 11, the helper alone).

**The helper** is `src/wex-bkrp/wex-bkrp.py` (GPL-3.0-or-later), its tests `test-bkrp.py` and `test-lab.sh` beside it. What differs from 4.9.4 and 4.9.6:
- The pipe protocol, version 1 (its text is at the top of the program): `wrap` gets the **certificate**, not its GUID, so the helper reads no file; the caller reads the cached one, and the helper checks it again before it wraps. `wrap` also gets the
  SID and the format.
- An answer has one of six states: done, unreachable (try again later), refused by the controller, bad request, unusable key, failed. Only the message on standard error says more, and never data of a request.
- The CN is compared with the realm of the computer's own `smb.conf`.
- The caller reads the certificate only from the root-owned cache, and takes the GUID for its record from bytes 12 to 28 of the wrapped answer.
- **It protects what passes through it** (C2): no core dump (`RLIMIT_CORE` 0) and not dumpable, set by the helper itself, since a start of a program resets the latter. It ends itself after 30 s, whoever started it.
  Without `KRB5CCNAME` it does nothing, and it drops the variables from which Samba would take a password or another account.
- There is no option to name a controller. The lab puts a program in `wbinfo`'s place for test 8 (b), which passes: a computer of the domain that is no controller gets nothing.
- Before step 5: one run against a Windows Server controller (its certificate, the three-part name, the unsealing of its answers).

#### 4.9.10 Step 4 in detail: the module and the user's recovery service (plan, 2026-12-24)

Built so far: `wex-bkrp-key` (`src/wex-bkrp/wex-bkrp-key.py`, its unit and timer), which keeps the domain's key by 4.9.3 and 4.9.4: the first key at once, another one only when it is still
offered a day after it was first seen. The helper's answer to `fetch` has the key's GUID in front of the certificate, so that the service does not take it apart. Not tried yet under
systemd with the unit's restrictions.

**1. The `domain-backup` protector** (type 3). Payload: u16 format of the record (2 or 3), u16 reserved (0), the Client-Side-Wrapped Secret as it is. Its key's GUID is in the
record itself (bytes 12 to 28). States: `pending` until one restore returned the secret with the record's `kcv`, then `active`. At most four for one record of ours (keys of the domain over time);
the server and the older module skip what they do not know, so nothing changes for them.

**2. Which accounts.** `prepare_job` lets domain accounts through (today it ends there). For them:

| At a logon with a password | Today, local account | Domain account |
|---|---|---|
| no file yet | new record, `password` protector | new record, `file` protector |
| current record opens by `file` | becomes `password` | becomes `password` **only when an `active` `domain-backup` protector is there**, else stays `file` |
| current record opens by the password | keys into the keyring | the same |
| no `password` protector opens | a reset: a new record, the old one closed | **no new record.** The KEK for the new password is derived and kept (3), the flag for the service is set |

A domain account's shadow entry says nothing, so the reset rules of 4.11 and `blank` do not apply to it.

*An older record can be open without the password for a while* (review of 2d3b75c54, kept on purpose). A current record without an `active` `domain-backup` protector keeps its `file` protector. An older record with a confirmed copy
of its own has lost its `file` protector and is bound to its password. When a password opens such an older record at the same logon that made or re-sealed the current one, it is linked to that one and opens without the password
from then on: until the controller has confirmed the current record's copy **and** the user has logged on once more. It needs an earlier password of a domain account to come back, and somebody who can read the user's closed folder in
that time. Not linking would be worse: the older record would be closed again at the next logon, because older records are tried with the password only when something has changed. And without a copy the `file` protector is the only way back into the
current record.

**3. The kept KEK** (`wex:protect-pending:<SID>` in the user keyring): KDF id, limits, salt, KEK. Derived right after the current record failed, before the history. It opens nothing. It goes with the user's
last session, as the secrets do (`wex-protect-revoke` removes every `wex:protect-*`).

**4. The recovery service**, `wex-protect-recover`: a small C program of the user, on `protect.c`, started by a unit of the user manager when the flag `/run/user/UID/wexprotect/recover` exists. One run does
what is possible and ends; a timer tries again every 15 minutes while the flag is there. It works on the locked file as the module does (4.10.1) and never holds the lock during a request to the controller:
read, unlock, ask, lock, read again, and change only when the record is still the same.
   - *A record's secret is in the keyring and the preferred key has no `domain-backup` protector:* wrap it (format 3), store it as `pending`, restore it once; the same secret back makes it `active`. Refused: once more
     in format 2. Then `file` becomes `password` at the next logon, not here: the service has no password.
   - *No secret in the keyring, and an `active` `domain-backup` protector:* restore; when the `kcv` fits, into the keyring. With a kept KEK also a new `password` protector (the old one becomes `pending`, 4.8.3), and the KEK goes.
   - *Nothing left to do:* the flag goes. Unreachable or refused: everything stays, the flag too.

**5. The emergency restore at the logon** (4.9.4) is the same code, called by the module's child with what is left of the deadline. It comes last: without it everything works, only later, so the parts before it can be
tested alone.

**6. Order:** (a) type 3 in `wexprot.c` and `protect.c` with the table of 2, tested with a helper program that needs no controller; (b) the kept KEK; (c) the service; (d) the emergency restore; (e) lab tests 1 to 6, 10
and 11 with a domain user on the member, then 7 and 13.

**7. The review of this plan (2026-12-24): GO, with these points.** Where they differ from 1 to 6, they count.

- **C1, the last `file` protector.** For a domain account it goes only when the record has an `active` `domain-backup` protector, **wherever** it is removed. Besides the table's place that is the user's own password change
  (`protect_change` adds a `password` protector to a record that opens by `file`) and the clean-up at a later logon (`tidy_current`). D3 stays (it goes only at a later logon that the password opened), and automatic
  logon keeps its own rule. Of the four `domain-backup` protectors the last active one is never dropped.
- **C2, the kept KEK.** One rule, in every branch: the current record's secret is at hand (from the keyring or restored) **and** there is a kept KEK, so the `password` protector is written. That needs no controller. After a
  restore the older records are opened by their links too, as after a logon.
- **C3, when the old secret never comes back.** Else the account could not protect anything new, for ever. A new record is made
  - at once, when the current record has no active `domain-backup` protector (and the password does not open it, and there is no `file` protector);
  - when a proved controller refused all its active ones, and still refuses them a day after the first refusal. "Unreachable" never counts.

  The new record gets a `file` protector, like that of a new account. The old one moves to the history untouched, and the service goes on trying it there, seldom. The time of the first refusal is in a file of its own in the protector
  folder, `<SID>.refused` (record id and time; it outlives the session), written and removed under the folder's lock.
- **C4, the flag.** The service takes it when it starts: it renames `recover` to `recover.busy`. Only the timer looks at that name. (`PathExists=` is looked at again when a service ends, so a flag that stays would start it until systemd gives up.) A new flag during a run
  starts one more run.
- **C5, the tickets.** A unit of the user manager does not know the logon's `KRB5CCNAME`. The module's child writes it into the flag file, after it has dropped to the uid. To measure at the start of (c): does winbind get a ticket after a cached logon by itself once a
  controller answers, and under the same name? And the join does not set `winbind refresh tickets`, so a long session's ticket ends; if that is so, the join sets it.
- **R1:** an account that has not reached a controller yet stays on `file`: accepted, with a line in the admin guide, and logged once at each logon (info). **R2:** no new record when `file` becomes `password`: the same rule as for local
  accounts. **R3:** the flag and its folder belong to the user alone: nothing that runs as root makes, reads or removes them.
- **S1:** the cache has the key of the computer's own domain. An account from another (trusted) domain stays on `file`. **S2:** after a refusal the service waits an hour, then a day, not 15 minutes. **S3:** it removes a kept KEK only when its salt is the one it
  used: a newer logon may have replaced it. **S4:** it holds a secret, so no core dump and not dumpable.

**8. (a) and (b) as built (2026-12-24).** In `protect.c`, with `struct protect` told by the module that the account is a domain account:

- `may_drop_file()` is the one place that decides C1. `tidy_current` and the history's clean-up ask it. An older record's `file` protector goes too when the *current* record has an active copy, since its link opens the older one.
- A password that opens nothing is tried in this order: the current record's `file` protector; its secret in the keyring (another session's, checked against the `kcv`), which gives a new `password` protector at once, the old
  ones `pending`; an active copy, or no time to try everything: the KEK is kept and nothing in the file changes; none of these: a new record with a `file` protector (C3, first case).
- A kept KEK is removed as soon as a later password has a protector of its own (it opened the record, was sealed at this logon, or got the new record). Else the service would make the earlier password's protector the active one.
- The user's own change (`protect_change`) takes the secret from the keyring too. While the record is closed it keeps the KEK of the **new** password.
- For the service: `protect_add_backup` (pending), `protect_confirm_backup` (active, only with the record's secret), `protect_use_kek`. Each reads the file again and tries once more when another writer was faster. At most four copies; pending
  ones go first.
- The module does not read a domain account's shadow entry, and logs at info level that no controller has a copy yet (R1). The flag comes with (c).

Tests: `test-protect` (`test_domain`; also with the address and undefined behaviour checks), and `test-pam.sh` through PAM with `test-domain`, which does the service's part without a controller. Broken on purpose, one rule at a time, nine of ten
changes are noticed; the tenth ("never the last active copy") cannot happen while pending copies go first and four are allowed.

The review of (a) and (b) was GO, and these came out of it: the KEK of **this** logon's password is kept *before* the file is written and dropped only after it (also at the user's own change), so a lost write or the deadline
leaves the right one for the service; a logon that lost the race twice asks for the service too; at most three earlier passwords stay `pending`; `protect_secret_back` puts a restored secret into the keyring and links an older
record to the current one, else every session would ask the controller for it again.

**9. C5, measured (2026-12-24, lab domain, Samba 4.25.4).** With a controller, pam_winbind makes `FILE:/tmp/krb5cc_UID` and names it in `KRB5CCNAME`; the logoff removes it. A logon with cached credentials took 18 s with the cable out
(winbind's own waiting, before `open_session`), names the same file, and there is none.

| `winbind refresh tickets` | After the controller is back |
|---|---|
| not set (the join until now) | no ticket for the rest of the session (looked at for 6.5 min); winbind tried once and had no credentials for it ("no memory creds") |
| `yes` | the ticket is there 8 s after the cable (1 s in a later run: winbind tries at times of its own), under the same name |

So `wex-domain-join.sh` sets it. What it costs (the reviewer, from Samba's source): winbindd, which is root, keeps the password and its NT and LM hashes of each logged-on domain user in locked memory until pam_winbind's logoff. So the
join also writes `LimitCORE=0` for winbind.service. Computers that joined before need both (Administrator Guide, 4.7).

**10. (c) as built.** `wex-protect-recover` (C, the user's; `bkrp.c` speaks to the helper, `flag.c` has the flag) and three units of the user manager: `.path` on the flag, `.service`, `.timer` every quarter of an hour.

- **The flag** (`/run/user/UID/wexprotect`): `recover` has the account's SID; the service's first step renames it to `recover.busy`, which also has the refusals in a row and the time before which nothing is asked (S2). A new logon's flag takes its
  place, so a logon always tries at once. The tickets' name is in a file of its own, `ccache`, because a password change in a session (`passwd`) sets the flag without knowing it.
- **One run:** the current record's secret from the keyring, else from a controller (its active copies, the newest first); then the kept KEK, and only then the secret into the keyring (S3 of the review); then the copy for the domain's
  preferred key (format 3, and 2 when that is refused); then older records that nothing opened, which get their link.
- **"Refused"** is the error that `BackuprKey` itself returned, a copy the helper cannot read, or another secret than the record's. Everything else is "unreachable" and never counts for C3: a malformed answer, a controller
  without the interface, a fault. Those say something about the controller, not about the record.
- **C3, second case:** the service notes the first and the latest refusal in `<SID>.refused`. A logon whose password opens nothing makes a new record when the two are a day apart. A session that is open then waits for its next logon: only a
  logon has shown that the password is right.
- Not in it: the server's part of the flag (N6: a DPAPI call that finds no secret sets it), a start when the network comes up (the timer's quarter of an hour covers it), and the restore at the logon (11).

Tests: `test-recover.sh`, on the member of the lab domain with real winbind, controller and helper: 42 checks for tests 2 to 5 and 10 of 4.9.7, S2, both cases of C3 and the older record's link. The module stood after `pam_winbind` as an
`optional` line in the `login` stack and got the password there (N2). Only the refusing controller is played, by a program in the helper's place, and the day of refusals is written into the note. A copy in format 3 was taken by Samba, so
format 2 has not been used here. The test starts the service by hand. The units were tried apart from it, under the user manager of a throwaway user: three flags one after the other start it three times, the path unit goes on waiting, a
`recover.busy` that is not due stays, and without a flag the condition ends it. Not tried: a real domain logon with logind and the units together (step 5), and `lightdm` or `sshd` in place of `login`.

**11. (d) as built: the restore at the logon.** When the password opened nothing, the module's child asks the controller itself after everything else, with what is left of the time: at most 5 s, and 0.7 s of the 8 s stay for the file.
It shares the code with the service (`recovery.c`), so the order is the same: kept KEK, file, keyring.

- The flag is set *before* it tries, so that whatever stops it, the service goes on; when it worked, the flag is withdrawn. If the service has taken it already, both ask, and the second finds the work done.
- Without the ticket file nothing is asked, by the service neither: after a cached logon the helper would wait 5 s for winbind to look for a controller.
- A refusal at the logon is not noted: the service asks again right after it and does that.
- The helper has its own standard error (none), signal mask and descriptors, whatever the program around the module has done with them. The parent ends the whole process group whenever the child has ended: a helper that ran out
  of time had left a program of its own behind (found by the test).

In the lab domain a logon after a change elsewhere took 0.34 s from the password to the open session, restore included. With a helper that never answers it took 5.2 s, also under a program that ignores `SIGCHLD`; nothing stayed behind, and
the service finished the work (test 11, the silence played in the helper's place). `test-recover.sh` had 57 checks with this.

**12. After the review of (c).**

- **What is left is read off the file at every logon** (`recovery_wanted`), not only when a logon found something closed: the current record without an active copy for the domain's *preferred* key, a kept KEK, and older records that are
  still closed and that a controller could open. The last was missing: the flag goes with the session, so a record that was given up (C3) would never have been tried again. The first was missing for a domain that changes its key.
- **The note of refusals goes as soon as the current record is open** at a logon. Else one refusal, months later, would have made a day of an old one.
- **Test 7, a changed key:** the lab's controller made a new one when its preferred one was taken away. `wex-bkrp-key` waited its day (the note's time was set back for it), the next logon asked for the service, the record got a second copy,
  and after password changes elsewhere each of the two opened it, the one for the old key too. `test-recover.sh` has 75 checks now.

**13. O1 and test 13: read-only controllers (2026-12-24).** One was joined to the lab domain (`bxdom.sh up ro`), and `test-ro.sh` makes winbind name it.

- *Before:* the KDC had a ticket for `ldap/ro.../<domain>`, so the helper took it for a controller. Samba's read-only controller answered both requests with error 87. For a restore that would have counted as "refused", so a computer whose winbind talks to
  one could have given up a record after a day.
- *What tells the two apart:* the replication name. The specification has it only for controllers that others replicate from; the lab's read-only controller has none, and the KDC has no ticket for it. A computer cannot give it to itself: the validated
  write takes three-part names only with `ldap` and `GC` ([MS-ADTS] 3.1.1.5.3.1.1.4). In the lab the read-only controller's own account was refused (19), while `TERMSRV/<its host name>` was accepted.
- *How it is used:* the host says its DSA GUID over LDAP, which is only a hint. With another controller's GUID the KDC gives a ticket that the host cannot read; with its own, none. The seal is made for this ticket, so it proves the controller **and** that
  it is writable, for `fetch` and for `restore`.
- *Another one is looked for* when winbind's controller is no writable one, or a computer that is no controller: Samba's locator, asked for a writable one. Its answer is a hint too and has to pass the same proof. Without any, the result is "unreachable".
- *The limit:* the ticket is the word of the KDC that gave it. A read-only controller that keeps this computer's own key (or the user's) can be that KDC, and then could give out a ticket for any name. Nothing on this side shows that. What it
  wins is the key fetch on this computer. But with the computer's key it is already the authority for logons here: it can say who a user is and which groups they are in, administrators too, and an administrator here gets every secret at the next
  logon. For the users of other computers nothing changes: a secret is wrapped only where its user logs on. (Reasoned, with the reviewer; not tried.)
- *The middle part has to be a GUID.* For classes other than `ldap` and `GC` the validated write lets a read-only controller register `E3514235-.../<its own host name>/<domain>` (the reviewer, from Samba's source). The helper takes only a GUID there.
- To see in the run against a Windows Server (S6): that it accepts the seal under this name for `protected_storage`. Samba does.
- *Without the new proof* the read-only controller answered a restore in both formats with 87 as well (measured with the helper as it was). With both controllers there winbind named the writable one at each of four starts. With only the
  read-only one within reach (and as the name server) `wbinfo --ping-dc` had no answer in four minutes. So this lab never saw winbind name one by itself; a site of its own for the read-only controller, the usual case, was not tried.

#### 4.9.11 Step 5: putting the parts together (plan, 2026-12-24, before the review)

What is new here is packaging, the PAM lines of an image, and tests on an installed machine. No new behaviour, except the one line of point 3.

**1. Files.** Everything goes into `wineexplorer-session`, which already has the join's tools and other native programs. (4.9.6 wanted `wex-bkrp` in the join tools' package: that is this one.)

| File | Where | On |
|---|---|---|
| `pam_wexprotect.so` | `/usr/lib/x86_64-linux-gnu/security/` | through the profile of point 2 |
| the profile `wexprotect` | `/usr/share/pam-configs/` | `wex-pam-update.sh package` in the postinst (`pam-auth-update --package`, safe against a power cut: `UPDATE_POWER_CUT.md`) |
| `wex-protect-revoke` | `/usr/local/libexec/wineexplorer/` | drop-in `/usr/lib/systemd/system/user@.service.d/50-wexprotect.conf`: `ExecStopPost=-+... %i` |
| `wex-protect-recover` | the same | `.service`, `.path`, `.timer` in `/usr/lib/systemd/user/`; **the join** turns `.path` and `.timer` on (`systemctl --global enable`), the leave turns them off: without a domain there is no timer in anybody's session |
| `wex-bkrp` with its GPL-3.0 text, `wex-bkrp-key` | the same | `wex-bkrp-key.timer` and one start by the join; off by the leave (the cached keys stay, 4.9.5) |

- New dependencies: `libpam0g`, `libsodium23`. The join's own list gets `python3-samba` and `python3-cryptography`; the join only warns when they are missing (accounts then stay on `file`).
- The build machine needs `libpam0g-dev` and `libsodium-dev`. The module is built without `LAB` and without `PROTECT_TEST_HOOKS`; the image test looks for the hooks' names in it.
- Removing the package takes the profile out of the stacks first (`prerm`: `wex-pam-update.sh remove wexprotect`). A line whose module is gone does no harm: a logon still works and a wrong password is still refused (tried with `pamtester`).

**2. The profile.** `Default: yes`, `Priority: -10`, type `Additional` for auth, session (`Session-Interactive-Only: yes`) and password, each line `optional pam_wexprotect.so`. Tried in a copy of a plain Debian 13:

- With `Priority: 0` the session line came **before** `pam_systemd`, where `/run/user/UID` is not there yet, so the flag for the recovery service would be lost. With `-10` it is the last one, after `pam_systemd` and `pam_mkhomedir`.
- auth: after the primary block (`pam_unix`, then `pam_winbind`, deny, permit). password: after the primary block, so a change that was refused never gets there.
- `common-session-noninteractive` does not get it (cron, systemd-user).
- When an administrator has changed `common-*` by hand, `pam-auth-update` leaves them alone. The postinst then says so in the journal and goes on. Accounts stay on `file` protectors: nothing is lost, and nothing is bound to the password.

**3. The services.**

| | auth | session | what to see to |
|---|---|---|---|
| `lightdm` | `wex-blank-pam.sh`'s pair, then `common-auth` | `common-session` | the pair, below |
| `lightdm-autologin` | none | `common-session` | 4.11, as tested in r4 |
| `login` | `common-auth` | `common-session` | nothing: `pam_keyinit` comes before, and the child makes a session keyring of its own |
| `sshd` (not in the image) | `common-auth` | `common-session` | password logons and keyboard-interactive (N3); a logon with a key opens nothing |
| `passwd` | – | – | `common-password` |

**A gap at the greeter (built 2026-12-24).** The pair let a member of `nopasswdlogin` who *has* a password in with `[success=done]`, which ended the stack before `common-auth`: our line never saw the password, and the protected data stayed closed. The reconcile
takes such a member out of the group, but it can be late, which is why the pair exists. `wex-blank-pam.sh` now writes four lines, together and directly before `common-auth`:

```
auth [success=ignore default=3] pam_succeed_if.so quiet user ingroup nopasswdlogin
auth [success=ok default=2] pam_unix.so nullok
-auth optional pam_wexprotect.so
auth [success=done default=ignore] pam_unix.so nullok use_first_pass
```

The last one was `pam_permit` in the plan. The review: a line that somebody puts in between makes `default=3` land there, and then anybody would be let in. `pam_unix` asks again, so whoever lands there still needs the password. Before the four go in, every line
of their kinds goes out, Debian's and ours of any version. The file is made whole beside the old one and renamed, so an update that stops leaves the old one; the postinst does the same with its own two lines. `scripts/test_blank_password.sh`: from every earlier state
to the same four lines, stopped before the rename, and through PAM: a blank member (asked for nothing), a member with a password (the module's place sees it, asked once), wrong passwords, a line in between, no module file.

**4. Merging.** r4 is on batch 1264. The Wine branch and this one are merged with the batch's base first: new numbers for the server protocol and the session link are taken then, as the other branches' order requires. The Wine part, the module and the packages go into one batch: a Wine that
expects bound secrets without the module works (accounts stay on `file`), a module without that Wine would make files nobody reads.

**5. Tests on an installed machine** (own VM, packages of the merged tree, through setup's update pass as for r4):

1. *Files and stacks:* the table of 1, owners and modes; the order of 2 in all four `common-*` files; no test hook in the module; `libpam` finds every module; after removing the package the stacks are as before and a logon works.
2. *A local account* at the greeter, on the console and over ssh (`openssh-server` in the test only): first logon, second logon (`file` goes), `passwd`, an administrator's reset, blank, automatic logon, the lock screen. A Windows program (32-bit and 64-bit) protects data in
   one session and opens it in the next; from another account it does not open.
3. *The logoff:* the keys are gone 10 s after the last session, and stay when a second session goes on.
4. *A domain account* with the lab's controllers (the VM on their switch): the join by `wex-domain-join.sh` itself, then logon at the greeter, with logind and the units: the copy is made without anybody starting the service; a change elsewhere; the cable out, a cached logon, the
   cable in: open again by the timer or a new flag. Time from the password to the desktop, with and without.
5. *A child domain:* the helper against a child's controller; the replication name has the child's DNS name.
6. *A Windows Server* (S6): fetch, wrap in both formats, restore, the replication name, and its answer to a record of another account.
7. The suite's DPAPI sections and the full harness before the merge: this can lock people out of their data.

**6. Order of work:** (a) packaging, the profile and the greeter's lines, with their script tests; (b) the merge; (c) tests 1 to 3; (d) 4 and 5; (e) 6, when the machine is free; (f) the full harness. The reviewer gets (a) alone, then the merge.

**From the review of the plan (GO, 2026-12-24).** Q1: the join turns the recovery units on and the leave off, and the postinst does it on a computer that is joined already. Q2: the journal's line and one in the admin guide are enough. C3: the helper for
taking away one's **own** password (4.8.5) belongs to step 5, before the merge: no image may have this and the new User Accounts without it. C4, two more tests on the installed machine: the older system started from the boot menu and then the new one
again, and the package removed and installed again; in between the data is closed, nothing writes over the file, and all of it opens afterwards. The image test compares the whole order of the stacks. From the Orchestrator, for the merge: after an update
from the last shipped image a logon works with a password, blank at the console, automatic, and after a wrong password first; an update that stops halfway leaves the old lines whole.

**P1, the three lines belong together (review, 2026-12-24).** Without our line in `common-password` the user's own change goes past the module, and the next logon takes it for an administrator's reset: the older data would be closed although the user did everything
right. So the parent looks into `/etc/pam.d/common-password` at every logon (`sees_changes`). Without an active line there: a local account's `file` protector stays; one that has gone is put back at the next logon that opens the record, because the line can also be
taken out later; and a kept protector (automatic logon) is not given up on the sign of a changed shadow entry, neither at a password logon nor at an automatic one. A journal line says that the data is not bound. A record without any `file` protector whose
password was changed unseen before the next logon is still taken for a reset: its old password opens it.

**(a) as built (2026-12-24).** `installer/stage-protect.sh` builds and places the files of point 1; `package-wine.sh` calls it, and `scripts/test_protect_package.sh` runs the same script, so the test sees what the package gets. It builds from
scratch in a folder of its own: a module left over from a test build looks for its files elsewhere. The join and the leave turn the domain's part on and off (`recovery_on`, `recovery_off`); the postinst does it for a computer that is joined already. The test makes the PAM files in
a mount namespace, for a local machine and one with winbind, and checks the order, the removal, and that files changed by hand are left alone. Not tried yet: the packages themselves on an installed machine.

#### 4.9.12 The run against a Windows Server (S6), prepared

It waits for the evaluation ISO, which the owner has to register for. The controller's proof is in one place (`Pipe.__init__` in `wex-bkrp.py`), so a change after this run stays small.

**The machines.** On wexgpo2 with QEMU, in a network of their own without a way out (a switch in a namespace, as `bxdom.sh` makes it), new throwaway domain, throwaway accounts, random passwords that nobody sees. Needed: for the Windows Server (Desktop Experience is not needed)
2 processors, 4 GB of memory and a 40 GB disk (sparse; about 15 GB used is a guess); for a second one as read-only controller the same again, only while M5 runs; for the member a namespace as in the lab domain, under 1 GB of each. A snapshot after the installation and one after the
promotion. The clock is the host's: Kerberos allows five minutes.

**What is measured, in this order.** Each has to be answered before the next one says anything.

| | What | Expected | If not |
|---|---|---|---|
| M0 | The version, with its defaults: signed LDAP and SMB, which Kerberos encryption types | the helper's LDAP question for the GUID and the SMB connection go through | what the server asks for is set on our side, never turned off on the server |
| M1 | The names in the controller's `servicePrincipalName`; a ticket for `E3514235-.../<DSA GUID>/<domain>` for a computer and for a user | there, [MS-DRSR] 2.2.3.2 | the proof needs another name |
| M2 | The seal under that name for `protected_storage` over SMB: bind, and the first call | accepted: the name belongs to the account whose key opens the ticket | no pipe: the endpoints of [MS-BKRP] 2.1 first. The seal refused: **not** simply `ldap/HOST/DOMAIN` with the ticket of M1 as a condition, since a read-only controller can name a writable one's GUID. The two have to be tied together (review): one sealed connection under the replication name to an interface that has to take it (DRSUAPI or LDAP), that connection says its host name, and the calls are sealed for `ldap/<that name>/<domain>` |
| M3 | `fetch`: the certificate and the checks of 4.9.3 (2048 bits, common name, self-signature, the GUID in `subjectUniqueID`) | passes; the key is made at the first request | the check that fails is looked at with the certificate's fields, which are public |
| M4 | `wrap` in formats 3 and 2, `restore` of both; a changed byte; another account's record; the error numbers | both formats; the call's own status for the rest (4.9.10, point 12); an answer in more than one fragment, if it comes | which format is made first |
| M5 | A read-only controller: its names, its answers, whether its own account can register the name | no such name; refused | as M1 |
| M6 | A child domain: the third part of the name, the child's own key | the child's DNS name, a key of its own | which domain's name the helper asks for |
| M7 | `test-recover.sh`'s cases with this controller: changed elsewhere, cable out and in, a new key of the domain | as with Samba | |
| M8 | How long a logon with the restore takes, and one with the controller's SMB service stopped | under 1 s; about 5 s | the limits of 4.9.4 |

Every step has a script before the machine is started, and what it prints is names, numbers and yes or no. Never a real domain, never a key.

**Results, Windows Server 2025 (10.0.26100) with its defaults, 2026-12-24.** M0 to M5, M7 and M8 are done; M6 (a child domain) is not.

- **M0:** LDAP signing on, signed SMB required. Our LDAP question and the SMB connection go through as they are.
- **M1, M2: the proof holds.** The controller has the replication name, the KDC gives a ticket for it, and the server accepts the seal under it for `protected_storage`. No fallback is needed.
- **A realm that was wrong** (found here; Samba does not mind). The third part of our service names is the domain's own name, and the Kerberos library takes the realm from what is behind its first dot: `TEST` for `bxwin.test`. The controller's referral puts it right, so the first
  connection worked, but the ticket is kept under the wrong realm, and Windows refused every later connection made with it (bind refused, reason 9). With the mapping of the domain to its realm all of them work. The helper says it itself, for its own process, in front of the
  computer's settings (`say_the_realm`), and names the reason of a refused bind.
- **M3: the certificate is unlike Samba's.** The common name is UTF-16 with a zero at its end inside a PrintableString; the serial number is negative, which the library warns about and its next version refuses; it is signed with SHA-1 under the old identifier 1.3.14.3.2.29; it is
  valid for one year, which nobody looks at here. So the helper takes the certificate apart itself and takes the encoding less strictly than the library did (the
  reviewer compared the two on about 50 certificates: what gets through now still has the whole domain name, the right key and GUID and a good signature). The checks are the same: 2048 bits, one common name that is the whole domain name, a good self-signature, one GUID of 16 bytes.
- **M4:** both formats are restored. Refusals come from the call itself: a changed secret 87, a changed access check 13, another account's record 12, an unknown key 0xC0000034 (a changed GUID; Samba gives 13). All of them count as "refused" (4.9.10, point 12).
- **M5: a read-only controller** (a second server of the same version, promoted as one). It is as with Samba in every point:
  - It has `ldap/<host>/<domain>` and not the replication name, and the KDC has no ticket for the latter. The same when the read-only controller itself is the only KDC that is asked: none for its own name, and it passes on one for the writable controller's.
  - Its own account may register `TERMSRV/<its host>`, is refused `E3514235-.../<its DSA GUID>/<domain>` (0x8007202F, a constraint), and **may** register the same form with its host name in the middle. So the GUID there is what the proof rests on, on Windows too.
  - Asked directly, past our proof, it answers `fetch` and `restore` in both formats with 87 from the call itself. Without the proof that would count as "refused".
  - When winbind names it, the helper leaves it and gets the key and the secret from the writable one.
- **M7: the module and the service** (`BXWIN=1 test-recover.sh`, 68 checks, no failure; three restores in a row as the user, and the counter-test without the realm file, are among them): the copy made and proved, a change elsewhere given back at the logon, the cable out and in, a helper that never answers, a day of refusals, the older record's link. Every restore ran as the
  user, so the helper reads its own realm file although it is not dumpable. Not in it: another key of the domain, which this controller was not made to change; and the refusing and the silent controller are played, as on Samba.
- **M8, times:** 0.6 s from the end of the authentication to the open session with a restore in it (Samba 0.3 to 0.7 s), 5.2 s with a helper that never answers. After the cable was back winbind had a ticket after 26 s (Samba 1 to 9 s), and the service was done 1 s later.

### 4.10 Step 2 in detail: the PAM module for local accounts

Step 2 builds 4.8 for local accounts: `pam_wexprotect.so` (`auth`, `open_session`, `chauthtok`), `password`
protectors, history and rotation on a signal, the keyring keys, the revocation step, the user
tool's warning, and session 0's gate for logon-less tokens. Domain accounts get nothing new in this step (a `file`
protector, as in step 1); `domain-backup` and `wex-bkrp` are steps 3 and 4. The step installs the PAM lines on lab
machines only: images get them in step 5 (O7).

#### 4.10.1 The folder lock: what it covers, and the KDF outside it

The server reads a protector file **without** the lock: writers replace the file atomically (temporary file, `fsync`,
`rename`), so a read sees one whole version. The server takes the lock only to create the file at a first use, with
`LOCK_NB`; a busy lock gives `STATUS_RETRY`, and `NtWexGetProtectKey` tries again 40 times, 50 ms apart, then fails
with `ERROR_BUSY`. **So no holder may keep the lock for anything near 2 s, and no Argon2id runs under it.**

The lock covers one read-compare-write of the file, nothing else: read, compare, AEAD with keys already derived,
write the temporary file, `fsync`, `rename`, unlock. That takes milliseconds.

Before it forks, the parent (still root) reads the user's shadow entry (`getspnam_r`) and computes
`D = SHA-256("wex-pwstamp" || sp_pwdp)`; it wipes its copy of the entry and the child inherits only `D`. The child,
once it has dropped to the uid, cannot read the shadow file. It is not dumpable after the credential change, so the
user's other processes cannot read `D` from it: the child calls `prctl(PR_SET_DUMPABLE, 0)` itself after the uid
drop, since the kernel's own reset depends on `fs.suid_dumpable`, and the child holds the password too. With no
readable shadow entry (no `D`) there is no signal and nothing rotates (4.8.3). In the logon child
(`open_session`):
1. Read the file unlocked (snapshot A). With no file at all (a new local account, 4.8.5), skip to 3. The module
   creates the protector folder when it is missing, with the server's rules (`wex_secret_open_dir`: 0700, owned by
   the uid, no links followed). If the home directory does not exist yet (`pam_mkhomedir` later in the stack), the
   logon creates nothing; the lab script orders the line after `pam_mkhomedir` where that is present.
2. Derive and unwrap the **current record's** `password` protector first, check its `kcv`, and put it into the user
   keyring at once: a normal logon is one Argon2id, and the part that matters survives whatever follows. Only if it
   does not open are the history records tried (at most 4, newest first, 4.8.1), each going into the keyring as it
   opens. The keyring is not the file, so it needs no lock.
3. Decide whether the file must change:
   - drop a `pending` protector whose successor has opened `S` (D3);
   - add a `password` protector to a record that has only a `file` protector (4.8.5);
   - refresh an opened protector's stamp when it differs from the entry's (4.10.4);
   - rotate on a signal (4.8.3);
   - create the file with a first record (a new account).

   Every new `S'` and every new protector's salt and nonce are drawn, and its KEK derived, **now**, still outside the
   lock.
4. Take the lock (blocking, under the child's deadline), read again (snapshot B), and compare the records the change
   touches, byte for byte, with snapshot A (for a new file: that there is still none). If they differ, someone else
   changed the file: the change is dropped for this logon and logged, and the keys already loaded stay. Nothing is
   ever derived under the lock. If they match, write and unlock.
   **A rotation is one write** (BXSRV-50): the new record, and the links of the older ones that its password opens. The older ones are tried first, in memory. With two
   writes, a child ended between them left a new record that opened by itself at every later logon, so that nobody tried the password on the older ones again. A child that
   is ended before the one write has changed nothing, and the next logon does all of it.
5. **Only after the `rename` has succeeded**, and the sync of the folder with it, does a new `S'` (rotation, a new file) go into the keyring. A change the
   compare dropped (two logons at once) therefore leaves no key in the keyring that no file names, since blobs made
   with such a key would be lost at logoff. The other logon's write named its own `S'`, and the next logon loads it.
   If the deadline kills the child between the `rename` and `add_key`, that one session runs without the new key: a
   protect fails with `ERROR_ACCESS_DENIED` until the next logon, which loads it. That costs one session and is
   accepted.

`chauthtok` (`PAM_UPDATE_AUTHTOK`) follows the same order. It derives the old KEK (unwrap and check `S`) and the new
KEK (fresh salt) first, then locks, reads, compares, writes the new protector `active` (stamped with `D` of the
entry as it is then) and the old one `pending`, and unlocks. Whether it runs before or after `pam_unix`'s update no
longer matters: the stamp is refreshed at the next logon at which the protector opens. Rotation (4.8.3) makes `S'`,
wraps it with a KEK derived before the lock, and under the lock puts the new record first and keeps the old one as
history. Records are never deleted, since blobs name them by id.

**Budget.** Planned with 0.3–0.6 s per Argon2id at 64 MiB; measured on wexgpo2 in step 2: 0.06–0.09 s. A normal logon
is one derivation. The worst logon (current record, 4 history records, one new protector) is six, 3.6 s at 0.6 s, inside the
parent's 8 s deadline.
- **On a machine where it does not fit**, the current record's key is already in the keyring (step 2). The order
  after that is: the one new protector this logon needs (creation, rotation, adding a `password` protector), then the
  history records. The child times each derivation and, before each further one, goes on only if the elapsed time plus
  1.5 times the slowest derivation so far fits its share of the deadline. Otherwise it stops, logs what it skipped,
  and writes only the changes whose keys it already has, so it is not killed at every logon. History records it skips
  stay closed for this session.
- **If the deadline kills the child anyway**, the kernel drops its `flock` and a temporary file it left is ignored
  (C4); the file is the old version or the new one, whole.
- **The server's hold.** It holds the lock only to create a file (random bytes and one write, no KDF), so the
  child's blocking lock waits at most that long.

#### 4.10.2 Logon-less tokens: session 0 refuses to forward (the gate chosen)

**Choice: session 0 refusing to forward**, not a gate at token creation.

Rule: in session 0, a user-scope request from a thread impersonating a user's SID is forwarded to that user's server
only when the impersonation token is **link-bound** (`token_is_link_bound`, H3). Link-bound tokens are:
- tokens session 0 made from a user's server's description over the link (`link_bound_token`);
- the token session 0 builds for a linked session's user (`token_create_session_user`, B216, which
  `get_session_user_token` hands out);
- copies of either (duplication keeps the mark).

The mark is set in two places only: `link_bound_token_own` (session0.c) and `token_create_session_user`
(token.c). `create_token` clears it, and `token_duplicate` copies it, so filtered and restricted copies (through
`filter_token`) keep it. `NtCreateToken` never gets it.

Any other token of a user account that session 0 holds was made inside session 0 without that user's logon: by
`NtCreateToken` with `SeCreateTokenPrivilege`, or by a future S4U `LsaLogonUser` without a password. Such a token is
refused before anything is forwarded, as a logon whose keys are not open: `STATUS_NO_SUCH_LOGON_SESSION`, the status
of a user without a running server.
- **Protect** gives `ERROR_ACCESS_DENIED`, which Windows gives for an S4U token (measurement 4, measured).
- **Unprotect** gives `NTE_BAD_KEY_STATE`, as every unprotect whose keys are closed (4.8.2). That is ours: measurement
  4 measured only the protect.

**Where the check sits, and the token tied to its peer (G1).** The check sits in `DECL_HANDLER(get_protect_key)`
inside the `session0_server && !session0_own_sid( sid )` branch, before `peer_of_sid`. Directly after the level check
it would also refuse session 0's own accounts, whose tokens are not link-bound. The request is forwarded only when the
token is link-bound, and then to the server of the session the token is bound to: the peer is
`x_peer_of_session( token_link_session( token ) )` (a small `token_link_session` accessor), checked to be a server
whose uid's own SID is the token's SID. `peer_of_sid` is not used on this path, so a user with two linked servers is
served by the one the token came from.

Today the second condition follows from `described_token_bound`. But in a development build (`session0_dev`) that
accepts any SID, so one user's server could describe another user's SID and get that user's key forwarded. The extra
compare makes the gate hold by itself.

Why not at token creation:
- **Creation is already gated.** `create_token` needs `SeCreateTokenPrivilege`, and `get_session_user_token`,
  `create_service_token` and `create_linked_token` need TCB or the system role. But that gate decides who may make a
  token, not whether a token made without a logon may open a logged-on user's keys. On Windows even a TCB service's
  S4U token gets no keys.
- **One place instead of many.** A gate at creation would have to be remembered by every future way of making a
  token. The forwarding check is one place, fails closed for any token it does not recognise, and uses a mark the
  server already keeps and copies.

The token of a linked session's user stands for that user's running logon, as `WTSQueryUserToken` does on Windows,
whose logon has its keys. It is allowed, and still fails when the user keyring does not hold `S`.

A user's own server needs no gate: it serves only its own user's SID, every token in it comes from that user's
logons, and an O2 copy (another account in this uid) uses the prefix file. Plain mode (no session 0) is unchanged.

#### 4.10.3 The keyring read (N2, for the reviewer with this step)

Step 1's server side (`keyring_secret` in `server/wex_protect.c`) and what step 2's module must match:
- **The calls.** The server makes raw `keyctl` system calls, no library: `KEYCTL_SEARCH` in `KEY_SPEC_USER_KEYRING`
  for type `user`, description `wex:protect:<SID>:<secret id hex>`, then `KEYCTL_READ` of that serial. Only the user
  keyring is searched, never the session or process keyrings.
- **Permissions.** The server runs as the user's uid but usually does not possess the key: its session keyring may
  not link the user keyring. So the read relies on the uid permissions the module sets (N1). The module calls
  `add_key("user", desc, S, 32, KEY_SPEC_USER_KEYRING)` and then `keyctl_setperm` with all for the possessor plus
  view, read and search for the user. Group and other get nothing, and no timeout is set (revocation is explicit). The
  tests read the key from a password session, an ssh key logon and session 0's forward (the three places of N1).
- **Revocation between search and read.** If the key is revoked or replaced between the two calls, the read fails and
  the key counts as absent (`STATUS_NO_SUCH_LOGON_SESSION`). A read of any length other than 32 bytes is never used.
- **The check value.** Every key read is checked against the record's `kcv` before use; a mismatch is logged without
  key material. A key planted by the same uid passes only if it is `S` itself, and that uid could read a `file`
  protector anyway.
- **No caching.** The key is read per request and wiped after the derivation (P4), so a revocation takes effect at
  the next call.
- **The revocation step.** A drop-in for `user@.service`:
  `ExecStopPost=-+/usr/libexec/wineexplorer/wex-protect-revoke %i`. It starts as root and becomes the user before it
  touches anything.
  - **Why the `+` (found when it was built, not in the reviewed design).** Without it systemd starts the step as the
    user through the unit's PAM service, `systemd-user`, and `pam_systemd` opens a logind session for the step itself.
    The helper then always finds a session of the user and keeps the keys, and that session waits for the unit that is
    stopping (over 20 s in the lab). With `+` there is no PAM and no session.
  - **Unlink, not revoke.** It reads the user keyring (`KEYCTL_READ` on `KEY_SPEC_USER_KEYRING`, which the uid may)
    and **unlinks** every `wex:protect:` key from it (`KEYCTL_UNLINK`, which needs write on the keyring, held by the
    uid), rather than revoking it. `KEYCTL_REVOKE` needs write or setattr on the key itself, which the uid does not
    get, and whether the stop step possesses the key depends on its keyring setup. An unlinked key is no longer found
    by the server's search, so the effect is the same, and the kernel frees it once nothing links it.
  - **A new logon first.** If logind still reports a session of class `user` for the uid when the helper runs (a new
    logon that came in while the old user manager stopped), it unlinks nothing and logs that. The user manager's own
    session (class `manager`, systemd 256 and later; Debian 13 has 257) may still be listed then and is not counted. The test of 4.10.6 shows the order in a
    real `user@.service` stop.
  - **Linger.** A user with logind's linger on never stops `user@.service`, so the keys stay until the machine
    restarts (4.8.7).
- **A reset does not wait for the logoff step** (found at the first logons on an installed machine, 2026-12-23). logind keeps `user@.service`
  for `UserStopDelaySec` (10 s) after the last session, and with linger for ever, so the older keys can still be there at the logon after a
  reset. The module therefore removes all of the account's keys itself, once, as soon as it has decided that there was a reset and before it
  makes or opens anything: a module that is ended at its deadline, or a file that cannot be written, leaves the data closed. This holds in the
  rotation, in the two cases without time, and at an automatic logon, with a kept protector or without. Not where nothing shows a reset
  (the shadow entry cannot be read, or has not changed), and not at the user's own change. A removal that fails is logged and the logon goes on.
  - **Two logons at once after a reset.** The slower one can have read the file before the faster one wrote it, and would take the new key out.
    Its own write is then refused (the file has changed), and it starts once more with the file as it is now, which opens the new record.
    **The limit:** this covers the rotation only. A slower logon without time, or an automatic one, that had read the file before the faster one
    wrote it also takes the new key out, and nothing adds it again: both sessions are without the current key until the next logon. That needs a
    second logon in the same second after a reset; nothing is lost.
  - **Different from Windows, on purpose.** There a running session keeps its keys after an administrator's reset, and only the new logon is without
    them. Our keyring belongs to the account, not to the logon, so from the first logon after the reset the older data is closed in all of the user's
    sessions. It would be closed at their next logon anyway, and the old password opens it again.

#### 4.10.4 The `password` protector (type 1)

The payload, little endian:
- `u16` KDF (1 = Argon2id 1.3), `u32` opslimit, `u32` memlimit in KiB, salt (16), nonce (24);
- the **shadow stamp** (16; at a logon `D` is taken when `auth` has just checked the password, not when the session opens: an administrator may have reset it by then, BXSRV-50):
  `HMAC-SHA256(key = the protector's salt, D)[0..15]`, where `D` is the parent's
  `SHA-256("wex-pwstamp" || sp_pwdp)` (4.10.1). It changes with every password change, a reset on the same day
  included, unlike the day count `sp_lstchg`. It is refreshed at each logon at which the protector opens, so the
  rule of 4.8.3 reads "the shadow entry changed since this protector last opened". It lies outside the AEAD, so a
  refresh needs no re-wrap. It is no new guessing oracle: the entry's own salt is unreadable to the user, and the
  Argon2id protector in the same file already is one;
- `S` under XChaCha20-Poly1305 (48 bytes: 32 plus the 16-byte tag), with associated data = the file's header bytes
  (magic, version, SID) || secret id || type.

The reader caps the limits it accepts from the file, since the file is the user's own: opslimit at most 10 and
memlimit at most 256 MiB. A protector beyond either is skipped and logged.

**The `link` protector (type 4), for older records** (from the code review). A password that opens an older record is
needed only once. From then on the record also holds its secret sealed with the current record's:
- payload: the newer record's id (16), a nonce (24), the older `S` under XChaCha20-Poly1305 (48); the key is
  `HMAC-SHA256(newer S, "wex-history")`, the associated data as above with type 4;
- every later logon opens it without a derivation, whatever the password is by then, also through a chain of links;
- a reset breaks the chain: the current record does not open, a new one is made, and what was linked to the old one
  stays closed until a password that opens one of them is back;
- the older records are tried with the password itself only at the first logon with a changed password, or when the
  current record did not open. Only the module reads this type.

**Where nobody follows the links** (the module does nothing without a password, and Wine's server does not read them):
- **A blank password:** `protect_change` follows the links once more and gives every record it opens a `file` protector
  of its own. They go again at a later logon with a password, once the link has opened the record.
- **Automatic logon:** the same with "kept" `file` protectors, for the older records too (4.11).

A try that ran out of time is not repeated: the older records are tried with a changed password at its first logon only.
Only a very slow machine gets there.

**The state 2, "kept"**, marks a `file` protector that stays beside a password on purpose (automatic logon, 4.8.5).
Wine's server and the module read it and keep it; the module writes and removes it as 4.11 says.

Step 1's parser already skips type 1. The module has its own reader and writer of the format, and the tests
cross-check both ways: files the module writes are read by the server, and files the server writes are read by the
module.

#### 4.10.5 Where it lives

- **The module.** `src/pam_wexprotect/` (GPL-2.0-or-later headers): the module, the format code and the uid-dropped
  child. It links libpam and libsodium; the build machines need `libpam0g-dev` and `libsodium-dev`. It is a native
  64-bit module only, since it is no Windows program.
- **The revocation helper.** `wex-protect-revoke` and the `user@.service` drop-in.
- **No reset marker** (decided 2026-12-22). Earlier drafts had the user tool leave a file for the module. The stamp already shows every reset of a local account, since AccountsService, `passwd` and `chpasswd` all
  write a new shadow entry with a new salt, also for the same password. The marker would have added something only where root cannot
  read the shadow entry (4.8.3). Its writer would have to be root: the accounts helper (`wex-accountsd`) runs as `wexaccounts` without
  capabilities and with a read-only system, on purpose.
- **The warning.** Computer Management's Set Password dialog says in our own words what the user loses, and that setting the old
  password again brings it back (4.8.3).
- **The PAM lines.** In step 2 only a lab script installs them, next to `pam_unix` in `common-auth`, after
  `pam_systemd` (and `pam_mkhomedir`, where present) in `common-session`, and after `pam_unix` in `common-password`
  for `chauthtok`, so it stamps the new entry (the refresh at the next logon covers the other order). The services the module acts in are its
  compiled allowlist (4.8.1): `lightdm`, `login`, `sshd`, and `passwd` for `chauthtok`; never `chpasswd`, `sudo`,
  `su`, `pkexec` or the lockers.

#### 4.10.6 Tests for step 2 (lab, throwaway local accounts only)

On wexgpo2 or wexgpo3, through `pamtester` with the services `login`, `sshd` and `passwd`. Passwords exist only
inside the test jobs and are never printed.
- A password logon loads the current record's key, and the server reads it from the three places of N1.
- `sudo -u` and `su` do nothing (N4).
- The user's own password change: the new protector is `active` and the old one `pending`; the next logon with the
  new password drops the `pending` one.
- A root reset rotates. Without a readable shadow entry it does not, and the old password opens the record again. Older blobs give `NTE_BAD_KEY_STATE` and a
  new blob works (measurement 8).
- **A root reset on the same day as the last change** (`passwd user` right after the account's first logon, also with
  the clock set back) rotates (F1).
- A password PAM accepted with no signal (the shadow entry unchanged since the protector last opened) rotates
  nothing.
- The old password set back opens the history record, but not the record the reset made (measurement 9). It rotates
  once, so a new blob works.
- **A new account:** its first password logon creates the folder and the file with a `password` and a `file`
  protector and loads the key; the second drops the `file` one. A first DPAPI call before any password logon gives a
  `file` protector only, which goes at the second password logon after it (N4, S2). The cross-read test includes a
  folder the module made (S5).
- **Two password logons at once** (`login` and `sshd`, a rotation pending): one write wins, the file stays valid,
  both sessions end up with a working key, and the keyring holds no key that no record names (F2).
- **The deadline kills the child during the write** (a lab build that stops it between the temporary file and
  `rename`): the file is whole, and the next logon works.
- **A slow derivation** (a lab build that slows each one): the current record's key is loaded, and the optional work
  is skipped and logged, not killed.
- **A file with limits above the caps:** that protector is skipped.
- **Revocation in a real user manager stop** (the last session logs off, `user@.service` stops): the keys are gone.
  A logoff followed at once by a new password logon keeps them (F3).
- **A reset with the older keys still loaded:** a logon within ten seconds of the logoff; beside a running session (closed in both, a value made
  afterwards opens in both); with linger on; the old password back within ten seconds; an automatic logon with a kept protector and with only a
  password one; the module ended right after the removal; a write that fails; two logons at once. The user's own change removes nothing.
- A blank password gives a `file` protector (measurement 10).
- A logon with 5 records holds the lock for under 50 ms. The module logs how long it held the lock at debug level,
  and the test reads that line.
- While a test helper holds the lock for 1 s, a first-use protect succeeds; held for 3 s, it fails with
  `ERROR_BUSY`.
- Cross-reading of the format between the module and the server (4.10.4).
- **Suite rows owed from step 1** (`s0_dpapi`):
  - **The user's server down.** Session 0 impersonating a user whose server has exited: unprotect gives
    `NTE_BAD_KEY_STATE` and protect gives `ERROR_ACCESS_DENIED`.
  - **The deadline.** A user's server stopped with `SIGSTOP`: the call ends after 30 s with `ERROR_TIMEOUT`, and
    session 0 serves other requests meanwhile. Then `SIGCONT`, and the next call works.
- **The gate (4.10.2).** A session 0 probe running as SYSTEM makes a token for a logged-on test user with
  `NtCreateToken` and impersonates it: protect gives `ERROR_ACCESS_DENIED`, unprotect `NTE_BAD_KEY_STATE`. The same
  probe with the user's `get_session_user_token` token works, and so do a duplicate and a filtered copy of it. In a
  development build, a link-bound token whose session is not the server of its SID (G1) is refused.

#### 4.10.7 N8, old-format blobs: decided by the owner, 2026-12-21

The owner: "We don't have any real users yet, only these lab machines, so we can support imports for migration but we
won't directly upgrade any existing Wine installs".

So the old format goes from crypt32 altogether (4.6). Step 1 (Wine 243e5c5b) still reads it by default; step 2 removes,
as a commit of its own for the reviewer:
- the old decryption path in `CryptUnprotectData`, with its derivation and SHA-1 fingerprint check;
- the `ReadLegacyProtectedData` setting (`read_legacy_allowed`);
- the `CRYPT_I_NEW_PROTECTION_REQUIRED` answer for old blobs.

Test row: an old-format blob made by our own test data fails with `ERROR_INVALID_DATA`. This replaces the earlier
recommendation (0 on fresh installs, 1 on upgrades) and O3.

**The readers in our tree** (the reviewer's note): rsaenh (`read_key_value`), dssenh (`main.c`) and secur32
(`schannel.c`). Each gets a test row with a refused blob: a clean error, no crash, no silent reuse of the old data.

**Open: a key that is only closed for now looks like no key at all** (from reading rsaenh, not run).
`read_key_container` ignores why `read_key_value` failed, so the container opens empty. For an old blob that is right:
the program makes a new key. But the same happens when the keys are not open in this logon, after a password reset, or
while session 0 does not answer. A program that then generates a key overwrites one that would have opened again later.
To settle with the reviewer before step 2 ships: measure on Windows, with the probe's own container, what
`CryptAcquireContext`, `CryptGetUserKey` and `CryptGenKey` give when the container's key cannot be decrypted, and make
rsaenh follow it. dssenh and schannel need the same look.

**Lab prefixes with old blobs** (the reviewer's note): the step 2 hand-over lists the long-lived ones (candidates: the
Office and licensing prefixes, the U1 guests) and which need a rebuild, so a refused blob there is not taken for a
regression. The list is not made yet. The ISO's template is built fresh each time and is not affected.

### 4.11 Automatic logon: the second protector (reviewed 2026-12-22: GO to build; built 2026-12-23, code review next)

**The problem.** Nobody types a password at an automatic logon. The keys then open only through a `file` protector, and the module drops
that one at the second password logon (D3). An account with a password that is logged on automatically after that finds its keys closed:
`CryptUnprotectData` fails with `NTE_BAD_KEY_STATE` and `CryptProtectData` with `ERROR_ACCESS_DENIED`, so a browser neither reads its
saved passwords nor saves new ones, until somebody logs on with the password. Nothing is lost, but no program says why. The state
"kept" of 4.8.2 is there for this; nothing writes it.

**Who switches it on today.** Setup (`oobe.c`), for a single account with a blank password only: that account has `file` protectors
(4.8.5) and works. It gets into the problem when its user sets a password later and logs on with it. Else an administrator, with
AccountsService (`SetAutomaticLogin`) or by editing lightdm's files. **Windows** keeps the password itself as an LSA secret and logs on
with it, so the keys open.

**1. The setting: lightdm is asked, there is no parser of ours.** The root parent has `/usr/sbin/lightdm --show-config` run and reads the merged
settings. Measured on lightdm 1.32.0-6+deb13u1: it reads `*.conf` only, in name order, from
`lightdm.conf.d` below `/usr/share`, `/usr/local/share`, `/etc/xdg` and `/etc`, then `/etc/lightdm/lightdm.conf`; the last value counts, an empty one
too; `[SeatDefaults]` is `[Seat:*]` (our own installer writes it); `[Seat:seat0]` and `[Seat:seat*]` stay sections of their own; a file with one
bad line is skipped as a whole, with a warning ahead of the settings and status 0. It answers without root too, in 6 ms (warm), and has a line for
each file or folder that it cannot read. The answer is one of three:
- **yes:** any seat section's `autologin-user` is this account, on purpose also when a more specific section empties it again;
- **no:** the output has the expected form, and no section names it;
- **unknown:** anything else: lightdm missing, failed or late, more than 64 KB, a line cut off, or a line of another form than a section, `X  key=value`,
  the list of sources or an empty one (such as that warning); or a `pam-autologin-service` other than `lightdm-autologin` (the module would never
  see the logon of point 6). Lines are judged by their form, not by known keys: a new key of a new lightdm is no "unknown". One line at warning level
  names lightdm's settings as the cause.

The answer decides point 3 and whether the new record of point 5 gets a kept protector, nothing else: "unknown" makes and removes nothing in point 3 and
gives the new record none. An ordinary ("active") `file` protector still goes by D3 with "unknown", as before: a machine without lightdm, where only
`sshd` and `login` log people on, always gets this answer, and its accounts would never be bound to their passwords otherwise. The change of point 4 and the removals of points 5 and 6 do not depend on it.

**How it is started.** Only at a password logon that has a job, after the account was accepted; not for a password change and not in `lightdm-autologin`.
The process closes every descriptor above 2 (the caller may be lightdm's session child or sshd's monitor), has `/dev/null` for input and one pipe
for its output, an empty environment, `/` as its folder, default signal handlers, an empty signal mask and a process group of its own; it becomes
`nobody` without groups and with `no_new_privs`, and then does nothing but the exec, or ends. The parent waits as in `run_job` (SIGCHLD at its default, a parent-death signal in the child, `pidfd` and `poll`), at most 1 s, which
counts against the 8 s of the whole step; after that it ends the group and waits for exactly that process.

**2. The digest (C1).** Locking an account puts `!` before the hash, and our own tools do that. A shadow field that starts with `!` or `*` gives
no digest, so nothing is decided from it: a locked account does not look like a reset one.

**3. At a password logon.** Kept protectors are written and removed where D3 would drop the `file` protector, and nowhere else (C5): only when an
`active` `password` protector opened the record at this logon. Not at the logon that makes a new account's record, not when only the `file`
protector or a `pending` one opened it.
- **yes:** the `file` protector becomes "kept", in place, or one is added when there is none; never a second one beside it. The older
  records that are open get theirs in the same write.
- **no:** a kept one goes like any other.
- **Never the last one (C4):** a kept protector is written only on a record that also has a `password` or a `link` protector after the same
  write, and no removal takes a record's last protector. `make_link` must tell "it has one" from "it could not be added"; only the first
  counts as having one.

**4. A change to a blank password (C2)** turns kept protectors into active ones, on every record. The old password's protector stays, marked
`pending`, as today. Else the next password, for which `pam_unix` asks no old one, would look like a reset.

**5. An administrator's reset.** No `password` protector opens, every stamp differs (4.8.3), and the current record has a kept protector: that is a
reset too, and not a record to go on with. A new record is made; **the kept protectors of all older records go in the same write, before the
older records are tried (C3)**, or the locked values would be linked to the new password. The new record gets a kept protector at once
when the answer is yes: its password protector has today's stamp. The old password back opens the older records again, as in 4.8.3.
The same holds for **a change that follows a reset** (a temporary password that the user has to change in the greeter, or changes with `passwd`): it does
not carry the kept secret over to the new password, but changes nothing, and the logon after it makes the new record. When a very slow machine
has no time to try every password protector or to make the new record, the kept protectors go all the same.

**6. An automatic logon after a reset,** before any password logon: the server would still open the keys by the kept protector. So the module has
an entry point of its own, without a password, for the session phase of the service `lightdm-autologin` only. It acts only with a digest, and
only removes: when every stamp differs, the kept protectors go where another protector stays. It makes no folder, file or record, and puts no key into
the keyring. The keys are then closed until the next password logon, as on Windows, where the stored password no longer fits.

**7. Switched on, no password logon since.** Where WineExplorer switches it on for an account that has a password, it asks for that password at that
moment, as Windows does, and has the second protector made at once. No page of ours does that today; the first one that does must bring it. For
a file edited by hand the gap stays: programs get the errors above, and the module writes one line into the journal at that logon, with the
account's name and no more: its protected data is closed, log on once with the password.

**What it means for security, for the administrator's guide.** With automatic logon, whoever can start the computer, or read its disk, can open what this
account's programs protected: saved passwords, private keys. It is the same on Windows. It holds from the first password logon after it was switched
on until the first one after it was switched off. Switching it off does not change the secret: a backup or an image of the disk made in between
still opens the record's values, later ones too.

**Limits.** While lightdm's settings cannot be read as a whole (a file with a bad line, say), the answer stays "unknown", and a kept protector stays
also after automatic logon was switched off: the safe side for the data, not for its secrecy, which is why it is logged. An administrator who clears the password leaves an empty field: no digest, no signal, and the kept protector goes on opening the old
values at the automatic logon, where Windows would close them. Root can read them anyway. A change by the user at which the module failed (it was
stopped at its deadline, or the file could not be written) looks like a reset afterwards: the data is closed until the old password is set back, from the next logon on also for programs that are open. That
was always so; a kept protector does not help there either. Domain accounts are not in this (4.9): their kept protector
would need an `active` backup record first. Safe Mode refuses the automatic logon in PAM and leaves lightdm's files alone; a password logon there
still finds "yes".

**Tests.** `test-protect`: kept made in place for all open records; not at a first logon, by a `file` protector alone or by a pending one; gone with "no", nothing
changed with "unknown"; reset with a kept protector, also with an older record that has a kept one and a link: closed, and not linked to the
new record; reset with "unknown": the new record has no kept one, the older ones are closed; the old password back; password, blank, new password with "yes": the values still open; lock and unlock with an automatic logon in
between; a disabled blank account; an automatic logon after a reset only removes; a record's last protector stays. The reading of `--show-config`: the
cases measured above, as `nobody` and with files it cannot read, a new key, too much output, a wrong service, a late or missing lightdm; no
descriptor of the caller reaches it. `test-pam` with a service `lightdm-autologin`. On the machine: password logon,
restart with automatic logon, the value opens; then the reset, a restart, and it does not. The time of the command at the first logon after a cold start.

**Measured on an installed machine, 2026-12-23** (Wine 5e6efae2, WE a6df4d16; lightdm logs the account on, programs run beside its desktop):
- Before any password logon a value can be saved (`file` protector). After two password logons the record has `password` and a kept `file`; after a
  restart the value opens.
- After a reset it is closed at the automatic logon at once and after a restart. A value made with the new password opens after a
  restart; the old password back opens the older one. Automatic logon off: the kept one goes at the next password logon.
- An automatic logon after a reset with the older key still in the keyring (linger, looked at before and after): no key is left, with a kept
  protector and with only a password one. The reset alone takes nothing.
- `lightdm --show-config` as `nobody`: 29 to 47 ms with the kernel's caches dropped, 2 to 4 ms warm. Not measured: a disk that is itself cold.
- Console logons (service `login`), 35 checks with real values: the list of 4.10.6 as far as it needs no greeter, the resets within ten seconds, and
  a program that runs across a reset (it loses the older value and has the new one) and across the user's own change (it loses nothing).

**Logons at the real screens, 2026-12-23** (the same machine; the Welcome screen driven with mouse and keyboard, the values read by a program on the user's own desktop). 90 checks, no failure:
- A password logon; a wrong password, then the right one in the same box; the user's own change beside the desktop; a reset right after the logoff; the old password back; lock and unlock, also with a wrong password in between.
- Two users beside each other (Switch User): each opens only their own value, and the logoff of one takes only that one's keys. One after the other.
- A blank password (a click on the tile), and then a first password that the user sets: the values stay open.
- The classic dialog: a wrong password opens nothing, the right one opens the value.
- An expired password, changed at the Welcome screen: the value opens afterwards and at the next logon. With automatic logon switched on for the account: the automatic logon with the expired password ends at the Welcome screen;
  after the change there the value opens, and at the next automatic logon too. (What the screens show meanwhile is B324.)

## 5. Smallest change to stock Wine

- `server/protocol.def`: `get_protect_key` (protocol +1). `server/protect.c` (new, WE-only file): the files, the
  rule, the level check, the forwards.
- `server/wex_secret.c` (new): SHA-256/HMAC moved out of `stored_sd.c`, and the one helper that loads or atomically
  creates a secret file (C4), used by both `stored_sd.c` (`wexsd.key`) and `protect.c`.
- `dlls/crypt32/protectdata.c`: the v2 format, the server call through a private ntdll export
  (`NtWexGetProtectKey`, as `NtLookupWexAccountSid`); the old format is removed (4.6).
- `dlls/rsaenh`: none required; O3 optional.
- The user's server reads `S` from the user keyring or a `file` protector (4.8.2); it never derives a KEK.
- Outside Wine (WE, not stock changes): `pam_wexprotect.so` (C, libsodium, the services of 4.8.1's allowlist,
  installed by `package-wine.sh` next to the existing `pam_exec` lines), the revocation step in `user@.service`, the
  reset warning in our user-management tool, `wex-bkrp-key.service` and its timer,
  `wex-protect-recover.service` (user unit), and the `wex-bkrp` helper (4.9.6, GPL-3.0-or-later if O6 (a)).
- wineserver links no crypto library for this: it reads `S` from the keyring or a `file` protector.
- Listed in `STOCK_CHANGES.md` as one section.

Alternative considered: crypt32 reading the file through an ntdll Unix call, with no server request. It is smaller
for the user scope, but session 0 cannot read users' homes and users cannot read the machine file, so the machine
scope and impersonation need the servers anyway; and the secret would then sit in every calling process.

## 6. B72 (token broker cache)

Recommend: once v2 has shipped (not with it), the token broker protects its refresh tokens with `CryptProtectData` (user scope), as
Windows' Web Account Manager keeps its cache with DPAPI. The cache file's group-read bits (0640, B72) then expose
only ciphertext. The Secret Service stays an option for interactive sessions (password-bound like Windows, but not
reachable from services, `ssh` logons or session 0), O4.

## 7. Choices for the owner (with recommendations)

- **O1, password binding: decided (b)** by the owner, 2026-12-21: "If Windows binds the encryption key to the
  password and it isn't problematic to implement, then yes go ahead and do that". Design in 4.8.
- **O5, domain accounts: decided (c)** by the owner, 2026-12-21: "Build recovery first". The MS-BKRP
  `domain-backup` protector comes first; binding ships for local and domain accounts together with it (4.9, steps in
  4.9.8).
- **O6, the MS-BKRP client: (a)**, a separate helper on Samba's client bindings, GPL-3.0-or-later as a program of its
  own, everything else GPL-2.0-or-later; covered by the owner's 2026-12-09 rule on GPL-3.0 reuse (orchestrator,
  2026-12-21), with the conditions of 4.9.6.
- **O7, shipping step 1 alone: decided no** by the owner, 2026-12-21: "Ship all together". The new format, recovery
  and binding reach users in one release (4.9.8).
- **O2, another account's token in a user's uid** (over-the-shoulder Alice in Bob's server, a user impersonating
  another account's token). (a) A secret for Alice's SID kept in Bob's prefix: Alice's elevated program can protect
  and read its own data there, Alice's real data is not exposed to Bob's uid. (b) Fail. **Recommend (a)**, the reviewer's view
  too; it follows from the one rule of 4.1 and matches how E1-S already gives Alice a prefix-local profile owned by
  Bob's uid (`E1_S_STANDARD_USERS.md:149, 154`).
- **O3, old blobs: superseded by the owner's N8 decision (4.10.7): crypt32 does not read them; an import may.** The
  choices were: (a) Read forever, re-protect when programs save, rsaenh re-saves at load. (b) Stop reading them
  after a release. **Recommend (a)**.
- **O4, B72.** **Recommend** DPAPI for the token cache once v2 has shipped, the Secret Service later as an option.

Order: O1 changes what a secret file holds and how it is unwrapped, so it is the owner's call **before** the server
part is written; O2-O4 do not change the format and can follow. The measurements of section 8 come first too.

## 8. Measurements before code (Windows lab VM, test data only)

A probe of ours, GPL-headed, makes every blob itself; it reads no existing master key, credential store or blob and
prints no key material, only return values and error codes. Run where the orchestrator and the UWP agent agree.
1. User A's blob unprotected by user B: the error.
2. A `CRYPTPROTECT_LOCAL_MACHINE` blob of A unprotected by B, by SYSTEM, by a Low and an AppContainer process of B.
3. User scope from a Low and from an AppContainer process of A (protect and unprotect, both ways with A's medium).
4. A service impersonating A without A's profile loaded: the error.
5. `CRYPTPROTECT_VERIFY_PROTECTION` on a fresh blob (expect TRUE, no `CRYPT_I_NEW_PROTECTION_REQUIRED`).
6. A service impersonating A at `SecurityIdentification` and at `SecurityAnonymous`: protect and unprotect, the error
   (expected `ERROR_BAD_IMPERSONATION_LEVEL`).

**Results of run 4** (UWP agent, Hyper-V Win10-B, 10.0.19045.6466, probe 6A013177..., 2026-12-21; B is a new
standard account logged on as a batch job, for which the run granted it `SeBatchLogonRight`):
1. `NTE_BAD_KEY_STATE` (0x8009000B) for B at medium, Low and in an AppContainer.
2. Machine blobs of A (made at medium, Low and in an AppContainer) open for B at medium, Low and AppContainer, and
   for SYSTEM. SYSTEM without impersonation gets `ERROR_PATH_NOT_FOUND` (3) for A's user blob.
3. All directions work: Low and AppContainer (no capabilities) protect and unprotect in user and machine scope,
   and A's medium opens their blobs and they open its.
4. (Run 5, guest restarted so that B's hive was unloaded; the S4U logon did not load it.) An S4U token of B, at
   the impersonation level, cannot protect: `ERROR_ACCESS_DENIED`, the same as in run 4 with the hive loaded. So
   "the keys cannot be opened in this logon" is `ERROR_ACCESS_DENIED` whatever the profile's state; crypt32 uses it
   for a password-bound record that is not loaded (4.8.2).
5. TRUE, last error 0: no `CRYPT_I_NEW_PROTECTION_REQUIRED` on a fresh blob.
6. Identification: protect `ERROR_ENCRYPTION_FAILED` (6000), unprotect `ERROR_ACCESS_DENIED` (5). Anonymous: the
   thread token cannot be opened (1347), protect 6000, unprotect 5. At impersonation, with A's hive loaded, both work.

On a throwaway account T only (made for the run, deleted with its profile afterwards; passwords only inside the
broker's jobs):
7. T protects; T changes its own password (old one given): T's blob still opens.
8. An administrator resets T's password: T's older blobs fail (the error), a new blob works.
9. The administrator sets the old password back: do the older blobs open again, and the one made after the reset?
10. T with a blank password (console-only rule lifted for the run and restored): protect and unprotect, and the blobs
    made with a password.

**Results of the password run** (UWP agent, Win10-B, probe BD36FCB7..., RUN.txt 392ED159..., 2026-12-21; T a
throwaway standard account, its steps started with its name and password and its profile loaded, an interactive
logon through the secondary logon service; A's from an elevated session):
7. T changes its own password (old one given): the blob made before opens; new blobs work.
8. An administrator resets T's password: both older blobs fail with `NTE_BAD_KEY_STATE` (0x8009000B); a new blob
   works.
9. The administrator sets the old password back: the blobs made before the reset open again; the one made after the
   reset fails with `NTE_BAD_KEY_STATE`.
10. A blank password set by the administrator: as a reset. Every older blob fails with `NTE_BAD_KEY_STATE`; a new
    blob works.
These match 4.8.3 as designed: a reset rotates and keeps the old record in the history; the old password back opens
the history record again but not the one the reset made (its protector is for the reset's password). The error of
an unprotect whose record is not open is `NTE_BAD_KEY_STATE`; a protect without open keys fails with
`ERROR_ACCESS_DENIED` (measurement 4). crypt32 uses each for its direction.

**Stored key pairs, measured on Windows 10 19045, 2026-12-23** (`scripts/bxsrv12-key-winprobe.c`; a throwaway account, key sets of the probe's own,
no key bytes printed; "open" means that the pair signs and the signature fits). RSA and DSS gave the same except where noted. "Ours" is what the suite
tests (`s0_dpapi`, `s0_dpapi_logon`).

| | Windows | Ours |
|---|---|---|
| K1: a pair is made and the process ends without closing the key set | it is stored, and open afterwards | the same (suite) |
| K2: after a reset, `CryptAcquireContext` of a set with a closed pair, also when its other place is empty | `NTE_BAD_KEY_STATE` (0x8009000B) | the same |
| K2: the same with `CRYPT_NEWKEYSET` | `NTE_EXISTS` (0x8009000F) | the same |
| K2: `CryptGenKey` and `CryptImportKey` over the closed pair, or into the empty place beside it | not reachable: the set does not open | the same |
| K2: `CRYPT_DELETEKEYSET`, then a new set of that name | both succeed, another pair | the same |
| K2: a new key set with the new password | works | the same |
| K3: the old password back | every pair of before is open again; the set that was made anew after the reset does not open (`NTE_BAD_KEY_STATE`) | the same (the set made anew: not tested) |
| K4: a machine key set that the user may only read | it opens and signs; `CryptGenKey` and `CryptImportKey` give `ERROR_ACCESS_DENIED`; the stored pair is unchanged | the same |
| K4: an empty one of that kind | `CryptGetUserKey`: `NTE_NO_KEY`; signing: RSA `NTE_BAD_KEYSET`, DSS `NTE_NO_KEY`; `CryptGenKey`: `ERROR_ACCESS_DENIED` | not compared |
| A certificate whose key set (the user's) is closed, while the machine has one of the same name: `CryptAcquireCertificatePrivateKey` | not measured | `CRYPT_E_NO_KEY_PROPERTY`; the machine's key is not taken |

Until this measurement our key set opened and only its use failed (`NTE_BAD_KEY_STATE` from `CryptGetUserKey`), and a program could make a new pair in the
empty place beside a closed one. Changed 2026-12-23, as the reviewer decided. The flags for a closed pair in an open key set are gone with it: they
were set only while a set was opened.

## 9. Tests (when built)

crypt32 `protectdata.c` tests (both architectures): round trips per scope, entropy, a tampered blob, an
old-format blob refused with `ERROR_INVALID_DATA`. Suite: user B cannot unprotect A's blob; a machine blob of A opens for B
and for SYSTEM (the BXSRV-12 measurement as a test, through rsaenh's machine key set); a 32-bit and a 64-bit program
share one user's blobs; a session 0 service impersonating a logged-on user succeeds, and fails once that user's server
is gone, and is refused at identification level; the deliberate difference pinned: a user-scope blob of SYSTEM inside
a user's session does not open for session 0's SYSTEM, nor for the user's medium programs, while a machine-scope blob
opens for both; with session 0 configured and stopped, the machine scope fails and no `machine` file appears in the
user's prefix; a secret file interrupted before its link (a stale temporary) is ignored and the next call creates the
file; a tampered byte anywhere from info0 to the ciphertext fails the MAC; the secret files' owner and mode.

## Review log

- Draft 1 (c533492a), Session 0 reviewer, 2026-12-21: CHANGES. C1 keyed MAC, encrypt-then-MAC, separate keys with the
  entropy (4.4); C2 impersonation level (4.2, measurement 6); C3 fallback by configuration (4.1, 4.3); C4 atomic
  creation, shared helper with `wexsd.key` (4.1, 5). Answers: (1) server derivation kept, reason restated as one path,
  not secrecy; transport as `NtLookupWexAccountSid` (4.2). (2) both forwards accepted; session 0 forwards by SID
  through the map to the SID's own server (4.2). (3) one rule, effective SID selects `protect/<SID>` in the server's
  prefix; the SYSTEM divergence is deliberate and tested (2, 4.2, 9). (4) O2 (a) follows from (3). Notes: N1 forgeable
  old blobs, a switch to stop reading them, best-effort re-save (4.6); N2 per-prefix secrets (4.7); N3 the server
  returns an error for a wrong secret id (4.2); N4 B72 only after v2 ships (6).
- Draft 2 (ba38ff5e), Session 0 reviewer, 2026-12-21: **GO for the design.** Zero IV safe as a stated requirement
  (single-use keys; the server draws the salt for "new", 4.2, 4.4). Implementation notes folded in: bcrypt primitives
  (4.4), fixed-width scope and exact salt length (4.2), O4 matches section 6, O1 and the measurements before code (7).
- Draft 3, 2026-12-21: the owner chose O1 (b). New section 4.8 (our PAM module and the kernel user keyring, protectors,
  password changes and resets, domain accounts, logons without a password, what it protects); a user's secret moves
  to the home (per account); O5 (domain accounts) is new; measurements 7-10.
- Draft 3 (30fd61aa), Session 0 reviewer: CHANGES. The PAM module accepted in principle, the kernel user keyring,
  history and libsodium accepted. P1 no rotation by inference: service allowlist, `PAM_USER` check, rotation only on
  an `sp_lstchg` advance or our tool's marker (4.8.1, 4.8.3); P2 `auth` stashes the authtok in `sodium_malloc`
  memory, the uid-dropped child derives in `open_session`, explicit Argon2 limits, wiped at the end of
  `open_session` (4.8.1); P3 `chauthtok` on UPDATE only, the old protector pending until confirmed, blank gives a
  `file` protector, `flock` (4.8.2, 4.8.3); P4 one key per record, no caching in the server, revocation from
  `user@.service`, linger and user namespaces (4.8.1, 4.8.2, 4.8.7). N1 SID in the AEAD's associated data; N2
  automatic logon needs `S` open; N3 O5 (since decided (c)); N4 a `sudo -u` test (4.9.7).
- Draft 4, 2026-12-21: the owner chose O5 (c). New section 4.9 (ClientWrap from [MS-BKRP], the backup record before
  any binding, recovery at logon and in the background, the controller's authentication, join/leave/key change, the
  helper and its licence (O6), lab tests, steps); O7 decided by the owner: everything ships together.
- Draft 4 (b1b53165), Session 0 reviewer: CHANGES, direction accepted. Questions: restore in the logon child accepted
  with D2 and D4; the GPL-3.0 helper boundary sound, O6 (a) supported; "active after one restore" right; refusing
  NTLM agreed. D1 Kerberos does not prove a controller: the controller from the secure channel, the three-part
  `ldap/` name to verify, a changed key adopted only after a delay, test 8 (b) (4.9.3, 4.9.4, 4.9.7); D2 the pending
  KEK in the keyring, so the recovery service finishes without a logon (4.9.4, test 10); D3 a protector dropped only
  after its successor opened `S` at a later logon (4.8.3, 4.8.5); D4 the parent's deadline and process group, the
  Argon2 share, no `kinit`, the helper's start, the backup record only in the user's service (4.8.1, 4.9.2, 4.9.4);
  D5 O7 recorded (4.9.8, 7). N1 key permissions; N2 the `PAM_SERVICE` check; N3 nothing stashed ends quietly; N4 the
  unit's confinement; N5 writable controllers; N6 how the service is started; N7 the certificate checks are format
  checks; 4.8.7 the limits of recovery; the pipe protocol fixed, the bindings pinned (4.9.6).
- Draft 5, 2026-12-21: the above. O6 decided (a) under the owner's 2026-12-09 rule (orchestrator).
- Draft 5 (d06867d5, 3c7c96ad, 1d182544), Session 0 reviewer: **GO for the design.** Notes folded in: I1 the secure
  channel's peer, not a locator call; I2 the pending key's salt and limits, derived before the history attempts; I3
  `PR_SET_PDEATHSIG` before exec; I4 after `pam_systemd`, `PathExists=`; I5 no two-controller alternative; I6 the
  helper's closed environment checked in the lab. Step 1 may start; steps 2 and later wait for measurements 7-10;
  each step to the reviewer on its branch before the next.
- Step 1 (Wine 243e5c5b, WE 8aac7f3d), Session 0 reviewer, 2026-12-21: **GO** for a batch. Step 2's design to carry:
  the password KDF outside the folder lock, the gate for logon-less tokens with the choice named, N8 to the owner,
  the keyring read (N2) reviewed with it, suite rows for the user's server down and the deadline.
- Step 2 design (4.10), 2026-12-21: the lock covers one read-compare-write, every KDF before it (4.10.1); session 0
  refuses to forward for a token that is not link-bound (4.10.2); the keyring read laid out for review (4.10.3); the
  `password` protector's layout (4.10.4); tests including the owed suite rows (4.10.6); N8 recommended 0 on fresh
  installs, for the owner (4.10.7).
- Step 2 design (d968698b), Session 0 reviewer, 2026-12-21: GO to build after three changes; the lock scheme and the
  gate are sound. Revised:
  - F1: a shadow stamp, keyed by the protector's salt and refreshed when the protector opens, replaces `sp_lstchg`;
    the root parent reads the entry (4.10.1, 4.10.4, 4.8.3).
  - F2: a new `S'` enters the keyring only after the `rename` (4.10.1 step 5).
  - F3: the helper unlinks the keys, and skips while logind still has a session (4.10.3).
  - G1: the token's link session must be the server found by the SID (4.10.2).
  - G2: the refusal is "keys closed"; the unprotect error is marked as ours (4.10.2).
  - N1: the history only after the current record fails, and 4.8.3 aligned.
  - N2: the current record's key first, optional work skipped on a slow machine.
  - N3: KDF limit caps.
  - N4: the first password logon creates the record; the old-password-back case rotates once.
  - N5: linger.
  - Tests added (4.10.6).
- Step 2 design (5e5e87c2), Session 0 reviewer: **GO to build**. Folded in:
  - S1: the time-left rule, with the needed new protector before the history (4.10.1).
  - S2: a new account's record gets a `file` protector too, dropped by D3 (4.8.5).
  - S3: only `user`-class sessions count (4.10.3).
  - S4: rotate only when every `password` protector's stamp differs; the module after `pam_unix` in the password
    stack; no `D`, marker only (4.8.3, 4.10.1, 4.10.5).
  - S5: `PR_SET_DUMPABLE`, the folder's rules, the home directory (4.10.1).
  - S6: the peer from the token's session (4.10.2).
  - The optional "reopen the history record instead of rotating" is not taken: rotation matches Windows.
- Changed while building step 2, for the code review: the revocation step runs with systemd's `+`, as root until it has
  become the user (4.10.3).
- Step 2 code (Wine b69a6bec, WE f82ada57), Session 0 reviewer: Wine GO, the logoff change GO. Changed in the module:
  - F1: older records that once opened stay open at later logons, by `link` protectors (4.10.4).
  - F2: a password changed between the logon and its session replaces the one that was kept; and when the `file`
    protector opens the record, a new `password` protector needs no sign of a reset, since nothing can be lost.
  - S1 to S5: the child's parent-death signal after the uid change, a status only from the module's own child, leftovers
    of an ended writer removed under the lock, an earlier kept password dropped, the later `user-...` session classes,
    `-+` for the logoff step.
  - The reserved "kept" state (4.10.4).
- Step 2 code (Wine 7e4f5384, WE e2934934), Session 0 reviewer: **GO**. N1, the older records with a blank password and
  with automatic logon, and N2 are in 4.8.5 and 4.10.4; the blank case is built, the automatic logon setting is not.
- N8 decided by the owner, 2026-12-21: no upgrades of existing installs, imports for migration. The design was read
  through with that in mind (the Orchestrator asked): crypt32 no longer reads the old format, and its switch and the
  re-protect path go; format versions and replaceable protectors stay for our own updates (4.6, 4.10.7).
- Step 2, after the code review (Session 0 reviewer, 2026-12-22: GO for the older records with a blank password, WE 59fc33ca): a blank
  password also follows links to an older record that opens by a `file` protector of its own. rsaenh: a key pair is stored when it is
  made or imported (stock Wine stored a made one when the key set was closed, so a crash lost it), and the call fails with the
  storing's error when it cannot be; the container keeps the key it had. dssenh did both already. schannel reads the stored key
  itself: with a closed one `AcquireCredentialsHandle` fails and nothing else happens. Which errors Windows gives for the two is not
  measured. Rows: a key that cannot be stored, a crash after `CryptGenKey`, schannel with a closed key (`s0_dpapi_logon`); session 0
  stopped (`s0_dpapi`).
- Session 0 reviewer, 2026-12-22 (WE 14adbf6e, Wine 10a8d117): GO for storing only the key that was made, and for the warning. Decided: no
  reset marker. The stamp shows every reset of a local account, also after a logon that ran out of time, so its reader is removed (the
  module's exit status with it), and an account without a readable shadow entry gets a log message of its own (4.8.3).
- Session 0 reviewer, 2026-12-23: a reset within ten seconds of the logoff left the older data open. Decided: at a reset the module takes all of the
  account's keys out of the keyring first, whatever sessions run, and adds what opens afterwards (4.10.3); the difference from Windows for a
  running session is meant. WE a6df4d16: GO as code, the second pass included; its limit and the closed programs of 4.11's missed change noted.

## Sources

- [CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)
- [Example C Program: Using CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/seccrypto/example-c-program-using-cryptprotectdata)
- [CryptUnprotectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptunprotectdata)
- [ProtectedData class](https://learn.microsoft.com/en-us/dotnet/api/system.security.cryptography.protecteddata)
- [CryptUpdateProtectedState](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptupdateprotectedstate)
- [DPAPI backup keys on AD domain controllers](https://learn.microsoft.com/en-us/windows/win32/seccng/cng-dpapi-backup-keys-on-ad-domain-controllers)
- [DPAPI MasterKey backup failures](https://learn.microsoft.com/en-us/troubleshoot/windows-server/certificates-and-public-key-infrastructure-pki/dpapi-masterkey-backup-failures)
- [MS-BKRP]: BackupKey Remote Protocol, Microsoft Open Specifications, revision 27.0 (2024-04-23),
  [learn.microsoft.com/openspecs/windows_protocols/ms-bkrp](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-bkrp/)
  (cited by section number; nothing copied)
