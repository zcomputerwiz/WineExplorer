# Bug-fix session: handoff for the Orchestrator

One document for everything this session (Claude, worktree `project-state-lab-setup-1ed635`, started 2026-12-01)
has finished or left open. Master has rounds 1 to 12 and the Wine 11.23 merge (round 6 also on branch
`claude/bugfix-round6`). Newest entries first. Bug numbers are the existing KNOWN_BUGS rows; this session's numbered
rows are B231-B234 (its range B230-B234, all used). From 2026-12-04 its new rows are `BGFX-<n>`, its own series
(KNOWN_BUGS, "Numbering"), so it needs no more ranges.

## Round 13 (2026-12-28, for a batch): Chromium's pictures on X11, the Start menu behind windows

- Findings of the first installation on a real computer. Rows BGFX-13, BGFX-14 (fixed) and BGFX-15 (open, low) in KNOWN_BUGS; BNPAD-15 is fixed by the same change.
- Branches, both from batch 1277 (their commits are on origin as part of `claude/dcomp-gpu-clip`): Wine `claude/x11-chromium-pictures` 4f2bdbf0 (from 338216cb, six commits), WineExplorer
  `claude/x11-chromium-pictures` (from bd16e735: documents, `x11-start-menu-front.sh`, two probes). No protocol change. `wined3d.h` and `gdi_driver.h` change:
  wined3d, dxgi, win32u and the drivers have to be built together.
- To be looked at on the real computer with the batch that has it: Edge while it is resized, with and without effects; a window dragged over Edge without
  effects (the empty blocks did not come up in the lab); parts of pages that came only under the pointer.
- Lab: wexgpo3 `/root/b13` (build layers over `/root/m77`, results), WineExplorer-FX `/opt/b13-old`, `/opt/b13-new` with their prefixes, and an X server package.
- On top of these, for the same batch or a later one: Wine `claude/dcomp-gpu-clip` fd672dd7 (three commits on 4f2bdbf0) and WineExplorer `claude/dcomp-gpu-clip`, both pushed on 2026-12-28. Rows
  BGFX-16 and BGFX-17 (Copilot's slow drawing). Only wined3d changes. Owed: Wayland, and Copilot on the real computer. If it is still slow there without
  desktop effects, look first at the read-back for the shape (`dcomp_shape_region`).
- On top of that: Wine `claude/x11-layered-shadow` d1feda3d and WineExplorer `claude/x11-layered-shadow`: BGFX-15 (only winex11 changes).
- On top of that: Wine `claude/custom-frame-edges` 5410a1e7 (dwmapi, uxtheme) and WineExplorer `claude/custom-frame-edges`: BGFX-18 and BGFX-19.
- On top of that: Wine `claude/resize-stale-frame` b5ec8a00 (BGFX-20; win32u, opengl32 and the drivers have to be built together) and WineExplorer `claude/theme-fixes`: the Aero taskbar and the lists of Display
  Properties (BGFX-21, 22, 23). The Aero style is installed into `Themes/AeroOpen` now; a machine root that was updated keeps the old folder `Aero`. Next free row BGFX-35.
- On top of that (2026-12-29), stacked in this order: Wine `claude/video-memory-size` (BXAML-154), `claude/wayland-screen-capture` (BINT-180), `claude/hook-alt-flag` (BGFX-25), `claude/hook-key-order` (BGFX-26); WineExplorer
  `claude/wayland-screen-read` (Print Screen, BGFX-24, and the tests). The last branch of each has all of them. No protocol change; the server, win32u and winewayland change.
- On top of that: Wine `claude/wayland-cursor-position`, WineExplorer and **wexcomp** branches of the same name (BINT-129; `wex_window_manager_v1` 25, so wexcomp has to be pinned to it; old and new work together).
- On top of that: WineExplorer `claude/restore-keeps-size` (BINT-64, BXSRV-15; the shell and the session scripts, no change to Wine or wexcomp).
- On top of that: Wine, WineExplorer and wexcomp `claude/taskbar-in-topmost-stack` (BINT-66; `wex_window_manager_v1` 26, Wine and wexcomp in the same batch).
- On top of that: Wine `claude/new-surface-keeps-picture` (BINT-71) and `claude/maximized-frame-one-monitor` (BINT-82); WineExplorer `claude/maximized-frame-one-monitor`.
- On top of that: WineExplorer `claude/luna-caption-corners` (BGFX-27; only the style) and `claude/shell-follows-dpi` (BINT-143, BINT-146; wexres, wexshell and wexbrowse have to be built together).
- On top of that: wexcomp, WineExplorer and Wine `claude/window-icons` (BGFX-28; `wex_window_manager_v1` 27; Wine has only the copy of the protocol file). wexcomp needs wayland-protocols 1.37 to build.
- On top of that: Wine and WineExplorer `claude/copilot-start` (BGFX-30, BGFX-31; wined3d, the server, and a new file of the session package, `/etc/security/limits.d/90-wineexplorer.conf`). To be looked at on an
  installed machine: `ps -o ni,comm -C wineserver` gives -11 in a user's session (`session0-guest.sh`, `server_priority`).
- On top of that: Wine and WineExplorer `claude/wayland-popup-shadows` (BGFX-32, BGFX-33; `gdi_driver.h` changes: win32u and the drivers have to be built together). To be looked at on the real computer in the Wayland session: Edge, Ctrl+D.
- On top of that: Wine and WineExplorer `claude/island-repaint` (BGFX-34, BXAML-72; win32u, wined3d and dxgi have to be built together). To be looked at on the real computer in the X11 session, with desktop effects: Calculator, Edge and Copilot minimized and restored.
- On top of that: Wine and WineExplorer `claude/wayland-configure-order` (BGFX-35, BGFX-36, BGFX-37: a program ended by the compositor, a desktop that stood still after a change of the display mode, both on Wayland; BINT-193 from `claude/wayland-frame-clock`, merged). To be looked at on the real computer in the Wayland session: a game or program that changes the resolution.
- On top of that (2026-12-29): Wine `claude/one-composition` (OS-211, BGFX-38: one composition for a frame, no freeze when two threads change a window; `gdi_driver.h` 113: win32u and the drivers together, wined3d and dxgi together) and
  Wine `claude/file-operation-admin` (has `claude/file-operation-errors`; BGFX-40, 41, 42, 44, OS-212, BXSRV-30: shell32, comctl32, wininet, the server; BGFX-44 was a loss of data), which do not touch each other; WineExplorer `claude/file-operation-admin` (has `claude/desktop-file-actions`; BGFX-39: wexshell; the new program `wexfileop.exe`, which has to be in the same batch as the Wine part). To be looked at on the real computer: `scripts/frame-cost-probe.cpp`
  (a double click) once more in both sessions, a file dragged from the desktop to a folder and to another drive.
- On top of that: Wine and WineExplorer `claude/glass-on-gpu` (OS-211 step 4: glass top-level windows by the GPU; wined3d, the drivers and win32u together). To be looked at on the real computer: menus and flyouts of WinUI in both sessions, and the frame cost probe's `glass` line.
- On top of that (2026-12-30): Wine `claude/signature-checks` (crypt32, wintrust) and WineExplorer `claude/program-signing` (OS-215: our programs are signed when the packages are made, the administrator's prompt names them). Into the same batch, and soon.
  The machine that makes the images needs the test key (`PROGRAM_SIGNING.md`; it is on wexgpo2, `/root/wineexplorer-signing`) and the package `osslsigncode`; with `WEX_SIGN_REQUIRED=1` a missing key stops the packaging.
- On top of that (2026-12-30): Wine `claude/copy-progress` (has `claude/file-operation-admin`; OS-214; ntdll, wow64 and kernelbase together: a new system call) and WineExplorer `claude/copy-progress`. To be looked at on the real computer: a large file to a USB stick, cancelled, and one that is pulled out meanwhile.
  Added the same day: folder windows work on while they copy (OS-217), copies of many files 9 to 19 times faster (OS-218), BGFX-45 to 48, the clips of the progress window, the shell's part of OS-213. wexbrowse and wexshell have to be in the same batch
  as shell32 (without them it works as before, in the foreground). To be looked at on the real computer: a folder window closed during a copy; a file dragged out of an archive program onto the desktop; Ctrl and a drag in the Wayland session.
- On top of that (2026-12-30): Wine and WineExplorer `claude/usb-drives` (has `claude/copy-progress`; OS-219, 220, 222, 223, BGFX-49, 50): USB sticks, a Recycle Bin on each disk, thumbnails in the background, icons of Linux programs. mountmgr.sys, shell32, stobject, wexbrowse, wexhost and wexshell in the same batch
  (`ddk/mountmgr.h` changes), and the image needs `udisks2`, `exfatprogs` and `ntfs-3g` (in the package list; an installed computer gets them by `apt`). To be looked at on the real computer: a stick plugged in, ejected and pulled out, formatted; a disc; a card reader.
- On top of that (2026-12-30): Wine and WineExplorer `claude/internal-disks` (OS-226): disks inside the computer are mounted at the start by a service of the session package, and have letters that stay. To be looked at on the real computer: a second disk, and one with another Windows.
- On top of that (2026-12-30): Wine and WineExplorer `claude/one-drive-c` (has `claude/internal-disks`, `claude/cancelled-prompt`, `claude/test-pc-suite`, `claude/idle-wakeups` and `claude/sticks-touchpad`): BGFX-51 to 55, B445, BINT-153, BINT-186, BINT-191, OS-210, OS-228 (part), the measuring
  programs for a stick (`scripts/test-pc`). ntdll, the server, mountmgr.sys, shell32, wexelevate and the setup scripts in the same batch. To be looked at on the real computer: a program installed into `C:\` that saves beside itself, a folder in `C:\` seen by a second account, two-finger scrolling on Wayland, files copied to a stick. The rows of B445, BINT-153, BINT-186 and BINT-191 (and B442, of which the case of an elevated program is right already) are not in this branch's KNOWN_BUGS yet: to be marked when the batch's documents come.
- On top of that: WineExplorer `claude/desktop-labels` (BGFX-56; only wexshell): names of desktop icons stay on the screen. To be looked at on the real computer: a file with a long name in the first column, and another scale.
- On top of that (2026-12-30): Wine and WineExplorer `claude/backlog-fixes` (has `claude/desktop-labels` and `claude/one-drive-c`): BINT-87, BINT-182, BINT-183, B364, OS-226 (renaming a drive). win32u; mountmgr.sys, kernel32 and shell32 together (`ddk/mountmgr.h` has a new operation at the end); wexhost and wexshell. Tried one by one in the lab and on
  an installed machine, not with the whole suite. Notes for rows that are not in this branch: BINT-189 was not seen again; BXAML-95 waits for B256 and B337; for the rest of B442, measured on Windows 11: `FILE_SUPERSEDE`, `FILE_OVERWRITE` and `FILE_OVERWRITE_IF` give `STATUS_ACCESS_DENIED` unless the caller names every one of hidden and system that the file has, and the file then has the named attributes; `MoveFileEx` and the shell replace such files all the same (`SHNotifyCopyFileW()` clears only read-only now), `TRUNCATE_EXISTING` works; names with a dot at the front must not count. To be looked at on the real computer: a stick renamed; the resolution changed and back.
- Added on 2026-12-31: BGFX-57 (wexhost, on `claude/backlog-fixes`) and BGFX-58 (wexcomp `claude/svg-render-error`, to be pinned with the batch). They come from a reading of the Wayland code by Gemini, whose claims were checked one by one: OS-230 to 232 are what is left of it. Not so: the "overflow" in `get_icon_info()` (win32u gives the length in characters).
- Pushed on 2026-12-31: Wine `claude/cancelled-prompt`, `claude/idle-wakeups`, `claude/sticks-touchpad`, `claude/one-drive-c`, `claude/backlog-fixes`, `claude/signature-checks`; WineExplorer the first five and `claude/test-pc-suite`, `claude/desktop-labels`; wexcomp `claude/svg-render-error`. `claude/cancelled-prompt` and `claude/signature-checks` are not contained in `claude/backlog-fixes`: merge the three.
- The desk test `max-caption` failed in batches because of its neighbours, not because of a title bar: an X server that chooses its number itself has no lock file, and a compositor beside it took the same number and removed its socket. `desk-tests.sh` gives each test a folder of its own for the X sockets now (`claude/backlog-fixes`).
- On top of that (2026-12-31): Wine and WineExplorer `claude/first-install-findings` (on `claude/backlog-fixes`): BGFX-59 to 83, findings of the installations on the real computer (BGFX-71 and 83 are open; BGFX-78, found on the way, is for session 0's registry). `gdi_driver.h` changes with BGFX-73: win32u and the drivers have to be built together. `loader/wine.inf.in` changes with BGFX-77. The server changes with BGFX-70, without a change of the protocol. BGFX-79 (winex11), BGFX-80 (server, win32u) and BGFX-82 (win32u, winex11) are the newest. BGFX-81 changes the fonts. Next free row BGFX-83. win32u and wexshell, stobject, wexhost in the same batch for the volume keys. To be looked at there: the volume keys in the Wayland session, "Logged on" after Log Off, the restart with the stick taken out, date and time in Setup. Left of that list: a tooltip that takes clicks and stays over Copilot's close button (Windows' own tooltips take the mouse too, measured, so the cause is where it stands or when it goes), the pointer while a program starts, the outline of a dragged window with "show window contents" off.
- Added on 2027-01-01, same branches: BGFX-82 (win32u and winex11 together) and BGFX-74 (dcomp and wined3d: Copilot's slow buttons and menus). To be looked at on the real computer, both sessions, without desktop effects: the buttons of Copilot's title bar, a right click in its page. Next free row BGFX-85.
- On top of that (2027-01-01): Wine and WineExplorer `claude/gpu-scene-clips` (BGFX-84: menus of WinUI by the GPU; wined3d alone, but dxgi and dcomp are built with its header). To be looked at on the real computer, both sessions: Notepad's menus and its context menu, with and without desktop effects.
- On top of that (2027-01-01): Wine and WineExplorer `claude/real-computer-2`, and wexcomp `claude/pointer-after-release` (on `claude/svg-render-error`): BGFX-85 to 92. In the same batch: win32u, opengl32 and the drivers (`gdi_driver.h`); shell32, `wexfileop.exe`, wexhost and wexshell.
  New in the packages: the service `org.wineexplorer.Files1` (`wex-files1`, polkit's `org.wineexplorer.files1.run`) and `openwith.exe`; `loader/wine.inf.in` changes. `claude/undo-own-files` meets it in `undo.c` and `shlfileop.c` (BGFX-89). BGFX-78 (HKCR without what is registered for the user alone) is
  worth its place in the plan: with the user's choice of programs solved, it is what is left between programs that install for one user and their file types. To be looked at on the real computer: Edge's first menu on Wayland; a right click on the desktop; a file copied into `Z:\opt` and taken back from the desktop;
  "Set as Default" in PDFgear. Then BGFX-93 to 98, see below.
- On top of that (2027-01-01): Wine and WineExplorer `claude/packaged-installers` (BGFX-93 to 98: Firefox's text, installers of app packages, 32-bit programs of the Windows App SDK; the server and `wexappx` change). win32u, dwrite, the modules with vkd3d in them (d3dcompiler, d2d1,
  wined3d, d3d12, d3dx), user32, wow64win and ntdll have to be built again. For the session that owns app packages: `wexappx.c` `names_equal()`, `uwp_context.c` `dependency_classes()` and `appxdeploymentclient` were changed. The links in `C:\windows\Fonts` are made by `setup-machine-root.sh`, so an updated machine has them after its next set-up and a restart. To be looked at on the real computer: Firefox, and Bing Wallpaper with app packages on (OS-59). Next free row BGFX-100.
- On top of that: `claude/wallpaper-app` in WineExplorer (on `claude/console-switch`) and in Wine (on `claude/packaged-installers`): BGFX-100, a new desktop picture shows at once; BGFX-99, all 32-bit modules are built with SSE2 arithmetic (`configure` changes, and make does not notice changed flags: build the first image with it with `WEX_FORCE_WINE_BUILD=clean`, and lab trees from nothing); BGFX-101.
- On top of that (2027-01-02): `claude/real-computer-3` in WineExplorer and in Wine (on `claude/wallpaper-app` of each): BGFX-43 (Ctrl+Alt+F7 leads to the desktop), BGFX-104 (sticks for everybody), packaged applications on by default, BGFX-105 (Teams, as far as its
  main window), BGFX-106. To be looked at on the real computer: a stick plugged in at the logon screen, F3 and back with F7. New files in the package: `wex-desktop-console`, `autovt@tty7` to `tty12`, a part of `logind.conf` (works after a restart),
  a polkit rule. `shlwapi`, `kernel32`, `kernelbase`, `twinapi.appcore`, `mountmgr.sys`, `iexplore`, `wexshell` and `wexappx` change. Next free row BGFX-110.
- **1278, 1279 and the finished parts of 1280, merged with all of the above (2027-01-02):** `claude/trial-1280` here and `claude/trial-1280-wine`, `claude/trial-1280-comp`, public with the owner's word. Left out: BXSRV-83 and 84 (half done), B449 and B453 (not written). `master` is at 1277.
  A merge without a conflict was wrong in two places, which only the build and the tests showed: a helper that one branch had renamed, and the broker's timer (BGFX-111). The first full run (b1280h) says nothing: it did not compile, and the later steps took an older build; the harness now compares the build's stamp with the revision.
- On top of that (2027-01-02): `claude/visual-layer` in WineExplorer and in Wine (on `claude/real-computer-3` of each), and wexcomp `claude/render-stack` (on `claude/pointer-after-release`): BGFX-105 (Microsoft Teams works), BGFX-108 (wrong screen size in the
  whole session after a component was installed), BGFX-110. No change of a protocol or its number; old and new compositor and driver work together, only Teams' window buttons need both. Together in a batch: the server and ntdll (`wine/wex_session0.h`), dcomp, windows.ui, d2d1, kernelbase, kernel32, winewayland.
  `configure` has a new module, `mfsensorgroup.dll`. To be looked at on the real computer: a component installed from the running desktop, then the clock; Teams, signed in by its user; a call. `dcomp_target_wants_argb()` was changed in other branches too: keep both conditions. Next free row BGFX-111.
- **Heads that have everything of round 13:** `claude/glass-on-gpu` (has `claude/one-composition`), `claude/internal-disks` (has `claude/usb-drives` and `claude/copy-progress`) and `claude/signature-checks` in Wine, `claude/internal-disks` (has `claude/usb-drives`, `claude/copy-progress` and `claude/program-signing`) in WineExplorer, `claude/window-icons` in wexcomp. Next free row BGFX-69. New and old shell and compositor work together (tried), without the icons.
- **Numbers of open steps:** OS-211 and OS-212 were OS-187 and OS-188 in commit messages up to 2026-12-29; other branches had used those two and all up to OS-210 already. Look at all branches before you take one
  (`git grep` over `git for-each-ref`). The next free one is OS-234.
- **Not to be forgotten, from the work on file operations:** OS-213 (an administrator's password for standard users), OS-214 (progress window and cancel), and OS-215 ("Unknown publisher" for our own programs).
- Open of what was looked at: BINT-133 (only with a test hook and `waylanddpi`), BINT-131; X11: a program in place of the shell is not started again when it ends (BXSRV-15).
- The owner wants Wayland to become the default session in time (2026-12-29): its bugs are worked on with the X11 ones, and what both sessions need is written once, in shared code.
- Wayland was checked for all of round 13 (STOCK_CHANGES, BGFX-20). Use the wexcomp that the batch pins (wexgpo3 `/root/b13/wexcomp-1277`): with `/root/wexcomp-1265` `wayland-dwm-frame.sh` and
  `wayland-mouse-resize.sh` fail on 1277 itself. Copilot's blank starts: BGFX-31.
- The state below is that of 2026-12-05. Its worktree `WE-b231` is gone.

## State for returning agents (2026-12-05)

- Pins: Wine `development` ca2accdb (BGFX-5 pbuffer fix on top of 9bda22f9: Wine 11.23, opaque layers, BGFX-8/9),
  WineExplorer `master` = `development` pins it. wexcomp `claude/wl-round10` unchanged (pinned 3258e502 line).
- Open rows of this session: BGFX-2 and B234 (intermittent DPI placement, untraced; debug branch
  `claude/wexcomp-d6-debug` daffba1a, never merge), BGFX-10 (single-buffered `SwapBuffers` on Wayland), BGFX-11
  (contents after two swaps, low), BGFX-12 (svga persistent coherent buffers, low). Everything else of BGFX-1 to BGFX-9
  is fixed and merged.
- Branches: merged agent branches (`claude/`, `codex/`, `agy/`, `gemini/`, `copilot/`) were deleted on 2026-12-05,
  locally and on origin, in WineExplorer (202 local, 157 origin) and Wine (175, 175). Branches checked out in a
  worktree, unmerged branches and `upstream/`, `wineexplorer/`, `feature/` branches were kept. Names and shas for
  restoring one: `WineExplorer-local/notes/pruned-branches-{we,wine}-2026-12-05.txt` (`git push origin
  <sha>:refs/heads/<name>`). Wine's shared config fetches `codex/uwp-runtime` by an explicit refspec, so that branch
  was restored (cf34eb4c); deleting it breaks `git fetch` in the Wine module. wexcomp branches were not touched.
- Labs: wexgpo3 is clean (the winewayland session's leftovers deleted, 12 GB); nothing of this session runs there.
  WineExplorer-FX VM: `/opt/wine-g2` holds Wine ca2accdb (G2 runtime, prefix `/root/g2fx-pfx`), `/opt/wine-g3` G3's
  last build; no Wine or labwc processes left. The VM was powered off and on again at 09:26 (host time) on 2026-12-05:
  the dropped BGFX-10 attempt wedged its virtual GPU (kworkers in `vmw_fence_wait`, load 16, runs timing out at
  `opengl.c:2681`); a guest reboot did not help and the next run aborted the VM process. If that recurs, power-cycle
  with `VBoxManage startvm WineExplorer-FX --type headless` after it stops; ca2accdb then gave 13/12 failures again. Test scripts: scratchpad `wl/wr11c.sh` (`WR_REF=<wine ref>`: Xvfb,
  pixman, FX VM whole `opengl32:opengl`), `wl/vmrun.sh <script>` (runs a script on the FX VM under the timing lock).

## Round 12 (2026-12-05, merged): BGFX-5

- BGFX-5 traced on the FX VM (`+wgl`, `MESA_DEBUG=1`): no GL errors; the memory DC's pbuffer is a Wayland window
  surface drawing to `GL_FRONT`, private per context on Mesa svga, so win32u's copy context missed the client's pixels.
  Fixed in Wine ca2accdb (pbuffers map front to back). FX VM 51/50 to 13/12 failures, pixman 2 to 0, Xvfb 0.
- Remaining FX VM lines split into BGFX-10 (`5572`), BGFX-11 (`5664`, `5750`), BGFX-12 (`5397`). A `SwapBuffers`
  change for BGFX-10 (Wine 1f188737) failed `5572` on Xvfb and pixman too and was dropped, not merged.

## Round 11 (2026-12-04, merged): A2, A2b, A1, A4; G1b review; BGFX-3, BGFX-4

- wexcomp `claude/wl-round10` fast-forwarded to 1edd4dd2 (G1b review: effects track their scene buffers, mirrors get
  no filter, `invalid_filter`), pinned in 88a7f8e0. Tests: wexgpo3 pixman `run.sh` 147, `run-effects.sh` 79, llvmpipe
  blur 45/45, Mica 18/18; WineExplorer-FX (svga) blur 45/45, Mica 18/18, B148.
- WineExplorer merges a78f4f54 (A2 shell by backend capability, A2b hosted events in Wine pixels from wexhost, A1
  `WEX_WM_CAP_SYNC_SERIAL`) and a4d455dc (A4 X Present frame tick). Tests on wexgpo2 (Wine 30e81055, wexcomp 1edd4dd2):
  A2b alone, switch on and off, every placement case; combined: X11 hosted window, DwmFlush clock on wayland and x11,
  switch off max, cycle, move, switch on cycle, max; `user32` 64- and 32-bit.
- G2 Wine `claude/g2-layer-surfaces` 56e3fde6 (all seven review findings fixed, released-buffers mask 0x81AF, presented
  buffer from `wp_presentation`): Xvfb 9562 tests, 0 failures, layer test skipped. WSL cannot run layers (llvmpipe has
  no dmabuf export; the render node cannot allocate). On WineExplorer-FX the extension is offered and the test passes
  its checks (23, 0 failures, 64 and 32 bit) but the compositor refuses the import: BGFX-4. Not merged until a layer
  is shown. G3 `claude/g3-layer-routing` 422585d0 rebased on it, compiles, untested for the same reason.
- BGFX-3: `opengl32:opengl` hangs on winewayland in WSL (other-process and read-DC tests), also on 76f01ebe. Open.
- BGFX-4: wlroots 0.18.2 refuses a client dmabuf when closing the imported handle fails, and on vmwgfx it always fails.
  Fixed: wexcomp 3258e502 (renderer import check once the close fails), pushed to `claude/wl-round10` and pinned.
  Tests: wexgpo3 pixman `run.sh` 147, `run-effects.sh` 79, llvmpipe Mica 18/18, blur with its usual one "Images
  differ" line (rc 0, as on 1edd4dd2); FX VM blur, B148, `es2gears_wayland` and the Wine GL windows stay connected,
  the G2 layer test 50 tests 0 failures 64- and 32-bit. Its early window tests show BGFX-5 (svga bitmap rendering),
  present before the fix too.
- Wine `development` c14f732f: G2 56e3fde6 and `claude/dpi-nits` merged onto 30e81055, pinned. Tests on wexgpo3:
  `opengl32:opengl` on Xvfb 9562, 0 failures (the layer test skips), the layer test on headless wexcomp (skips: no
  dmabuf in WSL), 64- and 32-bit.
- Wine `development` 4478f7a3: G3 db22a01e merged (experimental, `WINE_EXPERIMENTAL=dcomplayers`), pinned. FX VM runs:
  31a84ddf never entered the route (the probe's target is a glass sheet without DwmAlpha; refusals were silent);
  cb76ca06 (target's DC, traced fallback reasons) showed the layer over an opaque white target; db22a01e clears the
  target's surface. Final: DwmAlpha=1, alpha visual probe 64- and 32-bit, switch on pixel-identical to switch off,
  every Present a layer commit, one clear, 0 fallbacks, 0 refused buffers. Scripts: scratchpad `wl/g3fx.sh`
  (`G3_REF`), `g3fx-vm.sh`, `g3fx32.sh`, `vmrun.sh`. Not yet checked: the counters (G4 probe) and multi-layer scenes.
- BGFX-3 fixed: Wine `development` de411c4d (swap wait bounded, 8-bit EGL configs first), pinned. Tests: Xvfb 9562/0,
  wexgpo3 pixman no hang (3 and 4 failures), FX VM unchanged against 4478f7a3. New rows: BGFX-6 (svga run exits after
  the sync tests, pre-existing), BGFX-7 (`opengl.c:5528`, a fresh 8-8-8-0 surface reads back uninitialized).
- G2 opaque layers (for G3's `DXGI_ALPHA_MODE_IGNORE`) assigned to the G2 session; G3 wires it after. The shared Wine config had `core.worktree` again; removed (the main checkout
  keeps its own in `config.worktree`).
- Opaque layers merged: Wine 2e213be3 (G2 `claude/g2-opaque-layers` acd9e4b1, G3 `claude/g3-opaque-layers` 4ecfd8cb),
  probe `--ignore` (G3's 80c765ed). FX VM: layer test 56/0 (opaque part skipped), `--ignore` falls back on the refused
  XB24 import, alpha probe still 164 layer commits; screens identical to switch off. BGFX-9: positive path untested
  (svga lists no XB24). The shared Wine config had `core.worktree` again before the push; removed.
- Wine 9bda22f9: BGFX-9 (G2 ac2b8fa5, opaque by the opaque region on wexcomp) and BGFX-8 (winewayland df977df9, holder
  surface for a former subsurface's render role). Xvfb 0 failures; pixman 2 (2753) each; FX VM only BGFX-5 lines (now
  5572/5664/5750), layer test with the opaque part. The winewayland session's wexgpo3 leftovers (`/root/b8fix-WE`,
  `bgfx3-pfx`, `bgfx3-probe`, bgfx3*/bgfx7* logs, 12 GB) deleted 2026-12-05 with the owner's OK for lab cleanup.
- Lab: `/root/wine-tools` on wexgpo3 is a stable copy of WE-wl's tools for agents' compile checks; the FX VM has the
  G2 build in `/opt/wine-g2` (relocatable `install-lib`), prefix `/root/g2fx-pfx` with `Graphics=wayland`, and
  `libxkbregistry0` installed.

## Round 10 (2026-12-04, merged): D6 hosted frames, B231, B232, B233

- Wine `development` fast-forwarded to 8e863dae: D6 host wait (`claude/b231-host-wait` f135da78, 006de870, ba5e80dd) and
  B232 (`claude/b232-workarea-dpi` b4057076, 8e863dae). wexcomp pinned at 1b281755 (pushed as `claude/wl-round10`): G1b
  (53b5c24d, 1ebcd2c2), D6a `geometry_source` v18 (c6850a70), B232 relayout (f9189b75), B233 shadow edge (1b281755).
  WineExplorer: fcbe0483 (switch off: tagged geometry observed untagged, as before D6).
- Tests, wexgpo2 (Wine 8e863dae, wexcomp f9189b75): switch off, max OUTPUTS=2 and 1, cycle, move 10 of 10 each, cycle
  HANG=1 3 of 3, dpimove, dragback; switch on, max OUTPUTS=1 and 2 3 of 3, cycle, move, dpimove, dragback; 32-bit check;
  `user32:sysparams` 17, `win` 2, `monitor` 58 failures on 64 and 32 bit, as in round 9. B233: WineExplorer-FX (svga)
  shadow edges monotonic; llvmpipe blur 42 of 42, Mica 18 of 18.
- Open: B234 (a hosted foot lost its frame once, switch on, untraced); the G1b check "Surface Effects Sync Cached" fails
  on svga: BGFX-1, fixed the same day (wexcomp f969ae90, pinned; the buffer edge fade started inside the edge, not the
  cached state). BGFX-2: foot placed 1.5x once in 12 switch-on cycle runs, untraced.
- Agent branches (written by Claude sessions, under test on wexgpo3, not merged): A2 `claude/a2-shell-caps` (shell by
  backend capability; X11 hosted window maps), A4 `claude/a4-x11-present-1f1da7` (X Present ticks the frame clock;
  DwmFlush passes on x11 and wayland), Wine `claude/wl-driver-nits` (4.3 refresh for hosted frames only; output
  rotation, not yet verified: the rotation probe did not reach the compositor). One switch-on `cycle` run of the combined
  build placed foot at 1.5 times its position at 150% (BGFX-2); 5 of 5 more on each build pass, so not the agents'.
  Rotation failed at first (0 modes when rotated): fixed in win32u `add_modes` (30e81055). Merged: Wine `development`
  30e81055 (6fd0ff1c 4.3, 76f01ebe rotation, 30e81055), pinned in d8c63440; orientation 1/2/3/0 for 90/180/270/normal,
  user32 unchanged. A2b `claude/a2b-adapter-convert` 85d9cf34 (wexhost converts on delivery) under test on wexgpo2.
  G2 Wine `claude/g2-layer-surfaces` c73935a4 (`WGL_WINE_layer`, five commits, compiles) under test on wexgpo3. G3
  (wined3d routing onto layers, `WINE_EXPERIMENTAL=dcomplayers`) being written on `claude/g3-layer-routing`.
  Wine `claude/dpi-nits` 9c4d0bf8: parentheses for `-Wlogical-not-parentheses` in `map_dpi_winpos` (the logic was
  right: both sides are 0 or 1). wexcomp `claude/wexcomp-d6-debug` (local only, never merge) kept for BGFX-2's trace.

## Round 9 (2026-12-04, merged): per-monitor DPI on Wayland (D1-D5) and the DComp layer protocol (G1)

Owner's go-ahead (2026-12-03): write the design, assign the work, be Windows-like where it helps. Design:
`WAYLAND_PER_MONITOR_DPI.md` (D1-D5) and `WAYLAND_DCOMP_LAYERS.md` (G0-G4). Everything is behind
`WINE_EXPERIMENTAL=waylanddpi`, except the win32u rules, which only act with monitors of different DPI.

- Wine `development` 11e215a2 (fast-forward from 6d382ebe): D2 ed7fe035 (server/win32u monitor DPI, WM_DPICHANGED),
  D1+D3 via `claude/wl-dpi-driver` (merged 4be1cd5f), D5 9c759569 (rule 11: an unaware view keeps a mixed-DPI monitor's
  physical origin where scaling around (0,0) would overlap), 45c13cc4 (WM_DPICHANGED's rectangle in the window's own
  coordinates), 11e215a2 (cross-DPI SetWindowPos of a top-level window maps through its monitor).
- WineExplorer: D4 (shell), 084b6682 (hosted frames follow WM_DPICHANGED only; the checks expect unaware windows drawn
  scaled), docs f8fc7c9a, 601c26e9.
- Rule 11 measured on Copilot-Win10-B (two monitors, 100/150, 150/150, 150/100; `WINDOWS_MONITOR_DPI.md`, third series).
- Tests on wexgpo2: switch off, 10/10 cycle, max OUTPUTS=1 and 2, move; 3/3 cycle HANG=1, dpimove, dragback; 32-bit
  check. Switch on: dpimove and dragback pass; Linux (foot) windows and maximized windows do not follow a change yet:
  **B231**, open. Mapping foot's coordinates with the monitor DPI instead of the surface-scale property was tried and
  made it worse (frame x1.5 per cycle). The next step is tagging each observation with the scale the compositor used.
  `user32:sysparams` 7505 tests, 17 failures, the same as on round 8's tree (display modes on Xvfb and nine todo
  successes at sysparams.c:3714). `user32:win` has 2 failures (win.c:10785-10786, hit test of a transparent window).
  `user32:monitor` has 58, all display modes or VREFRESH (Xvfb has one mode). These counts are the same for 64-bit
  and 32-bit.
- G1 (wexcomp, branch `claude/wexcomp-layer-surface`, not pushed): Antigravity found that a `wl_surface` cannot be
  both a `wl_subsurface` and a `wex_render_surface_v1`. G1b (53b5c24d, 1ebcd2c2) is the role-less
  `wex_surface_effects_v1` from `get_surface_effects` (manager v17): corner radius and filter, double-buffered. Tests
  on wexgpo2: SceneFX 41/41, pixman 42/42. Reviewed and accepted. It stays unpinned until G2 (driver layer
  surfaces) uses it. Nits for G2:
  - every commit of an effects surface walks the whole scene; cache the surface's scene buffers;
  - an unknown filter value is ignored instead of posting a protocol error.

## Round 8 (2026-12-03, merged): Wayland, DWM and compositor against Windows

Owner's request: find and fix UI/DWM differences from Windows (probing Windows where needed), batch them, with Qwen,
Antigravity, the Windows VMs and Integration's fixes (Integration is offline until Saturday; this section is their
briefing too). Branches:

- Wine (merged into `development` as 6d382ebe, the tested batch tree): `claude/b208-scale-choice` (scale by Windows' monitor rule, aab05987 review
  fixes; also carries 2425b5bf hosted-frame wait and 0e728731 DragFullWindows), `claude/wayland-perf` (zone placement
  echoes, DwmFlush), `claude/dwmflush-review` (951b78a8, on wayland-perf), `claude/maxsize-primary` (230a8b54).
  Batch merge `claude/wl-batch-test` 93538ebf.
- wexcomp: `claude/wexcomp-mica-dirty` (d9991150 Mica dirty per output, 5c8d2e18, a992aa99, 12035fff, b1ca06f9), batch
  `claude/wexcomp-batch-test` 2fa535c9, pushed as `claude/wl-round8` and pinned; `claude/b208b-cap-timer` 8d23cf64.
- WineExplorer: `claude/wayland-b208` (worktree `WE-wl`: 34ab7d72 B213 refresh, ecd88afd + b27c1506 + 6ad4ec27 B209 F1
  worker, 2eb1ab91 scripts, docs).

Done (details in STOCK_CHANGES, KNOWN_BUGS B208, B209, B213):

- B208 (b): a maximized hosted frame overhanging a 150% output flipped scale; the driver now chooses by Windows' rule
  (largest intersection, a tie keeps the current output) and win32u's default maximized size is the primary monitor's
  in the desktop's process too. `CASE=max OUTPUTS=2` 10 of 10 (was 0 of 10), `OUTPUTS=1` 10 of 10.
- B209 F1: other processes' windows are converted on a worker; a hung program no longer stalls the taskbar (0-1 ms).
- DwmFlush returns at the next refresh, as measured on Windows 11 (idle 16.2 ms median, was 32.3 ms), on both backends.
- SceneFX's optimized blur is cached on every output (was the first output only); Mica's node follows layout changes.
- Review: Antigravity reviewed every diff (15 findings): 12 fixed, 5.1 was not present in our tree, 4.3 (an extra async
  frame refresh per scale change for non-hosted windows) and 1.6's wider part (the driver ignores output rotation, as
  stock Wine) are left as nits.
- Batch 1 (Wine db8f09b5, wexcomp 63806f20): max 2/1 outputs 10+10 of 10, cycle 10 of 10, move 10 of 10, dpimove 3,
  dragback 3, DwmFlush both backends, 32-bit check pass; `cycle HANG=1` 2 of 3 (fixed by 6ad4ec27: a program that hung
  at the change blocked the worker before IsHungAppWindow's 5 s); the wexcomp suites ran nothing (WSLg mounts
  `/tmp/.X11-unix` read-only twice and `run.sh` unmounts only once; the batch now unmounts every layer).
- Batch 2 on the review fixes (Wine 93538ebf, wexcomp 2fa535c9): all pass. Wine and wexcomp build; wexcomp `run.sh` 83,
  `run-effects` 31, `run-frame-primary` 2, `run-blur` 22 (its one FAIL line is the Acrylic test's expected "Images
  differ"), `run-mica-outputs` 18 of 18; DwmFlush on both backends; max 2/1 outputs 10+10 of 10, cycle 10 of 10,
  `cycle HANG=1` 3 of 3, move 10 of 10, dpimove 3, dragback 3; 32-bit check.
- On the VM's real GL driver (VMSVGA, Mesa svga): B148 starts, Mica 18 of 18, blur all but one. **Soft Shadow: right
  edge (840..860, 400) is not monotonic** ("232 -> 229" at step 1, every run). Not from this round: the old build
  fails it the same way under the new tests; the old tests stopped at the corner-AA check (fixed by 12035fff) before
  reaching it, so it never ran on a GPU before. llvmpipe passes. Unnumbered; to file and look at (shadow texture edge
  on GLES, or the test's tolerance).

For Integration (compositor): cherry-picked from their branches a6e37faa (`renderer-auto`, WEX_FRAME_TRACE, B150; as
dedf5a72) and f7baf93a (`mica-per-output`, the two-output Mica test; as 589151ca). Superseded, not merged: 76c83f99 (`b152-blur-damage`, whole-output
damage while a blur is visible; the per-output dirty tracking replaces it), 2dc09a20 (`scale-adopt-wip`, re-adopting a
dropped group; the scale choice and the placed-scale mark replace it) and 364ddb84 (`drag-full-windows`, a template
prefix value; Wine's default is TRUE now, 0e728731). Compositor sign-off: reviewer plus orchestrator while Integration is
offline (owner 2026-11-24).

Lab: VirtualBox VM `WineExplorer-FX` (Debian, VMSVGA 3D) checks SceneFX on a real GL driver (details and access in
WineExplorer-local `notes/LAB_MACHINES.md`); `fx-guest.sh` runs blur, Mica and B148 there. wexgpo2 has no DRM render
node, so B148 (SceneFX start without WEX_BLUR) only runs there.

Open, for the owner: G4B (zero-copy buffers) and per-monitor DPI (WM_DPICHANGED, B209's remark) are large designs;
not started. Proposed (2026-12-03): make win32u the only owner of a window's scale (the driver reports each output's
DPI; the driver's own output choice, its restore conversion and the shell's scale worker then go, except for hosted
frames), and for G4B let wexcomp compose DComp layers as subsurfaces (viewport, alpha modifier) instead of wined3d's
CPU reference compositor on Wayland. `user32:sysparams` for DragFullWindows (0e728731) is still to run.

## Round 7 (2026-12-03, merged): round 6's open items

Branches `claude/bugfix-round7` in WineExplorer (worktree `WE-r6`, from ca141c63) and Wine (from 6ed8c343). Owner's
request: plan the open items, with Qwen and Antigravity where they fit (Codex also available for review).

Status (details in STOCK_CHANGES under each section's "Round 7" entries):

- Item 1 done: Wine 418fd7f6 (a token lowered below Medium, or swapped by ProcessAccessToken, loses the group;
  ProcessAccessToken refused for a started process, as Windows 11) and 6e2e8987 (wow64 ThreadIoPriority, a
  pre-existing gap from 1ed7b9fe: i386 `ntdll:info` 2585). Rows `c2_lowered_process_loses_system_group_64/_32`
  pass (c2_launcher 14 checks). Left: another process lowering a running process's token takes its raised access
  at once, its Unix group only when it lowers itself (system APC needed). Codex (Sol) reviews items 1 and 2.
- Item 2 done (Wine 49aae6a7): host measured (`elevprobe.c`): LUA_TOKEN keeps Full/High (and Limited/Medium), TokenIsElevated 0,
  Administrators 0x10, five privileges, virtualization not allowed, linked token kept. Change (server
  `token_apply_filter`, the `lua_filtered` mark and `token_full_elevated`, which also guards token assignment and
  impersonation; kernelbase `is_elevation_required`; ntdll `sysrun_safe_shell_gate` and the saved-gid drop; test
  `advapi32:security` `test_lua_token`), module tests clean, reviewed by Antigravity and Codex. Windows keeps every
  other narrowed Full token elevated (all-three sandbox, Low): TokenIsElevated 0 marks LUA_TOKEN alone. Of the six gates only `is_elevation_required` changes: `virt_qualifies` (Full:
  no virtualization, as Windows), `elevate_token` (a filtered token is not raised), `get_admin_token` (the
  linked token of a Full token is the limited one), `msi_install_through_broker` and the broker (Limited
  callers only; a filtered Full caller is refused, a deviation: Windows would prompt) stay.
- Item 3 done: 5480faeb, plus a0ec5132 (shlwapi PathMakeSystemFolder/PathUnmakeSystemFolder as measured: hidden
  stays; UseSystemForSystemFolders was read backwards) and the read-only directory follow-up (server: a read-only
  directory is not deleted, also non-empty and by delete-on-close; created read-only it stays writable).
- Item 4: stays a documented deviation (STOCK_CHANGES, "A session's client of a session 0 pipe", Left). Qwen
  (addab23a) showed no in-band fix exists; its smallest proposal, a `MSG_OOB` byte, fails on the full socket this
  case is (EAGAIN, measured on the lab kernel). The working design is a second socket per bridge for the
  disconnect notice (~60-100 lines in session0.c and named_pipe.c): a follow-up. Antigravity confirmed Windows
  discards unread data on DisconnectNamedPipe and keeps it on CloseHandle (reads then ERROR_BROKEN_PIPE).
- Codex (Sol) reviewed items 1 and 2: its assignment/impersonation finding and the saved-gid finding are fixed in
  49aae6a7; the in-process drop window and ProcessWineGrantAdminToken are documented (STOCK_CHANGES, "LUA_TOKEN
  keeps the elevation type", Left).
- Lab note: scratchpad module-test scripts build in `/root/WE-prefetch`, the tree `wex-run.sh` uses; never run
  both at once (they collided once this round; restored).
- Measured (2026-12-03, wexgpo2, `wex-run.sh full` on f65f3765 with Wine 49aae6a7, 80 min): normal run 2 76 checks,
  broker, lab 347 checks pass; normal run 1 failed only `c4_e1s5_token-replaced_64`: item 1 refuses the broker's
  token swap on the running caller (as Windows), which the lab fixture relied on. Fixed in the fixture (60034f07: on
  STATUS_NOT_SUPPORTED it checks the H2 comparison and the unchanged binding and cancels); `WEX_SUITE_ONLY=c4_e1s5`
  then passes every case, 64 and 32 bit. Merged and pushed: Wine `development` 49aae6a7, WineExplorer `master` and
  `development` 60034f07 (+ this note).

The plan, in order of priority:

1. **A process that lowers its own token keeps the system group** (security). Qwen inventories every path that
   changes a running process's primary token (integrity level, groups, ProcessAccessToken, a handle another
   process holds); Antigravity researches Windows' rules for each and the programs that lower themselves (Chromium's
   delayed integrity level). Then here: the server clears the raised access when the token stops qualifying
   (`token_keeps_system_group`), and the process drops its Unix group in-process. If another process lowers the
   token, a system APC is the likely way to reach it (a protocol change; decided after the inventory). Rows: a
   64- and 32-bit probe that lowers itself and then fails to write a system-group file.
2. **LUA_TOKEN** (Windows: Full, High, TokenIsElevated 0). Antigravity researches what Windows keys each decision
   on (CreateProcess's ERROR_ELEVATION_REQUIRED, registry virtualization, ShellExecute and MSI elevation, the SAFER
   Basic User level). Measured here on the Windows 11 host with exported APIs only: the LUA token's type, integrity,
   TokenIsElevated, the virtualization flags, CreateProcess of a requireAdministrator program (740 or not). Then
   the token and the six gates (`virt_qualifies`, `elevate_token`, `is_elevation_required`, `get_admin_token` in
   shell32 and msi, `msi_install_through_broker`, `wexelevate`'s caller gate) read the elevated state.
3. **Localized rename: the read-only attribute.** Done in Wine 5480faeb (STOCK_CHANGES, the localized rename
   section): measured on Windows 11 that hidden stays and a read-only folder has no SFGAO_READONLY; module tests 0
   new failures on wexgpo2; full suite still to run with the round. Before it: Wine drops FILE_ATTRIBUTE_READONLY on a directory
   (`fd_set_file_info`, ntdll `file.c`: only HIDDEN and SYSTEM go into the xattr), and shell32 reads desktop.ini
   only for a folder with the system attribute (`shlfolder.c` ~82), so marking the folder read-only as Windows does
   would lose its localized name. Plan: a directory's READONLY is kept in the DOS xattr (never as Unix mode bits);
   shell32 reads desktop.ini for a folder that is system or read-only, as `PathIsSystemFolder` does; SetNameOf
   marks the folder as `PathMakeSystemFolder` does. Antigravity confirms Windows' rule (UseSystemForSystemFolders).
   Tests: `ntdll:file` (a directory keeps read-only, stays writable), `shell32:shlfolder`.
4. **The session 0 bridge's 4 MB limit at a disconnect.** Windows discards unread data on DisconnectNamedPipe, so
   the user side needs only to reach the mark. Qwen (resuming a21de29e) compares the ways: the user side reads past
   its limit and discards once a disconnect is known, session 0 drops its unsent queue at a message boundary
   before the mark, or another channel. Lowest priority: if no small fix exists, it stays a documented deviation.

Qwen runs one job at a time: item 1's inventory first, item 4 after it.

## Round 6 (2026-12-02): sandboxes lose the system group, the pipe server's session and attributes

Wine `claude/bugfix-round6` (on e409bb57, round 5's head: 5d883674, b481c183, 3b68f38c, 75e06551, 2b02cb2a,
76d38ca3, cab19c6e, 19f7cd92, 6ed8c343; server protocol 1009) and WineExplorer `claude/bugfix-round6` (worktree `WE-r6`: the c2 rows, docs, Wine pin). Owner's request:
related bugs and roadmap items, with Qwen, Antigravity and Codex.

**Status:** merged and pushed 2026-12-03. Wine `development` e409bb57 to 6ed8c343; WineExplorer `master` and
`development` a7eb2a2c to 4e5cc158. On wexgpo2: `c2_launcher` passed (12 checks, 2026-12-02); `s0_bridge` passed (28
checks, the three new rows included); `wex-run.sh full` passed (557, 76 and 347 checks, 78 min); `kernel32:pipe`,
`ntdll:pipe` and `shell32:shlfolder` 0 failures, 64 and 32 bit (`ntdll:pipe` after 6ed8c343; its 5 failures predated
round 6). Logs on wexgpo2: /root/r6-*.log, /root/r6-*.out, /var/tmp/wex-run/.

| Change | Wine commits | Found by / measured |
|---|---|---|
| A sandbox a system group process starts (Administrators deny-only, restricting SIDs, Low, AppContainer, or an inherited token the parent lowered) loses the Unix group and the server's raised access, with and without enforced elevation (STOCK_CHANGES) | 5d883674, b481c183 | Codex (High); Windows 11 tokens measured with `elevprobe.c`; rows `c2_sandbox_child_loses_system_group_64/_32` |
| A Unix program a system group client starts keeps the group only when the token it would run with does (the designated parent's or the client's own; `get_token_info` answers), also in `__wine_unix_spawnvp` | 76d38ca3 | Codex's final review (High); rows `c2_unix_child_follows_token_64/_32` |
| GetNamedPipeServerSessionId reports the server's session (0 through the session 0 bridge) | 3b68f38c | `kernel32:pipe` 3667/3668 todo removed |
| The server's attributes on FSCTL_PIPE_GET_PIPE_ATTRIBUTE, the client's on the connection FSCTL; Windows' error codes | 75e06551 | Antigravity's research, then measured on Windows 11 (`pipeattr` probes); new `ntdll:pipe` test; 3463, 3478, 3620 todo removed |
| FSCTL_PIPE_GET_HANDLE_ATTRIBUTE answers `STATUS_NOT_FOUND` (was `STATUS_NOT_SUPPORTED`); a client bridged from a session keeps its session until the disconnect, as a local one | 2b02cb2a | Codex's pipe review; handle FSCTL measured on Windows 11, 64 and 32 bit; `ntdll:pipe` checks |
| A session's client of a session 0 pipe gets the server's process id (was 0) and sees DisconnectNamedPipe as a disconnect (was a close) | 19f7cd92 | Codex's pipe review; Qwen's design (job a21de29e); `s0_bridge` rows `bridge_client_gets_the_server_process_id_and_disconnect`, `bridge_server_close_stays_a_close`, `bridge_32bit_client_gets_the_disconnect` |
| `ntdll:pipe` expects Windows 11's client access: a SYNCHRONIZE open also gets FILE_READ_ATTRIBUTES, so the pipe queries succeed (the fork's B179 rule since 2026-11-29; the test still expected older Windows); the default group test's todo removed (it passes) | 6ed8c343 | 5 failures in the round 6 module run; measured on Windows 11 (`syncopen.c`: granted 0x100080, both queries succeed) |
| Renaming a folder shown by its desktop.ini LocalizedResourceName sets that name (SHGDN_FOREDITING gives it); a parsing rename moves the directory | cab19c6e | Antigravity (XP gave the localized name); measured on Windows 11 (`locfolder.c`); `shell32:shlfolder` 2324 todo removed |

- **Codex reviews** (read-only, gpt-6.1-sol): the sandbox finding came from the round 5 review. Its review of
  5d883674 found that without enforced elevation (the c2 fixture, the machine setup) every token says Limited, so
  ntdll dropped the group of every child while the server kept the raised access, and a sandbox kept it (fixed in
  b481c183); a native program whose group could not be dropped looked started (fixed); the probe reused failed token
  handles and the rows left their fixture behind on a failure (fixed in the WineExplorer commits).
- **Antigravity** (read-only research): Windows' TokenIsElevated rule (any enabled admin-equivalent group or a "god"
  privilege) agrees with the Windows 11 measurements; Chromium derives its sandbox tokens straight from the broker's
  own token (lockdown: all groups deny-only, restricting SIDs, Low/Untrusted), so an elevated Edge's renderers are
  exactly the case fixed here; WebView2 runs its browser process at Medium as the interactive user. On the pipe
  attributes it named the pipe FSCTL, which the host measurement confirmed. On `shell32:shlfolder` 2324: XP returned
  the localized name for SHGDN_FOREDITING (the Wine test passed on XP when it was added in 2008; only Windows 2000
  was marked broken).
- **Codex pipe review** (of 3b68f38c and 75e06551): ordinary local pipes match Windows in every state; four gaps,
  all in the session 0 bridge or the handle FSCTL. Two fixed in 2b02cb2a, two older ones open (below).
- **Codex final review** (e409bb57..2b02cb2a): b481c183 and 2b02cb2a resolve what they answer; protocol 1009's
  generated files agree; no other path creates a Windows process past `keep_group`. One High finding: Unix programs
  skipped the decision (fixed in 76d38ca3).
- **Qwen** (job db34ef42, read-only, on round 5's tree): an inventory of 69 elevation gates (server, ntdll,
  kernelbase, shell32, msi, advapi32, programs, the broker) against five tokens. It confirms the round 5 gap round 6
  closes: every gate keyed on the elevation type alone (`token_is_elevated`, the ntdll group gate) took a sandbox
  derived from an elevated token for elevated, while the integrity-keyed gates (`token_caller_class`, the managed
  profile's High check, the token broker, pipe labels) already refused a Low one. Checked from it: ntdll's
  `sysrun_safe_shell_gate` still keys on the type, but it is only the first gate of the launcher's safe-shell; the
  server's `sysrun_main_image` check (now `token_is_elevated`) decides, so no change.
- **Qwen** (job a21de29e, read-only): the session 0 bridge's map and the two gaps' smallest fixes: the server id in
  the open reply's unused `flags` word (no wire or version change; trusted as the granted access is, over the
  SO_PEERCRED link), and a length above the message limit as the disconnect mark. Implemented in 19f7cd92, with the
  mark accepted only from session 0.

**Open:**

- A running process that lowers its own token, or whose token is replaced through ProcessAccessToken, keeps its Unix
  group and raised access (its children do not). Fix idea: drop in-process when the process token stops qualifying.
- LUA_TOKEN alignment (Windows: Full, High, TokenIsElevated 0): the system group gate no longer blocks it; the
  Full-type checks still do (Qwen's inventory): registry virtualization `virt_qualifies` (`wex_regkey.c`), the
  loader's `elevate_token`, kernelbase `is_elevation_required`, the `get_admin_token` of shell32 and msi,
  `msi_install_through_broker` (Limited only) and the broker's caller gate (`wexelevate`, Limited only).
- Session 0 bridge: a client with 4 MB or more unread when session 0's server disconnects still sees a close (the
  bridge stops reading at that much; ordinary data has the same limit when the server closes).
- Localized folder rename: Windows also turns the folder's system attribute into read-only; not done.

## Round 5 (2026-12-02): B170's real failures, B134, the item menu's ids

Wine `claude/bugfix-round5` (base f93ccfd2, head e409bb57, eight commits) and WineExplorer `claude/bugfix-round5`
(docs, Wine pin). Owner's request: fix the remaining module-test failures with a real cause, remove the todo markers
the fork now passes, fix B134.

**Status:** merged and pushed 2026-12-02 after `wex-run.sh full` passed on wexgpo2 (550, 76 and 347 checks, 87
minutes): Wine `development` e409bb57, WineExplorer `master` and `development` 544ad92a, branches
`claude/bugfix-round5` in both.

| Change | Wine commits | Measured (wexgpo2, Xvfb, 64 and 32 bit) |
|---|---|---|
| A pipe keeps its client's id and session until DisconnectNamedPipe; a local client's process is held meanwhile, a bridged client's id still goes when an end closes | 1a903f70, 34e0e23d | `kernel32:pipe` 0 failures (was 9); ten todo markers removed |
| ACCESS_SYSTEM_SECURITY needs SeSecurityPrivilege also on an object without a DACL | ab661280 | `advapi32:security` 7062, 7085, 7099 pass; two todo markers removed |
| B134: the elevated token is owned by Administrators, default DACL Administrators and SYSTEM all, the user read and execute (Windows 11 measured, STOCK_CHANGES) | e88065b6, c8febbce | host probe shapes match Windows except the documented deviations |
| The item menu's Open With and Send To submenu items get ids in the caller's range (they had their submenu handles); both are added only when the range holds them | 57638ecf, e409bb57 | `shell32:shlfolder` 0 failures (was 3, line 4737), `shell32:shlexec` 0 |
| Todo markers the fork passes | 58bcba06 | `advapi32:security` 3805, 3884; `shell32:shlfolder` 2314; `shell32:shlexec` 1786, 1788, 1790 |

- **advapi32:security, the 4 left (4133, 4142, 4152, 4185, "CreateFile error 0"):** root-only. The lab runs module
  tests as root, and root opens a file whose DACL denies it (Unix permissions do not stop root). Run as uid 65534,
  both architectures, they pass. Not a Wine bug: either run the module tests as an unprivileged user or keep them as
  B170's known rows. As uid 65534, other lines fail for the environment only (4035 to 4171 error 2, 4994, 5079,
  5092, 8116 to 8149), the same on both builds.
- **propsys:propstore rc 1** (round 4 and 11.23 notes above): not a bug. The comparison script asked for a test that
  does not exist ("Fatal: test 'propstore' does not exist").
- **Codex review** (read-only, from PowerShell): three findings, all fixed. A LUA-filtered token that stayed Full
  would keep the system group's file access, because every elevation gate takes Full for elevated (c8febbce). A
  bridged client's id could name another process of the same server after the client exits (34e0e23d). Open With
  and Send To ids could leave a small caller range, and a long Send To list could reach Open With's ids (e409bb57).
- **Qwen:** the B134 job (e34e4360) stalled: its worker was gone and the recorded owner pid belonged to another
  program. Its `active.json` lock was renamed to `active.json.stale-e34e4360`; the bridge reports ready. The job
  record still says running and has no result. B134 was done in this session.
- **Lab cleanup** (wexgpo2): the B98, B63, B65 and B83 trees, prefixes, probes and stock copies are deleted (all
  merged in round 4, about 17.6 GB).

**Open:**

- GetNamedPipeServerSessionId is still the stub (the caller's own session): `kernel32:pipe` 3667 and 3668 stay todo.
- LUA_TOKEN keeps making a token Limited and Medium (Windows: Full, High, TokenIsElevated 0). Matching Windows needs
  the elevation gates to read the elevated state instead of the elevation type first.
- `shell32:shlfolder` 2324 stays todo: `shfldr_fs.c` deliberately gives the file name, not desktop.ini's
  LocalizedResourceName, for SHGDN_FOREDITING. Windows 11 gives the localized name; XP is not measured yet.
- The 61 upstream commits after 11.23 wait for 11.24.

## Round 4 merge and the Wine 11.23 merge (2026-12-02, owner's go-ahead)

**Round 4: merged and pushed (2026-12-02).** Wine `development` 02a65bd0 to e214473e: batch 1172 and the fifteen
Wine branches below, merged in that order. WineExplorer `master` and `development` 4bb4a53d to 0f5f5fcf:
`claude/bugfix-round4` merged, Wine pinned to e214473e. So batch 1172 is in both repositories now.

- `wex-run.sh full` on wexgpo2 (96 min): 545 checks passed in run 1, run 2 and the broker passed; the lab suite and
  run 1 failed only `c4_shipping` and `c7_policy0`. Those two rows still expected ConsentPromptBehaviorAdmin 0 to fail
  closed (21); since the owner's decision it elevates without a prompt, as on Windows. Rows fixed (38067b3e) and the
  two sections rerun on the same build: pass.
- Wine tests on the merged build, both architectures: msi format/package/install, msxml3:domdoc, shell32:restrict
  pass; kernel32:pipe 9 and advapi32:security 10 failures, B170's known ones.
- No other session was online to tell; this note is the announcement.

**Wine 11.23: merged and pushed (2026-12-02).** Wine `development` e214473e to f93ccfd2; WineExplorer `master` and
`development` pin it (branch `claude/merge-wine-11.23` in both repositories).

- `wex-run.sh full` on wexgpo2 (97 min): all stages pass, no row changed.
- Wine tests under Xvfb, both architectures, against the round 4 build: the same results except
  `advapi32:security` (10 failures to 8) and `shell32:shlfolder`, which aborted. The new upstream test enumerates My
  Computer and asks each item for its parsing name; our My Computer lists My Documents, whose folder looked for its
  CLSID in the first item of `My Computer\{My Documents}`, asked My Computer for the path and bound itself again:
  a stack overflow. Fixed (f93ccfd2, `shfldr_fs.c` Initialize uses the last item); this was the same bug that made
  `shell32:brsfolder` abort on round 4 too, which passes now (28 tests). shlfolder's 3 remaining failures (line
  4737, size range) and `propsys:propstore` rc 1 are as on round 4.

Upstream `master` is 11.22 plus 362 commits: the 11.23 release (6a4bd25b)
and 61 after it, mostly macOS. The branch is e214473e with 11.23 merged (3345d59b)
and the drive rename pair cherry-picked (`shell32: Report SFGAO_CANRENAME for drives` and its test). The rest after
11.23 waits for 11.24. Twelve files conflicted; the merge commit's message says how each was resolved. Choices to
check in review:

- Token owner: upstream c18d47f2 makes the admin token's owner the user (it was Domain Users). Taken, for domain
  accounts too. The elevated token's owner (Administrators on Windows, B134) is still open. No suite row checks the
  old owner, but the default owner of new files changes, so watch the B41 and file-mode rows.
- Window DPI: 11.23 turns the window and thread DPI back into a UINT with a separate monitor scale. Our five users
  of the old `struct ratio` API (work area, GetWindowPlacement of another process, DWM backdrop) are ported; the
  window shm keeps our placement fields after upstream's `dpi` and `scale`; protocol version 1008.
- d2d1 rounded rectangle Simplify: ours (measured on Windows 11, with tests) kept instead of upstream's.
- `dcomp.idl` and `dwrite_3.idl` now use the C++ overloaded names; widl names the second overload `Name_1` in the
  slot of the old `NameAnimation`/`NameObject` method (checked: the old IDL always had that method first, so the
  vtables are unchanged). Only our dcomp tests used the old names (34 calls, renamed). WineExplorer `src` uses none.

**Next:** the next batch builds on these pins; the 61 upstream commits after 11.23 come with 11.24.

## Ready for a batch (round 4: merged 2026-12-02, kept for the record)

**One WineExplorer branch to merge: `claude/bugfix-round4`.** It is `claude/b84-b115-design` (the B84/B115 work, with
`claude/bugfix-1172` merged into it) plus round 4 (B104, B89). That branch starts from `claude/batch-1172` (62ed18ed, Wine pin a9bbe92e) and merges the four bug
branches below and the handoff branch. The only conflicts were in the docs, and they are resolved there:

- `STOCK_CHANGES.md`: batch 1172's dwrite section and each bug's section all append at the end; all are kept.
- `KNOWN_BUGS.md`: B63, B65 and B83 come from the bug branches (fixed), B64, B82 and B84 from the handoff branch.

The single branches below merge cleanly onto master (4bb4a53d), but not onto batch 1172 or onto each other, because
of `STOCK_CHANGES.md`. If batch 1172 changes again, merge it into `claude/bugfix-1172` or take the single branches
and keep both sides of `STOCK_CHANGES.md`.

| Bug | WineExplorer branch | Wine branch (base 02a65bd0) | Suite rows | Status |
|---|---|---|---|---|
| B83 | `claude/b83-save-key-sd` (head 9ff2fb2a, docs) | `claude/b83-save-key-sd` (head 7035aa9a) | none new (format change; the c-sections that save hives cover it) | lab-verified, Codex reviewed |
| B65 | `claude/b65-hive-root-delete` (head 06486ae6) | `claude/b65-hive-root-delete` (head a652f521) | `c3_LocalService_service_cannot_delete_profile_root`, `c3_NetworkService_service_cannot_delete_profile_root` (not run yet) | lab-verified, Codex reviewed |
| B63 | `claude/b63-msiexec-unfrozen` (head 64a6f773) | `claude/b63-msi-doc-none` (head df1da7fd) | `c4_msiexec_unread_package_runs_marked_unfrozen`, `c4_msiexec_dll_registration_is_refused` (section `c4_msi_doc`; not run yet) | lab-verified, Codex 4 rounds |
| B98 | `claude/b98-xpath-unary` (head fa63a049, docs only) | `claude/b98-xpath-unary` (7c8f207e) | Wine `msxml3:domdoc` (7 new rows) | lab + Windows 11 verified, Codex clean |
| B104 | `claude/bugfix-round4` (probe, suite rows, docs) | `claude/b104-bridge-sqos` (7e05cc99, on the B84 branch efa57f69) | six `b104_*` rows (`s0_bridge`): the first fails without, all pass with; kernel32:pipe only B170's | lab-verified against Windows 11, Codex reviewed |
| B89 | `claude/bugfix-round4` (`wexshellpolicy.h`, gpedit text, probe) | `claude/b89-shell-policy` (a9c01190, base a9bbe92e) | Wine `shell32:restrict` (12 cases, also on Windows 11) | lab + Windows 11 verified, Codex reviewed |
| B177 | `claude/bugfix-round4` (probe, suite rows, docs) | `claude/b177-new-object-sd` (base a9bbe92e) | `b177_new_object_descriptor_checked_as_on_windows_64`/`_32` (`s0_hive`): fail without, pass with; `s0_xsection` passes | lab + Windows 11 verified, Codex reviewed |
| B94 | `claude/bugfix-round4` (probe, suite rows, docs) | `claude/b94-process-sd` (head 071a4faa, base a9bbe92e) | `b94_low_process_opens_medium_one_as_on_windows_64`/`_32` (`s0_hive`): fail without, pass with | lab + Windows 11 verified, Codex reviewed (its 3 points fixed) |
| B41 (creation) | `claude/bugfix-round4` (probe, suite row, docs) | `claude/b41-create-sd` (head f9814213, base a9bbe92e) | `b41_created_with_descriptor_keeps_system_group_bits` (`c7_s4`): fails without, passes with | lab-verified, Codex reviewed (its 2 points fixed) |
| B8 | (docs only) | `claude/b8-msi-basic-ui` (bcdbd737, base a9bbe92e) | msi format/package/install pass 32/64; `/qb` under Xvfb shows the window, rc 0, no process left | lab-verified, Codex 4 rounds |
| B52 | (docs only) | `claude/b52-notify-wake` (945f96eb, base a9bbe92e) | none (s0_service, s0_scmloop pass) | built; notification path not exercised |
| B84, B115 | `claude/b84-b115-design` (design note, wexappx, setup, AD tests, suite section, docs) | `claude/b84-b115-elevation-switch` (efa57f69, base 1422dfde below, on a9bbe92e) | section `reg_elev_switch` (7 rows): 7 passed on wexgpo2; groups `reg`, `c3`, `own`: 153 passed | lab-verified (own WoW64 build), Codex: design 2 rounds, implementation reviewed |
| B113, B48 | `claude/b84-b115-design` (suite row, docs) | `claude/b113-hive-exit-wait` (head 23270cde, base a9bbe92e) | `st_server_exit_waits_for_a_busy_session0` (`s0_hive`): fails without, passes with the fix | lab-verified (own build), Codex reviewed |
| (no row; Codex, B83 review) | same branch (STOCK_CHANGES) | `claude/sd-size-limit` (247fe08f, base a9bbe92e) | none (lab probe) | lab-verified 64/32, Codex reviewed |
| (no row; planted `#sd`) | same branch (probe, suite rows, STOCK_CHANGES) | `claude/hive-in-use-guard` (58331fc9, base a9bbe92e) | `st_user_hive_in_use_as_on_windows_64`/`_32` (`s0_hive`) | lab-verified against Windows 11, Codex reviewed |
| (no row; found with B84) | same branch (STOCK_CHANGES) | `claude/sc-least-access` (head 25924c96, base a9bbe92e) | none (lab) | lab-verified 64/32, Codex reviewed |
| (no row; found with B84) | in the same branch (STOCK_CHANGES entry) | `claude/services-elevation-fail-closed` (1422dfde, base a9bbe92e; contained in the B84 branch) | none | builds, smoke-tested; Codex: no defect, its open point checked (a missing parent key gives `STATUS_OBJECT_NAME_NOT_FOUND`, `server/registry.c` `open_key_prefix`, so still "unset") |

**Wine merge:** take `claude/b104-bridge-sqos` (it contains the B84 branch and the services fix), `claude/b89-shell-policy`,
`claude/b177-new-object-sd`, `claude/b94-process-sd`, `claude/b41-create-sd`, `claude/b52-notify-wake`,
the four bug branches and the four small ones (`claude/b113-hive-exit-wait`, `claude/sd-size-limit`,
`claude/sc-least-access`, `claude/hive-in-use-guard`) and `claude/b8-msi-basic-ui`. All fifteen, with
`claude/batch-1172` first, merge together cleanly onto Wine `development` 02a65bd0 (merge-tree, 2026-12-02; trial
tip 04a6e65f, 58 files). The combined tree has not been built or run as one yet. The B84 branch bumps the server protocol (1007), and B104 bumps the session 0 link version to 14, so
session 0 and the users' servers must come from the same build, as always.

The four bug branches start from the 1171 pin (02a65bd0). B63 (msi, msiexec) and B98 (msxml3) touch their own
files. B65 and B83 both change `server/registry.c`, but in different functions (the delete and rename handlers
against `save_subkeys`), so they merge without conflict. Pin after the merge as usual.

Checked again on 2026-12-01 against the newer heads:

- The 1172 pin (a9bbe92e) adds only dwrite and appxdeploymentclient. All four Wine branches merge onto it cleanly,
  and B83 and B65 merge together.
- The B239/B240 Wine head (c8941bb6, server, not merged) merges cleanly with B63, B65 and B83.
- The msi option B branch (WE `claude/msi-noimpersonate-system`, Wine 20f95d63, 2026-11-26, not merged) also
  changes `dlls/msi/package.c` and `programs/msiexec/msiexec.c`. It already conflicts with the 1172 pin by itself
  (`dlls/msi/custom.c`, `include/Makefile.in`). B63 adds no conflict of its own, but whoever revives option B must
  rebase it over B63 and keep the `WEXELEVATE_DOC_NONE` checks.
- No other branch since batch 1171 mentions B63, B64, B65, B82, B83, B84, B98 or B115.

## Round 4 (2026-12-02): B104 bridged SQOS, B89 policy readers, B90 and B77 closed, consent measured

- **B104, fixed.** Local pipes were already right since B147; the session 0 bridge dropped the client's quality of
  service, so a session 0 service could impersonate any bridged client. Wine `claude/b104-bridge-sqos` (7e05cc99)
  carries it over the bridge (link version 14).
  - It also implements effective only (EffectiveOnly, or no quality of service), measured on Windows 11.
  - It fixes an ntdll TokenPrivileges size bug that effective only exposed.
  - Suite rows in `s0_bridge`; kernel32:pipe has only the known B170 failures.
  - Codex: two points. EffectiveOnly was ignored: now implemented. PIPE_WAIT's size check: fixed.
  - The branch sits on the B84 branch (link version 13 to 14): merge it instead of `claude/b84-b115-elevation-switch`.
- **B89, fixed.** Antigravity implemented the work order (Windows rule measured first). Review found the type rule
  stricter than Windows, so Windows was measured again (any type, raw four bytes) and the readers corrected.
  - Wine `claude/b89-shell-policy` (a9c01190); WE `wexshellpolicy.h`, gpedit text, probe.
  - Codex: re-read untested. Windows caches SHRestricted for the process's life (measured), so a re-read check
    cannot be a conformance test; the deviation is documented. Fixed test key: kept (Wine tests do the same).
- **B90, closed as stale** (fixed by WE 50bc1037). Windows' consent behaviour measured on `Copilot-Win10-B`.
  - Owner's OK for this probe, 2026-12-02. The value was restored to 5, the probe folder removed, the VM powered off,
    and the session's own snapshot deleted.
  - Measured: 0 elevates with no prompt; 1 and 3 ask for credentials; 2, 4 and 5 ask for consent; 6, 99, 0xFFFFFFFF,
    a REG_SZ and no value ask for consent.
  - Ours: 2 and 5 only; anything else makes the broker refuse every request.
  - **Owner's decision (2026-12-02): match Windows for every value.** Done below ("Consent values as on Windows").
- **B77, closed:** `ntdll:om` 0 failures on both architectures; Qwen's read of `get_next_thread` agrees.
- **B177, fixed.** Local creations now get Windows' creation checks (owner, label, audit) while elevation is
  enforced. Windows 11 measured: a label above the token's is 1314, not 1299, for a token without SeRelabelPrivilege.
  `sd_check_new_object` and the administrator token follow that, and X5's rows still pass. Codex: no findings in the
  code shown; its open questions (other creation paths) are listed as not covered.
- **B94, fixed (general case), worse than the row said.** Qwen's read found the no-descriptor grant. A Low process
  could open a Medium process of its user for anything. Processes now get their token's descriptor and label, as
  measured on Windows 11.
  - Codex found three points, all fixed in f358749b: a token without a default DACL; the label exemption too wide
    for files; a label-only SDDL printing audit entries.
  - Threads are left (no descriptor unless the system role gives one).
- **Stale-row audit** (Antigravity, read-only; every cited commit checked here with `git merge-base --is-ancestor`
  against the 1172 pins a9bbe92e and 62ed18ed: all 47 are in). These open-looking rows are already shipped; the
  Orchestrator may close them:
  - B3, B4, B6, B10, B12, B13, B14, B18, B23, B26, B42, B44, B45, B47, B66, B67, B86, B87, B88, B97, B99, B112, B114,
    B117, B118, B132, B180, B199, B212, B229, B235.
  - B7 the audit links to B15 (Segoe Sans named instances); check before closing.
  - Partly shipped, the row should say what is left:
    - B5: the `.msi` compatibility-layer lookup.
    - B9: RegionPolicyEvaluator, PlatformTelemetryClient.
    - B17: `ncacn_np` pipes, waiting for an endpoint.
    - B41: descriptors given at CreateFile/CreateDirectory.
    - B70: catalogs.
    - B72: Secret Service, GetPictureAsync.
    - B76: the post-splash crash.
    - B79: the 32-bit limited user.
    - B108: two user-run MSI branches.
    - B110: an update hold.
    - B133: P1 (deferred).
    - B190: releases outside the lock.
    - B208 (b), B209: hosted foot, per-monitor DPI.
    - B216: steps 1 and 2 not in the 1172 pin.
- **B53, cause found (not a Wine defect).** The WSL runners expose WSLg's Wayland compositor, so a test that loads
  user32 gets winewayland's two helper threads. Their thread attach holds the loader lock when
  test_LdrLockLoaderLock runs. Fails 6 of 6 with WSLg, passes 3 of 3 with
  `env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR`.
  - **For the Orchestrator:** the batch's module-test runner (not in this repository) should unset both variables
    for module runs. Other "lab only" test rows may have the same cause.
- **Wide run of all round-4 changes together** (wexgpo2, own build, groups c3, c4, own, s0): 387 checks pass.
  - Two sections fail, both from this lab tree: B63's rows (c4_msi_doc) need B63's Wine branch, which this build
    lacks; B65's row (c3_std) needs B65's service probe source, which my run did not copy.
  - No section that this round touches fails.
- **B94 threads, done** (Wine 071a4faa). Windows 11 measured: a Low process gets only query-limited and synchronize
  on a Medium thread. The label masks now come from the type's own generic mapping, passed separately to
  `token_access_check`. Codex's one point compared against an intermediate commit; NtAccessCheck is unchanged against
  the base.
- **B41 creation part, fixed** (Wine `claude/b41-create-sd` f9814213). It was worse than the row said: the
  elevated administrator's CreateDirectory for a SYSTEM/NetworkService folder failed outright (mode 2000).
  - Codex found two points. The owner-bits rule could override an explicit deny: now only without deny entries. A
    trailing slash named the wrong parent: fixed.
  - The stat-then-create race is accepted (noted in the code).
- **B8 (msiexec /qb progress window), done** (Wine `claude/b8-msi-basic-ui` bcdbd737). Antigravity wrote the
  basic UI and the `/qb!` and `/qb+` handling; the window runs on its own UI thread.
  - Round 4 replaced the private thread messages with state flags plus a work event
    (`MsgWaitForMultipleObjectsEx`), so a nested modal loop only delays work; the end dialog is shown once per
    package whatever the UI state.
  - msi format/package/install pass on both architectures (0 failures); a real `/qb` install under Xvfb shows the
    window, returns 0 and leaves no msiexec process.
  - Codex round 4: its three round-3 points fixed. Its one new point (a destroy cannot interrupt an end dialog
    already showing) cannot happen: `msi_basic_ui_destroy` runs only from `MSI_FreePackage` at refcount zero, while
    the end dialog runs inside the install with the package held. Windows' end dialog is modal the same way.
- **Lab slip, corrected:** a suite run I thought had not started was running when I rebuilt the server under it.
  I stopped it, cleaned its marker and reran; the B41 results above come from clean runs only.
- **B52, smallest change done** (Wine `claude/b52-notify-wake` 945f96eb). The watch waits on the notification's
  event instead of sleeping, so a close ends it at once. Built; s0_service and the session 0 SCM sections pass. The
  notification path itself is covered only by a lab script (not run).
- **Consent values as on Windows** (owner's decision 2026-12-02; WE d4a79605). Measured on the lab VM:
  - 0 elevates without a prompt; 2, 4, 5 and any other value ask for consent; 1 and 3 ask for credentials.
  - 1 and 2 use the secure desktop whatever PromptOnSecureDesktop says.
  - The broker, consent, wexpolicy, secpol and gpedit use one mapping in `wexpreg.h`.
  - 1 and 3 still fail closed until the broker can verify an administrator's own password: that needs a design (an
    authenticated identity for the requester, docs/ELEVATION.md D), for the elevation broker's owner.
  - Lab: `sd_policy` 9 checks pass, `gp_secpol` passes. Codex: no findings.
  - The VM was used twice with the owner's OK; settings restored, probe folder removed, powered off, snapshots
    deleted.
- **B96, not reproduced:** 40 runs of `ntdll:info` under glibc's heap checker were clean. Qwen's main suspect
  (`build_argv`) cannot overrun.
- **B8 status:** the first two Codex rounds' threading defects are fixed (dedicated UI thread). Round 3 found
  smaller edge cases; Antigravity is doing round 4. The branch stays out of the batch until then.
- **Delegation this round:**
  - Antigravity: B89 implementation (reviewed and corrected here); audit of stale KNOWN_BUGS rows (running).
  - Qwen: B77 read (correct); B94 analysis (running).
- **Lab:** wexgpo2 `/root/elev-prefetch` now also carries the B104 and B89 patches; prefix `/root/r4-pfx`.

## Round 3 (2026-12-01): B113/B48, the #sd size limit, sc, and an open question on planted #sd

- **B113, B48 (the classic dialog forgets the last user):** cause found and fixed.
  - At its exit a user's server waited for session 0's last save of the user's hive only until the first 2 s of
    silence (`session0_client_exit`).
  - At a logon session 0 is busy for seconds (B26). That is when the greeter's server ends after logonui saved
    `DefaultUserName` in its own HKCU, so the save was dropped, mostly under load.
  - Fix: wait through 30 s of silence. Reproduced in the suite by stopping session 0 for 5 s across a server's exit:
    it fails before the fix and passes after.
  - Not run: the chain's `classic` stage. It runs with the batch.
- **#sd size:** a valid descriptor over 64 KiB (a near-maximal DACL) was saved and then dropped on load. The reader
  now accepts any valid size. Measured with a 65,608-byte descriptor.
- **sc:** it now asks only for the access each command needs and prints failures as Windows does. Before, a limited
  user's `sc query` failed silently with 5 on any machine that enforces elevation.
- **Codex on the three fixes:**
  - `#sd` size: no defect. The bound uses the 15-sub-authority SID, and the line reader grows its buffer: a 131 KB
    line was measured.
  - B113: the wait counted only silent seconds and had no overall limit. Fixed in 23270cde: 30 s in all.
  - sc: no defect from the change. Noted, and older: `start` or `stop` that succeeds then reports a failure if the
    status query is refused, which matters for a service that grants start without query.
- **Planted `#sd` in a user's hive: fixed** (no row number; the Orchestrator may assign one). The owner asked
  whether only an offline edit could do it, as on Windows. It could not: the user's own Windows programs could write
  `user.reg` while session 0 held the hive. Measured, too: before the fix the probe opened it for write.
  - Fix: Wine `claude/hive-in-use-guard` (58331fc9). The file is "in use", as a loaded NTUSER.DAT is on Windows.
  - Windows 11 was measured with the same probe, and the fork now gives the same lines, 64 and 32 bit.
  - Suite rows are in `s0_hive`. The whole `s0` group passes.
  - Codex's points were checked in the code, and none needed a change:
    - A symlinked `user.reg` is never served (`O_NOFOLLOW`).
    - Open by id goes through `open_fd`.
    - Truncation comes after the check.
    - Rename, delete and delete-on-close need DELETE.
  - Native Linux calls from Windows code stay out of scope (T5).
- **sc output,** measured on Windows 11 as a limited user: `query` prints `EnumQueryServicesStatus:OpenService`,
  `start` prints `StartService: OpenService`, and the other commands print `OpenService`. Wine's sc now does the same
  (`claude/sc-least-access`, head 25924c96).

## B84, B115: the elevation switch, built

- **Built 2026-12-01** after the owner chose the note's defaults ("act like Windows where possible").
  - Wine `claude/b84-b115-elevation-switch` (efa57f69).
  - WineExplorer `claude/b84-b115-design`.
  - Details are in STOCK_CHANGES "B84, B115" and in the note.
- **WineExplorer side:**
  - wexappx asks the server (with a registry fallback for a Wine without the export).
  - `setup-machine-root.sh` restarts session 0 after turning enforcement on during an update.
  - The AD guest tests and the guest-sysrole lab switch elevation only through a restart of session 0. They skip the
    switch when the image already enforces it, which is the default; Antigravity edited them and I reviewed them.
  - Suite section `reg_elev_switch` and a probe mode `elevation-policy`.
- **Measured** on wexgpo2, with an own tree at `/root/elev-prefetch`. X0's tree was not touched; wex-run's pid file
  was held during the runs.
  - `reg_elev_switch`: 7 of 7.
  - Groups `reg`, `c3`, `own`: 153 passed.
  - Plain prefix, 64 and 32 bit: live, as before.
- **Codex on the implementation:** wexappx was missing from the Wine diff; it is in the WineExplorer branch. Its other
  points were checked in the code:
  - shell32 never reads the helper buffer.
  - Every relink trigger goes through `relink()`, which stops once the session is ending.
  - Session 0 dispatches no request before `main_loop`.
- **Not run:** the AD guest tests (they need the GPO lab) and the full suite. Both belong to the batch.
- **Earlier, the design** (`docs/ELEVATION_SWITCH_DESIGN.md`):
- **Proposal:** the switch becomes a boot setting, as `EnableLUA` is on Windows.
  - Session 0 fixes its value when it starts.
  - Each user's server gets that value in its registration reply and keeps it for life.
  - ntdll and the six other user-mode readers ask their server.
  - Plain prefixes stay live.
  - A user's server whose session 0 comes back with another value ends its session.
- **Codex:** round 1 rejected (2 blockers), round 2 accepted with changes; all changes are in the note.
- **Qwen:** inventoried every reader of the switch (six more than the first draft knew).
- **Decisions** (end of the note): the owner took all three defaults on 2026-12-01.
  - A restart of session 0 applies a change.
  - The images enforce elevation from install.
  - A relink mismatch ends the session.

## services.exe: SCM access checks failed open

- Found by Qwen's inventory and checked by hand. `access_checks_enforced` turned the checks off for any key-open
  error.
- **Fix:** Wine `claude/services-elevation-fail-closed` (1422dfde, base a9bbe92e, 3 lines); STOCK_CHANGES entry
  on this branch.
- **Measured:** builds. With the switch unset, `sc query` answers as before.
- **Not reproduced:** the failing case itself (an open error other than "not found").
- With the switch set in a plain prefix, `sc query` prints nothing on stock too. This is pre-existing and was not
  looked into.

## B73 closed, B95 not reproduced, B103 checked (doc only, this branch)

- **B73:** the same fault as B159 (fixed in batch 1160) and B147 (fixed in 1161). `named_pipe_open_file` checks the
  pipe's descriptor in the 1171 pin.
- **B95:** a fresh prefix of a full WoW64 build tree of the 1171 pin (wexgpo2) has 899 files in syswow64. The 32-bit
  `cmd.exe` and `reg.exe` run there.
- **B103:** stock Wine behaviour. A non-alertable `NtDelayExecution` sleeps in `select()` with no fd, so a client
  notices a killed server only at its next request. No Wine change is proposed: the harness that restarts a session
  should kill that session's clients itself. Found by Qwen's read-only job and checked by hand. X0's row, so X0
  decides whether to close it.

## Upstream: WineHQ refuses LLM-written code

- Wine's Developer FAQ (gitlab.winehq.org wiki, read 2026-12-01) answers "Can I contribute code generated by a
  Large Language Model (LLM) tool?" with "No".
- So B98's fix cannot be sent upstream as written. The owner can report the bug upstream (bugs.winehq.org) with the
  Windows results instead.
- The same applies to every STOCK_CHANGES entry marked "upstream candidate" or "upstreamable" that an agent wrote.
  The Orchestrator may want to reword those.
- Antigravity's check found that the B98 change applies to upstream master as is, so a human-written fix would be
  one line.

## B83: key permissions survive a save by any server

- **Fault:** `#sd` lines (stored key descriptors) were written only by session 0, but every server reads them. A
  plain prefix, or a user's hive kept by the user's server, lost every permission set on its keys at the next save.
- **Fix:** `save_subkeys` writes `#sd` in every server. Session 0 is unchanged. Stock Wine skips the line. Strict
  loading (which refuses it) only reads session 0's managed hives, and their own serializer writes no `#sd`.
- **Measured** (wexgpo2, plain prefix, 64 and 32 bit):
  - A `RegSetKeySecurity` DACL survives a server restart; on stock it reverts to the default.
  - A fresh prefix has 0 `#sd` lines.
  - `wineboot -i` and `-u` work.
- **Codex, for session 0** (both pre-existing, not changed here):
  - The reader drops a descriptor over 64 KiB that the writer saved.
  - Session 0 accepts a valid `#sd` from a user's hive file. Planting one is possible for anyone who can edit that
    file. Worth a look for keys the user must not control, such as the policy trees.

## B64 and B84: rows updated (doc only, this branch)

- **B64:** closed, not a bug. In session 0 the server user is SYSTEM, which has its own ACE anyway, and forwarded
  user and service tokens carry SYSTEM only as deny-only.
- **B84:** still open, confirmed. The server reads its machine copy, which is loaded once, while ntdll reads through
  session 0. To be designed with B115.
- Both were checked by Qwen's read-only job (9 min), then by hand against `server/token.c` and `server/registry.c`.

## B82: closed as stale (doc only, this branch)

- The row asked for one per-session key list. Wine 9df8f18d (R1a) already made one list, and R4c (4720cf25) removed
  the server's list and `is_per_session_value` entirely; both commits are in the 1171 pin.
- The KNOWN_BUGS row is now marked fixed. There is no code change.
- Found by Qwen's read-only recon (4.5 min, correct with citations), then checked by hand.

## B65: service accounts could delete or rename their own profile root

- **Fault:** LocalService and NetworkService have full control of `HKU\S-1-5-19` and `HKU\S-1-5-20`, DELETE
  included. A service could empty its profile and delete the root, or rename it away. Windows refuses both, because
  each profile is a hive root.
- **Fix:** `server/registry.c`.
  - The `delete_key` handler refuses any key directly below `\Registry\User` with `STATUS_CANNOT_DELETE`.
  - The `rename_key` handler refuses the same keys with `STATUS_ACCESS_DENIED`.
  - The ACE is unchanged: subkeys still need DELETE.
  - The server's own hive load and unload deletions do not go through these handlers.
- **Measured** (wexgpo2, own full WoW64 build of 02a65bd0 plus the fix, plain prefix, 64 and 32 bit):
  - Deleting a key directly below HKU: `0xc0000121`, and `RegDeleteKeyW` returns 5.
  - Renaming it: 5.
  - Its subkeys still delete and rename.
  - wineboot of a new prefix is unchanged.
- **Not measured:** the stock comparison ran on X0's older build (protocol 1006), where the delete succeeded.
- **Codex:**
  - Rename gap: found and closed.
  - Accepted:
    - `NtUnloadKey` can still remove a profile, but it needs SeRestorePrivilege and is the real unload path.
    - The probe, run on an unfixed build, attempts the deletion. The profile has subkeys, so that fails; it runs only
      on disposable suite machines.

## B63: msiexec started by the elevation broker with no frozen package

- **Fault:** the broker freezes (lease, hash) the package only when it can read it from msiexec's command line.
  Attached forms (`/iC:\x.msi`, `/packageX`), long paths and `/j` froze nothing, and the elevated msiexec then
  opened whatever the path led to at run time.
- **Fix, Wine side:**
  - The broker now marks every msiexec it starts without a frozen package with `WEXELEVATE_DOC_NONE=1`.
  - With the marker set, msi opens no package, patch or transform outside `%windir%\Installer`.
    It refuses the file before downloading or parsing it.
  - Product-code maintenance (`/x {code}`, repair) still works.
  - msiexec refuses `/y` and `/z` (DLL registration) when the broker started it.
  - A recache (`REINSTALLMODE=v`) checks a new copy before it replaces the cached package.
  - A package copy that cannot be made writable is refused.
- **Fix, broker side:**
  - The broker recognises msiexec by its name or by the SHA-256 of the machine's msiexec.exe.
  - It fails closed when it cannot check.
  - It refuses `/y` and `/z` before consent.
  - The lab-only standard-user launch (`WEXELEVATE_E1S18`) now passes the same variables.
- **Measured** on wexgpo2 (msi and msiexec of the 1171 pin with the change; wine-gecko package):
  - `/i` of a new package with the marker: 1392, nothing installed.
  - `/x` by an unfrozen path: 1392.
  - `/x {code}`: uninstalls.
  - `/y` and `""/z`: 5 with the marker, the normal load error without it.
  - Recache with a wrong hash: 1392; the cached package keeps its bytes and no extra file is left behind.
  - Recache with the right hash: succeeds, and the cache holds the checked copy.
  - A refused read-only copy leaves no file.
  - Broker: compiles with x86_64 and i686 MinGW, with the lab defines and the shipping define, under `-Wall -Werror`.
- **Not covered (in the KNOWN_BUGS row):**
  - Another build of msiexec under another name is an ordinary program to the broker.
  - Registered patches open from `LocalPackage` (HKLM, administrators only), unchecked as before.
  - The standard-user path change is compile-checked only.
  - Codex round 4, accepted: if clearing the read-only attribute fails, the refused copy may stay in the Installer
    directory. It cannot be deleted then, and it has a random name. Making that fail needs control of an
    administrator-only directory.
- **Upstream:** not needed. Upstream has no broker, and the variables are never set there.

## B98: msxml3 XPath unary minus

- **Fault:** `xpath_push_unary_step` left `ch2` at 0, so a unary minus evaluated step 0 again. Any comparison with a
  negative number gave the wrong answer (`-1 = -1` was false).
- **Fix:** one line (`step->ch2 = -1`) plus seven test rows.
- **Results:**
  - Fixed Wine (64 and 32 bit) and Windows 11 (64 and 32 bit): 0 failures in `msxml3:domdoc`.
  - Stock Wine fails all seven new rows.
- **Not fixed:** Windows msxml3 refuses `--1` with E_FAIL; Wine accepts it (valid XPath 1.0). This is a parity
  quirk only, with no row.
- **Upstream:** WineHQ master has the same bug, and there is no merge request yet. The fix cannot be sent as written
  (WineHQ refuses LLM-written code, see above); the owner can report the bug instead.

## Lab state left behind

- wexgpo2, on loan:
  - The B98, B63, B65 and B83 files are deleted (2026-12-02).
  - `/root/WE-prefetch` (the wex-run tree) builds whatever the worktree a run syncs from holds. Round 5's module
    tests copied its files in by hand; the f93ccfd2 originals are in `/root/r5-orig`.
  - Kept: `/root/elev-prefetch` (round 4 comparison build), prefixes `/root/cmp-pfx-new`, `/root/cmp-pfx-old`,
    `/root/merge-mt-pfx`, `/root/w1123-mt-pfx`; round 5 logs `/root/r5-*.log` and `/root/r5-*.out`, probes
    `/root/tokenowner{64,32}.exe`; `Xvfb :97` runs for module tests.
  - All are recorded in WineExplorer-local `notes/LAB_MACHINES.md`; they may go once the 11.23 merge has been
    through a batch.
- No VMs are running. Nothing was started on wexbuild or wexgpo.
- Copilot-Win10-B (round 9, rule 11): powered off by ACPI and handed back with `monitorcount` 1 again. Left in the
  guest: `C:\dpiprobe` (the probe) and DISPLAY2's mode in the guest registry (1920x1440).
- wexgpo2, round 9: `/root/WE-wl` (D5 build, Wine 11e215a2), `/root/wexcomp-wl`, runs in `/root/wl-runs`, user32 logs
  `/root/u32-*.log`.

## Delegation notes

- Codex reviews ran through `codex exec --sandbox read-only` from PowerShell.
  When its shell failed, the diffs were inlined in the prompt.
- Antigravity did the upstream check for B98. It needed `allow_all` to fetch pages; the first, read-only run
  returned an empty answer.
- Qwen works through the JSON CLI (`server.mjs call`, see the qwen-bridge skill); no MCP tools are registered in
  Claude sessions. Its B82 read-only job was correct. Model: Inkling-2-Mini.
