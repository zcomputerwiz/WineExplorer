#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# test_bootmode_file.sh [WINE_BUILD_DIR]: which files count as the record of a Safe Mode start (docs/SHARED_CHECKS.md, W9). The file decides
# whether an administrator's programs are approved without a prompt, so it has to be root's own. Two parts:
#   1. wex_boot_mode_read() of wine/wex_bootmode.h, the one reader, on files in a folder of the test's own;
#   2. with WINE_BUILD_DIR: what a Windows program is told (wineboot publishes SafeBoot\Option), in a mount namespace with a
#      /run/wineexplorer and an /etc of its own and a plain prefix.
# Run as root. One line per check, then "bootmode_file=PASS" or "=FAIL".
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"; ROOT="$(dirname -- "$HERE")"; B=${1:-}
W=$(mktemp -d /run/wex-bootmode-test.XXXXXX); trap 'rm -rf -- "$W"' EXIT; F=0
check() { if [ "$2" = "$3" ]; then echo "ok $1"; else echo "FAIL $1: got $2, want $3"; F=1; fi; }

cat > "$W/t.c" <<E
#include <stdio.h>
#include "$ROOT/wine/include/wine/wex_bootmode.h"
int main(void) { printf( "%d\n", wex_boot_mode_read() ); return 0; }
E
cc -O2 -Wall -Wextra -Werror -DWEX_BOOTMODE_FOLDER="\"$W/run\"" -o "$W/t" "$W/t.c" || { echo "bootmode_file=FAIL"; exit 1; }

# the cases, for both parts: NAME FOLDER-COMMANDS (run in the folder, which is root's and empty) and the mode that counts
cases=(
    "no file|true|-1"
    "normal|echo normal > bootmode|0"
    "Safe Mode|echo safe > bootmode|1"
    "with networking|echo safenet > bootmode|2"
    "with Command Prompt|echo safecmd > bootmode|3"
    "the boot menu has not chosen yet|echo menu > bootmode|-1"
    "an unknown word|echo safest > bootmode|-1"
    "an empty file|: > bootmode|-1"
    "a user's file|echo safe > bootmode; chown nobody bootmode|-1"
    "a file that its group may write|echo safe > bootmode; chmod 664 bootmode|-1"
    "a link to a good file|echo safe > other; ln -s other bootmode|-1"
    "a user's folder|echo safe > bootmode; chown nobody .|-1"
    "a folder that everybody may write|echo safe > bootmode; chmod 1777 .|-1"
    "a pipe|mkfifo bootmode|-1"
)
fresh() { rm -rf -- "$1"/bootmode "$1"/other; mkdir -p "$1"; chown root:root "$1"; chmod 755 "$1"; }
for c in "${cases[@]}"; do
    IFS='|' read -r name cmd want <<<"$c"
    fresh "$W/run"; ( umask 022; cd "$W/run" && eval "$cmd" )
    check "the reader: $name" "$(timeout 10 "$W/t")" "$want"
done

if [ -n "$B" ]; then
    MADE=; [ -d /run/wineexplorer ] || { mkdir /run/wineexplorer && MADE=1; }   # (only the place to mount on)
    # shellcheck disable=SC2016
    unshare --mount --propagation private bash -c '
        B=$1; W=$2; shift 2
        mkdir -p "$W/etc" && mount -t tmpfs -o mode=755 tmpfs /run/wineexplorer && cp -a /etc/. "$W/etc" && rm -rf "$W/etc/wineexplorer" &&
            mount --bind "$W/etc" /etc || exit 1
        export WINEPREFIX=$W/pfx WINEDEBUG=-all; unset DISPLAY WAYLAND_DISPLAY
        for c in "$@"; do
            IFS="|" read -r name cmd want <<<"$c"
            rm -rf /run/wineexplorer/*; chown root:root /run/wineexplorer; chmod 755 /run/wineexplorer; ( umask 022; cd /run/wineexplorer && eval "$cmd" )
            timeout 600 "$B/wine" wineboot --init >/dev/null 2>&1
            got=$(timeout 60 "$B/wine" reg query "HKLM\\System\\CurrentControlSet\\Control\\SafeBoot\\Option" 2>/dev/null | tr -d "\r" |
                awk "\$1 == \"OptionValue\" { o = \$3 } \$1 == \"UseAlternateShell\" { a = \$3 } END { print (o == \"\" ? \"none\" : o) (a == \"0x1\" ? \" cmd\" : \"\") }")
            timeout 60 "$B/server/wineserver" -k; timeout 60 "$B/server/wineserver" -w
            echo "$name|$want|$got"
        done' x "$B" "$W" "${cases[@]}" > "$W/out" || { echo "FAIL the namespace"; F=1; }
    [ -z "$MADE" ] || rmdir /run/wineexplorer
    while IFS='|' read -r name want got; do
        case $want in 1) w=0x1 ;; 2) w=0x2 ;; 3) w='0x1 cmd' ;; *) w=none ;; esac
        check "SafeBoot\\Option: $name" "$got" "$w"
    done < "$W/out"
    check "all cases ran" "$(wc -l < "$W/out")" "${#cases[@]}"
fi
[ $F = 0 ] && echo "bootmode_file=PASS" || { echo "bootmode_file=FAIL"; exit 1; }
