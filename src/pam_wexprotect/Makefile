# SPDX-License-Identifier: GPL-2.0-or-later
# pam_wexprotect: an account's CryptProtectData secret bound to its logon password (docs/DPAPI_SECRETS.md 4.8, 4.10)
# Needs libpam0g-dev and libsodium-dev. A native module of this machine's own architecture: no Windows program loads it.

CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
# the readers of the accounts map and of the protector file are the server's
WINE_INCLUDE ?= ../../wine/include
CFLAGS += -D_GNU_SOURCE -idirafter $(WINE_INCLUDE)
MAP_READER = $(WINE_INCLUDE)/wine/wex_accounts_map.h $(WINE_INCLUDE)/wine/wex_accounts_status.h

TESTS = test-wexprot test-protect test-lightdm test-account
CORE = protect.c wexprot.c
HEADERS = account.h bkrp.h flag.h keyring.h lightdm.h protect.h recovery.h wexprot.h $(WINE_INCLUDE)/wine/wex_protect_file.h
DOMAIN = bkrp.c flag.c recovery.c

all: pam_wexprotect.so wex-protect-revoke wex-protect-recover wex-protect-blank

pam_wexprotect.so: pam_wexprotect.c account.c keyring.c lightdm.c $(DOMAIN) $(CORE) $(HEADERS) $(MAP_READER)
	$(CC) $(CFLAGS) $(LAB) -fPIC -shared -fvisibility=hidden -Wl,-z,relro,-z,now,-z,defs pam_wexprotect.c account.c keyring.c lightdm.c $(DOMAIN) $(CORE) \
	    -lpam -lsodium -o $@

wex-protect-revoke: wex-protect-revoke.c keyring.c keyring.h
	$(CC) $(CFLAGS) wex-protect-revoke.c keyring.c -o $@

# as the user, from a unit of the user manager
wex-protect-recover: wex-protect-recover.c keyring.c $(DOMAIN) $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) $(LAB) -Wl,-z,relro,-z,now wex-protect-recover.c keyring.c $(DOMAIN) $(CORE) -lsodium -o $@

# as the user, for User Accounts
wex-protect-blank: wex-protect-blank.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) $(LAB) -Wl,-z,relro,-z,now wex-protect-blank.c $(CORE) -lsodium -o $@

test-wexprot: test-wexprot.c wexprot.c $(HEADERS)
	$(CC) $(CFLAGS) test-wexprot.c wexprot.c -o $@

# PROTECT_TEST_HOOKS: a place to end the process in the middle of a write; never in the module
test-protect: test-protect.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) -DPROTECT_TEST_HOOKS test-protect.c $(CORE) -lsodium -o $@

test-lightdm: test-lightdm.c lightdm.c lightdm.h protect.h
	$(CC) $(CFLAGS) test-lightdm.c lightdm.c -o $@

# as root: the map must be root's own file
test-account: test-account.c account.c account.h $(MAP_READER)
	$(CC) $(CFLAGS) -DACCOUNTS_MAP='"$(CURDIR)/test-account.map"' test-account.c account.c -o $@

test-keyring: test-keyring.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) test-keyring.c $(CORE) -lsodium -o $@

test-domain: test-domain.c keyring.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) test-domain.c keyring.c $(CORE) -lsodium -o $@

check: $(TESTS)
	./test-wexprot
	./test-protect
	./test-lightdm
	./test-account

clean:
	rm -f $(TESTS) test-keyring test-domain pam_wexprotect.so wex-protect-revoke wex-protect-recover wex-protect-blank

# through PAM, as root on a lab machine only (pamtester; throwaway accounts, a private /etc/pam.d)
check-pam:
	bash ./test-pam.sh

.PHONY: all check check-pam clean
