# Office 2024 (Click-to-Run): where it stands

State of 2026-12-24. Tested with Office LTSC Standard 2024, 32-bit, installed offline with Microsoft's Office Deployment
Tool on batch 1269. Rows: `docs/KNOWN_BUGS.md`.

**It does not install on the shipped image yet.** In the lab, with a stand-in for one missing licensing call, it installs,
and Word and Excel open documents. Editing and saving are untested: without a licence Office
allows viewing only.

## The way there

| Step | Shipped image | In the lab with the fixes | Needs the stand-in |
|---|---|---|---|
| Start `setup.exe`, consent, the service starts | works | works | no |
| Read the source from the user's home | fails (B215) | fails (B215) | no |
| Read the source from `/srv` | works | works | no |
| Install the licence files | fails (B217), setup ends here | passes | **yes** |
| Finish: "You're all set!", shortcuts, uninstall entry | not reached | works | yes |
| Word starts | not reached | works (B328) | yes |
| Word opens a document | not reached | 12 of 12 (B329, B331, B332) | yes |
| Excel opens a sheet, calculates it, closes | not reached | works (B331, B332) | yes |
| Edit and save | not reached | not testable: Office turns editing off | needs a licence |

The stand-in is a lab-only `sppc.dll`. It accepts the licence files, stores nothing and never reports a licence. It is in
no repository and in no build. Office shows itself as unlicensed with it.

## What is missing

1. **The licence step (B217).** It is the only thing that stops an installation from a readable folder. No licensing back
   end goes into Wine or WineExplorer; whether Wine may accept the licence files without storing them is the owner's
   decision.
2. **A source in the user's home (B215).** A design is being reviewed. Until then the source goes outside the home, for
   example to `/srv`.
3. **The fix of B332** (Word or Excel sometimes stops shortly after the start) is on its Wine branch
   `claude/regnotify-status-block` and in no image yet. The fixes of B328, B329 and B331 are in the image since batch
   1268.

Smaller, not blocking: the two scheduled tasks (B219), Microsoft's signatures (B220), a box before a window's name in the
taskbar (B334).

## Not tested

Setup's exit code, an installation from Microsoft's servers, the 64-bit edition, Office 2019 and 2021 on this image, the
other programs of the suite, updates, repair and removal.
