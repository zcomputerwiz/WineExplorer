<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Folder window responsiveness: measurement and design

Baseline: WineExplorer `fa490c5c` (`origin/master`), Wine `bee4eb0` (`origin/development`, batch 1272).
All Wine paths below are relative to the Wine tree (`dlls/shell32/...`).

## 1. Measured UI-thread stalls (`scripts/ui-freeze-preload.c`)

Fixture `C:\LateTest`: ten ordinary files (`file00.txt`..`file09.txt`), a shortcut to a dead folder
(`dead-folder.lnk` -> `T:\hang\dead-folder`), a shortcut to a dead program without explicit icon
(`dead-app.lnk` -> `T:\hang\dead-app.exe`), and a shortcut with explicit icon location
(`dead-app-icon.lnk` -> `T:\hang\dead-app.exe,0`). `T:\` maps to a healthy directory whose
`hang/` subdirectory is gated by `scripts/ui-freeze-preload.c` (`WEX_FREEZE_PATH=$prefix/troot/hang`),
so Wine process startup is not blocked while every file call below `T:\hang\` hangs until release.

Baseline run (`scripts/wexbuild-root/x11-folder-late.sh`, 64-bit, 96 DPI, `/root/small/baseline-late2`):

| Scenario | Intercepted call (`WEX_FREEZE_LOG`) | Result before fix |
|---|---|---|
| Explorer folder window (`explorer.exe C:\LateTest`) | `explorer.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | `PING_TIMEOUT` at 734 ms; `LVM_GETITEMW` timed out (`err=1460`) on item 0 |
| `IExplorerBrowser` with tree (`EBO_SHOWFRAMES`) | `probe64.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | 15/15 `WM_NULL` pings timed out (101–106 ms), hung until 30 s timeout (`rc=124`) |
| File Open dialog (`IFileOpenDialog`) | `probe64.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | Hung until 30 s timeout (`rc=124`) |

In healthy mode the same folder returned 13 items: `dead-app` (`img=10`), `dead-app-icon` (`img=11`),
`dead-folder` (`img=10`), and `file00`..`file09` (`img=12`).

Notice why `t:/hang/desktop.ini` appeared first: `shlview.c:2428` (`LVN_GETDISPINFO`) calls
`SHMapPIDLToSystemImageListIndex` -> `PidlToSicIndex` -> `IExtractIconW_fnGetIconLocation`
(`folders.c:302-345`). For a shortcut without an explicit icon location, it calls `IShellLinkW_GetIDList`,
then `SHBindToParent(target)` -> `SHELL32_BindToChild` (`shlfolder.c:262`), which calls
`get_folder_shortcut_target("T:\\hang")` -> `GetPrivateProfileStringW("T:\\hang\\desktop.ini")` on the
UI thread. For a shortcut **with** an explicit icon location (`dead-app-icon.lnk`),
`SIC_GetIconIndex` calls `PrivateExtractIconsW("T:\\hang\\dead-app.exe", ...)` on the UI thread.

## 2. Full audit of folder-window metadata paths

| Area | Source | Blocks on dead target? |
|---|---|---|
| List icons | `shlview.c:2428`, `folders.c:134,182,302`, `iconcache.c:722` | **Yes**: opens `.lnk`, target `desktop.ini`, and target/self `.exe`/`.ico` on the UI thread. |
| Thumbnails / Filmstrip | `shlview.c:469-515` (`make_thumbnail`) | **Yes**: calls `SHMapPIDLToSystemImageListIndex`, `draw_picture`, and `get_folder_shortcut_target` synchronously. |
| Icon cache lock | `iconcache.c:722-745` (`SHELL32_SicCS`) | **Yes (process-wide)**: `SIC_GetIconIndex` and `SIC_ReloadShellIcons` hold `SHELL32_SicCS` across `SIC_ExtractIcons` / `PrivateExtractIconsW`. One dead target stalls every icon lookup in the process. |
| Link loading | `shelllink.c:272,1126` (`ShellLink_UpdatePath`) | Only if the `.lnk` lacks an absolute `sPath` and has `sPathRel` (`GetFileAttributesW`). |
| Attributes | `shlfolder.c:473-517` (`SHELL32_GetItemAttributes`) | Folder/hidden/readonly come from PIDL when non-zero (falls back to `GetFileAttributesW` only if 0). `SFGAO_LINK` is lexical (`.lnk` extension). `SFGAO_COMPRESSED` is unimplemented (masked out). `SFGAO_HASSUBFOLDER` enumerates the child directory synchronously. |
| Type names | `pidl.c:2448`, `shlfolder.c:622` | No: extension + `HKCR` registry only. |
| Sizes | `shfldr_fs.c:1090-1102` (`GetDetailsOf`, `PID_STG_SIZE`) | **Yes for dead-linked files in Details/Tiles**: calls `GetFileAttributesExW` on every file even though size is in the PIDL. Does not follow `.lnk` targets. |
| Info tip | `shlview.c` | No `LVN_GETINFOTIP` / `IQueryInfo` handler exists in `shlview.c`. |
| Status bar & task pane | `src/dlls/wexbrowse/browser_ui.c:954`, `browser_taskpane.c:204,272,688` | Status bar uses list counts only (no I/O). Task pane calls `SHGetFileInfoW` on current folder/selection. |
| Sorting | `shlview.c:1127,1165` | No: compares PIDL fields only; never reads `iImage`. |
| Left folder tree | `dlls/explorerframe/nstc.c:323,375,566` | **Yes when expanded/shown**: calls `SHGetFileInfoW`, `EnumObjects`, and `SFGAO_HASSUBFOLDER` synchronously. |

## 3. Windows shell interfaces (public docs)

- **`IShellIcon::GetIconOf`**: declared in `include/shobjidl.idl:767`; `shfldr_fs.c` does not implement it.
- **`IExtractIconW::GetIconLocation` (`GIL_ASYNC` / `GIL_DEFAULTICON`)**: constants exist in
  `include/shobjidl.idl:1428-1429`. When `GIL_ASYNC` (0x20) is set, a slow extractor returns `E_PENDING`;
  `GIL_DEFAULTICON` (0x40) asks for the generic icon without touching disk. Stock `folders.c:182` ignores both.
- **`IShellTaskScheduler`**: not declared or implemented in Wine.
- **`SHMapIDListToImageListIndexAsync` (SHELL32.148)**: exported in `shell32.spec:140`; stub returning `E_FAIL`
  at `iconcache.c:834`.

## 4. Design

1. **Lock-free extraction in `dlls/shell32/iconcache.c`**:
   - Release `SHELL32_SicCS` before calling `SIC_ExtractIcons` / `PrivateExtractIconsW`.
   - Re-acquire `SHELL32_SicCS` and re-search `sic_hdpa` before appending; discard duplicates.
   - Make `SIC_OverlayShortcutImage` cache `s_imgListIdx` and read `shell_imagelists[]` safely under the lock.
   - Snapshot entries in `SIC_ReloadShellIcons` and extract outside the lock.
   - Expose `SIC_LookupIconIndex` (cache-only, zero disk I/O). Failures are never cached.
2. **Async icon queue in new file `dlls/shell32/iconasync.c`**:
   - Small fixed pool of **4** worker threads for the process (created lazily; never more than 4, since a hung
     thread cannot be terminated). Each worker pins `shell32.dll` (`GetModuleHandleExW` + `FreeLibraryAndExitThread`)
     and initializes its own STA (`CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)`).
   - Fast UI-thread path (`icon_async_get_icon`) performs **zero disk I/O** and never calls `GetUIObjectOf`:
     - Already-resolved result in the view's icon map -> return immediately.
     - Special folders / drives -> registry or stock `shell32.dll` icon directly.
     - Ordinary files whose `HKCR` default icon is not `"%1"` (e.g. `.txt`) and have no `IExtractIconW` ShellEx
       handler -> resolve from registry + `SIC_GetIconIndex` (for system modules / cached entries) with **no job**.
     - Shortcuts (`.lnk`), `"%1"` self-icon files (`.exe`, `.ico`, `.scr`, `.cpl`, `.cur`, `.ani`, `.dll`),
       folders (for possible `desktop.ini`), and ShellEx handlers -> return generic icon immediately
       (shortcut-overlaid document, generic app, generic folder, generic document) and queue a job.
   - Priority queue: visible items (`priority = 1`) ahead of offscreen items (`priority = 0`); repeated requests
     for a queued offscreen item promote it.
   - **Per-mount serialization (two-phase for shortcuts)**:
     - Mount key is `X:` for drive paths and `\\server\share` for UNC paths (lowercased).
     - Only one worker accesses a given mount key at a time. A dead mount holds at most **one** worker regardless
       of how many items point to it; the other three workers keep serving healthy mounts.
     - For `.lnk` files, phase 1 acquires the source drive gate, reads only the `.lnk` (with `SLGP_RAWPATH`,
       no target probe), releases the source gate, then tries to acquire the **target/icon** mount gate.
       If the target mount is already busy, the job is re-queued in phase 2 keyed by the target mount so the
       worker is immediately free for healthy work.
   - **Lifetimes & identity matching**:
     - Workers never hold `IShellViewImpl*`, `IShellFolder*`, or `hWndList`.
     - Each view owns a unique `view_id` and generation `gen` (bumped on refresh / folder change).
     - On `WM_DESTROY` / `DestroyViewWindow`, the view deactivates `view_id` and cancels queued jobs without waiting
       for in-flight workers.
     - Results are matched by `(view_id, gen, item_id, pidl)` on the UI thread via `SHV_ICON_READY` (`WM_USER + 0x1114`).
       Deleted, renamed, or stale items are ignored and freed.
   - **No flicker or disturbance**:
     - Updates call `LVM_REDRAWITEMS(iItem, iItem)` only — never `LVM_UPDATE` or `LVM_SETITEMW`. Selection,
       in-place rename, drag, and open menus stay undisturbed. Sorting never reads `iImage`.
3. **Honor `GIL_ASYNC` / `GIL_DEFAULTICON` in `dlls/shell32/folders.c`**:
   - Return `E_PENDING` for `GIL_ASYNC` when locating the icon requires disk I/O (`.lnk`, folders with
     `desktop.ini`, `"%1"` files).
   - Return the generic stock icon for `GIL_DEFAULTICON`.
4. **Minimal hooks in `dlls/shell32/shlview.c`**:
   - Register/destroy `view_id` on create/destroy; reset on `ShellView_FillList`.
   - Call `icon_async_get_icon` from `LVN_GETDISPINFO` (`LVIF_IMAGE`) and `make_thumbnail`.
   - Handle `SHV_ICON_READY` by updating the view map and redrawing only the matched item.
   - Clean up item entries on `LVN_DELETEITEM`, `LV_RenameItem`, `sync_with_folder`, and `LVN_ENDLABELEDITW`.
5. **Lock-free `desktop.ini` reader in `dlls/shell32/shlfolder.c` / `shfldr_fs.c`**:
   - During testing, moving `fstatat .../t:/hang/desktop.ini` to the worker thread still stalled the UI thread
     because kernel32's `GetPrivateProfileStringW` holds a single process-wide `PROFILE_CritSect` across file I/O.
     When the worker stalled reading `T:\hang\desktop.ini`, the UI thread blocked on `C:\LateTest\desktop.ini`
     (via `SHELL32_BindToChild` / `get_folder_shortcut_target`).
   - Replaced all three `desktop.ini` reads in `shell32` (`shlfolder.c:75`, `shfldr_fs.c:903,979`) with a
     small lock-free `SHELL32_GetIniStringW` helper (`CreateFileW`/`ReadFile`, UTF-16LE/UTF-8/ACP, 64 KB cap).
