<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Our programs are signed, and the administrator's prompt names them

Decided by the owner on 2026-12-30: signed with a key of the project, a test key for now (OS-215). Before, the prompt said "Unknown publisher" for
`wexfileop.exe`, the Registry Editor and every other program of ours, as it does for a program from anywhere, and users learn to ignore such a line.

## How it works

1. `installer/signing/make-signing-key.sh` makes a root and, under it, the key that signs. They stay on the machine that makes the images, in
   `/root/wineexplorer-signing` (or `WEX_SIGNING_DIR`), readable by root alone.
2. `installer/package-wine.sh` signs every `.exe` of our Wine installation, 64 and 32 bit (`installer/signing/sign-programs.sh`, Debian's `osslsigncode`; about 3 KB
   for each). Without a key the packages are made as before and the prompt says "Unknown publisher"; `WEX_SIGN_REQUIRED=1` makes that an error.
3. `consent.exe` knows the SHA-256 of our root (`src/include/wexsign.h`). A program whose signature is good and whose only fault is that no certificate store
   knows the root is ours when the root is that one. The prompt shows the name in the certificate, today "WineExplorer (test)", on blue.

What the prompt does not do: it approves nothing by itself, for no signer (`E1_DECISIONS.md`). Every other answer is as before: unsigned, changed, expired, made for
something else or under another root of the same name is "Unknown publisher".

**The root is in no certificate store.** There it would vouch for web sites and other publishers as well, and whoever got hold of a test key could pass for any of them. This way the worst
is a program that passes for ours in the prompt.

**The same program and key give the same bytes.** The time in a signature is the first day of the certificate, not today, so a program that has not changed is not a changed
file for an update (`UPDATES_DESIGN.md`, section 4), and two builds can be compared.

## What others do (looked up on 2026-12-30)

| Who | What | What we take from it |
| --- | --- | --- |
| Windows | The prompt sorts programs into three kinds: Windows' own, a verified publisher, not verified. All system files are signed, many by catalogs: one signed list of hashes, the files themselves unchanged | Our own programs as a kind of their own, known by our root. The signature is in the file: Microsoft calls that the easier way, and it stays with a program that is copied. A catalog would save an update nothing here, because our signatures do not change with the day |
| Debian | Signs the index of the packages, not files; the exception is what starts the computer (GRUB, shim, kernel), signed by a service of its own that gets the finished programs and gives back detached signatures | The packages themselves are covered by `UPDATES_DESIGN.md` in the same way. For the real key: the machine that builds does not hold it |
| Fedora | A signature for every file in a package since the Signed RPM Contents change, checked only where the administrator installs the plug-in for it | Nothing now. It would cover our Linux programs too, which no prompt shows |
| Bitcoin Core | Everybody builds the same unsigned program, a few people sign, the signature is published by itself and attached (`osslsigncode attach-signature`) | The way for the real key; our signing is repeatable already, which it needs |
| SignPath Foundation | Certificates that Windows trusts, free for open source; the publisher is then "SignPath Foundation" | Not for the prompt, which should name WineExplorer. Worth a look if we ever publish programs for Windows |

Sources: Microsoft Learn, "How User Account Control works", "Understanding executable file signing", "Release-Signing a Driver Binary through an Embedded Signature"; Fedora wiki, "Changes/Signed RPM Contents";
Debian wiki, "SecureBoot/Discussion"; `contrib/guix/README.md` of Bitcoin Core; signpath.org, "Terms".

## Before the first release

- The owner makes the real root, offline, and keeps it (`UPDATES_DESIGN.md`, "Keys": the same rule, another kind of key). It signs one signing key at a time.
- The signing key lies on the release machine, where no agents run, or signs there alone: build unsigned, sign, attach.
- `wexsign.h` gets the new root; the test root goes in the same release, and `tests/signing/make-fixtures.sh` makes the test programs anew.
- A root is changed in two releases: the first knows both, the second signs with the new one.

## Tests

`c5_signed` in `scripts/test_sysrun_server.sh` shows seven programs to the prompt: ours; one under another root with the same names; an expired certificate and one for web servers, both under our root;
ours with one byte changed; ours with the signature cut off; and another program with the signature of ours (`tests/signing/change.py`). Only the first is named. `WinVerifyTrust` itself calls our root unknown.

The checks of signatures in `crypt32` and `wintrust` were completed for this, for every publisher (Wine branch `claude/signature-checks`, `STOCK_CHANGES.md`). Windows 11 gives the same results for all seven.
