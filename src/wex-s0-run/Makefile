# SPDX-License-Identifier: GPL-2.0-or-later
# wex-s0-run: root starts a program of session 0 (docs/SESSION0_LAUNCH_CAPABILITY.md, B241)

CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
CFLAGS += -D_GNU_SOURCE -I../../wine/include/wine

PREFIX ?= /usr/local
DESTDIR ?=

all: wex-s0-run

wex-s0-run: wex-s0-run.c ../../wine/include/wine/wex_session0.h
	$(CC) $(CFLAGS) wex-s0-run.c -o $@

install: all
	install -d $(DESTDIR)$(PREFIX)/sbin
	install -m 0700 -o root -g root wex-s0-run $(DESTDIR)$(PREFIX)/sbin/wex-s0-run

clean:
	rm -f wex-s0-run

.PHONY: all install clean
