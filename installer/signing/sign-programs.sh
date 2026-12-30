#!/bin/bash
# sign-programs.sh KEYDIR FOLDER...: sign the .exe files in each FOLDER (not below it) as WineExplorer's own (docs/PROGRAM_SIGNING.md)
#
# KEYDIR is what make-signing-key.sh made (sign.key, sign.crt, root.crt). The same program and key give the same bytes, whenever and
# wherever it is done: the time in the signature is the certificate's first day. A file keeps its own time. Any failure ends it.
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer Desktop Environment Project
set -euo pipefail
KEYS="${1:?usage: sign-programs.sh KEYDIR FOLDER...}"; shift
command -v osslsigncode >/dev/null || { echo "sign-programs.sh: osslsigncode is missing (package osslsigncode)" >&2; exit 1; }
for f in sign.key sign.crt root.crt; do [ -r "$KEYS/$f" ] || { echo "sign-programs.sh: no $KEYS/$f" >&2; exit 1; }; done
TIME=$(date -u -d "$(openssl x509 -in "$KEYS/sign.crt" -noout -startdate | cut -d= -f2)" +%s)
export KEYS TIME

sign_one()
{
    local new="$1.signing"
    osslsigncode sign -certs "$KEYS/sign.crt" -key "$KEYS/sign.key" -ac "$KEYS/root.crt" -h sha256 -n WineExplorer -time "$TIME" \
        -in "$1" -out "$new" >"$new.log" 2>&1 || { cat "$new.log" >&2; echo "sign-programs.sh: $1 was not signed" >&2; rm -f "$new" "$new.log"; return 1; }
    rm -f "$new.log"
    chmod --reference="$1" "$new" && touch -r "$1" "$new" && mv -f "$new" "$1"
}
export -f sign_one

count=0
for dir; do
    [ -d "$dir" ] || { echo "sign-programs.sh: no folder $dir" >&2; exit 1; }
    find "$dir" -maxdepth 1 -type f -name '*.exe' -print0 | xargs -0 -r -n1 -P"$(nproc)" bash -c 'sign_one "$1"' _
    count=$((count + $(find "$dir" -maxdepth 1 -type f -name '*.exe' | wc -l)))
done
[ "$count" -gt 0 ] || { echo "sign-programs.sh: no program found" >&2; exit 1; }
echo "Signed $count programs as $(openssl x509 -in "$KEYS/sign.crt" -noout -subject -nameopt multiline | sed -n 's/^ *commonName *= //p')"
