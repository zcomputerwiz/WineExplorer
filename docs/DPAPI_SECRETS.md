<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# One secret per user and one per machine for CryptProtectData (BXSRV-12 design note)

Status: draft 3, 2026-12-21, for the Session 0 reviewer: the owner chose O1 (b), password binding; section 4.8 is
new, the rest is draft 2 with the reviewer's GO. Waiting for that review and the Windows measurements before code. Draft 1 (c533492a) got CHANGES: C1 keyed MAC,
C2 impersonation level, C3 fallback by configuration, C4 atomic creation; answers and notes N1-N4 folded in (listed
at the end). No code yet. Base: Wine development 8a4efed1, WE master
2788fb9e. Facts about our system are cited from our own docs and code; Windows behaviour is from Microsoft's public
documentation, and the points marked **measure** still need a black-box probe on test data the probe makes itself.

## 1. Today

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
| Another user's blob | fails; **measure** the error (expected `NTE_BAD_KEY_STATE`) | |
| Low integrity, AppContainer caller of the same user | **measure** (expected: works for Low; AppContainer unknown) | |
| Old blob that should be re-protected | `CRYPTPROTECT_VERIFY_PROTECTION` returns TRUE with `CRYPT_I_NEW_PROTECTION_REQUIRED` | `CryptUnprotectData` |
| Caller with an identification or anonymous impersonation token | **measure** (expected `ERROR_BAD_IMPERSONATION_LEVEL`) | |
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
| no session 0 configured (plain Wine, tests) | the same names in the one prefix | the prefix's owner | that prefix's server |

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
  identification token would get the user's keys (**measure** the Windows error, expected
  `ERROR_BAD_IMPERSONATION_LEVEL`).
- In a user's server: for the user's own SID, `S` from the user keyring or a `file` protector (4.8); for any other
  SID, that SID's file in the user's prefix (SYSTEM and the service accounts of that session, over-the-shoulder
  Alice). So a medium program cannot open what SYSTEM protected in user scope there,
  with the same error as another user's blob, as on Windows. A user's uid never gets session 0's SYSTEM key
  (section 2, deliberate difference).
- In session 0: its own tokens get the service files in its prefix. A thread impersonating a user is forwarded **by
  SID through the accounts map to that SID's own server**, never to a server that only holds an O2 copy for the SID,
  over the authenticated reverse channel (`SESSION0_REVERSE_PIPES.md`); the receiving server answers on that channel
  only, and for its own SID only. If the user's server is not running, the call fails as Windows fails without a loaded
  profile (**measure** the error).

### 4.3 The machine scope

A user's server forwards a machine-scope request to session 0 (the routing of `SESSION0_CROSS_SERVER.md`). The
request carries only the scope, the salt and the secret id, and gets back only the key; no caller identity is needed,
since any user on the computer decrypts, as on Windows. With no session 0 configured, the prefix's own `machine` file
is used; with session 0 configured and not answering, the call fails (C3). rsaenh's machine key sets (`HKLM\Software\Wine\Crypto\RSA`, session 0's
registry) then open for SYSTEM and for every administrator alike, which is what the BXSRV-12 measurement lacked.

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
- Errors: a blob whose secret id is not the caller's (another user, a re-created account, a deleted secret) fails with
  the error Windows gives (**measure**); a blob that fails its MAC keeps `NTE_BAD_DATA`.

### 4.5 32-bit and 64-bit

The key comes from the server, so both architectures of one prefix share it; no file is per architecture. Only
`HKLM\...\Crypto\RSA` may land under `Wow6432Node` for 32-bit callers (registry redirection, untested; a separate
question for rsaenh, not this note).

### 4.6 Existing blobs

- The old format (`info0` = `"Wine Crypt32 ok"`) still decrypts with the old derivation, for any caller whose name
  matches, as today. It protects nothing, but refusing it would lose every saved password and machine key set.
- `CRYPTPROTECT_VERIFY_PROTECTION` on an old blob returns TRUE with `CRYPT_I_NEW_PROTECTION_REQUIRED`, as Windows
  does for a blob that should be re-protected, and a `WARN_ONCE` names the old format. crypt32 cannot rewrite the
  caller's storage itself; programs that save again (most password stores) re-protect in the new format.
- rsaenh rewrites a machine or user key set it loaded from an old blob at its next save, and could save at load (O3).
  A re-save at load is best effort: a standard user cannot write HKLM's machine key sets, and a failed re-save never
  fails the load.
- Old blobs need no key, so anyone can forge one: a program that takes a DPAPI blob as proof of who made it accepts
  forgeries as long as the old format is read (N1). A machine setting (draft: `HKLM\Software\Wine\Crypt32`,
  `ReadLegacyProtectedData`, default 1) lets a later release, or an administrator, stop reading it.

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
| A password-handling component | existing, but GNOME's, outside our control | new, small, ours: the reviewer must accept it |

**Recommendation: our own module**, written to `pam_fscrypt`'s and `pam_gnome_keyring`'s pattern (design only, no
code taken):
- `auth` (returns `PAM_IGNORE` always): takes `PAM_AUTHTOK` and keeps only the **derived key**
  `KEK = Argon2id(password, the protector's salt)` (libsodium `crypto_pwhash`, limits tuned to about 0.3 s) in PAM
  data with a wiping cleanup; the password is never stored, logged, written or passed on. If the protector file
  cannot be read yet (home not mounted before `pam_mount`), it keeps the KEK only until `open_session`.
- `open_session` (always `PAM_IGNORE`): in a child that drops to the user's uid (`setresgid`, `setgroups`,
  `setresuid`; no file work as root in the user's home), with a 5 s alarm: opens the protector file without following
  links, unwraps `S` (XChaCha20-Poly1305 AEAD), and adds it to the uid's **user keyring** as `wex:protect:<SID>`
  (`add_key`, permissions possessor and user only). Nothing reaches a Wine process but `S` through the keyring.
- `close_session`: when the user's last session ends (logind's session list for the uid), the key is unlinked and
  revoked: gone at logoff, as LSA drops a logon session's keys.
- `chauthtok` (password stack, `PAM_UPDATE_AUTHTOK`): see 4.8.3.
- A failure of any kind (no file, wrong format, timeout) is logged without key material and returns `PAM_IGNORE`:
  **this module can never make a logon fail or hang longer than its alarm.**

The user's server reads `S` from the user keyring (`keyctl` system call, no library) when a user-scope key is asked
for; session 0's forwards (4.2) reach it through that server. Wine processes never see the password or the KEK.

#### 4.8.2 Protectors and the file format

`~/.local/share/wineexplorer/protect/<SID>`, the user's uid, 0600 in 0700, written atomically (C4):
- header: magic `WEXPROT`, version 1;
- one or more **secret records** (the current one first, older ones as history): secret id (16 bytes), creation
  time, and its **protectors**, each: type, KDF id and limits, salt (16), nonce (24), `AEAD(KEK, S, aad = header ||
  secret id || type)`.
- Protector types: 1 `password` (Argon2id KEK); 2 `file` (no KEK: `S` stored as is, protected by the file's
  permissions alone, the design before O1); 3 `domain-backup` (4.8.4, later). Adding or removing a protector never
  changes `S`, so no data is re-encrypted.
- The server reads `S` from the keyring; if the key is not there, from a `file` protector; otherwise the call fails
  as Windows fails when the keys cannot be opened (**measure** the error, measurement 4).

#### 4.8.3 Password changes

- **By the user, old password known** (our tools, `passwd` in a terminal, the greeter's expired-password dialog,
  anything through PAM's password stack): `chauthtok` derives the old and new KEKs, unwraps `S` with the old, adds a
  `password` protector for the new and drops the old one, in one atomic file replacement. Data stays readable.
- **No old password** (root's `passwd user`, `chpasswd`, our user tool's reset, `usermod -p`, which bypasses PAM):
  nothing is re-wrapped. At the next password logon the `password` protector does not open with a password PAM has
  just accepted: that is how we notice the mismatch. The module then **keeps the old record untouched** (moved to the
  history) and creates a new `S'` (new id) with a protector for the new password, and logs the mismatch (no key
  material). Blobs made before the reset fail; new ones work. This is Windows' result after a reset (**measure**,
  measurements 7-9).
- **Old password back** (the administrator sets it again): the next logon also tries the history records; any record
  that opens is loaded too, so the older blobs open again (**measure**, measurement 9).
- **Our user-management tool** warns before a reset, in our own words: the user's protected data (saved passwords,
  certificates' private keys) can no longer be opened unless the old password is set again.

#### 4.8.4 Domain accounts (GPO/AD lab, winbind/sssd)

PAM gives the domain password at logon, so 4.8.1 works unchanged; offline logons with cached credentials also give
it.

**Recognising a domain account at logon:** by its SID, not by the PAM stack that authenticated it. The module (root,
in `auth`) looks the user's uid up in the accounts map (`/etc/wineexplorer/accounts.map`, root:wexsys 0640); a
SID under the computer's own account domain (`S-1-5-21-<machine>`) is local, any other `S-1-5-21-` SID is a domain
account. An account missing from the map (not yet synced) gets nothing at this logon: no protector is made, so
the first DPAPI call makes a `file` protector as in 4.8.5.

**Joining or leaving a domain:** local accounts keep their SIDs and protectors; nothing is re-wrapped. Joining adds
domain accounts, which start on a `file` protector under O5 (a). After leaving, domain accounts can no longer log on
(Windows keeps cached logons for a while; ours follow sssd/winbind's cache), and their protector files stay as they
are; joining again with the same SIDs finds them. A `domain-backup` protector, once it exists, is added at the next
logon of a domain account; the `file` one is dropped only after the `password` one has been written.

**A password changed on another computer** is the case Windows covers with the domain's backup key (MS-BKRP,
the BackupKey protocol; Samba's AD DC implements its server side): the master key's backup copy, wrapped for the DC,
is unwrapped by the DC and re-wrapped with the new password. Without it the data would be lost where Windows keeps
it, so a `domain-backup` protector (type 3) is needed before domain accounts get a `password` protector at all.
Until it exists, domain accounts keep a `file` protector (4.8.2). This is a choice for the owner (section 7, O5).

#### 4.8.5 Logons that supply no password

| Logon | Windows | Ours |
|---|---|---|
| Automatic logon | the password is stored as an LSA secret (`DefaultPassword`), so the keys open | no password at logon: an account set for automatic logon keeps a `file` protector (our setting adds it), which is as strong as Windows' stored password; the keys open |
| Blank password | the key is derived from the empty password: no real protection | a `file` protector (no KEK from an empty string); console only, as now |
| ssh with a key | no password: DPAPI cannot open the keys unless they are already open (**measure**, the S4U case) | works while the user has a password session (the user keyring holds `S`); otherwise fails as Windows does |
| Service or scheduled task as the user, stored password | the stored password logs on: keys open | we have no stored-password logons yet; when they come, they must run the same unwrap. Until then: works while the user is logged on, else fails (a difference only where Windows has a stored password) |
| Task "do not store password" (S4U) | keys do not open (local resources only) | same: works only while the user keyring holds `S` |
| Over-the-shoulder elevation (Alice in Bob's uid) | Alice's password: her keys open | Alice's token uses the Alice-in-Bob file (O2), a `file` protector in Bob's prefix; her own secret is never opened in Bob's uid |
| A session already running when this ships | n/a | the first call finds no secret and makes `S` with a `file` protector; the next password logon adds a `password` protector and drops the `file` one. No program fails meanwhile |
| Fingerprint, smart card at the greeter | Windows Hello and smart cards have their own key paths | not offered by our greeter today; if added, each needs a protector type of its own |

None of these makes a logon fail: the module only ever returns `PAM_IGNORE`, and no program fails at start where
Windows works (a missing key fails only the DPAPI call, as on Windows).

#### 4.8.6 Machine scope and SYSTEM

Unchanged: the machine secret and session 0's service secrets have no password (4.1); Windows does the same with
its DPAPI_SYSTEM secret.

#### 4.8.7 What it really protects

- **Root can still take the key while the user is logged on**: from the user keyring, from the server's memory, or by
  replacing the PAM module to catch the next password. So can the account's own uid. The same holds on Windows for an
  administrator and for LSA.
- The gain is for **data at rest and logged-off users**: a stolen disk or a backup of the home, or root while the
  user is logged off (until the user's next logon), no longer opens a user's protected data without the password.
  Accounts with a `file` protector (automatic logon, blank password, domain accounts until 4.8.4) keep today's
  protection: Unix permissions.

## 5. Smallest change to stock Wine

- `server/protocol.def`: `get_protect_key` (protocol +1). `server/protect.c` (new, WE-only file): the files, the
  rule, the level check, the forwards.
- `server/wex_secret.c` (new): SHA-256/HMAC moved out of `stored_sd.c`, and the one helper that loads or atomically
  creates a secret file (C4), used by both `stored_sd.c` (`wexsd.key`) and `protect.c`.
- `dlls/crypt32/protectdata.c`: the v2 format, the server call through a private ntdll export
  (`NtGetWexProtectKey`, as `NtLookupWexAccountSid`), the old format read-only.
- `dlls/rsaenh`: none required; O3 optional.
- The user's server reads `S` from the user keyring or a `file` protector (4.8.2); it never derives a KEK.
- Outside Wine (WE, not a stock change): `pam_wexprotect.so` (C, libsodium, about 600 lines, `auth`, `session` and
  `password` stacks of the greeter and `common-password`, installed by `package-wine.sh` next to the existing
  `pam_exec` lines), and the reset warning in our user-management tool.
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
- **O5, domain accounts (new with O1 = b).** A domain password changed on another computer would leave the data
  closed where Windows recovers it through the domain's backup key (4.8.4). (a) Domain accounts keep a `file`
  protector until a `domain-backup` protector (MS-BKRP against Samba's DC) exists, then get a `password` protector;
  (b) bind them to the password at once and accept the loss on a password change elsewhere; (c) build the
  `domain-backup` protector first and ship password binding for domain accounts with it. **Recommend (a)**: no data
  loss where Windows keeps it, and local accounts get the binding without waiting.
- **O2, another account's token in a user's uid** (over-the-shoulder Alice in Bob's server, a user impersonating
  another account's token). (a) A secret for Alice's SID kept in Bob's prefix: Alice's elevated program can protect
  and read its own data there, Alice's real data is not exposed to Bob's uid. (b) Fail. **Recommend (a)**, the reviewer's view
  too; it follows from the one rule of 4.1 and matches how E1-S already gives Alice a prefix-local profile owned by
  Bob's uid (`E1_S_STANDARD_USERS.md:149, 154`).
- **O3, old blobs.** (a) Read forever, re-protect when programs save, rsaenh re-saves at load. (b) Stop reading them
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

On a throwaway account T only (made for the run, deleted with its profile afterwards; passwords only inside the
broker's jobs):
7. T protects; T changes its own password (old one given): T's blob still opens.
8. An administrator resets T's password: T's older blobs fail (the error), a new blob works.
9. The administrator sets the old password back: do the older blobs open again, and the one made after the reset?
10. T with a blank password (console-only rule lifted for the run and restored): protect and unprotect, and the blobs
    made with a password.

## 9. Tests (when built)

crypt32 `protectdata.c` tests (both architectures): round trips per scope, entropy, a tampered blob, the old format
read with `CRYPT_I_NEW_PROTECTION_REQUIRED`. Suite: user B cannot unprotect A's blob; a machine blob of A opens for B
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

## Sources

- [CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)
- [Example C Program: Using CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/seccrypto/example-c-program-using-cryptprotectdata)
- [CryptUnprotectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptunprotectdata)
- [ProtectedData class](https://learn.microsoft.com/en-us/dotnet/api/system.security.cryptography.protecteddata)
- [CryptUpdateProtectedState](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptupdateprotectedstate)
- [DPAPI backup keys on AD domain controllers](https://learn.microsoft.com/en-us/windows/win32/seccng/cng-dpapi-backup-keys-on-ad-domain-controllers)
- [DPAPI MasterKey backup failures](https://learn.microsoft.com/en-us/troubleshoot/windows-server/certificates-and-public-key-infrastructure-pki/dpapi-masterkey-backup-failures)
