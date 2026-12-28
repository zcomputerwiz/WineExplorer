# Office 2024 (Click-to-Run): where it stands

State of 2026-12-28. Tested with Office LTSC Standard 2024, 32-bit, installed offline with Microsoft's Office Deployment
Tool on an installed machine of batch 1277, with nothing replaced. Rows: `docs/KNOWN_BUGS.md`.

**It installs on batch 1277's image**, from a folder outside the user's home. Word and Excel open documents. Editing and
saving are untested: without a licence Office allows viewing only.

## The way there

| Step | Batch 1277 | Open |
|---|---|---|
| Start `setup.exe`, consent, the service starts | works | |
| Read the source from the user's home | fails | B215 |
| Read the source from `/srv` | works | |
| Install, with "You're all set!", shortcuts and the entry in Add or Remove Programs | works, about 2.5 minutes | |
| The service starts again with the machine | works, in session 0 | |
| Word and Excel open a document | works | |
| Update, started by an ordinary user | hangs; with the fix for batch 1279 it goes in with whole files, about 1 GB; with the one for batch 1280 its last step completes, too | B439, B443 |
| Quick Repair | works, when started with administrator rights | B441 |
| Uninstall | works, when started with administrator rights | B441 |
| Edit and save | not testable: Office turns editing off | needs a licence |

**Update.** Office's updates come as deltas, which Wine cannot apply. With the fix of B439 the call fails instead of ending a
thread of Office's service, and Office fetches the whole files (about 1 GB). Afterwards the new version is in place and Word
opens. Office's last step fails (B443, fixed for batch 1280) and it notes the update as failed; the next one says that all is well.

**Repair and removal from Add or Remove Programs** do nothing visible on batch 1277, because the panel does not ask for
administrator rights. Fixed for batch 1279 (B441): Quick Repair and removal from the panel were tried and work. After the removal the service, the entry and the programs are
gone. About 6700 of the 35500 registry keys that setup made stay; what stays on Windows is not known.

**Packages.** This configuration installs no Windows app package.

## The licence step

What Office LTSC 2024 calls in `sppc.dll` (recorded in the lab on batch 1269), and what Wine answers since batch 1277:

| Program | Calls | Answer |
|---|---|---|
| `msiexec.exe` (setup) | `SLOpen`, `SLPersistApplicationPolicies`, `SLClose` | succeed, as before |
| `integrator.exe` (setup, session 0) | for each licence file `SLInstallLicense` | succeeds with a new file id; the file is discarded |
| | `SLGetSLIDList` | E_NOTIMPL |
| `WINWORD.EXE`, `EXCEL.EXE`, at each start | `SLLoadApplicationPolicies`, `SLSetAuthenticationData`, `SLConsumeRight` | E_NOTIMPL |
| | `SLGetLicensingStatusInformation` | SL_E_RIGHT_NOT_CONSUMED, as before |

Nothing is stored, no key is taken, and no licence, right or policy is ever reported. Office stays "Unlicensed Product".

The run with the branch (2026-12-26, batch 1272 with its four DLLs, no key and no sign-in): setup took 166 s. The title
bars say "(Non-Commercial Use) (Unlicensed Product)", the editing commands are grey, viewing works. No licence file, token
store or licence folder was found outside Office's own program folder. At the first starts Office shows its own licence
page, and Word does not close while that is open. Seen once, not explained: a Word that did not react to its close button
for about 40 s (row B217).

## What is missing

1. **A source in the user's home (B215).** A design is being reviewed. Until then the source goes outside the home, for
   example to `/srv`.
2. **Repair and removal from Add or Remove Programs (B441)**, for batch 1279.
3. **Deltas (OS-205)**, after the first release. Until then an update fetches whole files.

The licence step (B217) is in batch 1277: Wine accepts the licence files, does not store them and never reports Office as
licensed. The fixes for Word and Excel are in the image: B328, B329 and B331 since batch 1268, B332 since batch 1272.

Smaller, not blocking: the two scheduled tasks (B219), Microsoft's signatures (B220), a box before a window's name in the
taskbar (B334), downloads with ranges (B440).

## Not tested

An installation from Microsoft's servers, online repair, the 64-bit edition, Office 2019 and 2021 on this image, the other
programs of the suite, two users at once.
