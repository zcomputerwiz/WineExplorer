/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>

int main(int argc, char **argv)
{
    XkbControlsRec ctrl;
    XkbDescRec desc = { .device_spec = XkbUseCoreKbd, .ctrls = &ctrl };
    Display *display;
    int event_base, major = XkbMajorVersion, minor = XkbMinorVersion;

    if (argc != 2) return 2;
    if (!(display = XOpenDisplay(NULL))) return 1;
    if (!XkbQueryExtension(display, NULL, &event_base, NULL, &major, &minor) ||
        XkbGetControls(display, XkbAllControlsMask, &desc) != Success)
    {
        fprintf(stderr, "XKB controls not available\n");
        return 1;
    }
    if (!strcmp(argv[1], "host-repeat"))
    {
        if (!XkbSetAutoRepeatRate(display, XkbUseCoreKbd, 725, 32)) return 1;
        XSync(display, False);
    }
    else if (!strcmp(argv[1], "repeat"))
        printf("%u %u %u\n", !!(ctrl.enabled_ctrls & XkbRepeatKeysMask), ctrl.repeat_delay, ctrl.repeat_interval);
    else if (!strcmp(argv[1], "snapshot"))
        printf("%x %x %u %u %u %u %u %u %u %u %d %x %x %x %x\n", ctrl.enabled_ctrls, ctrl.ax_options,
               ctrl.repeat_delay, ctrl.repeat_interval, ctrl.slow_keys_delay, ctrl.debounce_delay,
               ctrl.mk_delay, ctrl.mk_interval, ctrl.mk_time_to_max, ctrl.mk_max_speed, ctrl.mk_curve,
               ctrl.axt_ctrls_mask, ctrl.axt_ctrls_values, ctrl.axt_opts_mask, ctrl.axt_opts_values);
    else if (!strcmp(argv[1], "slow-enabled"))
        printf("%u\n", !!(ctrl.enabled_ctrls & XkbSlowKeysMask));
    else if (!strcmp(argv[1], "sticky-enabled"))
        printf("%u\n", !!(ctrl.enabled_ctrls & XkbStickyKeysMask));
    else if (!strcmp(argv[1], "owner"))
    {
        Atom sel = XInternAtom(display, "_WINE_KEYBOARD_AIDS", True);
        Window owner = sel ? XGetSelectionOwner(display, sel) : None;
        printf("0x%lx\n", (unsigned long)owner);
    }
    else if (!strcmp(argv[1], "has-saved"))
    {
        Atom prop = XInternAtom(display, "_WINE_KEYBOARD_AIDS_SAVED", True);
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = NULL;
        int present = 0;
        if (prop && XGetWindowProperty(display, DefaultRootWindow(display), prop, 0, 1, False,
                                       AnyPropertyType, &type, &format, &nitems, &after, &data) == Success)
        {
            if (type != None) present = 1;
            if (data) XFree(data);
        }
        printf("%d\n", present);
    }
    else if (!strcmp(argv[1], "corrupt-saved"))
    {
        Atom prop = XInternAtom(display, "_WINE_KEYBOARD_AIDS_SAVED", False);
        unsigned long bad[3] = { 99, 0xffffffffUL, 0xffffffffUL };
        XChangeProperty(display, DefaultRootWindow(display), prop, XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)bad, 3);
        XSync(display, False);
    }
    else if (!strcmp(argv[1], "delete-saved"))
    {
        Atom prop = XInternAtom(display, "_WINE_KEYBOARD_AIDS_SAVED", True);
        if (prop) XDeleteProperty(display, DefaultRootWindow(display), prop);
        XSync(display, False);
    }
    else if (!strcmp(argv[1], "bells"))
    {
        if (!XkbSelectEvents(display, XkbUseCoreKbd, XkbBellNotifyMask, XkbBellNotifyMask)) return 1;
        XSync(display, False);
        puts("ready");
        fflush(stdout);
        for (;;)
        {
            XkbEvent ev;
            XNextEvent(display, &ev.core);
            if (ev.type == event_base && ev.any.xkb_type == XkbBellNotify)
            {
                puts("bell");
                fflush(stdout);
            }
        }
    }
    else return 2;
    XCloseDisplay(display);
    return 0;
}
