<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Frame clock: one owner for publication and wake (design note, 2026-11-28)

Review item 4 of `GRAPHICS_ARCHITECTURE_REVIEW.md` (timing and protocol compatibility), the frame-clock half. The protocol
copies half is a suite check now (`scripts/check-wex-protocol.py`). **Note only; no code has been written.** For the
Orchestrator's decision.

## What exists

The clock is `DwmFlush`'s: the shell (`dwm_bridge.c`, `dwm_clock_start`) maps a shared page (`struct dwm_clock_page`:
sequence counter, flags with `DWM_CLOCK_COMPOSED`, frame counter, QPC of the last composed frame, QPC period), hands it to
the Unix side with `WexWmSetClock( page, event )`, and runs a thread that calls `WexWmWaitFrame( &generation, 500 )` and
pulses the Win32 event when the generation changed. Both backends write the page; the code that is shared is already
shared, but it sits in the X11 file:

| Piece | Where today | Used by |
| --- | --- | --- |
| Page write with the sequence counter (`compose_clock_publish`) | `compose.c`, before the `COMPOSE_X11` guard | X11 `clock_tick`, `clock_disable`; Wayland `frame`, `clock_disable`, `wayland_wm_set_clock` |
| Generation counter, condition variable, wake (`compose_clock_wake`) | `compose.c`, same place | both |
| The wait on a Wine thread (`composition_clock_wait`, `wm_clock_wait`) | `compose.c`, same place; entry in `unixlib.c` | the shell, either backend |
| Source of ticks | X11: `clock_tick()` at the end of a composed paint (`compose.c`); Wayland: the `frame` event of the manager (v14), handled on the reader thread (`waylandwm.c`) | one each |
| Frame counter | X11: `page->frame + 1`; Wayland: its own `static clock_frames`, never reset | one each |
| QPC stamp | X11: time of the paint; Wayland: time the event was read (the event's own `sec`/`nsec` are not used) | one each |
| Off and loss | X11: `clock_disable` when composition goes off; Wayland: `clock_disable` when the reader exits or the page changes | one each |

So the review's point is right in detail: the waiting and publishing code is backend-neutral but lives in `compose.c`, and
the Wayland reader calls into it. Nothing is wrong today; the contract is implicit and the two sources differ in three
small ways (counter, stamp, and what ends the clock).

## Proposal

1. **A neutral file, `src/dlls/wexhost/clock.c`**, owns the generation counter, the condition variable, the page write and
   the wait: the code now at the top of `compose.c`, moved unchanged. `compose.c` and `waylandwm.c` call it. No behaviour
   change; the page layout and the shell side stay as they are. (A move only; the diff is small and checked by the existing
   clock tests.)
2. **One entry for a tick:** `wex_clock_tick( page, qpc )`, which does `frame = page->frame + 1`, publishes with
   `DWM_CLOCK_COMPOSED` and wakes. Both backends call it instead of keeping a counter each (Wayland drops `clock_frames`).
   The count is then monotonic per page for both and restarts with a new page, as the X11 one does.
3. **One entry for the end:** `wex_clock_stop( page )` clears `DWM_CLOCK_COMPOSED` and wakes; called on composition off,
   compositor loss (reader exit), and page replacement, by both.
4. **The stamp is the frame's display time where the backend has it.** Wayland's `frame` event carries the compositor's
   monotonic time; Wine's QPC on Linux comes from `CLOCK_MONOTONIC`, so the event time converts directly when the clock
   id matches (the v14 text says CLOCK_MONOTONIC). Today the stamp is the time the reader thread got to the event, which
   adds scheduling jitter to `DwmGetCompositionTimingInfo`. X11 keeps the paint time (there is no better one). To be
   checked before changing: that QPC and `CLOCK_MONOTONIC` share an origin in this Wine (the conversion must not shift).
5. **Contract, written in the header next to `struct dwm_clock_page`:** a tick is one composed frame of the selected
   output(s); the count increases by one per tick; `DWM_CLOCK_COMPOSED` is cleared and the waiters woken when composition
   goes off, the compositor goes away, or the page is replaced; a waiter returns after its timeout with an unchanged
   generation when no frame comes. What `DwmFlush` does on that timeout is `dwmapi`'s decision (it has its own fallback
   timing); this note does not change it. **Open, to verify:** an idle Wayland desktop sends no `frame` events (they follow
   commits), so a `DwmFlush` waiter relies on that fallback; a test with an idle compositor should show it.
6. **Output selection is part of the contract and stays a separate decision.** The v14 clock follows the primary output,
   the one at the layout origin as Wine's primary monitor is (`output_clock_source`, wexcomp `output.c`; two-output check
   `wexcomp/tests/wex/run-frame-primary.sh`). X11 paints the whole screen, one clock for all of it. An explicitly
   configured primary monitor is a policy change that needs its own two-output test; not part of this.

## Not proposed

No protocol change (the `frame` event stays as v14), no change to the shared page, no change to the shell's wait thread.
Not a move of the Wayland reader or of the X11 paint loop.

## Checks for each step

- Step 1 and 2: the DWM clock tests in the normal suite (`c4_dwm`), the existing frame-clock checks on both backends, and
  a `DwmFlush` loop probe (frames per second equal to the output's refresh, on X11 and Wayland headless).
- Step 3: kill the compositor during a wait (waiter wakes, flag cleared), restart it, and the clock resumes with a new page.
- Step 4: a probe that prints the stamp minus a `CLOCK_MONOTONIC` reading taken at the event; the stamp must not lead it.
- Idle compositor and hotplug cases as listed in the review's validation table (the idle case also answers item 5's open
  question).

## Order

Steps 1 to 3 are one small change (about the size of a move and a handful of call sites). Step 4 is a second change after
the origin check. They can go after the protocol-check branch (`claude/wex-protocol-check`) and never in the same batch as
a compositor pin change.
