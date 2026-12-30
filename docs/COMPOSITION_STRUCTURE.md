<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# The structure of composition: what makes it fragile and slow, and what to change (2026-12-29)

The owner asked which structural changes would make composition and rendering less fragile and faster. This note measures one frame on each way to
the screen, sorts the faults so far by their cause, compares with Windows and others, and proposes an order of work. Nothing here is built yet.
It does not reopen what `GRAPHICS_PRIOR_ART_AUDIT.md` has settled: the shared window manager core, the effect requests, the frame clock, and that X11 keeps
its own renderer for maintenance only.

## How the parts are connected today

A program's picture passes `dcomp` (the visual tree), `dxgi` (binding, repaints), `wined3d` (composition), `win32u` (window surfaces, client surfaces)
and the driver (`winex11`, `winewayland`) before the display server or wexcomp has it. Our part of these modules and `dwmapi` is about 40,000 lines on
top of stock Wine. Four things tie them together:

1. **Several ways to the screen**, chosen anew for each frame in `wined3d/swapchain.c`: compositor layers (Wayland, behind a switch), a copy of opaque
   layers on the GPU, the GPU scene, composition on the processor to the GL drawable, to GDI (glass top-level windows) or to Vulkan, and on X11 the copy of a kept
   frame. Each has its own answer to "the pixels are gone, who draws them again?".
2. **Window properties as a side channel**: the seven modules have about 260 calls of `GetProp`, `SetProp` and `RemoveProp`. How a window is shown (alpha, glass, backdrop, GDI
   presentation, repaint receiver) is not written down in one place; each module works it out from its own choice of properties. Each read is a round trip to the wineserver.
3. **Nested locks across modules**: surface, `surfaces_lock`, the user lock, the driver's `win_data_mutex`, dxgi's binding lock, the wined3d mutex.
4. **Requests to draw again** as messages, with marks and timers against loops.

## What a frame costs

`scripts/frame-cost-probe.cpp`, window of 900x600, 240 frames at 60 a second, software graphics (llvmpipe), four processors, Wine 2d6e9137. "ms" is the processor time of the
program for a frame, "trips" the requests of all processes to the wineserver for a frame.

| Case | X11, no effects | X11, effects | Wayland, effects |
| --- | --- | --- | --- |
| GDI painting | 0.5 ms, 1 trip | 0.5 ms, 2 trips | 0.6 ms, 6 trips |
| Opaque child, Present | 8.0 ms, 5 trips | 7.4 ms, 6 trips | 8.9 ms, **46 trips** |
| The same with a Commit that changes nothing | **14.9 ms**, 14 trips | **15.5 ms**, 15 trips | **16.7 ms**, **95 trips** |
| Translucent child, Present and Commit | 29.6 ms, 16 trips | 28.3 ms, 17 trips | 32.1 ms, 98 trips (46 frames a second) |
| Glass top-level window, Present and Commit | 22.3 ms, 26 trips | **59.9 ms, 58 trips, 17 frames a second** | **62.0 ms, 89 trips, 17 frames a second** |

The traces say why:

- A Present composes and shows the scene, and the Commit after it composes and shows it again (`dcomp_binding_activate_scene` always presents).
- On Wayland each present lists the windows of the desktop twice to order the subsurfaces (`wayland_surface_restack_subsurfaces`: 36 `get_window_tree` and 4 `get_window_list`), and
  finds the order unchanged.
- A glass window with effects is composed on the processor twice for a frame, drawn through GDI, flushed 3.6 times and repainted twice.

A real graphics card moves the drawing off the processor, but not the second composition, the round trips or the glass window's way through memory. The layers behind
`WINE_EXPERIMENTAL=dcomplayers` changed nothing here: the test compositor draws in software and cannot take the program's buffers.

## The faults so far, by cause

Rows of `KNOWN_BUGS.md` that touch composition:

| Cause | Rows | Examples |
| --- | --- | --- |
| Nobody owned drawing lost or changed pixels again | at least 13 | BINT-15, BINT-16, B197, BNPAD-31, BGFX-20, BGFX-34, BXAML-72 |
| Two modules convert sizes or scales, or do it at different times | at least 15 | B213, B231, BINT-101, BINT-105, BINT-126 (the scale transaction, D6, deals with these) |
| Modules disagree on a window's transparency | at least 10 | BINT-21, BNPAD-8, BGFX-15, BGFX-33, BINT-108 |
| Lock order, or an object freed while another thread used it | at least 7 | B187, B282, B290, BINT-13, BGFX-36 |

## What others do

- **Windows:** one engine in `dwm.exe` composes all windows. The program sends changes to a retained tree; the engine collects the pending batches once for each frame, so any number of
  Commits costs one composition, and only the last value of a property counts. The program never composes. ("Architecture and components" and "Basic concepts" in Microsoft's DirectComposition documentation.)
- **Firefox** has cut its own Commits down to those that change something, twice (Mozilla bugs 1582011 and 1979238; from their titles and summaries).
- **Chromium** hands its layers to the system's compositor where it can, so that a picture is composed once and not twice. It has switched this off on ordinary Linux, because no compositor there offers all the
  protocols it needs. We own ours.
- **KWin** keeps one tree of items for a window's shadow, frame and surfaces, and redraws an item only when it was damaged.
- **Wine** itself moves window state from server requests to shared memory that all processes read (`window_shm_t`: styles, DPI, scale; merge requests 7512, 8061, 8976). Properties are not there yet.

## Proposal

In this order; each step stands alone, has its own numbers and can be taken back.

1. **Order the subsurfaces when the order changes, not for each frame** (Wayland; size S). Remember it, and forget it when a window of the group is made, goes, is restacked or changes its owner. Expected: 46 trips for a
   present become about 6. Risk: a missed event leaves a wrong order; BINT-20's and BINT-22's tests cover it.
2. **One composition for a frame** (size M; the most useful step). Present, Commit, a repaint request and a flush of the window under a scene only mark the target as changed. One place composes it once, on the command
   stream, when it gets there; a Commit without changes marks nothing. BGFX-34's receiver and `dcomp_repaint_queued` are the start of it. Expected: 15 to 17 ms become 8 to 9, and 28 to 32 become about 15. The settle timer and most marks
   against loops can go, because a mark that is set twice is still one frame. Risk: programs that wait for their Present; frame statistics have to count shown frames.
3. **A check of the lock order in test builds** (size S). Each lock of the graphics path gets a rank; taking one of a lower rank with a higher one held is reported at once, with both places, also when no deadlock
   happens in this run. A fault inside a locked part is reported as well: Wine swallows it today, and the lock stays taken (BGFX-36). The table of held surface locks (BNPAD-44's diagnostic) is there to build on.
4. **Glass top-level windows through the GPU** (size M). Their client surface gets an alpha channel as the children of glass windows have it since BGFX-33, and the way through the processor and GDI is for what the GPU cannot do.
   Expected: from 60 ms towards the 15 of the translucent child after step 2. WinUI's menus and flyouts are such windows. OS-54 and OS-126 meet here.
5. **One record of how a window is shown** (size M to L). One function decides (opaque, alpha, glass, backdrop, which way to the screen, whose turn it is to repaint) and writes a small record into `window_shm_t`; all modules read it there, without a
   round trip and all fields at once. The properties go one by one. It changes the server's protocol, so it needs a batch of its own.
6. **The compositor composes** (Wayland; size L; the design is `WAYLAND_DCOMP_LAYERS.md`, the code is there behind the switch). This is Windows' structure. It is worth its risk only with a real graphics card, so: first the
   same table on the test PC with the switch on and off. If it holds, layers are the ordinary way on Wayland, the GPU scene the one on X11, and the processor's composition stays as the reference for tests and the last resort.

Not proposed: one renderer for X11 and Wayland (settled, A3), and a compositor process of our own on X11.

## How to repeat the numbers

Build line in the probe's head. `frame-cost-probe.exe MODE FRAMES LOG`, MODE one of `gdi`, `flip`, `commit`, `blend`, `glass`, in a session with the shell. For the round trips run the
wineserver with `-d -f` and count the requests between the lines with the event names `frame-start` and `frame-end`.
