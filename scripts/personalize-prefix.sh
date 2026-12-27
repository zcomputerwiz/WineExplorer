#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Prefix helper for the template profile (wexsetup) that setup's own prefix names. Two modes:
#   personalize-prefix.sh PREFIX USER [TEMPLATE_USER]
#       Replace the template profile name in the registry hives that the prefix owns. For a prefix that was copied from
#       an older template; shared by the session first-logon code (wine-explorer-session-common.sh), the installer
#       acceptance test and the lab scripts.
#   personalize-prefix.sh --strip PREFIX [NAME...]     (NAME defaults to wexsetup)
#       Make a template prefix (/etc/skel/.wine) name no profile at all (B221): HKCU\Environment TEMP and TMP become
#       the expand strings %USERPROFILE%\AppData\Local\Temp, and the derived values that Wine writes from the profile
#       path (the Shell Folders and User Shell Folders keys, HKLM Common Favorites) and the ProfileList entry of the
#       setup runner are removed. Wine builds them again for each user (shell32 and wineboot's update_user_profile).
#       Not for the machine root: that user.reg is session 0's own HKCU and keeps naming the wexsetup profile, whose
#       Temp directory exists there. Only hives that are regular files are changed; symlinked ones are skipped.
# The registry text has two backslashes per separator (users\\wexsetup\\), so the grep pattern below has four
# backslashes after shell quoting and the sed patterns two; do not "simplify" the escapes.
set -Eeuo pipefail

usage() { echo "usage: $0 PREFIX USER [TEMPLATE_USER] | $0 --strip PREFIX [NAME...]" >&2; exit 2; }

valid_name() { [[ $1 =~ ^[A-Za-z_][A-Za-z0-9_.-]*$ ]]; }

# put_hive COMMAND [ARGS]: what COMMAND prints becomes the hive $path, whole (B361), with its owner, mode and ACL. Not the shared
# library's wex_put_output: this helper is also used as a single file (the lab guests, scripts/lab/guest-sysrole).
put_hive() {
    local tmp
    tmp=$(mktemp "$prefix/.wex-new.XXXXXXXXXX")   # (setup removes what a cut leaves of this name)
    if cp -a --attributes-only -- "$path" "$tmp" && "$@" > "$tmp" && sync -- "$tmp" && mv -fT -- "$tmp" "$path" &&
       sync -- "$prefix"; then
        return 0
    fi
    rm -f -- "$tmp"
    return 1
}

strip_profile_names() {
    local prefix=$1 name hive path names=
    shift
    (( $# )) || set -- wexsetup
    for name in "$@"; do
        valid_name "$name" || { echo "invalid name: $name" >&2; exit 1; }
        names=$names${names:+ }$name
    done
    for hive in user.reg userdef.reg system.reg; do
        path=$prefix/$hive
        [[ -f $path && ! -L $path ]] || continue
        put_hive awk -v names="$names" '
            BEGIN { n = split(names, nm, " ") }
            function names_profile(s,    i) {
                for (i = 1; i <= n; i++)
                    if (index(s, "users\\\\" nm[i] "\\\\") || index(s, "users\\\\" nm[i] "\"")) return 1
                return 0
            }
            function flush(    i, out, line, key) {
                if (nbuf == 0) return
                if (index(hdr, "\\\\ProfileList\\\\S-") && names_profile(body)) { nbuf = 0; body = ""; return }
                # the volatile environment belongs to the last logon; Wine writes it again at every start
                if (index(hdr, "[Volatile Environment]") == 1 && names_profile(body)) { nbuf = 0; body = ""; return }
                for (i = 1; i <= nbuf; i++) {
                    line = buf[i]
                    if (i > 1 && names_profile(line)) {
                        if (index(hdr, "Explorer\\\\Shell Folders]") || index(hdr, "Explorer\\\\User Shell Folders]")) continue
                        if (index(hdr, "[Environment]") == 1) {
                            key = line; sub(/=.*/, "", key)
                            if (key == "\"TEMP\"" || key == "\"TMP\"") {
                                print key "=str(2):\"%USERPROFILE%\\\\AppData\\\\Local\\\\Temp\""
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
        ' "$path"
    done
}

if [[ ${1-} == --strip ]]; then
    (( $# >= 2 )) || usage
    shift
    prefix=$1
    shift
    strip_profile_names "$prefix" "$@"
    # A Wine program in the template (setup's wineboot, OOBE in the template itself) leaves the server's key of stored
    # descriptors, and a program that used CryptProtectData its DPAPI keys: useradd would give every account the same key
    # (docs/STORED_FILE_DESCRIPTORS.md). Also when the hives are links
    rm -rf --one-file-system -- "$prefix/wexsd.key" "$prefix/wex"
    # The stripped template carries a marker: an account whose prefix is a copy of it has no profile folders and shell
    # folder values yet, and its first logon makes them (wine-explorer-session-common.sh removes the marker once that
    # worked). Not the profile folder as the test: wineboot makes it for accounts that only used su or ssh.
    [[ -f $prefix/user.reg && ! -L $prefix/user.reg ]] && : > "$prefix/.wex-new-profile"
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
        put_hive sed -e 's/\\\\users\\\\'"$template"'\\\\/\\\\users\\\\'"$user"'\\\\/g' \
               -e 's/\\\\users\\\\'"$template"'"/\\\\users\\\\'"$user"'"/g' \
            "$path"
    done
fi
