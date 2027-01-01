#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2027 WineExplorer contributors
#
# timestamps.sh WINE-BUILD [OUT]: what WinVerifyTrust says about programs whose certificate has ended, with RFC 3161 time stamps.
# Signing certificates of the Microsoft Store are valid for three days, others for a year: only the time stamp says that the
# signature was made while the certificate was good. Makes its own authorities (openssl) and stamps (osslsigncode), in a new
# prefix that trusts them (none of them makes a stamp with a certificate that is not for stamps, so that case is missing). Needs openssl, osslsigncode 2.6 or later, and both MinGW compilers. Exit code: failed cases.
set -u
W=${1:?usage: timestamps.sh WINE-BUILD [OUT]}; O=${2:-$(mktemp -d)}; H=$(cd "$(dirname "$0")" && pwd); mkdir -p "$O"; cd "$O" || exit 99
for t in openssl osslsigncode x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc; do command -v $t >/dev/null || { echo "no $t"; exit 77; }; done
cert() { # NAME ISSUER FROM TO EXTENSIONS
    openssl req -newkey rsa:2048 -nodes -keyout $1.key -out $1.csr -subj "/C=US/O=WineExplorer Test/CN=$1" 2>/dev/null
    printf '%b' "$5" >$1.ext; local by="-CA $2.pem -CAkey $2.key"; [ $1 = $2 ] && by="-key $1.key"
    openssl x509 -req -in $1.csr $by -not_before $3 -not_after $4 -set_serial $((RANDOM + 1)) -sha256 -extfile $1.ext -out $1.pem 2>/dev/null || { echo "no certificate $1"; exit 99; }
}
CA='basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n'
cert root root 20200101000000Z 20400101000000Z "$CA"
cert other other 20200101000000Z 20400101000000Z "$CA"
cert signer root 20240101000000Z 20240104000000Z 'extendedKeyUsage=codeSigning\n'
cert stamper root 20230101000000Z 20400101000000Z 'extendedKeyUsage=critical,timeStamping\nkeyUsage=critical,digitalSignature\n'
cert stranger other 20230101000000Z 20400101000000Z 'extendedKeyUsage=critical,timeStamping\nkeyUsage=critical,digitalSignature\n'
cert oldstamper root 20230101000000Z 20240201000000Z 'extendedKeyUsage=critical,timeStamping\nkeyUsage=critical,digitalSignature\n'
x86_64-w64-mingw32-gcc -nostdlib -e mainCRTStartup -o tiny.exe "$H/tiny.c" || exit 99
D="-municode -DARRAY_SIZE=ARRAYSIZE"; x86_64-w64-mingw32-gcc $D -o sigtest64.exe "$H/sigtest.c" -lwintrust -lcrypt32 && i686-w64-mingw32-gcc $D -o sigtest32.exe "$H/sigtest.c" -lwintrust -lcrypt32 &&
    x86_64-w64-mingw32-gcc $D -o trustcert.exe "$H/trustcert.c" -lcrypt32 || exit 99
openssl x509 -in root.pem -outform DER -out root.cer
GOOD=$(date -u -d '2024-01-02' +%s) LATE=$(date -u -d '2024-06-01' +%s)
sign() { # NAME [STAMPER TIME]
    local ts=; [ $# -gt 1 ] && ts="-TSA-certs $2.pem -TSA-key $2.key -TSA-time $3"
    rm -f $1.exe; osslsigncode sign -certs signer.pem -key signer.key -h sha256 -time $GOOD $ts -in tiny.exe -out $1.exe >$1.log 2>&1 || { echo "not signed: $1"; tail -n 3 $1.log; exit 99; }
}
sign unstamped; sign stamped stamper $GOOD; sign late stamper $LATE; sign unknown stranger $GOOD; sign oldstamp oldstamper $GOOD
# the time of a stamp is changed afterwards: from after the end of the certificate to before it
python3 - <<'E' || exit 99
s = open('late.exe', 'rb').read(); assert s.count(b'20240601000000Z') == 1
open('altered.exe', 'wb').write(s.replace(b'20240601000000Z', b'20240102000000Z'))
E
export WINEPREFIX=$O/pfx WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'; unset DISPLAY WAYLAND_DISPLAY
"$W/wine" wineboot -i >/dev/null 2>&1; "$W/wine" trustcert.exe root.cer | tr -d '\r'
bad=0; expect() { # FILE STATUS WHAT
    for b in 64 32; do r=$("$W/wine" sigtest$b.exe $1.exe 2>/dev/null | tr -d '\r' | sed -n "s/^$1.exe: \([0-9a-f]*\).*/\1/p")
        [ "$r" = "$2" ] && echo "ok   $b $1: $r ($3)" || { echo "FAIL $b $1: '$r', expected $2 ($3)"; bad=$((bad + 1)); }; done
}
expect unstamped 800b0101 'the certificate has ended'
expect stamped 00000000 'stamped while it was good'
expect oldstamp 00000000 'the certificate of the stamp has ended since, too'
expect late 800b0101 'stamped after its end'
expect altered 800b0101 'the time of the stamp was changed'
expect unknown 800b0101 'nobody trusts the one who stamped'
"$W/server/wineserver" -k; echo "$bad failed"; [ -n "${2:-}" ] || rm -rf "$O"; exit $bad
