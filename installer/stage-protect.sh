#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# stage-protect.sh STAGE: builds what binds an account's protected data to its password (docs/DPAPI_SECRETS.md 4.9.11) and puts it into a package's tree.
# package-wine.sh calls it, and scripts/test_protect_package.sh, so that the test sees what the package gets. Needs libpam0g-dev and libsodium-dev
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"; SRC="$HERE/../src"; STAGE=${1:?a folder}
LIBEXEC="$STAGE/usr/local/libexec/wineexplorer"
# from scratch, in a folder of its own: a module left over from a test build looks for its files elsewhere
W=$(mktemp -d "${TMPDIR:-/tmp}/wexprotect.XXXXXXXX"); trap 'rm -rf -- "$W"' EXIT
cp "$SRC"/pam_wexprotect/*.c "$SRC"/pam_wexprotect/*.h "$SRC"/pam_wexprotect/Makefile "$W/"
env -u LAB CFLAGS='-std=gnu11 -Wall -Wextra -O2 -D_FORTIFY_SOURCE=2 -fstack-protector-strong' make -C "$W" WINE_INCLUDE="$SRC/../wine/include" all >/dev/null
install -D -m644 "$W/pam_wexprotect.so" "$STAGE/usr/lib/$(${CC:-gcc} -print-multiarch)/security/pam_wexprotect.so"
install -D -m644 "$HERE/pam/wexprotect" "$STAGE/usr/share/pam-configs/wexprotect"
install -D -m755 "$W/wex-protect-revoke" "$LIBEXEC/wex-protect-revoke"
install -m755 "$W/wex-protect-blank" "$LIBEXEC/wex-protect-blank"
install -D -m644 "$HERE/systemd/dropins/user-wexprotect.conf" "$STAGE/usr/lib/systemd/system/user@.service.d/50-wexprotect.conf"
# only for computers in a domain: the join turns these on
install -m755 "$W/wex-protect-recover" "$LIBEXEC/wex-protect-recover"
for u in service path timer; do install -D -m644 "$HERE/systemd/wex-protect-recover.$u" "$STAGE/usr/lib/systemd/user/wex-protect-recover.$u"; done
install -m755 "$SRC/wex-bkrp/wex-bkrp.py" "$LIBEXEC/wex-bkrp"
install -m755 "$SRC/wex-bkrp/wex-bkrp-key.py" "$LIBEXEC/wex-bkrp-key"
install -D -m644 "$SRC/wex-bkrp/LICENSE" "$STAGE/usr/share/doc/wineexplorer-session/wex-bkrp-LICENSE"
for u in service timer; do install -D -m644 "$HERE/systemd/wex-bkrp-key.$u" "$STAGE/lib/systemd/system/wex-bkrp-key.$u"; done
