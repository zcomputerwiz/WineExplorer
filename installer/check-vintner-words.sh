#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# check-vintner-words.sh VINTNER_CORE_DEB: does the vintner program still have the words that Setup looks for in its log?
# They are the WEX_VINTNER_* texts of textsetup/secureboot.h. Without them Setup would silently stop telling the user that
# the computer does not start the installed system in UEFI mode. build-iso.sh stops when this fails.
set -eu
HEADER=$(cd "$(dirname "$0")" && pwd)/textsetup/secureboot.h
DIR=$(mktemp -d)
trap 'rm -rf "${DIR:?}"' EXIT
dpkg-deb -x "$1" "$DIR"
PROGRAM=$(find "$DIR" -type f -name vintner -path '*bin/*' | head -n 1)
[ -n "$PROGRAM" ] || { echo "FAIL $(basename "$1") has no vintner program"; exit 1; }
sed -n 's/^#define WEX_VINTNER_[A-Z_]* *"\(.*\)"$/\1/p' "$HEADER" > "$DIR/words"
[ "$(wc -l < "$DIR/words")" -ge 2 ] || { echo "FAIL no WEX_VINTNER_ texts found in $HEADER"; exit 1; }
rc=0
while IFS= read -r words; do
    grep -aqF -- "$words" "$PROGRAM" ||
        { echo "FAIL $(basename "$1"): vintner no longer says \"$words\"; put its new words into installer/textsetup/secureboot.h"; rc=1; }
done < "$DIR/words"
[ $rc = 0 ] && echo "PASS vintner has the words Setup looks for"
exit $rc
