#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Shared shell library for WineExplorer scripts.
# Sourcing this file has no side effects.
#
# Scripts find this library as:
#   . "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" 2>/dev/null || . "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"

# Prints the machine root. Order:
# 1. $WEX_MACHINE_ROOT if set.
# 2. The value of exactly one machine_root= line in /etc/wineexplorer/sysrun.conf
#    (or $WEX_SYSRUN_CONF if set) if the file is a regular, root-owned file
#    not writable by group/others (stat -c), refusing a repeated key and a line without its end (a file that was cut off).
# 3. /var/lib/wineexplorer/machine.
wex_machine_root() {
    wex_machine_root_named || printf '%s\n' /var/lib/wineexplorer/machine
}

# The same without 3.: nothing and status 1 when nobody names one, or sysrun.conf cannot be relied on. For a caller that changes things
# by the answer.
wex_machine_root_named() {
    if [ -n "${WEX_MACHINE_ROOT:-}" ]; then
        printf '%s\n' "$WEX_MACHINE_ROOT"
        return 0
    fi

    local conf="${WEX_SYSRUN_CONF:-/etc/wineexplorer/sysrun.conf}"

    if [ -f "$conf" ] && [ ! -L "$conf" ]; then
        local st_info uid mode
        st_info=$(stat -c '%u %a' "$conf" 2>/dev/null) || return 1
        uid=${st_info% *}
        mode=${st_info#* }

        # Root-owned check: in production (/etc/wineexplorer/sysrun.conf), uid must be 0.
        # When WEX_SYSRUN_CONF is set, allow non-root owner for testing unless stat returns 0.
        if [ "$uid" -ne 0 ] && [ -z "${WEX_SYSRUN_CONF:-}" ]; then return 1; fi

        # Not writable by group or others: mode & 022 must be 0
        if [ "$(( 0$mode & 022 ))" -ne 0 ]; then return 1; fi

        # Exactly one machine_root= line, refusing repeated keys (read gives no line without its end)
        local line count=0 val=
        while IFS= read -r line; do
            case "$line" in machine_root=*) count=$((count + 1)); val=${line#machine_root=} ;; esac
        done < "$conf" 2>/dev/null
        if [ "$count" -eq 1 ]; then
            val=$(printf '%s' "$val" | tr -d '\r')
            case "$val" in
                /*)
                    printf '%s\n' "$val"
                    return 0
                    ;;
            esac
        fi
    fi

    return 1
}

# wex_sysrun_value KEY [FILE [READER]]: prints KEY's value in sysrun.conf (or FILE), read by the reader that the server's rules are in
# (wex-is-admin; tools/wex-is-admin), so that no script takes a file for good that the server refuses: one with a key twice, or that
# others can write. Status 3: no such file or key; anything else but 0: refused, and nothing may be made of it. (The machine root alone
# has wex_machine_root, which the users' scripts call too, and which has a default.)
wex_sysrun_value() {
    "${3:-/usr/local/libexec/wineexplorer/wex-is-admin}" --print-value "$1" "${2:-/etc/wineexplorer/sysrun.conf}"
}

# wex_accounts_records MAP: the people in the accounts map (docs/E1_S4_ACCOUNTS_MAP.md), one line each: NAME KIND SID. These are the active
# records with a user's number (1000 and more, not nobody's). NAME is the Winbind name DOMAIN\user for a domain account
# (docs/DOMAIN_LOGON.md); KIND is local or domain, or unknown in a map of version 1, which does not say it; SID is made of the record's
# last parts: 21 and four numbers, one column further on in version 2, which has KIND in column 5.
wex_accounts_records() {
    awk 'NR == 1 { v = $2; next }
         $4 == "active" && $2 >= 1000 && $2 != 65534 {
             o = (v == 2) ? 1 : 0
             print $1, (v == 2 ? $5 : "unknown"), "S-1-5-21-" $(6 + o) "-" $(7 + o) "-" $(8 + o) "-" $(9 + o)
         }' "$1"
}

# Prints the value lines of one key of a Wine .reg hive, from the line after
# [KEY] (case-insensitive match on the bracketed name, ignoring the timestamp after ])
# up to the next line that starts with [. A key can be there more than once: text appended to a hive, which Wine merges when it loads the
# file (the later value wins) and writes as one key at its next save.
# Takes the hive's .reg.lock with flock -s if present (shared lock, short timeout). That is for wex-lastgood, which holds it while it puts
# the control set back, and for a server from before R4c (2026-11-23), which wrote the file in place under it; since then session 0 alone
# writes a machine hive, into a new file that it renames, so a reader sees the old hive or the new one.
wex_reg_section() {
    local file="${1:-}"
    local key="${2:-}"
    [ -n "$file" ] && [ -f "$file" ] || return 1
    [ -n "$key" ] || return 1

    local lock=""
    local dir
    dir=$(dirname -- "$file")
    if [ -e "$dir/.reg.lock" ]; then
        lock="$dir/.reg.lock"
    elif [ -e "$file.lock" ]; then
        lock="$file.lock"
    fi

    (
        if [ -n "$lock" ] && [ -e "$lock" ] && command -v flock >/dev/null 2>&1; then
            exec 9<"$lock" 2>/dev/null && flock -s -w 10 9 2>/dev/null || true
        fi
        TARGET_KEY="$key" awk '
            BEGIN {
                target = tolower(ENVIRON["TARGET_KEY"])
                gsub(/\\/, "/", target)
                gsub(/\/+/, "/", target)
            }
            /^\[/ {
                in_key = 0
                line = $0
                sub(/^\[/, "", line)
                sub(/\].*/, "", line)
                gsub(/\\/, "/", line)
                gsub(/\/+/, "/", line)
                line = tolower(line)
                if (line == target) {
                    in_key = 1
                    next
                }
            }
            in_key {
                print
            }
        ' < "$file"
    )
}

# wex_reg_dword FILE KEY VALUE: prints the number of a DWORD of a key (wex_reg_section), decimal; nothing, and status 1, when it is not
# there. VALUE is matched in any case, as in the registry. (awk reads to the end: a pipe that is closed early is a failure for pipefail.)
wex_reg_dword() {
    local hex
    hex=$(wex_reg_section "$1" "$2" | WEX_REG_NAME="$3" awk '
        BEGIN { name = "\"" tolower(ENVIRON["WEX_REG_NAME"]) "\"=dword:" }
        { line = tolower($0) }
        index(line, name) == 1 { hex = substr(line, length(name) + 1); sub(/[^0-9a-f].*/, "", hex) }
        END { print hex }') || hex=
    [ -n "$hex" ] && printf '%d\n' "0x$hex"
}

# wex_wine_overrides KIND: prints WINEDLLOVERRIDES for a step of the machine. A step that finds neither Wine Mono (.NET) nor its installer
# asks in a window whether to download it, and so does one that uses mshtml without Wine Gecko: nobody answers that in a step of setup, of a
# package or of a service. Two kinds:
#   quiet    neither of them: the step needs no .NET and no HTML (wineboot of a prefix whose machine part is made already, reg)
#   addons   the step installs them from the files that the package ships (the template prefix, whose Mono the machine root gets, and
#            Gecko in setup): each is on as long as its files are there, and off, so without a question, when they are not
# No step makes menu entries for Linux (winemenubuilder). Written out where this library is not at hand: the logon screen (wex-greeter.sh,
# quiet) and session 0's services (wex-session0-services.service, which says why it leaves mscoree on and appwiz.cpl off instead). A
# desktop session leaves both on, for the user's programs. scripts/test_wex_common.sh knows these places.
# wex_copy_prefix SOURCE TARGET: a prefix's copy (the template's, for an account, the logon screen or OOBE) into TARGET,
# a new or empty folder, which takes SOURCE's mode. An account's own secrets stay out: the key of its stored descriptors
# (wexsd.key, docs/STORED_FILE_DESCRIPTORS.md) and its DPAPI keys (wex). A key that two accounts share is no key, and the
# template's can be root's 0600, which the account cannot read: its copy must not fail at a file it has no business with.
# Every copy of a prefix goes through here.
wex_copy_prefix() {
    local src=$1 dst=$2 entry
    [ -d "$src" ] || return 1
    mkdir -p -- "$dst" || return 1
    for entry in "$src"/* "$src"/.[!.]* "$src"/..?*; do
        [ -e "$entry" ] || [ -L "$entry" ] || continue
        case "${entry##*/}" in wexsd.key|wex) continue ;; esac
        cp -a -- "$entry" "$dst/" || return 1
    done
    chmod --reference="$src" -- "$dst"
}

wex_wine_overrides() {
    local dir mono= gecko= off
    case "${1:-}" in
        quiet) ;;
        addons)
            # (where appwiz.cpl looks for them)
            for dir in ${WEX_WINE_DATA:-/usr/local/share/wine /usr/share/wine /opt/wine}; do
                set -- "$dir"/mono/wine-mono-*-x86.msi
                [ ! -f "$1" ] || mono=1
                set -- "$dir"/gecko/wine-gecko-*-x86.msi
                [ ! -f "$1" ] || { set -- "$dir"/gecko/wine-gecko-*-x86_64.msi; [ ! -f "$1" ] || gecko=1; }
            done ;;
        *) echo "wex_wine_overrides: quiet or addons" >&2; return 2 ;;
    esac
    case "$mono$gecko" in
        11) off= ;;
        "") off="mscoree,mshtml=;" ;;
        *) if [ -n "$mono" ]; then off="mshtml=;"; else off="mscoree=;"; fi ;;
    esac
    printf '%s\n' "${off}winemenubuilder.exe=d"
}

# Set 640x480 resolution for Safe Mode or VGA mode via xrandr.
wex_low_resolution() {
    local output
    output=$(xrandr --current 2>/dev/null | awk '$2 == "connected" && / primary / && !n++ { print $1 }')
    [ -n "$output" ] || output=$(xrandr --current 2>/dev/null | awk '$2 == "connected" && !n++ { print $1 }')
    [ -n "$output" ] || return 0
    xrandr --output "$output" --mode 640x480 2>/dev/null || echo "$output offers no 640x480 mode"
}

# Prints the parts of a user's prefix that are links into the machine root (docs/PREFIX_SPLIT.md), one per line,
# relative to both: the machine folders under drive_c, then the shared hives. Setup's template prefix and the
# migration of an old prefix both link these; each caller decides what to do with a part the machine root lacks.
wex_machine_links() {
    printf '%s\n' "drive_c/windows" "drive_c/Program Files" "drive_c/Program Files (x86)" "drive_c/ProgramData" \
        "drive_c/users/Public" "system.reg" "userdef.reg"
}

# wex_prefix_aside PREFIX: a prefix that is not to be used goes into a new folder beside it (PREFIX.backup-DATE.XXXXXX/prefix), whose name
# is printed. Nothing is removed: it can hold a user's files.
wex_prefix_aside() {
    local backup
    backup=$(mktemp -d "$1.backup-$(date +%Y%m%d-%H%M%S).XXXXXX") || return 1
    mv -T -- "$1" "$backup/prefix" || return 1
    printf '%s\n' "$backup"
}

# wex_drop_empty_programs DRIVE_C: empty program files, which a power cut left while Wine wrote them, go: Wine would take one for somebody's
# own and keep it (B361).
wex_drop_empty_programs() {
    local dir
    for dir in system32 syswow64; do
        [ ! -d "$1/windows/$dir" ] || find "$1/windows/$dir" -xdev -type f -size 0 -regextype posix-extended \
            -iregex '.*\.(dll|exe|drv|sys|ocx|cpl|acm|ax|com|tlb|ds|vxd)' -printf '  removed, an empty program file: %P\n' -delete
    done
}

# Returns 0 if prefix needs wineboot -u update, 1 otherwise.
# Checks WEX_NTDLL (or default /usr/local/lib/wine/x86_64-unix/ntdll.so) and
# MACHINE_ROOT/.update-timestamp against PREFIX/.update-timestamp: when they were written, not what they say. An update to an
# older commit counts too: wineboot writes the machine root's stamp whenever wine.inf's time is another one, older or newer.
# (ntdll.so has its commit's time (OS-154): without a machine root an older one would not be seen. Every installed machine has one.)
wex_prefix_needs_update() {
    local prefix="${1:-}"
    local machine_root="${2:-}"
    [ -n "$prefix" ] || return 1
    [ -n "$machine_root" ] || machine_root=$(wex_machine_root)

    local ntdll="${WEX_NTDLL:-/usr/local/lib/wine/x86_64-unix/ntdll.so}"
    local pfx_stamp="$prefix/.update-timestamp"

    if [ -f "$ntdll" ]; then
        if [ ! -e "$pfx_stamp" ] || [ "$ntdll" -nt "$pfx_stamp" ]; then
            return 0
        fi
    fi

    if [ -n "$machine_root" ] && [ -e "$machine_root/.update-timestamp" ]; then
        if [ ! -e "$pfx_stamp" ] || [ "$machine_root/.update-timestamp" -nt "$pfx_stamp" ]; then
            return 0
        fi
    fi

    return 1
}

# wex_prefix_updated PREFIX: after a wineboot -u that worked. wineboot writes the stamp only when wine.inf's time is another one than the
# stamp's: an account that did not log on between an update and the way back would be updated again at every logon.
wex_prefix_updated() {
    [ ! -f "$1/.update-timestamp" ] || touch -c "$1/.update-timestamp"
}

# B361: files of the system are never written in place. A power cut in the middle of an update left sysrun.conf and two programs
# empty, and the machine had no logon any more. The new file is made beside the old one, with its owner and mode, reaches the
# disk, takes the old one's name, and the folder reaches the disk: after a cut there is the old file or the new one, whole.

# wex_put_ready NEW DEST: NEW, a finished file on the same file system, takes the place of DEST (a link there is replaced, not followed).
wex_put_ready() {
    sync -- "$1" && mv -fT -- "$1" "$2" && sync -- "$(dirname -- "$2")"
}

# wex_put_file SOURCE DEST MODE OWNER:GROUP [CAPABILITIES]: a copy of SOURCE in the place of DEST. WEX_PUT_STAGE names the
# folder where the new file is made (default: DEST's own). It must be on the same file system, and only root may write to it:
# it is needed when others can write to DEST's folder, who could put a link under the name of the unfinished file. (On two file
# systems mv copies, and the file is not put in place whole.)
wex_put_file() {
    local new
    new=$(mktemp "${WEX_PUT_STAGE:-$(dirname -- "$2")}/.wex-new.XXXXXXXXXX") || return 1
    if cat -- "$1" > "$new" && chown -- "$4" "$new" && chmod -- "$3" "$new" && { [ -z "${5:-}" ] || setcap "$5" "$new"; } &&
       wex_put_ready "$new" "$2"; then
        return 0
    fi
    rm -f -- "$new"
    return 1
}

# wex_new_file DEST [MODE]: prints the name of a new, empty file, to be filled and then given to wex_put_ready with DEST. It has the owner,
# the mode and the ACL of DEST when that is a plain file; else MODE (0644) and the caller's owner. It is made beside DEST, or in
# WEX_PUT_STAGE (above) when that is on the same file system.
wex_new_file() {
    local new beside
    beside=$(dirname -- "$1")
    if [ -n "${WEX_PUT_STAGE:-}" ] && [ "$(stat -c %d -- "$WEX_PUT_STAGE" 2>/dev/null)" = "$(stat -c %d -- "$beside")" ]; then
        beside=$WEX_PUT_STAGE
    fi
    new=$(mktemp "$beside/.wex-new.XXXXXXXXXX") || return 1
    if [ -f "$1" ] && [ ! -L "$1" ]; then cp -a --attributes-only -- "$1" "$new"; else chmod -- "${2:-0644}" "$new"; fi ||
        { rm -f -- "$new"; return 1; }
    printf '%s\n' "$new"
}

# wex_put_output DEST MODE COMMAND [ARGUMENTS]: what COMMAND (a program or a function) prints becomes DEST, whole, with the rights that
# wex_new_file gives it. When COMMAND fails DEST stays as it is, so COMMAND is not a pipe whose first part can fail unseen.
wex_put_output() {
    local wex_put_dest="$1" wex_put_new
    wex_put_new=$(wex_new_file "$1" "$2") || return 1
    shift 2
    if "$@" > "$wex_put_new" && wex_put_ready "$wex_put_new" "$wex_put_dest"; then return 0; fi
    rm -f -- "$wex_put_new"
    return 1
}

# wex_put_clean FOLDER...: what a cut left of unfinished files
wex_put_clean() {
    local dir
    for dir in "$@"; do rm -f -- "$dir"/.wex-new.*; done
}

# wex_sysrun_conf_cut_off FILE: 0 when FILE is a sysrun.conf that setup began to write and did not finish: empty, or the exact
# beginning of what setup-machine-root.sh writes, key after key, with the end missing. Only a plain file of the caller (root)
# that nobody else can write counts. Everything else is no accident of a power cut, and setup has to refuse it as before.
# The list of keys below is the order in which setup writes them. The file is whole once session0_user is there: a new key goes before it,
# as an optional one. Behind it, or not optional, it would make every older file look cut off (scripts/test_wex_common.sh takes the
# lines from setup itself).
wex_sysrun_conf_cut_off() {
    local info text ended newline='
'
    [ -f "$1" ] && [ ! -L "$1" ] && info=$(stat -c '%u %s %a' -- "$1") || return 1
    [ "${info%% *}" = "$(id -u)" ] && [ $(( 0${info##* } & 022 )) -eq 0 ] || return 1
    info=${info#* }
    [ "${info%% *}" -le 4096 ] || return 1
    # (blocks that never reached the disk read as zero bytes)
    text=$(tr -d '\000' < "$1"; printf x)
    text=${text%x}
    [ -n "$text" ] || return 0
    case "$text" in *"$newline") ended=1 ;; *) ended=0 ;; esac
    printf '%s' "$text" | LC_ALL=C awk -v ended="$ended" '
        BEGIN {
            last = split("group loader ntdll wineserver machine_root admin_group admins_user builtin_administrator session0_socket session0_user", key, " ")
            optional[7] = optional[8] = 1
        }
        # the place of the next key that name can be, 0 for none: only optional ones are left out
        function next_key(name, part,    j) {
            for (j = at + 1; j <= last; j++) {
                if (part ? index(key[j] "=", name) == 1 || index(name, key[j] "=") == 1 : key[j] == name) return j
                if (!optional[j]) return 0
            }
            return 0
        }
        { line[NR] = $0 }
        END {
            whole = ended ? NR : NR - 1
            for (i = 1; i <= whole; i++) {
                if (!at && line[i] ~ /^#/) continue
                eq = index(line[i], "=")
                if (eq < 2 || eq == length(line[i]) || !(j = next_key(substr(line[i], 1, eq - 1), 0))) exit 1
                at = j
            }
            if (!ended && !(!at && line[NR] ~ /^#/) && !next_key(line[NR], 1)) exit 1
            exit at == last
        }'
}

# wex_end_wineserver SERVER [SECONDS]: ends the Wine of WINEPREFIX and waits until its server has saved the registry and is gone. Not with
# "wineserver -k": that kills a server that is still there after 10.5 seconds, saved or not, and on a slow disk a save has taken 30.
# Status 1: it is still there after SECONDS (5 minutes).
wex_end_wineserver() {
    "$1" -k2 2>/dev/null || true   # SIGINT; there may be no server
    timeout -k 2 "${2:-300}" "$1" -w
}

# wex_sysrun_conf_decide READER FILE: what setup does with the old sysrun.conf. "rebuild": it was cut off, also at the end of a line, where
# the rest is a valid file for READER (wex-is-admin), which then answers "sudo" for a line that is gone. "keep GROUP": it is whole.
# Status 1: refused.
wex_sysrun_conf_decide() {
    local group
    if wex_sysrun_conf_cut_off "$2"; then echo rebuild; return 0; fi
    group=$("$1" --print-group "$2") || return 1   # (it says why)
    printf 'keep %s\n' "$group"
}
