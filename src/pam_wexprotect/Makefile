# SPDX-License-Identifier: GPL-2.0-or-later
# pam_wexprotect: an account's CryptProtectData secret bound to its logon password (docs/DPAPI_SECRETS.md 4.8, 4.10)

CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
CFLAGS += -D_GNU_SOURCE

all: test-wexprot

test-wexprot: test-wexprot.c wexprot.c wexprot.h
	$(CC) $(CFLAGS) test-wexprot.c wexprot.c -o $@

check: test-wexprot
	./test-wexprot

clean:
	rm -f test-wexprot

.PHONY: all check clean
