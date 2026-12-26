# Office 2024 (Click-to-Run): where it stands

State of 2026-12-26. Tested with Office LTSC Standard 2024, 32-bit, installed offline with Microsoft's Office Deployment
Tool on batch 1269. Rows: `docs/KNOWN_BUGS.md`.

**It does not install on the shipped image yet.** In the lab, with a stand-in for the missing licensing calls, it installs,
and Word and Excel open documents. Wine's own answer to these calls is on a branch; the run of Office with it is still
to do. Editing and saving are untested: without a licence Office allows viewing only.

## The way there

| Step | Shipped image | In the lab with the fixes | Needs the stand-in |
|---|---|---|---|
| Start `setup.exe`, consent, the service starts | works | works | no |
| Read the source from the user's home | fails (B215) | fails (B215) | no |
| Read the source from `/srv` | works | works | no |
| Install the licence files | fails (B217), setup ends here | passes | **yes**, until the branch of B217 ships |
| Finish: "You're all set!", shortcuts, uninstall entry | not reached | works | yes |
| Word starts | not reached | works (B328) | yes |
| Word opens a document | not reached | 12 of 12 (B329, B331, B332) | yes |
| Excel opens a sheet, calculates it, closes | not reached | works (B331, B332) | yes |
| Edit and save | not reached | not testable: Office turns editing off | needs a licence |

The stand-in is a lab-only `sppc.dll`. It accepts the licence files, stores nothing and never reports a licence. It is in
no repository and in no build. Office shows itself as unlicensed with it. Wine's own `sppc.dll` on the branch
`claude/b217-licence-files` was written without looking at it, from Microsoft's documentation and the
calls and answers listed below.

## The licence step

What Office LTSC 2024 calls in `sppc.dll` (recorded in the lab on batch 1269), and what Wine answers on the branch:

| Program | Calls | Answer |
|---|---|---|
| `msiexec.exe` (setup) | `SLOpen`, `SLPersistApplicationPolicies`, `SLClose` | succeed, as before |
| `integrator.exe` (setup, session 0) | for each licence file `SLInstallLicense` | succeeds with a new file id; the file is discarded |
| | `SLGetSLIDList` | E_NOTIMPL |
| `WINWORD.EXE`, `EXCEL.EXE`, at each start | `SLLoadApplicationPolicies`, `SLSetAuthenticationData`, `SLConsumeRight` | E_NOTIMPL |
| | `SLGetLicensingStatusInformation` | SL_E_RIGHT_NOT_CONSUMED, as before |

Nothing is stored, no key is taken, and no licence, right or policy is ever reported. Office stays "Unlicensed Product".

## What is missing

1. **The licence step (B217).** It is the only thing that stops an installation from a readable folder. The owner decided on
   2026-12-26 that Wine may accept the licence files, without storing them and without ever reporting Office as licensed; no
   licensing back end goes into Wine or WineExplorer. Fixed on the Wine branch `claude/b217-licence-files`, Office run still
   to do, in no image yet.
2. **A source in the user's home (B215).** A design is being reviewed. Until then the source goes outside the home, for
   example to `/srv`.

The fixes for Word and Excel are in the image: B328, B329 and B331 since batch 1268, B332 (Word or Excel sometimes stops
shortly after the start) since batch 1272.

Smaller, not blocking: the two scheduled tasks (B219), Microsoft's signatures (B220), a box before a window's name in the
taskbar (B334).

## Not tested

Setup's exit code, an installation from Microsoft's servers, the 64-bit edition, Office 2019 and 2021 on this image, the
other programs of the suite, updates, repair and removal.
