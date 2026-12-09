<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# Design note: delegated input for the Windows App SDK (mouse in Notepad), 2026-11-29

For sign-off by the Session 0 reviewer and the orchestrator before code (win32u input routing is a stock change). Keyboard input
reaches Notepad's XAML today; mouse input does not: a click on the File menu does nothing.

## What Windows does (measured at the interface boundary, Windows 11 26300, host wintrace of exported calls and window messages)

1. **The input thread makes a sink per island.** `NtCreateCompositionInputSink(block, &sink)`: the 0xe8-byte block names, in all
   four entries, kind 2 and one window: a `MITMessageOnlyWindowClass` message-only window of the input thread itself.
2. **It delegates to that window.** `DelegateInput` (user32 ordinal 2503, `NtUserDelegateInput`) right after, on the same thread,
   with seven arguments: a handle-sized value, a callback in the Windows App SDK, a pointer to a small block of the caller's data,
   **the same message-only window**, `0x1000`, `0`, and **the sink**. It returns 1. Five pairs in a Notepad run, one per island.
   (Wine's user32 declares six parameters and stubs it; the seventh, the sink, is not even read.)
3. **The compositor thread attaches each sink to the island's visual.** dcomp visual private method 35 is called once per sink with
   that sink handle (five calls, the same five handles). Wine's method 35 is a semi-stub that drops it.
4. **A click on an island arrives at the input thread as pointer messages for its message-only window.** Clicking File (window
   point 30,57): `WM_POINTERDOWN` and `WM_POINTERUP` (wParam pointer id 1 with contact flags, lParam screen coordinates) dispatched
   on the input thread to one of the five message-only windows, followed by `GetPointerInfo` (`NtUserGetPointerInfoList`) for
   pointer 1 on that thread. **No `WM_LBUTTON*` and no pointer message reach the island's windows on the UI thread** (its
   `DesktopChildSiteBridge` windows, each holding an `InputSiteWindowClass` child).
5. A click into the text box (a plain Win32 window of the edit thread) is not delegated: `WM_POINTERDOWN`, `WM_LBUTTONDOWN`,
   `WM_POINTERUP`, `WM_LBUTTONUP` reach that window directly.

6. **Right button** on an island: `WM_POINTERDOWN`/`UP` with the second-button flag (wParam high word 0x2026 down, 0x2002 up),
   to the input thread's message-only window; no `WM_RBUTTON*` and no `WM_CONTEXTMENU` at the island.
7. **Wheel** over an island is **not** delegated: `WM_POINTERWHEEL` then `WM_MOUSEWHEEL` go to a window of the UI thread (the
   ordinary route with mouse in pointer on that thread).
8. **Posted, not sent:** the pointer messages are dispatched through `DispatchMessageW` on the input thread (sent messages are
   not).
9. **`UndelegateInput` is not called** when Notepad closes its window: the delegation ends with the windows and the process. Its
   arguments are therefore not measured; Wine's version clears a sink's delegate when its window or the sink goes away.
10. Cursor moves made with `SetCursorPos` gave no `WM_POINTERUPDATE` at the delegate. `SendInput` moves are delegated (point 13).
11. **`DelegateInput`'s first argument is the source thread, and the delegate must not be one of its windows** (probe
    `tests/uwp/alpc/delegateinput-probe.c`, Windows 11 26300, return value and `GetLastError` only). With a valid sink:
    NULL delegate: 0, `ERROR_INVALID_WINDOW_HANDLE`; the desktop window: 0, `ERROR_ACCESS_DENIED`; a value that is no sink: 0,
    `ERROR_ACCESS_DENIED`; first argument 0 and a window of the calling thread: 0, `ERROR_ACCESS_DENIED`; first argument 0 and a
    window of another thread: 1; first argument the id of another thread and a window of the calling thread: 1; first argument a
    thread or event handle: 0, `ERROR_INVALID_PARAMETER`. So the first argument names a thread (0: the caller) that must not own
    the delegate. In Notepad (Wine lab trace) the input thread passes a third Windows App SDK thread, the one with
    `LiftedDMITCursorRecalculateWindow`, not the UI thread that owns the island windows. So the routing follows the sink
    (the visual), not a thread, and Wine diverts the input of any of the process's windows that show the sink.
    The Windows trace agrees: the first argument is the thread that calls `SetCapture`/`ReleaseCapture`, not the UI thread.
12. **`GetPointerInputTransform` succeeds for delegated input** (2026-11-29, `tests/uwp/alpc/np-drive.c` NP_SEQ with wintrace,
    the output buffer at return). The input thread calls it after each pointer message (two calls per message). It returns
    TRUE with the identity and `_41`, `_42` = the screen position of the island window's client area: (471, 297) for the menu
    bar of a Notepad window at (465, 255), whose island sits at (6, 42) in it. `Microsoft.UI.Input.dll` fail-fasts on the UI
    thread (`FAST_FAIL_FATAL_APP_EXIT`, `E_UNEXPECTED`) when it fails, which Wine's lab showed with `ERROR_NO_DATA`.
13. **Hover is delegated.** Moves without a button over an island: `WM_POINTERUPDATE` (wParam high word 0x2002, in range and
    primary) to the delegate, `GetPointerInfo` and `GetPointerInputTransform` after each. Leaving the island (for a window
    without a sink or for another island): `WM_POINTERLEAVE` (0x2002, lParam 0) to the old delegate. No `WM_POINTERENTER`.
    Button ups carry the primary flag too (0x2002).
14. **Which parts of Notepad are islands** (delegated): the menu bar with the formatting toolbar and the Settings button, the
    status bar, and each menu flyout (a popup with its own sink and `DelegateInput`, seven pairs once a flyout has opened). Not
    delegated, ordinary mouse in pointer on their own threads: the text box (the edit thread; a right click there gives
    `WM_RBUTTONDOWN`/`UP`), the tab strip and its new-tab button (the UI thread).
15. **Keyboard input is not delegated.** With the find box (Ctrl+F) or the menu bar (F10, arrows) focused, `WM_KEYDOWN`,
    `WM_CHAR`, `WM_KEYUP` and `WM_SYSKEYDOWN`/`UP` reach a window of the UI thread; the input thread gets no key message.
16. **The delegate keeps the pointer while a button is down** (capture-like). Press on File, drag to the text box (another
    thread's window), release: the delegate gets `WM_POINTERUPDATE` (0x2016) and `WM_POINTERUP` at the text box's coordinates.
    **Leaving the window**: hovering from an island to outside Notepad gives the delegate `WM_POINTERLEAVE`. Wine missed both
    cases in the first version (the move or the up is routed to another thread's or process's window); the leave is posted
    by a timer since BNPAD-11, the up waits for phase 2.
17. **Middle button and double click.** A middle click on an island is delegated (down 0x2046: third button, in contact,
    in range, primary; up 0x2002). A double click gives two down/up pairs; there is no pointer double-click message.
18. **Each island has its own transform.** The status bar: (471, 982), its island at (6, 727) in the window. A menu flyout:
    (465, 327), the popup's own screen position. Opening a flyout posts `WM_POINTERLEAVE` to the menu bar's delegate between
    the press and the release. In one run, hovering over the open flyout gave no `WM_POINTERUPDATE`; that case is not
    settled.
19. **The delegate's `GetPointerInfo`** (the output buffer at return): pointerType `PT_MOUSE`, id 1, frame ids counting up per
    message, pointerFlags with `POINTER_FLAG_HASTRANSFORM` (0x00422002 hover, 0x00412016 press, 0x00442002 release),
    sourceDevice -1, hwndTarget the delegate window, pixel and himetric locations in screen coordinates, historyCount 1,
    dwKeyStates `MK_LBUTTON` (1) on the press and 0 on the release, ButtonChangeType 1 on the press and 2 on the release.
    Wine matched all of it except `POINTER_FLAG_HASTRANSFORM` and dwKeyStates.
20. **The rest of the input thread's reads, and the UI thread.** `GetPointerDeviceRects(-1)`: device (0,0)-(50800,28575),
    display (0,0)-(1920,1080), as Wine returns. `GetPointerFrameInfoHistory`: one entry and one pointer, the same
    `POINTER_INFO` as `GetPointerInfo`. Around a click on an island, the UI thread makes no pointer, capture or focus call
    (a `SetFocus` later). The thread named in `DelegateInput` does `SetCapture` on its own window and `ReleaseCapture`
    in pairs all the time, independent of input.

How Windows decides which island a point belongs to (DWM hit-testing the composition tree) is not observable from the
application; the design below uses the window that shows the island.

## What Wine has

- `NtCreateCompositionInputSink` makes a sink (an event with a LUID, remembered in a list) and checks the four windows.
- Mouse in pointer per thread and process (`NtUserEnableMouseInPointer[ForThread]`), pointer messages built from mouse input,
  and `NtUserGetPointerInfoList` answering from the pointer messages a thread has retrieved (`pointer_info_from_msg`, per thread).
- dcomp knows each window target's committed visual tree (portal and scene code).

## Design

Signed off with conditions by the orchestrator and the Session 0 reviewer (2026-11-29); the conditions are folded in below.

**Status: on by default since batch 1171 (owner's decision, 2026-11-30; Wine `claude/delegated-input-default`).**
Shipped in batch 1164 (Wine `claude/delegated-input` 2195bfce) behind `WINE_EXPERIMENTAL=delegatedinput`, because
Notepad's UI thread then fail-fasted after a delegated press (B175). That was msctf's missing `TF_Notify` (fixed in batch
1168). The default-on pass on batch 1168 found no failure the flag adds:
- 32 Notepad menu clicks without a fail-fast;
- the Notepad scenarios identical with and without the flag, except that menus open only with it;
- plain Win32 untouched, 64- and 32-bit.
`tests/uwp/alpc/delegated-stress-probe.c` forces the deviations of the client-side routing, which are accepted until
phase 2: B172 (clicks wait for a busy UI thread) and B225 (no up after a release over another thread's window or the
desktop). B226 (no leave to such a window) is fixed by a leave timer of the island's thread (BNPAD-11, below).

**A. win32u: a sink remembers its delegate.**
- `struct composition_input_sink` gains `HWND delegate` and `DWORD source` (the source thread, from `DelegateInput`).
- `DelegateInput` (user32, through `NtUserCallHwndParam`), seven arguments, with the checks and error codes of point 11: the source
  is a thread id of this process (0: the caller); the delegate a window of this process that is neither the desktop window nor a
  window of the source thread; the sink (argument 7) one this process created. The routing goes by the sink, whatever thread
  owns the window that shows it (point 11). The callback, the data block and the flags are not used (their use is not
  observable). A process-wide count of sinks that have a delegate guards every lookup: while it is 0 no mouse
  message pays anything.
- The delegate is cleared when its window is destroyed, when the sink is closed, by `UndelegateInput`, and when a post to it fails
  (input then fails open to the UI thread instead of being dropped).

**B. dcomp: the island window carries its sink as a window property.**
- Visual private method 35 stores the sink handle on the visual.
- At Commit, for each window target whose committed tree holds a visual with a sink, dcomp sets a private window property
  `__wine_dcomp_input_sink` (value: the sink handle) on the target's window (the island's `DesktopChildSiteBridge` window), and
  removes it when no such visual is left in the tree. Same channel and lifetime as `include/wine/dcomp_underlay.h` (it dies with the
  window); no new syscall. Outside the device lock and outside every win32u lock.
- **Process boundary:** dcomp sets the property only on windows of its own process (`GetWindowThreadProcessId`); win32u honours a
  property only when its sink is in the calling process's list and the island window belongs to the process. A test checks that
  another process's window cannot be made a source.

**C. win32u: mouse input for an island window goes to its delegate (`process_mouse_message`, this version).**
- Right after `window_from_point` and the `is_current_thread_window` check, before the mouse-in-pointer block, the
  `WH_JOURNALRECORD` and `WH_MOUSE` hooks, `check_hwnd_filter`, double-click translation and `update_current_mouse_window`: if the
  hit window, or for the `InputSiteWindowClass` child its parent, has the property, its sink has a delegate, and the message is
  a button down/up of the left, right, middle or X buttons, or a move (with or without a button, point 13):
  - post `WM_POINTERDOWN`/`UP`/`UPDATE` (pointer id 1, the flags of the existing mouse-in-pointer code, the original time and point)
    to the delegate window;
  - `accept_hardware_message( hw_id )` and return FALSE, whether or not `remove` is set (a peek followed by GetMessage must not post
    twice; the message never belonged to the UI thread);
  - no capture (the reviewer's condition: capture is observable to the application); the UI thread remembers the delegate of a
    diverted button down (`pointer_delegate` in its thread info) and diverts moves and ups to it while a button is down. Known
    deviation: an up that the server routes to a window of another thread (the button released outside the thread's windows) is
    not diverted, so the delegate misses it.
  - hover: the UI thread also remembers the delegate of the island under the pointer (`pointer_hover_delegate`) and posts it
    `WM_POINTERLEAVE` when a move reaches a window without a sink or another island's window. A move that the server routes
    to another thread's window, or to the desktop, never reaches this thread; for it a system timer of the island's thread
    (`SYSTEM_TIMER_POINTER_LEAVE`, 100 ms, as TrackMouseEvent's leave tracking) looks at the window under the cursor while
    the island has the hover and posts the leave once that window is not one of the thread's own (BNPAD-11; was B226).
  - the delegate's `GetPointerInputTransform` (`NtUserGetPointerInputTransform`, a new win32u syscall with a WoW64 thunk):
    the island window's client origin in screen coordinates, recorded on the sink at the diverted press and set on the
    delegate thread's pointer when it retrieves the message (point 12). Other pointers: `ERROR_NO_DATA`, as documented.
- The delegate gets pointer messages even when mouse in pointer is not on for its thread. The pointer state is updated on the
  delegate's thread when it retrieves the message (the existing retrieval-time code), not on the UI thread.
- The mouse-to-pointer switch (message, flags, PRIMARY/INCONTACT, buttons) is factored into one helper used by the existing
  mouse-in-pointer send and by the delegate post.
- Not diverted: the wheel (measured: Windows delivers it to the UI thread), keyboard input, and windows without a delegated sink
  (the text box, the tab strip).

**Known limitation of this version (also in KNOWN_BUGS and STOCK_CHANGES):** the pointer message reaches the input thread only
after the UI thread has retrieved the mouse message, so input stalls while the UI thread is busy; and a posted message can overtake
an earlier key still queued as hardware input. Phase 2, its own follow-up: queue the pointer message in the server as hardware
input on the delegate's thread (`server/queue.c`, where the target thread is chosen), which needs the sink and delegate state in the
server and a protocol change.

## Tests

- user32: `DelegateInput`'s checks with the results of point 11 (they pass on Windows too).
- A Wine test of the routing: a window of thread A with a sink whose delegate is a message-only window of thread B; a mouse
  message for A's window (injected with `SendInput` inside the test's own desktop as the user32 input tests do) arrives at B as a
  pointer message, and B's `GetPointerInfo` gives pointer 1 at that point; A gets nothing.
- 32-bit: the sink block's 32-bit layout is unknown, so the argument and routing tests make sinks on 64-bit only (a gap to
  measure); the 32-bit run checks that nothing else regresses.
- A peek with `PM_NOREMOVE` followed by `GetMessage` on the island's thread: exactly one pointer message at the delegate.
- A drag that starts in the island and leaves it: the delegate's until the button goes up.
- Regression: a window without a sink, and a thread with mouse in pointer, get today's messages.
- Process boundary: a window of another process cannot be made a source (the property is ignored).
- Lab: Notepad's File, Edit and View open with clicks; the text box still takes clicks; B168/B169 rates.
- STOCK_CHANGES entry for win32u, user32 and dcomp when the code lands.

## Measured before code (2026-11-29)

`UndelegateInput` (not called on close), post versus send (posted), wheel (not delegated) and right button (delegated):
points 6 to 9 above. Hover stays open (point 10).

## Not part of this change

Touch and pen; DWM-level hit-testing by visual bounds (an island is a whole window here); the callback of `DelegateInput`.
