/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * Test tool: key events through the compositor's zwp_virtual_keyboard_v1, with evdev key codes and the default xkb keymap
 * (what a physical keyboard sends). wtype cannot be used for this: it uploads a keymap of its own and sends codes of that
 * keymap, which a client using the seat's keymap reads as other keys (an 'a' arrived as Escape).
 *
 * usage: vkey-client TOKEN...        (WAYLAND_DISPLAY names the compositor's main socket)
 *   dN      key N (evdev code, decimal) down          uN   key N up
 *   m0      no modifier depressed                     ma   Alt depressed     mas   Alt and Shift depressed
 *   gN      no modifier depressed, and the layout N of several (0 is the first)
 *   mg      AltGr depressed (key 100). XKB_DEFAULT_LAYOUT in the environment is the keyboard's layout, as for any xkbcommon program
 *   sN      sleep N milliseconds
 * The tokens are checked before any key is sent. Whatever way the tool ends once its keyboard exists (the end of the tokens,
 * SIGTERM, SIGINT), every key still down is released and the modifiers are cleared: a compositor does not do the second when a
 * keyboard goes away, and wexshell's Alt+Tab switcher would stay up on a held Alt.
 * Alt+Tab, released as a user does:   d56 ma d15 u15 s800 u56 m0     (56 = Left Alt, 15 = Tab)
 */

#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"

static volatile sig_atomic_t stop;
static struct zwp_virtual_keyboard_manager_v1 *manager;
static struct wl_seat *seat;

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	if (!strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name)) {
		manager = wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	} else if (!strcmp(interface, wl_seat_interface.name) && !seat) {
		seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
	}
}

static void
registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static void
on_signal(int sig)
{
	stop = 1;
}

/* sleep in short steps so a signal ends it */
static void
sleep_ms(int ms)
{
	for (; ms > 0 && !stop; ms -= 20) {
		usleep(20 * 1000);
	}
}

static uint32_t
now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int
main(int argc, char **argv)
{
	/* all tokens first: a bad one ends the tool before any key is sent */
	for (int i = 1; i < argc; i++) {
		const char *t = argv[i];
		bool ok = ((t[0] == 'd' || t[0] == 'u') && atoi(t + 1) > 0 && atoi(t + 1) < 256) ||
			(t[0] == 's' && atoi(t + 1) >= 0 && t[1]) ||
			(t[0] == 'g' && t[1] >= '0' && t[1] <= '3' && !t[2]) ||
			!strcmp(t, "m0") || !strcmp(t, "ma") || !strcmp(t, "mas") || !strcmp(t, "mg");
		if (!ok) {
			fprintf(stderr, "unknown token %s\n", t);
			return 2;
		}
	}

	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		fprintf(stderr, "cannot connect to the Wayland display\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager || !seat) {
		fprintf(stderr, "no virtual keyboard manager or seat on this socket\n");
		return 1;
	}

	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = context ? xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	if (!keymap) {
		fprintf(stderr, "cannot compile the default xkb keymap\n");
		return 1;
	}
	char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	size_t size = strlen(text) + 1;
	int fd = memfd_create("vkey-keymap", 0);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		fprintf(stderr, "cannot make the keymap file\n");
		return 1;
	}
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	memcpy(map, text, size);
	munmap(map, size);

	struct zwp_virtual_keyboard_v1 *keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(manager, seat);
	zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
	wl_display_roundtrip(display);

	uint32_t alt = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_ALT);
	uint32_t shift = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_SHIFT);
	uint32_t altgr = 1u << xkb_keymap_mod_get_index(keymap, "Mod5");

	bool down[256] = { false };
	struct sigaction sa = { .sa_handler = on_signal };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	for (int i = 1; i < argc && !stop; i++) {
		const char *t = argv[i];
		switch (t[0]) {
		case 'd':
			down[atoi(t + 1)] = true;
			zwp_virtual_keyboard_v1_key(keyboard, now_ms(), atoi(t + 1), WL_KEYBOARD_KEY_STATE_PRESSED);
			break;
		case 'u':
			down[atoi(t + 1)] = false;
			zwp_virtual_keyboard_v1_key(keyboard, now_ms(), atoi(t + 1), WL_KEYBOARD_KEY_STATE_RELEASED);
			break;
		case 'g':
			zwp_virtual_keyboard_v1_modifiers(keyboard, 0, 0, 0, atoi(t + 1));
			break;
		case 'm':
			zwp_virtual_keyboard_v1_modifiers(keyboard, !strcmp(t, "ma") ? alt : !strcmp(t, "mas") ? alt | shift : !strcmp(t, "mg") ? altgr : 0, 0, 0, 0);
			break;
		case 's':
			wl_display_roundtrip(display);
			sleep_ms(atoi(t + 1));
			continue;
		}
		wl_display_flush(display);
	}
	/* the cleanup, on every way out: keys still down are released, then no modifier, then a roundtrip */
	for (int k = 1; k < 256; k++) {
		if (down[k]) {
			zwp_virtual_keyboard_v1_key(keyboard, now_ms(), k, WL_KEYBOARD_KEY_STATE_RELEASED);
		}
	}
	zwp_virtual_keyboard_v1_modifiers(keyboard, 0, 0, 0, 0);
	wl_display_roundtrip(display);
	zwp_virtual_keyboard_v1_destroy(keyboard);
	wl_display_roundtrip(display);
	return 0;
}
