#!/bin/bash
# make-fixtures.sh KEYDIR: the programs of tests/signing, which section c5_signed of scripts/test_sysrun_server.sh shows to the
# administrator's prompt. KEYDIR has the project's keys (docs/PROGRAM_SIGNING.md); needed again only when the root changes.
#   own.exe      signed with the project's key
#   forged.exe   signed with a key under another root, which has the same names
#   expired.exe  signed under the project's root with a certificate that has expired
#   usage.exe    the same with a certificate for web servers
# The program does nothing. The keys of the last three are thrown away.
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer Desktop Environment Project
set -euo pipefail
KEYS="$(cd "${1:?usage: make-fixtures.sh KEYDIR}" && pwd)" HERE="$(cd "$(dirname "$0")" && pwd)"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cd "$T"
printf 'void mainCRTStartup(void) { }\n' >tiny.c
x86_64-w64-mingw32-gcc -Os -s -nostdlib -mwindows -o tiny.exe tiny.c
bash "$HERE/../../installer/signing/make-signing-key.sh" "$T/forged" >/dev/null
for k in expired usage; do
    mkdir $k; cp "$KEYS/root.crt" $k/
    openssl req -newkey rsa:3072 -nodes -sha256 -keyout $k/sign.key -out $k.csr -subj '/O=WineExplorer/CN=WineExplorer (test)' 2>/dev/null
done
leaf() { openssl x509 -req -in "$1.csr" -CA "$KEYS/root.crt" -CAkey "$KEYS/root.key" -set_serial "$2" -sha256 "${@:4}" -out "$1/sign.crt" 2>/dev/null \
    -extfile <(printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=%s\n' "$3"); }
leaf expired 2 codeSigning -not_before 20200101000000Z -not_after 20210101000000Z
leaf usage 3 serverAuth -days 5475
for k in own forged expired usage; do
    dir="$T/$k"; [ $k != own ] || dir="$KEYS"
    osslsigncode sign -certs "$dir/sign.crt" -key "$dir/sign.key" -ac "$dir/root.crt" -h sha256 -n WineExplorer -time 1798633573 -in tiny.exe -out "$k.exe" >/dev/null
    install -m 0644 "$k.exe" "$HERE/$k.exe"
done
ls -l "$HERE"/*.exe
