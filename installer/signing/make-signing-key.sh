#!/bin/bash
# make-signing-key.sh DIR [NAME]: a root and, under it, the key that signs WineExplorer's own programs (docs/PROGRAM_SIGNING.md)
#
# DIR gets root.key, root.crt, sign.key and sign.crt, readable by its owner alone. NAME is what the administrator's prompt shows as the
# publisher. The keys never enter the repository; what does is the SHA-256 of the root, printed at the end for src/include/wexsign.h.
# After that root.key is needed only for the next signing key and is better kept away from the build machine.
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer Desktop Environment Project
set -euo pipefail
DIR="${1:?usage: make-signing-key.sh DIR [NAME]}" NAME="${2:-WineExplorer (test)}"
umask 077
mkdir -p "$DIR"; chmod 0700 "$DIR"
[ -z "$(ls -A "$DIR")" ] || { echo "$DIR is not empty: a key is never replaced here" >&2; exit 1; }
cd "$DIR"
openssl req -x509 -newkey rsa:3072 -nodes -sha256 -days 7300 -keyout root.key -out root.crt -subj "/O=WineExplorer/CN=$NAME root" \
    -addext 'basicConstraints=critical,CA:TRUE,pathlen:0' -addext 'keyUsage=critical,keyCertSign,cRLSign' \
    -addext 'extendedKeyUsage=codeSigning' 2>/dev/null
openssl req -newkey rsa:3072 -nodes -sha256 -keyout sign.key -out sign.csr -subj "/O=WineExplorer/CN=$NAME" 2>/dev/null
openssl x509 -req -in sign.csr -CA root.crt -CAkey root.key -CAcreateserial -sha256 -days 5475 -out sign.crt 2>/dev/null \
    -extfile <(printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=codeSigning\n')
rm -f sign.csr root.srl
openssl verify -CAfile root.crt sign.crt >/dev/null
echo "$NAME: the keys are in $PWD. For src/include/wexsign.h:"
openssl x509 -in root.crt -outform DER | sha256sum | cut -c1-64 | sed 's/../0x&, /g; s/, $//' | fold -s -w 96 | sed 's/^/     /; s/ *$//'
