<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# U1.1 UWP view lifecycle probe

`view.cpp` is a native UWP application (C++/WinRT, MSVC, `/APPCONTAINER`, `EntryPoint="view.App"`) that calls
`CoreApplication.Run` with an `IFrameworkViewSource` of its own and checks, from inside the callbacks, what
`docs/uwp/DESIGN_LIFECYCLE.md` describes. The **same unchanged binaries** run on Windows 11 and on Wine.

A UWP launch passes no command line: the activated application id selects the mode and the output goes to
`%LOCALAPPDATA%\view-MODE.txt` (the package's own folder inside the AppContainer on Windows).

| Application id | mode | |
|---|---|---|
| `View` | `positive` | multithreaded apartment, ends with `CoreApplication.Exit` |
| `ViewReturn` | `return` | multithreaded apartment, returns from `Run` |
| `ViewSta` | `sta` | single-threaded apartment: `Run` fails |

`view.exe unpackaged OUT X` is a control for Wine only (Windows ends such a process with a fast fail).

* `build.ps1 [-Architecture x64|x86] -Execute` builds `build\<arch>\view.exe` (`vswhere` must be on `PATH`:
  `C:\Program Files (x86)\Microsoft Visual Studio\Installer`).
* `package.ps1` builds and signs one package with a two-day certificate (a new one, or `-CertificateThumbprint` of
  one it made before); `run.ps1` installs it, activates the three applications through the U1.0 `launcher.exe`,
  compares the output with `expected-MODE.txt` (PASS and FAIL lines, sorted) and removes the package. Trusting the
  certificate is a separate step the owner takes: **machine** TrustedPeople, an elevated `Import-Certificate`.
* `run-wine-lifecycle.sh WINE_BUILD U1_0_DIR U1_1_DIR RESULTS_DIR`: fresh prefix per architecture, development
  registration (`../u1_0/register-wine.py`), the same activations, the same comparison.
* `expected-*.txt` are what Windows 11 produced.

* For a batch: `make-fixture.ps1 -OutTar FILE` packs the built files of both architectures (view.exe, the launcher,
  `build\payload`) with their hashes and the hashes of their sources; `run-fixture.sh WINE_BUILD FIXTURE_DIR RESULTS`
  on the runner checks that the unpacked fixture was built from the tree's sources and runs `run-wine-lifecycle.sh`
  (about 90 s for both architectures). Exit 2 means the checks did not run (no fixture, a damaged or a stale one, a
  missing payload): after a change of `view.cpp`, `plm.cpp` or the launcher the fixture must be made again.

## Evidence

2026-11-12. Windows 11 Pro build 26300 (x64 host, x86 package under WoW64), MSVC 19.44, SDK 10.0.26100.0, signed with
a throwaway certificate trusted by the owner in TrustedPeople for the run (to be removed afterwards).

* **Windows**: three runs each on x64 and x86: `positive` 34 checks, `return` 32, `sta` 3 all match. Findings are in
  `DESIGN_LIFECYCLE.md`; the full TRACE and INFO output of the exploratory runs is in
  `..\WineExplorer-local` *(not copied here)*.
* **Wine** (candidate `u11-2` of `codex/uwp-runtime`, owned U1 guest, fresh prefix per architecture): `positive` 34,
  `return` 32, `sta` 3 and the unpackaged control all pass on x64 and x86 with the same `view.exe` bits.
  The U1.0 fixture (all checks, 14 server refusals), the 61 + 59 install checks (including installing the UWP package
  with `wexappx` and activating it), windows.ui (12, 82), twinapi (73), windows.storage (599) and kernel32 version
  (541) pass on both architectures; `rpcrt4_test server` has only its two known failures.

## U1.1b presentation and input probe (Windows, started)

Application `ViewPresent` (mode `present`), run by `run-present.ps1` (it takes a screenshot at READY and moves and
types only into a window it has checked; it needs an unlocked desktop that nobody uses for about 40 seconds).

2026-11-12, x64, unlocked desktop (output in `..\WineExplorer-local`, not copied):

* `window.Activate()` **does** show the window when the desktop is unlocked: `Visible=1` after about 80 ms, then
  `WindowActivated` (CodeActivated) and `InputEnabled=1` at about 140 ms. No `SizeChanged`. `Bounds` stay 1200x900 and
  the window opens in a cascading position (the origin moved between runs). The earlier "Activate raises nothing, the
  window stays invisible" measurements (the `window_stays_invisible_after_activate` and `activate_raises_no_window_events`
  checks) were made with a locked desktop and have to be reread: **with the desktop locked** `Visible` stays 0 and
  `Suspending` is raised after about 5 s (confirmed again by this probe's first run).
* `D3D11CreateDevice` and `IDXGIFactory2::CreateSwapChainForCoreWindow` succeed: 1200x900, B8G8R8A8 (87), 2 buffers,
  flip-sequential, `DXGI_SCALING_NONE`; five `Present(1, 0)` calls return `S_OK` at about 110 ms intervals.
* **Input** (the owner clicked and typed by hand into the window, `run-present.ps1 -Manual`; this tool's shell
  cannot inject input, and the frame opens behind the foreground window). Mouse (`PointerDeviceType` Mouse, pointer id
  1 throughout):
  * `PointerEntered` and the first `PointerMoved` are raised together (same millisecond) when the pointer enters the
    window; `PointerExited` when it leaves. Positions are in the window's client coordinates, DIPs, origin at the
    client's top-left (title bar not included); they can touch 0 at the edges. Moves arrive about every 16 ms.
  * Left button: `PointerPressed` (`IsLeftButtonPressed` true), `PointerReleased` (false). Right button: its own
    `PointerPressed`/`PointerReleased` pair (left flag false). `KeyModifiers` 0 with no key held.
  * `PointerWheelChanged`: `MouseWheelDelta` +-120 per notch (negative for the first direction scrolled), position
    unchanged.
  * A click on an inactive window raises `WindowActivated` with state `PointerActivated` before `PointerPressed`;
    losing the foreground raises `WindowDeactivated`; getting it back without a click raises `WindowActivated`
    (`CodeActivated`). Input events only arrive while the window has the pointer or the focus.
  Keyboard: `KeyDown` then, for a character key, `CharacterReceived` (same millisecond), then `KeyUp`.
  `a`: vk 65 scan 30, char 97; `Shift`: vk 16 scan 42 (no char, repeats while held with `WasKeyDown` true and
  `RepeatCount` 1 per event); `Shift+b`: vk 66 scan 48, char 66 (`B`); `Enter`: vk 13 scan 28, char 13; `Left`: vk 37 scan
  75, `IsExtendedKey` true, no char; `F5`: vk 116 scan 63, no char. First `KeyDown` has `WasKeyDown` false, `KeyUp`
  has `WasKeyDown` true and `IsKeyReleased` true.
  No `SizeChanged` and no `VisibilityChanged(false)` at any time (the window was never resized or covered completely).
  The full output is in `..\WineExplorer-local\uwp-u11b-present-windows.txt` *(not copied here)*.
* The presented swap chain content shows white in `screen-at-ready.png` (GDI `CopyFromScreen` does not capture the
  composed flip-model surface). The owner watched the window: the five frames cycled quickly and ended on purple,
  which is the last clear colour (0.4, 0.3, 0.6). The swap chain works; screenshots cannot verify what is drawn.

## Not asserted (observed, varies or races on Windows)

`PreviousExecutionState` (0 and 3 seen), anything after `CoreApplication.Exit` or after `Run` returns (the process may
end at any point), whether `ProcessOneAndAllPending` waits with nothing queued, the exit code of the ended process,
`Bounds` (1200x900 at 0,33 on Windows). Not done: presentation and input, suspend and resume (U1.1b, U1.1c).

## U1.1b on Wine

2026-11-13, candidate `u11-2` of `codex/uwp-runtime` (70b6c0e3 plus merges of Wine `development`), owned U1 guest, Xvfb,
mesa llvmpipe (Wine built with OpenGL, EGL and Vulkan headers), fresh prefix per architecture: the lifecycle modes
(32, 30, 3 checks), the unpackaged control and `ViewPresent` (39 checks since 2026-12-16, with the ten for `AcceleratorKeyActivated` measured on Windows 10 19045; 29 before: window events, key and pointer events with
`inject.exe`, `CreateSwapChainForCoreWindow`, five presented frames, pixel read back B=153 G=76 R=102 after the last
clear) pass on x64 and x86 with the unchanged `view.exe` bits. Without a 3D device the swap chain and pixel checks
are skipped (one check fewer). `run-wine-lifecycle.sh` runs it with `PRESENT=1` under `xvfb-run`.

## MapChanged of the settings (measured on Windows, passes on Wine)

2026-12-15, application `ViewAppdata` (`run-mode.ps1 -Mode appdata -Runs 2`): 13 more checks (37 and 39 in all) pass
on Windows 11 build 26300, x64 and x86. What Windows does:

* `MapChanged` of `LocalSettings.Values`, of a container's `Values` and of an `ApplicationDataCompositeValue` is
  raised at once, on the caller's thread, with **null** `IMapChangedEventArgs` (C++/WinRT code that reads the
  arguments crashes; the probe checks for null): once per `Insert`, replace and `Remove`, and once per entry and once
  more for `Clear` (an empty `Clear` raises one).
* Every `Values` call returns a new object (also `LocalSettings` twice); a change made through one `Values` object
  does not raise the handlers of another over the same settings. After `remove_MapChanged` nothing is raised.

Wine (`windows.storage.applicationdata`, 2026-12-15): the same, all checks on x64 and x86 with
`run-wine-lifecycle.sh`. One difference no check covers: Wine gives the same `LocalSettings` object twice.

### ClearAsync and a junction (measured on Windows, passes on Wine from 4e6d1dab)

2026-12-21, the second run: a junction `LocalState\linked` to `TempState\u1_link_target`, which holds `keep.txt`, is
made before `ClearAsync(Local)`; both are the package's own test folders. Windows 11 build 26300, x64 and x86: the
junction is removed and `keep.txt` is still there (2 more checks, 41 in the second run). Wine before 4e6d1dab went
into the junction and deleted `keep.txt` (the check fails); from 4e6d1dab it removes the link only (both checks pass,
x64 and x86). If the junction cannot be made the two checks are left out and the run fails on their absence.
Covered: a mount-point junction only. Symbolic links to a folder or a file are not tested (Wine reports a Linux
symbolic link to a folder as a reparse point too, by its code; no run).

### The types of a setting (measured on Windows)

2026-12-24, in `ViewAppdata`: every type that `PropertyValue` can make is written in the first run and read in both, the
single ones and arrays of them (37 checks). All of them come back with the same type and the same content. An array
without items is refused with 800705b6 and leaves nothing behind, an array of objects with 8007065e, and null is S_OK and
stores nothing. Wine before `claude/settings-types` refused `TimeSpan`, `Guid`, `Point`, `Size`, `Rect` and all arrays;
Media Player ended at its first `Guid`.

The first run writes with a locale that has a decimal comma set in ucrtbase, the second reads without one.

Limits: a value of 8192 bytes (a string of 4095 characters with its end; each string of an array counts 4 bytes and its end),
more gives 80073dc8, also inside a composite value. A composite value of 65536 bytes, more gives 80073dc7: 8 bytes, and for
each entry 12 bytes, the name with its end and the value, up to a multiple of 8 (checked with names of 5 to 10 characters).
A name of 254 characters, more gives 80073dc9. The old value stays when a new one is refused.

### Settings of two processes (measured on Windows, passes on Wine from f89e9689: BXAML-63)

2026-12-21, six applications (`run-settings.ps1`; on Wine a part of `run-wine-lifecycle.sh`). A writer's launcher
must not be waited for: `ActivateApplication` returns only when the application's wait is over (a first run that
waited measured nothing).

* `ViewSettingsA`, `ViewSettingsB`, `ViewSettingsRead`: A sets `set_a`, prints `WAITING` and waits for a marker file
  in `TempState`; B checks `set_a`, sets `set_b`, makes a container `shared` with a value and a composite value
  `comp_b`, then the marker; A looks for all of B's through the `Values` object it held from the start and through a
  new one, and sets `set_a2` through the held one; the reader looks for the three values, replaces an `Int32` by a
  `DateTime` and reads it back. The reader then measures three things in one process, in a container `probe`.
* `ViewSettingsW1`, `ViewSettingsW2`, `ViewSettingsCount`, the stress row: W2 inserts 200 `pre_` values and makes a
  marker; from a common start time 500 ms later W1 and W2 each insert 1000 values of their own, and W1 removes the
  200 on its way; the third process counts.

Windows 11 build 26300, x64 and x86 (the same on both):

* Every process sees the others' values, containers and composite values at once, through an object it already held
  too. Nothing is lost: 2000 of 2000 stress values, none of the 200 removed ones back; the loops took 40 to 70 ms and
  overlapped 40 to 45 ms.
* A `DateTime` is stored (`PropertyType` 14) and reads back the same ticks.
* A composite value looked up twice is two objects, neither the inserted one; a change made through either without
  `Insert` is not stored.
* Names ignore case and keep their first spelling: after `Insert("Key")`, `HasKey("key")` and `HasKey("KEY")` are
  true, `Insert("KEY")` replaces, `Size` is 1, the iterator gives `Key`.
* The empty name is refused: `Insert`, `HasKey`, `Lookup` and `Remove` fail with 0x800700A1 (ERROR_BAD_PATHNAME).

Wine (wexgpo2, both architectures): with the module of 5a46445f 4 checks of A, 11 of the reader and 2 of the counter
fail (A never sees B's value or composite, the reader finds `set_b` gone, the `DateTime` is refused, a composite is
the cached object, names differ by case, the empty name is taken; the stress loops take 45 to 95 s, W1's 1000 values
are lost and all 200 removed ones are back). With Wine f89e9689 (`claude/appdata-settings-shared`) every check
passes; the stress loops take 160 to 240 ms.

## StorageFolder, StorageFile and FileIO (U1.5, measured on Windows, passes on Wine)

2026-11-13, application `ViewStorage` (run with `run-mode.ps1 -Mode storage`): 59 checks pass on Windows 11 (list in
`expected-storage.txt`, raw output in `..\WineExplorer-local`). What Windows does, beyond the obvious:

* `CreateFileAsync`: default option is `FailIfExists` (`0x800700B7` when present); `GenerateUniqueName` makes `a (2).txt`
  (the first copy is numbered 2); `OpenIfExists` and `ReplaceExisting` return the file; an empty name is an error; **a name
  with a backslash is a relative path and the folders in between are created**.
* `GetFileAsync`/`GetFolderAsync`/`GetFileFromPathAsync` of something missing: `0x80070002`; a relative path to
  `GetFileFromPathAsync`: `0x80070057`; a folder path given to it fails; `TryGetItemAsync` of a missing name returns null.
* `GetFilesAsync` and `GetFoldersAsync` list only files or folders, sorted by name; `GetItemsAsync` lists both.
* `DisplayName` of `a.txt` is `a.txt`; `ContentType` of `.txt` is `text/plain`.
* `FileIO.WriteTextAsync` writes UTF-8 **without** a BOM by default; `UnicodeEncoding.Utf16LE` writes the BOM (`FFFE`);
  `WriteLinesAsync` ends every line with CRLF; `ReadTextAsync` strips a UTF-8 BOM and detects a UTF-16 BOM; an empty
  file reads as an empty string; `PathIO` on a missing file fails (`0x80070002`), it does not create it.
* `RenameAsync` onto an existing name fails (`0x800700B7`); `CopyAsync(folder)` keeps the name and fails on a collision;
  `CopyAsync(folder, name)` and `MoveAsync(folder, name)` work and `MoveAsync` updates the object's `Name` and `Path`;
  `DeleteAsync` of a deleted file is `0x80070002`; deleting a folder removes its content.
* `GetFileFromApplicationUriAsync` takes `ms-appdata:///local/...` and `ms-appx:///...` (the package folder).
* The change tracker of a library (2026-12-24, needs the capability `musicLibrary`): after `Enable` the first batch is
  empty and `GetLastChangeId` gives 0; `StorageLibraryLastChangeId.Unknown` is the largest 64-bit number. Wine watches no
  files: its first batch has one change, `ChangeTrackingLost`, with the id Unknown, until it is accepted or the tracker is
  reset; then it is empty with the id 0. A program that keeps a list of files reads them all again after such a change.
  Known limit: such an empty batch does not mean that no file has changed, only that Wine has nothing more to say.

Wine, 2026-11-13, candidate `u11-2` of `codex/uwp-runtime`: the same `view.exe` bits pass all 59 checks on x64 and
x86 (`run-wine-lifecycle.sh` runs application `ViewStorage` after the application data runs). What is in Wine now:

* `dlls/windows.storage/folder.c`: one object for a file or a folder (a path). `StorageFolder`: create, get, try-get,
  list, rename, delete (with content), basic properties. `StorageFile`: type, content type, copy, move, replace,
  rename, delete, basic properties, display name. Statics: `GetFolderFromPathAsync`, `GetFileFromPathAsync`,
  `GetFileFromApplicationUriAsync` (`ms-appdata:///local|roaming|temp/...`, `ms-appx:///...`).
* `dlls/windows.storage/fileio.c`: `FileIO` and `PathIO` (text, lines, buffer, bytes; the three encodings).
* `dlls/wintypes/datareader.c`: `DataReader.FromBuffer` and the read methods.
* Reused from Wine: the asynchronous-operation framework of `windows.storage`, `Buffer` of `wintypes`, the vectors of
  `windows.media.speech` (copied to `dlls/windows.storage/vector.c`). Upstream Wine (checked 2026-11-13) has no
  `StorageFile`, `FileIO` or `DataReader`.

Not done: `Properties`, streamed files. Thumbnails, queries, `KnownFolders` and pickers came later (sections below).
The operations finish on the calling thread (the
returned asynchronous object is already completed); the recycle bin is not used by `DeleteAsync`.

### File streams (measured on Windows, pass on Wine)

The same application then measures the streams of a file: 28 more checks (87 in `expected-storage.txt`), which pass
on Windows 11 in two runs and on Wine x64 and x86 (commit 9484da1a: `dlls/windows.storage/filestream.c`, the write
methods of `DataWriter` and `DataReader.LoadAsync` in `dlls/wintypes`). What Windows does:

* `OpenAsync(ReadWrite)`: `CanRead` and `CanWrite`; a second `ReadWrite` stream of the same file is a sharing violation
  (`0x80070020`); `Read` streams and `FileIO` reads work beside it. `OpenAsync(Read)`: `CanWrite` is false,
  `WriteAsync` gives `0x80070005`, setting `Size` returns success and changes nothing; a `ReadWrite` stream and `FileIO`
  writes work beside it. A deleted file gives `0x80070002`.
* `DataWriter.StoreAsync` on the stream returns the byte count and the bytes are on disk at once; `FlushAsync` gives
  true. `DataReader.LoadAsync(100)` with 8 bytes left returns 8.
* `Size(4)` truncates and leaves `Position` where it was (8). `GetOutputStreamAt` and `GetInputStreamAt` have their own
  position and leave the stream's alone. `CloneStream` starts at 0 and can write. A read past the end gives an empty
  buffer; a count over the buffer's capacity is `0x80070057`.
* After `Close`, `Size` gives `0x80000013`; a second `Close` is fine.
* `OpenReadAsync` gives a read stream with the content type of the file (`text/plain` for `.txt`, empty for `.bin`);
  `OpenSequentialReadAsync` gives an input stream.
* `OpenTransactedWriteAsync`: the stream starts with the content of the file at position 0; the file changes at
  `CommitAsync` (writing `new` over `12xy` gives `newy`).

### Parents, equality and publisher cache folders (measured on Windows, pass on Wine)

20 more checks (107 in `expected-storage.txt`), measured on Windows 11 build 26300 at x64 and x86 on 2026-12-15 and
passing on Wine at both widths (Wine branch `claude/storage-item2`). The manifest declares one publisher cache folder,
`pcache` (`windows.publisherCacheFolders`). What Windows does:

* `IStorageItem2.GetParentAsync` of a file or folder inside `LocalState` gives its folder. For `LocalState`,
  `TemporaryFolder`, `LocalCacheFolder`, `InstalledLocation` and a publisher cache folder it gives null with success:
  the application sees no folder above its own.
* `IsEqual` compares the kind and the path, ignoring case; a folder is never equal to a file; a null item gives
  `0x80070057`.
* `GetPublisherCacheFolder(name)` is `<AppData\Local>\Publishers\<publisher id>\<name>`, where the publisher id is the
  part of the family name after the last `_`. The declared folder exists after the install, can be written, and its
  name ignores case. An undeclared name gives a folder object whose folder does not exist; an empty name gives
  `0x80070057`.
* `ClearPublisherCacheFolderAsync` empties the folder and keeps it; for a folder that does not exist it gives
  `0x80070003`.
* Inside the AppContainer `%LOCALAPPDATA%` is the package's own folder, so the probe takes `AppData\Local` from the path
  of `LocalState`.

On Wine the declared folder is made at its first use rather than at the install, and `Package.InstalledLocation` is now
a `Windows.Storage` folder (it lacked `IStorageItem2`).

The check `application_ids_are_all_applications_of_the_package` of `ViewPkgapi` counts the applications of the
manifest: it was 7 and is 8 since `ViewStorage` was added (a probe correction, measured again on Windows: 39 and 59
checks pass).

### File queries (measured on Windows, pass on Wine)

40 more checks (147 in `expected-storage.txt`), measured on Windows 11 build 26300 at x64 and x86 on 2026-12-15
(Wine branch `claude/storage-queries`). The probe makes a folder of its own, `q`, which the indexer does not cover:
`b.txt` (empty), `a.txt` (12 bytes), `C.log` (2 bytes), `sub\d.txt`, `sub\e.log`, `sub\inner\` and `empty\`, written in
the order b, a, C. What Windows does:

* `IsCommonFileQuerySupported` is true for `DefaultQuery`, `OrderByName` and `OrderBySearchRank`, false for the title,
  music and date orders; of the folder queries only `DefaultQuery` is supported. `GetIndexedStateAsync` is
  `NotIndexed`.
* `QueryOptions()` is shallow, `DoNotUseIndexer`, sorted by `System.ItemNameDisplay`. Each common query sets its
  depth, indexer option and sort order (the table is in `view.cpp`); the folder groupings are deep, `OnlyUseIndexer`,
  with a group property and, for the dates, a date stack. A file type without a dot gives `0x80070057`; `*` and a null
  list are accepted. The vectors' class names are `SortEntryVector` and `Pickers.FileExtensionVector`.
* An unsupported query is made without an error and fails with `0x80070057` when it is read; the folder's own
  `GetFilesAsync` and `GetFoldersAsync` fail at once.
* Files are sorted by name ignoring case (a, b, C). An item query lists the folders first, and a deep one lists all
  folders (by name across levels) before all files. The file type filter applies to files only and ignores case.
* A sort of one entry by `System.Size`, `System.DateModified` or the name (also descending) works; other properties
  fail when read; entries appended after the default name entry change nothing; an empty sort is by name.
* The user search filter `a` keeps `a.txt`; the application search filter `System.FileName:~<"b"` keeps `b.txt`.
* `FindStartIndexAsync(value)` gives the first item whose name without its extension is not before the value in a
  case-sensitive linguistic comparison (`b` < `B` < `C`), or `0xFFFFFFFF`; a number is compared as text.
* `GetCurrentQueryOptions` gives a new copy each time. `ApplyNewQueryOptions` raises `OptionsChanged` once.
* `ContentsChanged` is raised once, from another thread, after a file is added.

On Wine a query lists the folder each time it is read (there is no indexer); `ContentsChanged` comes from a thread of
the result that waits on a change notification and makes one event of changes within 100 ms. A result released while
the event has handlers raises it no more and releases the handlers, as on Windows 11 (Wine module test).

### Thumbnails (measured on Windows, pass on Wine)

9 more checks (156 in `expected-storage.txt`), measured on Windows 11 build 26300 at x64 and x86 on 2026-12-15 (Wine
branch `claude/storage-thumbnails`), on a text file, a folder, a 300x200 bitmap and an empty `.bmp`. What Windows does:

* A thumbnail is a `StorageItemThumbnail` at position 0 that can read but not write (`0x80030005`); `CloneStream`
  gives another one. Its content type is `image/bmp`: a bottom-up 32-bit BMP with a `BITMAPV5HEADER` (`BI_BITFIELDS`,
  `LCS_WINDOWS_COLOR_SPACE`) followed by the blue, green and red masks, so the pixels start at byte 150.
* An item without a picture of its own gives its icon, square: 40 for the list, documents and music views, 190 for the
  pictures and videos views, 256 for a single item, or the size asked; sizes over 1600 give 1600.
* A picture gives a picture (type `Image`), scaled into the size (64 with `ResizeThumbnail` gives 64x43) and not
  enlarged without that option (1000 gives 300x200).
* A folder has no thumbnail (null) in the pictures and videos views; an unreadable picture has none in the list view
  and gives the icon as a single item.
* A mode over `SingleItem`, an unknown option or `ResizeThumbnail` with a size over 1600 is `0x80070057`, from the
  operation in this packaged probe (an unpackaged process gets it from the call: Wine module test).

The thumbnails Windows keeps in its cache can differ (another size, PNG data); the probe asserts only what it makes
itself. On Wine the icon comes from the shell's image lists and a picture is read with WIC.

### Pickers (measured on Windows, pass on Wine)

16 more checks (172 in `expected-storage.txt`), measured on Windows 11 build 26300 at x64 and x86 on 2026-12-15 (Wine
branch `claude/storage-pickers`). This mode has no window, so the probe checks the properties and that a pick fails
without one; the dialogs themselves are driven in the Wine module test (`test_Pickers`, an unpackaged program that
gives its window with `IInitializeWithWindow`). What Windows does:

* Defaults: list view, the documents library, empty commit text, settings identifier and file types. The filter is
  a `Pickers.FileExtensionVector` and the save choices a `Pickers.FilePickerFileTypesOrderedMap`.
* A file type is `*` or an extension with one dot (`.txt`, `.`, `.t xt`); `txt`, `*.txt`, an empty string and
  `.tar.gz` are `0x80070057` from `Append`, `InsertAt` and `SetAt`; `ReplaceAll` checks nothing. The save choices
  refuse `*`, and an empty list is `0x80004005`.
* The save choices append on every insert: a name given again is a second entry, `Lookup` and `Remove` find the
  first one. They are not iterable (`First` is `0x80004002`) and `GetView` is `0x80004001`.
* A view mode over `Thumbnail` and a start location outside the ten (`Unspecified` included) are `0x80070057`;
  commit text, settings identifier and the suggested name take any string; `DefaultFileExtension` is checked and kept.
* An open picker with no file types and a save picker with no choices fail in the call (`0x80004005`); a folder
  picker needs none. With file types but no window the call returns and the operation fails with `0x80070578`.

An earlier measuring pass read some values before the call that set them (MSVC evaluates arguments right to left);
the checks set and read in separate statements.

## Package resources (U1.6, measured on Windows, passes on Wine)

2026-11-14, application `ViewResources` (run with `run-mode.ps1 -Mode resources`): 43 checks pass on Windows 11, x64
twice and x86 (list in `expected-resources.txt`). The package has a `resources.pri` that `package.ps1` builds with
MakePri from `resources/Strings` (en-US and de-DE `.resw` files) and two images (`Assets/pic.scale-100.png`,
`Assets/pic.scale-200.png`); the `packaging` element of the MakePri configuration is removed so that every language
and scale stays in one file (with it, MakePri splits them into resource-pack files that a single package never loads).
`build/payload` keeps `resources.pri` and the images for the Wine runs (`register-wine.py stage --payload`).

What Windows does:

* `ResourceLoader` names are relative to its map (`Resources` by default): `GetString(L"Resources/Greeting")` is empty,
  `GetString(L"/Resources/Greeting")` is the string. Lookups ignore case. A missing name gives an empty string; an empty
  name is `0x80070057`; a loader for a map that is not there fails with `0x80073B1F`.
* MakePri turns the dots of a `.resw` name into slashes: `Button.Content` is found as `Button/Content`.
* `GetStringForUri` and `GetStringForReference` take `ms-resource:///Resources/Greeting`, `ms-resource:Greeting` (relative
  to the map) and `ms-resource://<package name>/Resources/Greeting`.
* The main map holds the strings and every file of the package (`Files/...`, 10 entries here), its URI is
  `ms-resource://<package name>/`, `AllResourceMaps` has one map named after the package. `GetValue` of a missing name
  returns a null candidate (no error); `GetSubtree` of a missing scope returns null.
* A file candidate's value is the full path in the package folder; `Files/Assets/pic.png` is found without the scale in the
  name; `GetValueAsFileAsync` gives that file.
* Candidates are listed best first for the default context; a string candidate's qualifier `Language=en-US` is the
  default (the default language of the PRI).
* Contexts: `Language=de-DE` picks `Hallo`, a resource without a German string falls back to the default language;
  `de` and `de-AT` match `de-DE`; `fr-FR;de-DE` is a list; `ja-JP` gives the default. `Scale=200` picks the 200 image,
  150 also picks 200 (the next bigger one), 400 picks 200 (the biggest). An unknown qualifier can be set.
* The default context has 12 qualifiers (`Language`, `Contrast=standard`, `Scale` empty, `HomeRegion`, `TargetSize`,
  `LayoutDirection`, `Theme`, `AlternateForm`, `DXFeatureLevel`, `Configuration`, `DeviceFamily=Desktop`, `Custom`).
* `ResourceContext.GetForViewIndependentUse()` is one object for the process: a qualifier set through it changes what
  every `ResourceLoader` returns. `ResourceManager.DefaultContext` and `new ResourceContext()` are separate.

Wine, 2026-11-14 (commit fe9776eb of `codex/uwp-runtime`, merged to Wine `development`): the same bits pass all 43
checks on x64 and x86, with and without a display. The code is in `dlls/windows.applicationmodel` (`pri.c`,
`resources.c`); `Package.Id` was a stub before and is now implemented (the probe reads the package name through it).

Prior art used for the Wine side: the PRI layout described in "Package Resource Index File Format" of PriTools
(https://github.com/chausner/PriTools, Apache-2.0, a description written from analysis of files; no code taken), checked
against the files MakePri made with a Python reader before the C code was written; the map and vector code of Wine
(`dlls/wintypes/map.c`, `dlls/windows.media.speech/vector.c`). Microsoft's MRT Core (WindowsAppSDK, MIT) is the
reference implementation; not used.

## Suspend and resume (U1.1c, measured on Windows, passes on Wine)

2026-11-14, application `ViewSuspend`, `run-present.ps1 -Mode suspend`: `plm.exe` (built by `build.ps1`, a host tool)
puts the package in debug mode and asks the process lifetime manager to suspend it and, 8 s later, to resume it
(`IPackageDebugSettings`). 25 checks pass on Windows 11, x64 and x86 (`expected-suspend.txt`). The runner never sends
input in this mode: an earlier version typed its test keys into the window that had the focus.

What Windows does:

* At launch, `LeavingBackground` comes after `Run` and before the window becomes visible.
* Suspended by the lifetime manager: `Suspending` once, on the view thread, with a deadline about 5 s away; the deferral
  can be completed from another thread; `Resuming` on the view thread. The window stays visible and no background
  event is raised.
* Minimized by hand (two runs with the owner): `WindowDeactivated`, `Visible=0` and `EnteredBackground` (either order),
  then `Suspending` at once; restored: `Resuming`, `LeavingBackground`, `Visible=1`, `WindowActivated`.

Wine (`dlls/twinapi.appcore/lifecycle.c`): there is no process lifetime manager; the visibility of the main window
drives the events (hidden: `EnteredBackground`, then `Suspending` from the dispatcher; shown again: `Resuming`,
`LeavingBackground`). The process is not frozen. Once `Exiting` is raised the closing window no longer counts.
`ICoreApplication2` (`EnteredBackground`, `LeavingBackground`, `EnablePrelaunch`) is new. The Wine runner minimizes and
restores the window with `suspend.c` (no keys or clicks). The same bits pass the 25 checks on x64 and x86.
