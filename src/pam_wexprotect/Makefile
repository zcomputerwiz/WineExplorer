# SPDX-License-Identifier: GPL-2.0-or-later
# pam_wexprotect: an account's CryptProtectData secret bound to its logon password (docs/DPAPI_SECRETS.md 4.8, 4.10)
# Needs libsodium-dev.

CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
CFLAGS += -D_GNU_SOURCE

TESTS = test-wexprot test-protect

all: $(TESTS)

test-wexprot: test-wexprot.c wexprot.c wexprot.h
	$(CC) $(CFLAGS) test-wexprot.c wexprot.c -o $@

# PROTECT_TEST_HOOKS: a place to end the process in the middle of a write; never in the module
test-protect: test-protect.c protect.c protect.h wexprot.c wexprot.h
	$(CC) $(CFLAGS) -DPROTECT_TEST_HOOKS test-protect.c protect.c wexprot.c -lsodium -o $@

check: $(TESTS)
	./test-wexprot
	./test-protect

clean:
	rm -f $(TESTS)

.PHONY: all check clean
