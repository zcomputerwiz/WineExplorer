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

How Windows decides which island a point belongs to (DWM hit-testing the composition tree) is not observable from the
application; the design below uses the window that shows the island.

## What Wine has

- `NtCreateCompositionInputSink` makes a sink (an event with a LUID, remembered in a list) and checks the four windows.
- Mouse in pointer per thread and process (`NtUserEnableMouseInPointer[ForThread]`), pointer messages built from mouse input,
  and `NtUserGetPointerInfoList` answering from the pointer messages a thread has retrieved (`pointer_info_from_msg`, per thread).
- dcomp knows each window target's committed visual tree (portal and scene code).

## Design

**A. win32u: a sink remembers its delegate and its island window.**
- `struct composition_input_sink` gains `HWND delegate` (from `DelegateInput`), `DWORD flags`, and `HWND source` (the window that
  shows the sink's visual, set by dcomp, below).
- New `NtUserDelegateInput` behaviour behind user32's `DelegateInput`, seven arguments: find the sink by handle (argument 7); the
  delegate window must be a window of the calling thread (the message-only window); store window and flags; return 1, or 0 with
  `ERROR_INVALID_PARAMETER` for an unknown sink or a foreign window. The callback and the data block are kept but not called
  (Windows' use of them is not observable). `UndelegateInput(sink?, ...)` clears it (its arguments are measured before code).
- An internal entry for dcomp, `NtUserCallTwoParam( hwnd, sink, NtUserCallTwoParam_SetWindowInputSink )` (Wine-only), sets or
  clears a sink's source window.

**B. dcomp: a visual's sink names its window.**
- Visual private method 35 stores the sink handle on the visual (a reference to nothing: the handle value, checked through win32u).
- At Commit, for each window target, the visuals of its committed tree that carry a sink tell win32u their target's window (the
  island's `DesktopChildSiteBridge` window, whose target the UI thread made with `CreateTargetForHwnd`); a sink whose visual left
  every tree is cleared. Outside the device lock and outside every win32u lock (lock rule of the portal design).

**C. win32u: mouse input for an island window goes to its delegate.**
- Where the client turns a mouse message for window W into what the thread sees (`process_mouse_message`): if W, or its
  `InputSiteWindowClass` child, is the source of a sink with a delegate, the message is not delivered to W. Instead a pointer
  message (`WM_POINTERUPDATE`/`DOWN`/`UP` for move, button down, button up; pointer id 1; the flags and screen coordinates that the
  existing mouse-in-pointer code computes) is posted to the delegate window. The input thread retrieves it, and its
  `GetPointerInfo` answers through the existing per-thread code.
- While a button is down the pointer stays with that delegate (capture), as Windows' pointer capture does.
- Keyboard input, and windows without a delegated sink (the text box), are untouched.

## Tests

- user32: `DelegateInput` with a sink of the calling thread's window: returns 1; unknown sink or another thread's window: refused
  (results measured on Windows first, `tests/uwp/alpc` probe).
- A Wine test of the routing: a window of thread A with a sink whose delegate is a message-only window of thread B; a mouse
  message for A's window (injected with `SendInput` inside the test's own desktop as the user32 input tests do) arrives at B as a
  pointer message, and B's `GetPointerInfo` gives pointer 1 at that point; A gets nothing.
- 32-bit: the sink block's 32-bit layout is unknown, so the routing test runs 64-bit only; `DelegateInput`'s argument checks run on
  both.
- Lab: Notepad's File, Edit and View open with clicks; the text box still takes clicks; B168/B169 rates unchanged.

## Open before code

1. `UndelegateInput`'s arguments (trace on Windows when an island goes away).
2. Whether Windows posts or sends the pointer messages (affects ordering with keyboard input); start with post.
3. Pointer messages for `WM_MOUSEWHEEL` (`WM_POINTERWHEEL`) and right button: same path, measured with a click and a wheel turn.

## Not part of this change

Touch and pen; DWM-level hit-testing by visual bounds (an island is a whole window here); the callback of `DelegateInput`.
