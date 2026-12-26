#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-locale-gen [LOCALE]: makes sure glibc has the system locale, as root.
#
# Setup writes /etc/default/locale through wex-apply-regional (keeping LANG and LC_MESSAGES in en_US.UTF-8 and
# placing non-English format locales in LC_*). This helper ensures glibc has generated every locale named there.
# A locale that was never generated leaves programs in the C locale ("cannot change locale (en_US.UTF-8)").
# With no argument it reads LANG and LC_* from /etc/default/locale, or else /etc/locale.conf.
#   - The package's postinst runs it for en_US.UTF-8, Setup's default, so the image is built with it.
#   - wex-locale-gen.service runs it at each start before the logon screen and OOBE, for a locale typed in Setup.
# A locale that is already there costs one `locale -a`. One that glibc does not list in SUPPORTED is reported and
# left alone. The paths can be moved for the tests (scripts/test_safemode.py).
set -u
# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib"
default_file=${WEX_LOCALE_DEFAULT:-/etc/default/locale}
conf_file=${WEX_LOCALE_CONF:-/etc/locale.conf}
gen_file=${WEX_LOCALE_GEN:-/etc/locale.gen}
supported=${WEX_LOCALE_SUPPORTED:-/usr/share/i18n/SUPPORTED}

want=${1:-}
if [ -z "$want" ]; then
    wants=
    for f in "$default_file" "$conf_file"; do
        [ -r "$f" ] || continue
        wants=$(sed -n 's/^[[:space:]]*LANG=//p; s/^[[:space:]]*LC_[A-Z_]*=//p' "$f" | tr -d "\"'" | awk '!seen[$0]++')
        [ -z "$wants" ] || break
    done
else
    wants=$want
fi
[ -n "$wants" ] || exit 0

need_gen=0
for want in $wants; do
    case "$want" in
        ''|C|POSIX|C.*) continue ;;   # built into glibc
    esac

    # The name `locale -a` prints: the codeset in lower case without punctuation (en_US.UTF-8 is en_US.utf8)
    name=${want%%[.@]*}
    rest=${want#"$name"}
    codeset=
    modifier=
    case "$rest" in
        .*) codeset=${rest#.}; codeset=${codeset%%@*} ;;
    esac
    case "$rest" in
        *@*) modifier=@${rest#*@} ;;
    esac
    normal=$name
    if [ -n "$codeset" ]; then
        normal=$normal.$(printf '%s' "$codeset" | tr -cd '[:alnum:]' | tr '[:upper:]' '[:lower:]')
    fi
    normal=$normal$modifier
    # glibc SUPPORTED entries without ".UTF-8" (e.g. sr_RS, sr_RS@latin, fa_IR, hi_IN) appear in `locale -a`
    # either as "<name>" or as "<base>.utf8<modifier>".
    normal_utf8=$name.utf8$modifier
    if locale -a 2>/dev/null | grep -qxF -e "$want" -e "$normal" -e "$normal_utf8"; then
        continue
    fi

    line=$(awk -v w="$want" '$1 == w { print; exit }' "$supported" 2>/dev/null)
    if [ -z "$line" ]; then
        echo "wex-locale-gen: glibc cannot generate $want (not in $supported)" >&2
        continue
    fi
    # Turn it on in locale.gen: uncomment its line, or add the line from SUPPORTED
    if [ -f "$gen_file" ] && awk -v w="$want" '
            { s = $0; sub(/^#[[:space:]]*/, "", s); split(s, f, /[[:space:]]+/) }
            f[1] == w { found = 1 }
            END { exit !found }' "$gen_file"; then
        wex_put_output "$gen_file" 0644 awk -v w="$want" '
            { s = $0; sub(/^#[[:space:]]*/, "", s); split(s, f, /[[:space:]]+/)
              if (f[1] == w) print s; else print }' "$gen_file"
    else
        printf '%s\n' "$line" >> "$gen_file"
    fi
    echo "wex-locale-gen: generating $want"
    need_gen=1
done
[ "$need_gen" = 1 ] || exit 0
locale-gen
