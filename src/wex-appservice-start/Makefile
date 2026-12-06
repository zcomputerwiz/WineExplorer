# SPDX-License-Identifier: GPL-2.0-or-later
# wex-appservice-start: the app-service broker's session starter (docs/uwp/APP_SERVICES.md)

CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
DBUS_CFLAGS = $(shell pkg-config --cflags dbus-1)
LIBS = $(shell pkg-config --libs dbus-1)
# a test build names its Wine: make WINE_LOADER=/path/to/build/wine
WINE_LOADER ?= /usr/local/bin/wine

PREFIX ?= /usr/local
DESTDIR ?=

all: wex-appservice-start

wex-appservice-start: wex-appservice-start.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(DBUS_CFLAGS) -DWEX_WINE_LOADER='"$(WINE_LOADER)"' wex-appservice-start.c -o $@ $(LIBS)

install: all
	install -d $(DESTDIR)$(PREFIX)/libexec/wineexplorer
	install -m 0755 wex-appservice-start $(DESTDIR)$(PREFIX)/libexec/wineexplorer/wex-appservice-start

clean:
	rm -f wex-appservice-start

.PHONY: all install clean
