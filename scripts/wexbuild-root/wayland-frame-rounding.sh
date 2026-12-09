#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-frame-rounding.sh: BINT-7, the hosted client box against the hosted frame at fractional scales. The driver
# (winewayland.drv) maps the frame (the window rectangle, wayland_surface_reconfigure) and the client box inside it
# (wayland_wex.c) to surface coordinates. Each edge is rounded on its own, so a box with no margin on a side, mapped from
# window-relative coordinates, could be 1 px larger than the frame: 853 against 852 at 150% (left 1000, width 1279), 640
# against 639 at 200% (left 1001); wexcomp's layout transaction then never completes (2 s timeout).
#
# No compositor is needed: the check compiles the driver's OWN functions, cut out of the source by name, against a stub
# surface, and sweeps window positions, widths and margins at the scales the lab and the shell use (1.25 to 3). Two checks:
#   1. Out: for every client box (margins 0..40 on each side, including 0) the mapped box lies inside the mapped frame, and
#      a box with no margin equals the frame (map_client_rect_to_frame).
#   2. Back: a native's reported box (surface-local, the box as mapped and moved by -3..+3 surface px) becomes a physical
#      rectangle (resize_rect_from_surface) whose mapping out again is exactly that box on every edge. Before the edges were
#      solved one by one this failed for about 28% of the sweep (16% after only the frame rounding of check 1).
# REGRESS=1 applies the pre-fix mapping of check 1 (the window-relative rectangle mapped on its own) and must fail at
# 853/852 and 640/639: the proof the sweep catches the bug.
#
# Usage: scripts/wexbuild-root/wayland-frame-rounding.sh [wine-tree]   (default: ../wine from the repository root)
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WINE=${1:-$ROOT/wine}
DRV=$WINE/dlls/winewayland.drv
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

# functions cut out by name: from their signature to the closing brace at column 0
cut_fn() { awk -v sig="$2" 'index($0, sig) == 1 { on = 1 } on { print } on && /^}/ { exit }' "$1"; }
: > "$T/map.inc"; : > "$T/client.inc"
for sig in "RECT map_rect_to_surface(" "POINT map_point_from_surface(" "RECT map_rect_from_surface("; do
    cut_fn "$DRV/wayland_surface.c" "$sig" >> "$T/map.inc"
done
for sig in "static RECT map_client_rect_to_frame(" "static int map_client_edge_to_frame(" "static int physical_client_edge(" \
           "static RECT resize_rect_from_surface("; do
    cut_fn "$DRV/wayland_wex.c" "$sig" >> "$T/client.inc"
done
for sig in map_rect_to_surface map_point_from_surface map_rect_from_surface; do
    grep -q "$sig" "$T/map.inc" || { echo "FAIL could not find $sig in $DRV/wayland_surface.c"; exit 1; }
done
for sig in map_client_rect_to_frame map_client_edge_to_frame physical_client_edge resize_rect_from_surface; do
    grep -q "$sig" "$T/client.inc" || { echo "FAIL could not find $sig in $DRV/wayland_wex.c"; exit 1; }
done

cat > "$T/test.c" <<'EOF'
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
struct wayland_surface { struct { RECT rect, client_rect; double scale; } window; };
static void OffsetRect(RECT *r, int dx, int dy) { r->left += dx; r->right += dx; r->top += dy; r->bottom += dy; }
static int IsRectEmpty(const RECT *r) { return r->right <= r->left || r->bottom <= r->top; }
#include "map.inc"
#include "client.inc"
#ifdef REGRESS
/* the mapping before the fix: the window-relative rectangle rounded on its own */
#define MAP map_rect_to_surface
#else
#define MAP map_client_rect_to_frame
#endif

static const double scales[] = { 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0 };
static const int margins[] = { 0, 1, 3, 8, 23, 40 };
#define NSCALES (sizeof(scales) / sizeof(scales[0]))

int main(void)
{
    int fails = 0, checks = 0, shown = 0, back_fails = 0, back_checks = 0;
    unsigned s, m;
    int left, width, top, dx;

    for (s = 0; s < NSCALES; s++)
    for (left = 997; left <= 1010; left++)
    for (top = 100; top <= 103; top++)
    for (width = 1275; width <= 1283; width++)
    for (m = 0; m < 6; m++)
    {
        int ml = margins[m], mr = margins[(m + 2) % 6], mt = margins[(m + 1) % 6], mb = margins[(m + 3) % 6];
        struct wayland_surface surf = { .window = { { left, top, left + width, top + 700 },
                                                    { left + ml, top + mt, left + width - mr, top + 700 - mb }, scales[s] } };
        RECT frame = map_rect_to_surface(&surf, surf.window.rect), box;
        RECT client = { ml, mt, width - mr, 700 - mb };
        int fw, fh;

        OffsetRect(&frame, -frame.left, -frame.top);   /* the frame in its own coordinates */
        fw = frame.right; fh = frame.bottom;
        box = MAP(&surf, client);
        checks++;
        if (box.left < 0 || box.top < 0 || box.right > fw || box.bottom > fh ||
            (ml == 0 && box.left != 0) || (mr == 0 && box.right != fw) ||
            (mt == 0 && box.top != 0) || (mb == 0 && box.bottom != fh))
        {
            fails++;
            if (shown++ < 6)
                printf("  scale %.2f window left %d width %d margins %d,%d,%d,%d: box %d..%d x %d..%d in a frame %d x %d\n",
                       scales[s], left, width, ml, mt, mr, mb, box.left, box.right, box.top, box.bottom, fw, fh);
        }
#ifndef REGRESS
        for (dx = -3; dx <= 3; dx++)
        {
            RECT native = box, back, again;
            OffsetRect(&native, dx, dx);
            back = resize_rect_from_surface(&surf, native);
            again = map_client_rect_to_frame(&surf, back);
            back_checks++;
            if (again.left != native.left || again.top != native.top || again.right != native.right ||
                again.bottom != native.bottom)
            {
                back_fails++;
                if (back_fails <= 4)
                    printf("  back: scale %.2f left %d width %d: native %d,%d-%d,%d -> %d,%d-%d,%d maps to %d,%d-%d,%d\n",
                           scales[s], left, width, native.left, native.top, native.right, native.bottom,
                           back.left, back.top, back.right, back.bottom, again.left, again.top, again.right, again.bottom);
            }
        }
#endif
    }
    printf("%d of %d client boxes outside their frame or off an edge that has no margin\n", fails, checks);
#ifndef REGRESS
    printf("%d of %d native boxes do not map back to themselves\n", back_fails, back_checks);
#endif
    return fails != 0 || back_fails != 0;
}
EOF

BUILD=(cc -O1 -I"$T" -o "$T/test" "$T/test.c" -lm)
[ -n "${REGRESS:-}" ] && BUILD=(cc -O1 -DREGRESS -I"$T" -o "$T/test" "$T/test.c" -lm)
"${BUILD[@]}" || { echo "FAIL the check did not compile"; exit 1; }
"$T/test"; RC=$?
if [ -n "${REGRESS:-}" ]; then
    [ $RC != 0 ] && echo "PASS the old mapping is caught (expected failures above)" || { echo "FAIL the old mapping passes: the sweep does not catch BINT-7"; exit 1; }
    exit 0
fi
[ $RC = 0 ] && echo "PASS frame rounding: every client box is inside its frame and every native box maps back" || echo "FAIL frame rounding"
exit $RC
