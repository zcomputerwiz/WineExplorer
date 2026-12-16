#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Prefix helper for the template profile (wexsetup) that setup's own prefix names. Two modes:
#   personalize-prefix.sh PREFIX USER [TEMPLATE_USER]
#       Replace the template profile name in the registry hives that the prefix owns. For a prefix that was copied from
#       an older template; shared by the session first-logon code (wine-explorer-session-common.sh), the installer
#       acceptance test and the lab scripts.
#   personalize-prefix.sh --strip PREFIX [--temp PATH] [NAME...]     (NAME defaults to wexsetup)
#       --temp PATH sets TEMP and TMP to that literal Windows path instead of the expand string: the machine root's
#       user.reg is session 0's own HKCU, not a template, and its processes need a directory that exists (C:\windows\temp).
#       Make a template prefix or the machine root name no profile at all (B221): HKCU\Environment TEMP and TMP become
#       the expand strings %USERPROFILE%\AppData\Local\Temp, and the derived values that Wine writes from the profile
#       path (the Shell Folders and User Shell Folders keys, HKLM Common Favorites) and the ProfileList entry of the
#       setup runner are removed. Wine builds them again for each user (shell32 and wineboot's update_user_profile).
# The registry text has two backslashes per separator (users\\wexsetup\\), so the grep pattern below has four
# backslashes after shell quoting and the sed patterns two; do not "simplify" the escapes.
set -Eeuo pipefail

usage() { echo "usage: $0 PREFIX USER [TEMPLATE_USER] | $0 --strip PREFIX [NAME...]" >&2; exit 2; }

valid_name() { [[ $1 =~ ^[A-Za-z_][A-Za-z0-9_.-]*$ ]]; }

strip_profile_names() {
    local prefix=$1 name hive path tmp names=
    shift
    (( $# )) || set -- wexsetup
    for name in "$@"; do
        valid_name "$name" || { echo "invalid name: $name" >&2; exit 1; }
        names=$names${names:+ }$name
    done
    for hive in user.reg userdef.reg system.reg; do
        path=$prefix/$hive
        [[ -f $path && ! -L $path ]] || continue
        tmp=$path.strip.$$
        # the value goes through the environment (awk -v would take its backslashes as escapes), doubled as the hive has them
        temp_reg=${temp_value-}
        temp_reg=${temp_reg//\\/\\\\}
        WEX_STRIP_TEMP=$temp_reg awk -v names="$names" '
            BEGIN { n = split(names, nm, " "); tempval = ENVIRON["WEX_STRIP_TEMP"] }
            function names_profile(s,    i) {
                for (i = 1; i <= n; i++)
                    if (index(s, "users\\\\" nm[i] "\\\\") || index(s, "users\\\\" nm[i] "\"")) return 1
                return 0
            }
            function flush(    i, out, line, key) {
                if (nbuf == 0) return
                if (index(hdr, "\\\\ProfileList\\\\S-") && names_profile(body)) { nbuf = 0; body = ""; return }
                for (i = 1; i <= nbuf; i++) {
                    line = buf[i]
                    if (i > 1 && names_profile(line)) {
                        if (index(hdr, "Explorer\\\\Shell Folders]") || index(hdr, "Explorer\\\\User Shell Folders]")) continue
                        if (index(hdr, "[Environment]") == 1) {
                            key = line; sub(/=.*/, "", key)
                            if (key == "\"TEMP\"" || key == "\"TMP\"") {
                                if (tempval != "") print key "=str(2):\"" tempval "\""
                                else print key "=str(2):\"%USERPROFILE%\\\\AppData\\\\Local\\\\Temp\""
                                continue
                            }
                        }
                    }
                    print line
                }
                nbuf = 0; body = ""
            }
            /^\[/ { flush(); hdr = $0 }
            /^$/ { flush(); print; next }
            { buf[++nbuf] = $0; body = body "\n" $0 }
            END { flush() }
        ' "$path" > "$tmp"
        cat "$tmp" > "$path"
        rm -f "$tmp"
    done
}

if [[ ${1-} == --strip ]]; then
    (( $# >= 2 )) || usage
    shift
    prefix=$1
    shift
    if [[ ${1-} == --temp ]]; then
        (( $# >= 2 )) || usage
        temp_value=$2
        shift 2
    fi
    strip_profile_names "$prefix" "$@"
    exit 0
fi

(( $# == 2 || $# == 3 )) || usage
prefix=$1
user=$2
template=${3:-wexsetup}
valid_name "$user" || { echo "invalid user: $user" >&2; exit 1; }
valid_name "$template" || { echo "invalid template user: $template" >&2; exit 1; }
reg=$prefix/user.reg
[[ -f $reg && ! -L $reg ]] || exit 0

if grep -qs "users\\\\\\\\$template\\\\\\\\" "$reg"; then
    for hive in user.reg userdef.reg system.reg; do
        path=$prefix/$hive
        [[ -f $path && ! -L $path ]] || continue
        sed -i -e 's/\\\\users\\\\'"$template"'\\\\/\\\\users\\\\'"$user"'\\\\/g' \
               -e 's/\\\\users\\\\'"$template"'"/\\\\users\\\\'"$user"'"/g' \
            "$path"
    done
fi
