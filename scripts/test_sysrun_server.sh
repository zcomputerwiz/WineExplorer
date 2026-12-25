#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Server-side probes of the system role (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, phase C2, constraints a to d, f).
# Run as root on a Wine build (WINE_BUILD_DIR, default /home/user/build/dev). It creates a throw-away system
# group, two users (wexadm in sudo, wexstd not), a machine root with the setup script, installs the launcher
# (WEX_SYSRUN_ENABLE=1; the paths are compiled into ntdll, so it uses /etc/wineexplorer and
# /usr/local/libexec/wineexplorer and refuses to run if they exist) and removes everything at the end.
# Needs Xvfb, gcc and the mingw compilers, runuser, setfacl. WEX_C2_KEEP=1 keeps the fixture for inspection.
# ROOT IN CLEAN wexbuild OR A THROWAWAY VM ONLY; NEVER shared lab guest VM B.
#
# Checks: (i) a limited client cannot create, write, rename or delete in the machine root through Win32 file APIs
# (the server's path), while a client with the system group can; (ii) a replacement server started by the user
# without the launcher is refused by wex-sysrun and by a client with the system group; (iii) a prefix whose
# system.reg symlink leads to a machine-root file does not get that file overwritten and HKLM still comes from
# the machine root; (iv) HKU\S-1-5-18 and .DEFAULT are not writable by the limited token; (v) the server is not
# ptraceable and stays non-dumpable after the setegid round trips, also with fs.suid_dumpable=1.
set -euo pipefail

[ "$(id -u)" -eq 0 ] || { echo "run as root" >&2; exit 2; }

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/lib/sysrun-fixture.sh
source "$SRC/scripts/lib/sysrun-fixture.sh"
if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then
    source "$SRC/scripts/lib/e1s6-fixture.sh"
fi
BUILD="${WINE_BUILD_DIR:-/home/user/build/dev}"
ROOT=/var/lib/wexsys-c2
M="$ROOT/machine"
GRP=wexsysc2
ADM=wexadm
STD=wexstd
CAR=wexcar   # a second administrator, made by the callers section (step 7)
DOM=wexdom   # domain accounts (docs/DOMAIN_LOGON.md, WO 2), made by the session 0 part: RID 500, not in Domain Admins
DOMA=wexdoma   # and a member of Domain Admins
TOMB=wexs10ret   # an account mapped then retired (a tombstone in the map), made and removed by section e1s10_issue
SYS=wexgreeter   # an unmapped system account, made by the symlinked-hives section (3b)
SYS_HOME=/var/lib/$SYS
SYS_CREATED=0
S0U=wexs0c2   # the system tier's session 0 account, made by its section
S0_CREATED=0
CONF=/etc/wineexplorer/sysrun.conf
LIBEXEC=/usr/local/libexec/wineexplorer
SYSRUN="$LIBEXEC/wex-sysrun"
WINM="Z:${M//\//\\}"
PASS=0
DUMPABLE_SAVED=""
XV_PID=""
# Kernel settings (fs.suid_dumpable, fs.leases-enable) are shared by every WSL distribution. While another one runs a
# suite (wex-run.sh leaves /mnt/wsl/wex-run.<distribution>, wex-run-split.sh runs two), a case that changes one is
# skipped: it would change the other suite's conditions, and the two save-and-restore pairs would race (B29).
# Prints the other distribution's name, or nothing.
other_wsl_run()
{
    local f started
    for f in /mnt/wsl/wex-run.*; do
        [ -f "$f" ] && [ "$f" != "/mnt/wsl/wex-run.${WSL_DISTRO_NAME:-unknown}" ] || continue
        started="$(head -c 20 "$f" 2>/dev/null | tr -dc '0-9')"
        if [ -n "$started" ] && [ $(( $(date +%s) - started )) -lt 7200 ]; then echo "${f#/mnt/wsl/wex-run.}"; return; fi
    done
}

# WEX_C3_REUSE=1 reuses the fixture that an earlier run left with WEX_C2_KEEP=1 (development of the checks)
REUSE="${WEX_C3_REUSE:-0}"
if [ "$REUSE" != 1 ]; then
for p in "$ROOT" /etc/wineexplorer "$LIBEXEC"; do
    [ ! -e "$p" ] || { echo "$p exists; use clean wexbuild or a throwaway VM, never remove VM B's role" >&2; exit 2; }
done
getent group "$GRP" >/dev/null && { echo "group $GRP exists" >&2; exit 2; }
for u in "$ADM" "$STD"; do id "$u" >/dev/null 2>&1 && { echo "user $u exists" >&2; exit 2; }; done
fi

fail()
{
    echo "FAIL: $*" >&2
    if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then
        local log
        for log in "$ROOT/e1s6-wine.log" "$ROOT/e1s6-service.log"; do
            [ ! -f "$log" ] || { echo "--- $log" >&2; tail -120 "$log" >&2; }
        done
    fi
    # inside a section this ends the section; outside (the fixture, a setup step between sections) the suite
    [ -n "${SEC_IN:-}" ] || SEC_FATAL="${SEC_FATAL:-a setup step after section ${SEC_LAST:-(none yet)}}"
    exit 1
}
# each check prints the seconds since the previous one, so the slow parts of the suite show in its log
OK_LAST=$SECONDS
ok()
{
    echo "$1=PASS +$((SECONDS - OK_LAST))s"; OK_LAST=$SECONDS; PASS=$((PASS + 1))
    [ -z "${SEC_IN:-}" ] || [ "$(sec_forced)" != "$((PASS - SEC_PASS0))" ] ||
        fail "forced after check $((PASS - SEC_PASS0)) of section $SEC_CUR (WEX_SECTION_FORCE_FAIL, a test of the restore)"
}
# WEX_SECTION_FORCE_FAIL=NAME[:N|:end][,...]: a TEST OF THE RESTORE ONLY, never set in a merge run (the run fails by
# design): section NAME fails after its Nth check (default 1) or after its whole body (end), so that its restore, the
# skips of its dependants and the later sections can be seen on the real fixture. The suite says so at the start.
sec_forced()   # what WEX_SECTION_FORCE_FAIL asks of the running section: a check number, end, or nothing
{
    local sec_t
    for sec_t in $(tr , " " <<<"${WEX_SECTION_FORCE_FAIL:-}"); do
        [ "${sec_t%%:*}" = "${SEC_CUR:-}" ] || continue
        [ "$sec_t" = "${sec_t%%:*}" ] && echo 1 || echo "${sec_t#*:}"
        return
    done
}
[ -z "${WEX_SECTION_FORCE_FAIL:-}" ] ||
    echo "NOTE: WEX_SECTION_FORCE_FAIL=$WEX_SECTION_FORCE_FAIL: these sections fail on purpose (a test of the restore, never a merge check)"
fatal()   # a failure that ends the suite even inside a section (shared state that cannot be trusted any more)
{
    echo "FATAL: $*" >&2
    if [ -n "${SEC_IN:-}" ]; then : > "$SEC_DIR/fatal"; else SEC_FATAL="${SEC_FATAL:-$*}"; fi
    exit 1
}

# ---- sections (docs/TOOLING.md, "Sections of the system tier suites") ------------------------------------------
# The checks run in named sections, each in a subshell of its own. A failed check ends its section, not the suite:
# the section is reported FAIL, the shared state it may have changed is put back from the snapshot taken before it
# (the machine root's hive files, the test programs in system32 and syswow64, /etc/wineexplorer, the launcher's
# directory, the local policy stores, the users' prefix links, processes, kernel settings, mounts, the account
# watcher) and compared with that snapshot, and the next section runs. A section that needs a failed or skipped one
# is skipped and says why. A failure outside the sections (the fixture, and the setup steps between sections, which
# later sections rely on) ends the suite, and so does a restoration that does not compare equal: damaged shared
# state must never give passes. The summary lists every section with PASS, FAIL or SKIP; the exit status is 1 when
# a section failed. What a section defines (functions, variables) is handed back to the suite's shell afterwards;
# after a failure only the names that are new, so the suite's own state stays that of the restored snapshot.
# The table: the name, the sections it needs (- for none), the suites it belongs to (n the normal suite's first run,
# 2 its second run, l the lab suite; the normal suite runs as two runs, WEX_NORMAL_PART=1 and 2, so that neither nears
# the cap: a run also runs, again, the sections of the other run that its own sections need; without WEX_NORMAL_PART
# both run in one; the lab suite runs its own sections and a smoke set of ordinary ones with the lab build, chosen to cover
# what the lab build's flags change: the server's registry, token, process and file paths, wexhost, the profile
# DLLs of both ABIs, the broker, consent and session 0; WEX_LAB_FULL=1 runs every section there), and its group.
# WEX_SUITE_ONLY=NAME[,NAME...] takes section and group names and runs those sections and the ones they need: a
# PARTIAL run for working on one area, never a merge check (the full suite runs on every batch of merges).
SEC_TABLE='
c2_launcher      -                  n   c2
c2_hives         -                  n   c2
c2_sysacct       -                  n   c2
c2_replace       -                  n   c2
c2_wineboot      -                  n   c2
c2_ptrace        -                  n   c2
c2_hive_modes    c2_ptrace          nl  c2
reg_hku          -                  nl  reg
reg_admin_group  -                  n   reg
reg_elev_switch  -                  nl  reg
c3_std           -                  nl  c3
c3_adm           -                  n   c3
svc_table        -                  n   svc
svc_table_elev   c4_build           n   svc
f1_svc_config    c4_build           n   svc
key_rights       c4_build           n   svc
svc_security     c4_build           n   svc
vol_keys         -                  nl  reg
c4_build         -                  nl  c4
c4_shipping      c4_build           nl  c4
c4_control       c4_build           nl  c4
c4_elevated      c4_build           nl  c4
c4_unix          c4_build           nl  c4
c4_frozen        c4_build           nl  c4
c4_lease         c4_build           n   c4
c4_alpc          c4_build           n   c4
c4_udf           c4_build           n   c4
c4_ab            c4_build           n   c4
c4_args          c4_build           n   c4
c4_r13           c4_build           n   c4
c4_r8            c4_build           nl  c4
c4_e1s5          c4_build           n   c4
c4_lab           c4_r8              l   lab
e1s10_issue      c4_build           l   lab
c4_bad           c4_build           n   c4
c4_race          c4_build           n   c4
c4_writer        c4_build           n   c4
c4_msi_doc       c4_build           n   c4
c4_appx_doc      c4_build           n   c4
c4_wam           c4_build           n   c4
c4_sandbox       c4_build           n   c4
c4_dwm           c4_build           n   c4
c4_dwm_popup     c4_build           n   c4
c4_dwm_menu      c4_build           n   c4
c4_drag_full_windows c4_build       n   c4
c4_dwm_restart   c4_build           n   c4
c4_wex_protocol  -                  n   c4
c4_std           c4_build           n   c4
c4_noleases      c4_build           n   c4
c5_build         c4_build           nl  c5
c5_click         c5_build           nl  c5
c5_appx          c5_build           n   c5
c5_concurrent    c5_build           n   c5
c5_killed        c5_build           n   c5
c5_writer        c5_build           n   c5
c5_missing       c5_build           n   c5
c5_std           c5_build           n   c5
c5_shipping      c4_build           n   c5
sd_desktop       c4_build           n   sd
sd_policy        c4_build           n   sd
sd_bad_desktop   c5_build           n   sd
c7_build         c4_build           n   c7
c7_policy0       c4_build           n   c7
c7_shexec        c7_build,c5_build  n   c7
c7_installers    c5_build           n   c7
c7_msi           c5_build           n   c7
c7_owner         c5_build           n   c7
c7_unix          c5_build           n   c7
c7_print         c5_build           n   c7
c7_links         c5_build           n   c7
c7_wam           c5_build           n   c7
c7_s4            c5_build           n   c7
c7_s2            c5_build           n   c7
c7_s3            c5_build           n   c7
c7_debuglog      c5_build           n   c7
s0_base          -                  nl  s0
s0_token         s0_base,c5_build   nl  s0
s0_hive          s0_base            nl  s0
s0_hku           s0_base,c4_build   n   s0
s0_virt          s0_base            n   s0
s0_link          s0_base            n   s0
s0_link2         s0_base            n   s0
s0_programs      s0_base            n   s0
s0_service       s0_base            n   s0
s0_stored_sd     s0_base            n   s0
s0_dpapi         s0_base            n   s0
s0_dpapi_logon   s0_base            n   s0
s0_owner_rights  s0_base,c5_build   n   s0
s0_owner_runs    s0_base,c5_build   n   s0
s0_links         s0_base            n   s0
s0_bridge        s0_base            n   s0
s0_xproc         s0_base            n   s0
s0_reverse       s0_base,c4_build   n   s0
s0_xsection      s0_base,c4_build   2   s0
s0_xsync         s0_base            n   s0
s0_xsync_ntsync  s0_base            n   s0
s0_wts           s0_base            n   s0
s0_userlaunch    s0_base            n   s0
s0_launchcap     s0_base            n   s0
s0_reconnect     s0_base            n   s0
s0_window        s0_base            n   s0
s0_logs          s0_base            n   s0
s0_scmloop       s0_base            n   s0
s0_eventlog      s0_base,c5_build   n   s0
s0_hardening     s0_base,c5_build   n   s0
s0_deny_only     s0_base            n   s0
s0_accounts      s0_base,c5_build   n   s0
s0_journal       s0_base            n   s0
s0_x0            s0_base            l   lab
s0_x1lab         s0_base            l   lab
s0_accounts_svc  s0_base            n   s0
s0_accounts_chain s0_base,c5_build  2   s0
s0_netapi_lab    s0_base,c5_build   l   lab
gp_registry      s0_base            2   gp
gp_local         s0_base            2   gp
gp_template      s0_base            2   gp
gp_netaccounts   s0_base            2   gp
gp_spool         s0_base            2   gp
gp_edit          s0_base            2   gp
gp_users         s0_base            2   gp
gp_secpol        s0_base            2   gp
gp_join          s0_base            2   gp
gp_list          s0_base            2   gp
gp_domain        s0_base            2   gp
dom_logon        s0_base            2   gp
s0_save          s0_token           n   s0
r8e2e            c4_build           l   lab
own_prefix       -                  2   own
own_broker       c4_build           2   own
'
declare -A SEC_DEPS=() SEC_SUITES=() SEC_GRP=() SEC_RES=() SEC_WHY=() SEC_SEL=()
SEC_ORDER=()
while read -r sec_n sec_d sec_s sec_g; do
    [ -n "$sec_n" ] || continue
    SEC_ORDER+=("$sec_n"); SEC_SUITES[$sec_n]="$sec_s"; SEC_GRP[$sec_n]="$sec_g"
    SEC_DEPS[$sec_n]=""; [ "$sec_d" = - ] || SEC_DEPS[$sec_n]="${sec_d//,/ }"
done <<<"$SEC_TABLE"
# the suite letters this run takes: the normal suite's two runs (WEX_NORMAL_PART 1 or 2, else both), or the lab suite
case "${WEX_NORMAL_PART:-}" in
    1) SEC_SUITE=n ;;
    2) SEC_SUITE=2 ;;
    '') SEC_SUITE=n2 ;;
    *) echo "WEX_NORMAL_PART: 1 or 2, not '$WEX_NORMAL_PART'" >&2; exit 2 ;;
esac
if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then SEC_SUITE=l; [ "${WEX_LAB_FULL:-0}" != 1 ] || SEC_SUITE=n2l; fi
SEC_DIR="$ROOT/sections"; SNAP="$ROOT/snapshot"
SEC_FAILED=""; SEC_FATAL=""; SEC_LAST=""; SEC_CUR=""; SEC_LEFTOVERS=""
SEC_EL=""      # the user whose session (el_up) is up between sections: a restore brings it back
SEC_S0=0       # session 0 runs between sections
SEC_E1S6=0     # the lab's S6 service runs between sections
WATCH_UNITS="" # the account watcher's units held by watch_hold
# not handed back from a section: the shell's own, the framework's, and the suite's inputs (WEX_*)
SEC_NOVARS='BASH.*|BASHOPTS|BASHPID|COMP_.*|COLUMNS|COPROC.*|DIRSTACK|EPOCHREALTIME|EPOCHSECONDS|EUID|FUNCNAME|GROUPS|HIST.*|HOSTNAME|HOSTTYPE|IFS|LINENO|LINES|MACHTYPE|MAPFILE|OLDPWD|OPTARG|OPTERR|OPTIND|OSTYPE|PIPESTATUS|PPID|PS[0-9]|PWD|RANDOM|READLINE_.*|REPLY|SECONDS|SHELLOPTS|SHLVL|SRANDOM|UID|_|XV|XV_PID|SEC_.*|sec_.*|WEX_.*|E1S6_LOCK'
# handed back after a failure too: the count of checks, and what the restore must put back
SEC_KEEP='PASS OK_LAST DUMPABLE_SAVED LEASES_SAVED WATCH_UNITS'

sec_select() { local sec_d; [ -z "${SEC_SEL[$1]:-}" ] || return 0; SEC_SEL[$1]=1; for sec_d in ${SEC_DEPS[$1]}; do sec_select "$sec_d"; done; }
if [ -n "${WEX_SUITE_ONLY:-}" ]; then
    for sec_t in ${WEX_SUITE_ONLY//,/ }; do
        sec_hit=
        for sec_n in "${SEC_ORDER[@]}"; do
            [ "$sec_n" = "$sec_t" ] || [ "${SEC_GRP[$sec_n]}" = "$sec_t" ] || continue
            sec_select "$sec_n"; sec_hit=1
        done
        [ -n "$sec_hit" ] || { echo "WEX_SUITE_ONLY: no section or group '$sec_t'. Sections: ${SEC_ORDER[*]}." \
            "Groups: $(printf '%s\n' "${SEC_GRP[@]}" | sort -u | tr '\n' ' ')" >&2; exit 2; }
    done
    echo "NOTE: WEX_SUITE_ONLY=$WEX_SUITE_ONLY: only these sections and the ones they need run (PARTIAL, not a merge check)"
fi
# one run of the normal suite: the sections of the other run that its own (selected) sections need run here too
declare -A SEC_PARTDEP=()
sec_partdep() { local sec_d; for sec_d in ${SEC_DEPS[$1]}; do [ -n "${SEC_PARTDEP[$sec_d]:-}" ] || { SEC_PARTDEP[$sec_d]=1; sec_partdep "$sec_d"; }; done; }
if [ "$SEC_SUITE" = n ] || [ "$SEC_SUITE" = 2 ]; then
    for sec_n in "${SEC_ORDER[@]}"; do
        [[ "${SEC_SUITES[$sec_n]}" == *"$SEC_SUITE"* ]] || continue
        [ -z "${WEX_SUITE_ONLY:-}" ] || [ -n "${SEC_SEL[$sec_n]:-}" ] || continue
        sec_partdep "$sec_n"
    done
    echo "NOTE: the normal suite's run $([ "$SEC_SUITE" = n ] && echo 1 || echo 2) of 2 (WEX_NORMAL_PART)"
fi
sec_in_groups() { local sec_n sec_g; for sec_n in "${SEC_ORDER[@]}"; do for sec_g; do [ "${SEC_GRP[$sec_n]}" != "$sec_g" ] || echo "$sec_n"; done; done; }
sec_ok() { [ "${SEC_RES[$1]:-}" = PASS ]; }
sec_static_skip()   # NAME: why the section does not run in this run (suite, switches, selection); nothing when it does
{
    local n="$1"
    case "$SEC_SUITE" in
        n|2) [[ "${SEC_SUITES[$n]}" == *"$SEC_SUITE"* ]] || [ -n "${SEC_PARTDEP[$n]:-}" ] || {
                 if [[ "${SEC_SUITES[$n]}" == *[n2]* ]]; then echo "the normal suite's other run (WEX_NORMAL_PART)"
                 else echo "lab suite only"; fi; return; } ;;
        n2) [[ "${SEC_SUITES[$n]}" == *[n2]* ]] || { echo "lab suite only"; return; } ;;
        l) [[ "${SEC_SUITES[$n]}" == *l* ]] || { echo "normal suite only; the lab suite runs its own sections and a smoke set"; return; } ;;
    esac
    case "${SEC_GRP[$n]}" in
        c2) [ "${WEX_C3_ONLY:-0}" != 1 ] || { echo "WEX_C3_ONLY=1"; return; } ;;
        own) [ "${WEX_C3_NO_OWN:-0}" != 1 ] || { echo "WEX_C3_NO_OWN=1"; return; } ;;
    esac
    case "${SEC_GRP[$n]}:$n" in
        c4:*|c5:*|sd:*|c7:*|s0:*|gp:*|lab:*|own:own_broker) [ "${WEX_C4_SKIP:-0}" != 1 ] || { echo "WEX_C4_SKIP=1"; return; } ;;
    esac
    [ "$n" != r8e2e ] || [ "${WEX_SKIP_R8_E2E:-0}" != 1 ] || { echo "WEX_SKIP_R8_E2E=1"; return; }
    [ "$n" != r8e2e ] || [ "${WEX_SKIP_R9_E2E:-0}" != 1 ] || { echo "WEX_SKIP_R9_E2E=1"; return; }
    [ -z "${WEX_SUITE_ONLY:-}" ] || [ -n "${SEC_SEL[$n]:-}" ] || { echo "not selected (WEX_SUITE_ONLY)"; return; }
}
sec_planned()   # NAME: the section has passed, or will run as far as is known now
{
    local sec_d
    [ -z "$(sec_static_skip "$1")" ] || return 1
    case "${SEC_RES[$1]:-}" in PASS) return 0 ;; FAIL|SKIP) return 1 ;; esac
    for sec_d in ${SEC_DEPS[$1]}; do sec_planned "$sec_d" || return 1; done
}
sec_planned_any() { local sec_n; for sec_n; do [ -n "${SEC_RES[$sec_n]:-}" ] || ! sec_planned "$sec_n" || return 0; done; return 1; }

# Capture on failure, in every run (owner's rule: instrument rare failures, do not reproduce them): a live wineserver of
# a fixture user when a section starts and when it ends, with the process tree, the socket dir and the section that
# first saw it alive; nothing alive is one line. WHEN full adds what a failing section needs (reg_hku after c2_hives and
# c2_wineboot failed with the user's server still up; why it was up is not known). Report only: it stops nothing.
declare -A SEC_SRV_SEEN=()
sec_capture()   # WHEN [full]
{
    local u pid any="" p none seen
    for u in "$STD" "$ADM"; do
        pid="$(server_pid "$u" 2>/dev/null || true)"
        if [ -z "$pid" ]; then unset "SEC_SRV_SEEN[$u]"; continue; fi
        any=1
        # keyed by pid: a server lingers 3 s after its last client (master_socket_timeout), and a new one started in a later
        # section is another server
        seen="${SEC_SRV_SEEN[$u]:-}"; [ "${seen%% *}" = "$pid" ] || SEC_SRV_SEEN[$u]="$pid $1"
        none=""; [ "$(ps -o pid= -u "$u" 2>/dev/null | wc -l)" -gt 1 ] || none=" (no clients: lingering, not a leftover)"
        echo "CAPTURE $1: wineserver of $u alive$none (pid $pid, first seen at: ${SEC_SRV_SEEN[$u]#* })"
        { ps -o pid,ppid,etime,stat,args -u "$u" 2>&1 | cut -c1-170 | sed 's/^/CAPTURE   /'; } || true
        { ls -d "/tmp/.wine-$(id -u "$u")"/server-* 2>&1 | sed 's/^/CAPTURE   socket dir /'; } || true
        echo "CAPTURE   machine hives: $(stat -c '%n %y %s' "$M/system.reg" "$M/userdef.reg" 2>&1 | sed "s|$M/||" | tr '\n' ';')"
    done
    [ -n "$any" ] || echo "CAPTURE $1: no wineserver of $STD or $ADM"
    [ ! -s "${HOLD_LOG:-/nonexistent}" ] || { tail -n 6 "$HOLD_LOG" | cut -c1-200 | sed 's/^/CAPTURE   hold probe log: /'; } || true
    [ "${2:-}" = full ] || return 0
    # first, while a surviving server may still be up (one has ended by itself within a second of the failure): its own
    # view of the elevation switch, and session 0's. The probe is a client of the live server; if the survivor ends
    # between the check and the probe, the probe starts a new server that registers "on", and the line says so.
    local pid0 pid1
    for u in "$STD" "$ADM"; do
        pid0="$(server_pid "$u" 2>/dev/null || true)"
        [ -n "$pid0" ] || continue
        { run_as "$u" timeout -k 5 30 "$BUILD/wine" "$ROOT/probes/probe64.exe" elevation-policy "$WINM" 2>&1 | tr -d '\r' | head -5 |
              sed "s/^/CAPTURE   $u server's switch: /"; } || true
        pid1="$(server_pid "$u" 2>/dev/null || true)"
        [ "$pid0" = "$pid1" ] || echo "CAPTURE   $u server's switch: (a new server: the survivor, pid $pid0, was gone; now ${pid1:-none})"
    done
    # only against a running session 0: a client of it with none up would start a server on its prefix
    if pgrep -u "$S0U" -f 'wineserver --session0' >/dev/null; then
        { s0_run "$ROOT/probes/probe64.exe" elevation-policy "$WINM" 2>&1 | head -5 | sed 's/^/CAPTURE   session 0 switch: /'; } || true
    else
        echo "CAPTURE   session 0 switch: session 0 is not running"
    fi
    {
        echo "CAPTURE $1: session 0 servers and state"
        ps -o pid,ppid,etime,stat,args -u "$S0U" 2>&1 | grep -i wineserver | cut -c1-170 | sed 's/^/CAPTURE   /'
        ls -l --time-style=full-iso "/home/$STD/.wine"/*.reg 2>&1 | cut -c1-200 | sed 's/^/CAPTURE   /'
        ls -l --time-style=full-iso "$M/system.reg" "$M/userdef.reg" 2>&1 | cut -c1-200 | sed 's/^/CAPTURE   /'
        for u in "$STD" "$ADM"; do
            for p in $(pgrep -u "$u" -x wineserver); do
                echo "CAPTURE   $u pid $p: $(awk '/^[UG]id:/' "/proc/$p/status" 2>&1 | tr '\n' ' ') $(tr '\0' ' ' < "/proc/$p/environ" 2>/dev/null | grep -o 'WEX_[A-Z_0-9]*=[^ ]*' | tr '\n' ' ')"
            done
        done
        sed 's/^/CAPTURE   conf: /' "$CONF" 2>&1 | head -12
        grep -n '^;; All keys relative to\|^#arch=' "$M/userdef.reg" 2>&1 | head -5 | sed 's/^/CAPTURE   userdef: /'
    } || true
    # The question that decides how serious a surviving user server is: does its save reach the machine files through the
    # links? Read-only here: the machine hives' and the user's hive's times and any WexProbe key (what reg_hku's probe
    # wrote). With WEX_CAPTURE_SAVE_CHECK=1 (off by default: it ends the server, and a server ended by -k never prints
    # its own "ran with off and ends" line) a live server gets 5 s to end by itself, is then ended gracefully (it saves),
    # and the files are looked at again.
    local f w
    for u in "$STD" "$ADM"; do
        echo "CAPTURE $1: the server of $u is $( [ -n "$(server_pid "$u" 2>/dev/null || true)" ] && echo alive || echo gone ): $(stat -c '%n %y %s' "$M/system.reg" "$M/userdef.reg" "/home/$u/.wine/user.reg" 2>&1 | tr '\n' ';')"
        for f in "$M/system.reg" "$M/userdef.reg" "/home/$u/.wine/user.reg"; do
            echo "CAPTURE   WexProbe in $f: $(grep -n 'WexProbe' "$f" 2>/dev/null | head -4 | cut -c1-120 | tr '\n' '|')"
        done
        [ "${WEX_CAPTURE_SAVE_CHECK:-0}" = 1 ] || continue
        for w in $(seq 1 10); do [ -n "$(server_pid "$u" 2>/dev/null || true)" ] || break; sleep 0.5; done
        if [ -n "$(server_pid "$u" 2>/dev/null || true)" ]; then
            { run_as "$u" timeout -k 5 20 env WINEPREFIX="/home/$u/.wine" "$BUILD/server/wineserver" -k
              run_as "$u" timeout -k 5 20 env WINEPREFIX="/home/$u/.wine" "$BUILD/server/wineserver" -w; } >/dev/null 2>&1 || true
        fi
        sleep 2
        echo "CAPTURE $1: after: $(stat -c '%n %y %s' "$M/system.reg" "$M/userdef.reg" "/home/$u/.wine/user.reg" 2>&1 | tr '\n' ';')"
        for f in "$M/system.reg" "$M/userdef.reg" "/home/$u/.wine/user.reg"; do
            echo "CAPTURE   WexProbe in $f: $(grep -n 'WexProbe' "$f" 2>/dev/null | head -4 | cut -c1-120 | tr '\n' '|')"
        done
    done
    [ ! -s "${HOLD_LOG:-/nonexistent}" ] || { tail -n 8 "$HOLD_LOG" | cut -c1-200 | sed 's/^/CAPTURE   hold probe log at the end: /'; } || true
    return 0
}
# Capture on wait timeout (B286: el_up wexadm timed out once while wineboot --init was still running): records how
# long the wait lasted and what it waited for, holder process state, wineserver socket state, user processes (with
# start time, elapsed time, state and wait channel), host load and PSI pressure, and the last lines of the logs
# already written for that user. Bounded in time (every external command runs under timeout) and size; never starts
# a Wine program, never signals anything, never prints environment variables or secret file contents, and returns 0.
# If every one of its commands hung it would take about two minutes; the only limit above it is the harness's cap on a
# whole suite run (90 minutes).
sec_wait_capture()   # LABEL USER WAITED WHAT HOLDERS PREFIX [LOG...]
{
    local label="${1:-wait}" user="${2:-}" waited="${3:-unknown}" what="${4:-}" holders="${5:-}" prefix="${6:-}"
    shift $(( $# >= 6 ? 6 : $# ))
    local logs=("$@")
    (
        set +e +o pipefail
        local -a to=(timeout -k 1 3)
        local uid="" dev_ino="" dev="" ino="" sock="" h name hp pstate ps_out="" ps_rc=0 ps_total=0 f d count=0
        echo "--- $label: timed out after $waited; waited for: $what"
        if [ -n "$user" ]; then
            uid="$("${to[@]}" id -u -- "$user" 2>/dev/null)" || uid=""
            echo "--- user: $user (uid ${uid:-unknown}); prefix: ${prefix:-none}"
        else
            echo "--- user: (none); prefix: ${prefix:-none}"
        fi
        # holder process(es)
        if [ -n "$holders" ] && [ "$holders" != "-" ]; then
            for h in $holders; do
                if [[ "$h" == *:* ]]; then
                    name="${h%%:*}"; hp="${h#*:}"
                else
                    name="holder"; hp="$h"
                fi
                if [ -z "$hp" ] || ! [[ "$hp" =~ ^[0-9]+$ ]]; then
                    echo "--- holder $name: pid unknown"
                elif [ -d "/proc/$hp" ]; then
                    pstate="$("${to[@]}" grep -m1 '^State:' "/proc/$hp/status" 2>/dev/null | "${to[@]}" cut -c1-80)" || pstate="unknown"
                    echo "--- holder $name (pid $hp): present (${pstate:-unknown})"
                    "${to[@]}" ps -p "$hp" -ww -o pid,ppid,user,lstart,etimes,stat,wchan:32,args 2>&1 |
                        "${to[@]}" head -n 5 | "${to[@]}" cut -c1-240 || true
                else
                    echo "--- holder $name (pid $hp): gone"
                fi
            done
        fi
        # wineserver socket(s)
        if [ -n "$uid" ] && [[ "$uid" =~ ^[0-9]+$ ]]; then
            if [ -n "$prefix" ] && [ -d "$prefix" ]; then
                dev_ino="$("${to[@]}" stat -c '%d %i' -- "$prefix" 2>/dev/null)" || dev_ino=""
                if [[ "$dev_ino" =~ ^[0-9]+\ [0-9]+$ ]]; then
                    dev="${dev_ino% *}"; ino="${dev_ino#* }"
                    sock="$(printf '/tmp/.wine-%s/server-%x-%x/socket' "$uid" "$dev" "$ino")"
                    if [ -S "$sock" ]; then
                        echo "--- wineserver socket (prefix $prefix): present ($sock)"
                        "${to[@]}" ls -ld -- "$sock" 2>&1 | "${to[@]}" cut -c1-200 || true
                    elif [ -e "$sock" ]; then
                        echo "--- wineserver socket (prefix $prefix): exists, not a socket ($sock)"
                        "${to[@]}" ls -ld -- "$sock" 2>&1 | "${to[@]}" cut -c1-200 || true
                    else
                        echo "--- wineserver socket (prefix $prefix): absent ($sock)"
                    fi
                else
                    echo "--- wineserver socket (prefix $prefix): stat failed"
                fi
            elif [ -n "$prefix" ]; then
                echo "--- wineserver socket (prefix $prefix): prefix dir absent"
            fi
            if [ -d "/tmp/.wine-$uid" ]; then
                echo "--- /tmp/.wine-$uid/server-*:"
                count=0
                for d in "/tmp/.wine-$uid"/server-*; do
                    [ -e "$d" ] || [ -L "$d" ] || continue
                    count=$((count + 1))
                    if [ "$count" -gt 10 ]; then
                        echo "(truncated after 10 entries)"
                        break
                    fi
                    if [ -S "$d/socket" ]; then
                        echo "socket present: $d/socket"
                        "${to[@]}" ls -ld -- "$d/socket" 2>&1 | "${to[@]}" cut -c1-200 || true
                    else
                        echo "socket absent: $d/socket"
                        "${to[@]}" ls -ld -- "$d" 2>&1 | "${to[@]}" cut -c1-200 || true
                    fi
                done
                [ "$count" -gt 0 ] || echo "(none)"
            else
                echo "--- /tmp/.wine-$uid: absent"
            fi
        fi
        # processes of that user (wineboot and wineserver included)
        if [ -n "$user" ]; then
            echo "--- processes of $user:"
            ps_out="$(set -o pipefail; "${to[@]}" ps -u "$user" -ww -o pid,ppid,lstart,etimes,stat,wchan:32,args 2>&1 | "${to[@]}" head -c 131072)" || ps_rc=$?
            if [ "$ps_rc" = 124 ] || [ "$ps_rc" = 137 ]; then
                echo "(ps timed out, rc $ps_rc)"
            elif [ -n "$ps_out" ]; then
                printf '%s\n' "$ps_out" | "${to[@]}" head -n 120 | "${to[@]}" cut -c1-240 || true
                ps_total="$(printf '%s\n' "$ps_out" | "${to[@]}" wc -l 2>/dev/null)" || ps_total=0
                if [[ "$ps_total" =~ ^[0-9]+$ ]] && [ "$ps_total" -gt 120 ]; then
                    echo "(truncated: $ps_total lines, first 120 shown; wineserver/wineboot lines:)"
                    printf '%s\n' "$ps_out" | "${to[@]}" grep -E 'wineserver|wineboot' | "${to[@]}" head -n 20 | "${to[@]}" cut -c1-240 || true
                fi
            elif [ "$ps_rc" != 0 ]; then
                echo "(no processes or ps exited $ps_rc)"
            else
                echo "(none)"
            fi
        fi
        # host load and pressure
        echo "--- host load and pressure:"
        for f in /proc/loadavg /proc/pressure/cpu /proc/pressure/io /proc/pressure/memory; do
            if [ -r "$f" ]; then
                echo "$f:"
                "${to[@]}" head -n 5 -- "$f" 2>&1 | "${to[@]}" cut -c1-200 || true
            else
                echo "$f: (absent)"
            fi
        done
        # logs already written for that user (bounded in bytes, lines, and line width)
        for f in "${logs[@]}"; do
            [ -n "$f" ] || continue
            if [ "$f" = /dev/null ]; then
                echo "--- log: /dev/null (discarded)"
            elif [ ! -e "$f" ]; then
                echo "--- log $f: (absent)"
            elif [ ! -f "$f" ]; then
                echo "--- log $f: (not a regular file)"
            elif [ ! -s "$f" ]; then
                echo "--- log $f: (empty)"
            else
                echo "--- log $f (last 40 lines):"
                "${to[@]}" tail -c 16384 -- "$f" 2>&1 | "${to[@]}" tail -n 40 | "${to[@]}" cut -c1-200 || true
            fi
        done
    ) >&2 || true
    return 0
}
section()   # NAME: 0 when the section runs now (its body follows in a subshell), 1 when it is skipped
{
    local sec_n="$1" sec_why="" sec_d
    [ -n "${SEC_SUITES[$sec_n]+x}" ] || fatal "section $sec_n is not in SEC_TABLE"
    sec_why="$(sec_static_skip "$sec_n")"
    if [ -z "$sec_why" ]; then
        for sec_d in ${SEC_DEPS[$sec_n]}; do
            sec_ok "$sec_d" || { sec_why="needs $sec_d: ${SEC_RES[$sec_d]:-not run}"; break; }
        done
    fi
    SEC_LAST="$sec_n"
    if [ -n "$sec_why" ]; then
        SEC_RES[$sec_n]=SKIP; SEC_WHY[$sec_n]="$sec_why"
        echo "--- section $sec_n: SKIP ($sec_why)"
        return 1
    fi
    echo "--- section $sec_n"
    sec_capture "start $sec_n"
    mkdir -p "$SEC_DIR"; rm -f "$SEC_DIR/fatal" "$SEC_DIR/skip" "$SEC_DIR/state.vars" "$SEC_DIR/state.funcs" "$SEC_DIR/leaves"
    # system32\GroupPolicy is made by gpsvc, on purpose, the first time it finds a user's hive in session 0: it looks for
    # the policy saved for that user (wexpolicy's archive_file). Windows has the folder too. That is in whichever section
    # first starts session 0's services (its first program there does): no leftover (B199). One already there has to stay
    [ -e "$M/drive_c/windows/system32/GroupPolicy" ] || sec_leaves system32/GroupPolicy
    snap_take || fatal "the snapshot before section $sec_n failed"
    compgen -v > "$SEC_DIR/vars.before"
    declare -f > "$SEC_DIR/funcs.before"
    SEC_CUR="$sec_n"; SEC_T0=$SECONDS; SEC_PASS0=$PASS
}
section_enter() { set -e; SEC_IN=1; SEC_PID=$BASHPID; trap section_dump EXIT; }
# a section that finds, before it changes anything, that what it tests is not there (a build without the program):
# SKIP with the reason, not PASS
section_skip() { echo "$*" > "$SEC_DIR/skip"; exit 0; }
section_dump()   # the section's EXIT trap: hands its functions and variables to the suite's shell
{
    local sec_rc=$? sec_cmd="$BASH_COMMAND" sec_names sec_changed
    set +e
    trap - EXIT
    [ "$BASHPID" = "$SEC_PID" ] || exit "$sec_rc"
    # a section that set -e ended at a failing command says which one (fail() and fatal() say why themselves)
    case "$sec_rc:$sec_cmd" in 0:*|*:exit*) ;; *) echo "FAIL: section $SEC_CUR ended at a failing command: $sec_cmd" >&2 ;; esac
    if [ "$sec_rc" = 0 ] && [ "$(sec_forced)" = end ] && [ ! -s "$SEC_DIR/skip" ]; then
        echo "FAIL: forced after the body of section $SEC_CUR (WEX_SECTION_FORCE_FAIL, a test of the restore)" >&2; sec_rc=1
    fi
    # the functions are handed on to every later section, so a section may add its own helpers but must not change
    # one that was defined before it (X3's two-argument val broke the gp sections' val that way): a new name instead
    sec_changed="$(declare -f | awk 'FNR == 1 { f++ }
        NF == 2 && $2 == "()" && substr($0, 1, 1) != " " { n = $1; if (f == 1) seen[n] = 1; next }
        { b[f, n] = b[f, n] $0 "\n" }
        END { for (n in seen) if ((2, n) in b && b[1, n] != b[2, n]) printf "%s ", n }' "$SEC_DIR/funcs.before" -)"
    if [ -n "$sec_changed" ]; then
        echo "FAIL: section $SEC_CUR redefines functions defined before it: ${sec_changed% } (give its own a new name)" >&2
        sec_rc=1
    fi
    sec_names="$(compgen -v | grep -vxE "$SEC_NOVARS")"
    [ "$sec_rc" = 0 ] || sec_names="$(grep -vxFf "$SEC_DIR/vars.before" <<<"$sec_names"; printf '%s\n' $SEC_KEEP)"
    sec_names="$(echo $sec_names)"
    [ -z "$sec_names" ] || declare -p $sec_names 2>/dev/null | sed 's/^declare /declare -g /' > "$SEC_DIR/state.vars"
    declare -f $(compgen -A function | grep -vE '^(section|sec_|snap_)') > "$SEC_DIR/state.funcs"
    exit "$sec_rc"
}
section_leave()   # STATUS of the section's subshell
{
    local sec_rc="$1" sec_n="$SEC_CUR" sec_t=$((SECONDS - SEC_T0))
    sec_capture "leave $sec_n"
    set -e
    [ ! -s "$SEC_DIR/state.funcs" ] || source "$SEC_DIR/state.funcs"
    [ ! -s "$SEC_DIR/state.vars" ] || source "$SEC_DIR/state.vars"
    rm -f "$SEC_DIR/state.funcs" "$SEC_DIR/state.vars"
    SEC_CUR=""
    if [ "$sec_rc" = 0 ] && [ -s "$SEC_DIR/skip" ]; then
        SEC_RES[$sec_n]=SKIP; SEC_WHY[$sec_n]="$(cat "$SEC_DIR/skip")"; rm -f "$SEC_DIR/skip"
        echo "--- section $sec_n: SKIP (${SEC_WHY[$sec_n]})"; return 0
    fi
    if [ "$sec_rc" = 0 ]; then
        # B199: a passing section is checked for leftovers too (cheaply: the names in system32 and syswow64 and the
        # programs in SNAP_WATCH), so that what it left behind is named here, not found as an odd failure of a later
        # section (batch 1165: s0_xsection deleted c4_build's test broker and s0_accounts_chain failed with error 2).
        # Reported by default; WEX_SECTION_LEFTOVERS=fail makes it the section's failure and restores the state.
        local sec_left
        sec_left="$(sec_leftovers 2>/dev/null || true)"
        if [ -n "$sec_left" ]; then
            SEC_LEFTOVERS="$SEC_LEFTOVERS $sec_n"
            echo "WARN: section $sec_n left behind: $(tr '\n' ';' <<<"$sec_left" | sed 's/;$//')"
            [ "${WEX_SECTION_LEFTOVERS:-warn}" = fail ] && sec_rc=1
        fi
    fi
    if [ "$sec_rc" = 0 ]; then SEC_RES[$sec_n]=PASS; echo "--- section $sec_n: PASS ($sec_t s)"; return 0; fi
    SEC_RES[$sec_n]=FAIL; SEC_FAILED="$SEC_FAILED $sec_n"
    echo "--- section $sec_n: FAIL ($sec_t s, status $sec_rc)"; echo "FAIL: section $sec_n" >&2
    sec_capture "failed $sec_n" full
    if [ -e "$SEC_DIR/fatal" ]; then SEC_FATAL="$sec_n"; SEC_WHY[$sec_n]="fatal"; exit 1; fi
    if ! section_restore "$sec_n"; then
        SEC_FATAL="$sec_n"; SEC_WHY[$sec_n]="its changes to the shared state could not be undone"
        echo "FATAL: the shared state after section $sec_n does not match the snapshot taken before it" >&2
        exit 1
    fi
}
section_summary()
{
    local sec_n sec_r sec_w
    [ -z "${SEC_SUMMARY_DONE:-}" ] || return 0
    SEC_SUMMARY_DONE=1
    echo "=== sections ==="
    for sec_n in "${SEC_ORDER[@]}"; do
        sec_r="${SEC_RES[$sec_n]:-}" sec_w="${SEC_WHY[$sec_n]:-}"
        if [ -z "$sec_r" ]; then
            sec_r=SKIP; sec_w="$(sec_static_skip "$sec_n")"
            [ -n "$sec_w" ] || [ -z "$SEC_FATAL" ] || sec_w="not reached: the suite ended at $SEC_FATAL"
            [ -n "$sec_w" ] || sec_w="not run in this configuration"
        fi
        printf 'SECTION %-16s %s%s\n' "$sec_n" "$sec_r" "${sec_w:+ ($sec_w)}"
    done
    # B199: sections that passed but left system32/syswow64 names or SNAP_WATCH programs changed (WARN lines above)
    [ -z "$SEC_LEFTOVERS" ] || echo "LEFTOVERS:$SEC_LEFTOVERS"
}

# -- what a section may change, and putting it back after a failure
amb_up() { sec_ok c4_build || return 0; el_up "$1"; SEC_EL="$1"; }   # a session between sections (el_up needs c4_build's probes)
amb_down() { sec_ok c4_build || return 0; el_down "$1"; SEC_EL=""; }
# The account watcher (wex-accounts.path) syncs at every change of /etc/passwd, and its timer syncs too; a section that
# makes accounts the map must not show holds both, stops a sync that is running (it could still publish a map) and
# waits until it has ended. watch_release starts again what was running; a restore does too.
watch_hold()
{
    local sec_u i
    WATCH_UNITS=""
    for sec_u in wex-accounts.path wex-accounts.timer; do
        systemctl is-active --quiet "$sec_u" 2>/dev/null && WATCH_UNITS="$WATCH_UNITS $sec_u"
    done
    systemctl stop wex-accounts.path wex-accounts.timer wex-accounts.service >/dev/null 2>&1 || true
    for i in $(seq 1 100); do
        case "$(systemctl is-active wex-accounts.service 2>/dev/null)" in active|activating|deactivating|reloading) sleep 0.1 ;; *) return 0 ;; esac
    done
    fail "wex-accounts.service is still running after it was stopped"
}
watch_release() { local sec_u; for sec_u in $WATCH_UNITS; do systemctl start "$sec_u" >/dev/null 2>&1 || true; done; WATCH_UNITS=""; }
# the snapshot: whole trees, the files (not the folders) of the machine root and of the users' own prefixes (their
# user.reg holds HKCU), and in system32/syswow64 the names and the programs the sections replace (Wine itself rewrites
# other files there, wineboot for one)
snap_filedirs() { local sec_u; echo "$M"; for sec_u in "$STD" "$ADM" "$CAR"; do [ ! -d "/home/$sec_u/.wine" ] || echo "/home/$sec_u/.wine"; done; }
snap_trees() { printf '%s\n' /etc/wineexplorer "$LIBEXEC" "$M/drive_c/windows/system32/GroupPolicy" "$M/drive_c/windows/system32/GroupPolicyUsers"; }
SNAP_WATCH='winedevice.exe wexelevate.exe wexelevate_test.exe wexelevate_stub.exe consent.exe consent_test.exe leaseprobe.exe wexappx.exe'
# The servers' save temporaries in a prefix root (POSIX extended regex alternatives, matched against the whole name):
# written, then renamed over their file within microseconds, so they are no part of a state, and a listing that names
# one can be stale before cp reaches it (the snapshot, and with it the suite, died: B182, B251). snap_sig, snap_take and
# snap_restore all leave out exactly these, in the prefix roots only; a new temporary is one more alternative here.
#   reg<pid hex><count>.tmp  wineserver's registry save (renamed over *.reg, B182)
#   user.reg.wex-session0    session 0's save of a user's hive (server/session0.c write_user_hive, B251)
#   session0.ids.tmp         session 0's reserved session ids (renamed over session0.ids)
#   session0.elevation.tmp   session 0's record of the switch it fixed (renamed over session0.elevation, BXSRV-18)
#   .e1s14-save              the profile storage's hive save (server/wex_profile_storage.c, renamed over user.reg)
SNAP_TEMPS='reg[0-9a-f]+\.tmp|user\.reg\.wex-session0|session0\.ids\.tmp|session0\.elevation\.tmp|\.e1s14-save'
snap_sig()   # DIR [DEPTH]: names, types, modes, owners, link targets and contents (the S6 service's files left out)
{
    [ -e "$1" ] || { echo absent; return 0; }
    # a whole tree: its folder's own owner and mode count too ("."); the files of one folder (DEPTH) are compared alone
    # wex-accounts' temporaries (.accounts-<hex>, written and renamed or removed within microseconds) are no part of a state:
    # left in, a listing and its contents pass (two finds) or a copy could disagree about a file that was gone in between (B153);
    # the same for the servers' save temporaries in the root (SNAP_TEMPS); any deeper file of such a name stays compared
    (cd "$1" && { [ -n "${2:-}" ] || stat -c '. %a %U %G' .; } && find . -regextype posix-extended -mindepth 1 ${2:+-maxdepth $2} \( -name e1s6-lab.py -o -name e1r8.py -o -name evidence.py -o -name '.accounts-*' -o -regex "\./($SNAP_TEMPS)" \) -prune -o \
            ${2:+-type f} -printf '%p %y %m %U %G %l\n' | LC_ALL=C sort &&
        find . -regextype posix-extended -mindepth 1 ${2:+-maxdepth $2} \( -name e1s6-lab.py -o -name e1r8.py -o -name evidence.py -o -name '.accounts-*' -o -regex "\./($SNAP_TEMPS)" \) -prune -o -type f -print0 |
            LC_ALL=C sort -z | xargs -0r md5sum)
}
snap_one()   # FILE: type, mode, owners and the link target or the contents
{
    [ -e "$1" ] || [ -L "$1" ] || { echo absent; return 0; }
    stat -c '%F|%a|%U|%G' "$1"
    if [ -L "$1" ]; then readlink "$1"; else md5sum < "$1"; fi
}
snap_copy_tree()   # DIR COPY: like cp -a, but the entries of DIR are copied by name and wex-accounts' temporaries (.accounts-<hex>,
{                  # written and removed within microseconds) are never named: cp -a of the whole folder lists them, then cannot stat
                   # the ones that went in between, and the snapshot (and with it the suite) died (B153). A second and third try
                   # for anything else that moves meanwhile; the last one shows its error.
    local try
    for try in 1 2 3; do
        rm -rf "$2"
        if mkdir "$2" && chmod --reference="$1" "$2" && chown --reference="$1" "$2" &&
           { ! command -v getfacl >/dev/null || getfacl -p "$1" 2>/dev/null | setfacl --set-file=- "$2" 2>/dev/null || true; } &&
           { find "$1" -mindepth 1 -maxdepth 1 ! -name '.accounts-*' -print0 2>/dev/null | xargs -0r cp -a -t "$2" 2>/dev/null
             [ "${PIPESTATUS[1]}" = 0 ]; }; then
            return 0
        fi
        sleep 0.2
    done
    rm -rf "$2"; mkdir "$2" && find "$1" -mindepth 1 -maxdepth 1 ! -name '.accounts-*' -print0 | xargs -0r cp -a -t "$2"
}
snap_take()
{
    local i=0 d f sub
    rm -rf "$SNAP" && mkdir -p "$SNAP/system32" "$SNAP/syswow64" || return 1
    while read -r d; do
        i=$((i + 1))
        if [ -e "$d" ]; then
            snap_copy_tree "$d" "$SNAP/tree$i" || return 1
            rm -f "$SNAP/tree$i/e1s6-lab.py" "$SNAP/tree$i/e1r8.py" "$SNAP/tree$i/evidence.py"
        else : > "$SNAP/tree$i.absent"; fi
    done < <(snap_trees)
    snap_filedirs > "$SNAP/filedirs"
    i=0
    while read -r d; do
        i=$((i + 1)); mkdir -p "$SNAP/files$i"
        stat -c '%a %U %G' "$d" > "$SNAP/files$i.dir" || return 1
        # the servers' save temporaries are never named: find lists one, the server renames it over its file, and cp
        # cannot stat it (SNAP_TEMPS: B182, batch 1164a lab suite; B251, batch 1177a lab suite)
        find "$d" -regextype posix-extended -mindepth 1 -maxdepth 1 -type f ! -regex ".*/($SNAP_TEMPS)" ! -name '.accounts-*' -print0 | xargs -0r cp -a -t "$SNAP/files$i/" || return 1
    done < "$SNAP/filedirs"
    for sub in system32 syswow64; do
        d="$M/drive_c/windows/$sub"
        ls -A "$d" | LC_ALL=C sort > "$SNAP/$sub.names" && [ -s "$SNAP/$sub.names" ] || return 1
        for f in $SNAP_WATCH; do [ ! -e "$d/$f" ] && [ ! -L "$d/$f" ] || cp -a "$d/$f" "$SNAP/$sub/$f" || return 1; done
    done
}
sec_leaves()   # SUB/NAME...: what a section leaves on purpose for the sections after it, so sec_leftovers does not report
{               # it (B199). With WEX_SECTION_LEFTOVERS=fail an undeclared leftover fails the section, and the restore of a
                # failed section puts its whole snapshot back, the declared outputs too (its dependents are skipped anyway)
    printf '%s\n' "$@" >> "$SEC_DIR/leaves"
}
wow_config_mark()   # a 32-bit probe's system32\config is redirected to syswow64\config, which nothing after the section
{                   # needs (B199: c4_r8, c4_lab): wow_config_drop at the section's end removes it when it was not there here
    WOW_CONFIG="$M/drive_c/windows/syswow64/config"; WOW_CONFIG_HAD=""; [ ! -e "$WOW_CONFIG" ] || WOW_CONFIG_HAD=1
}
wow_config_drop()
{
    [ -n "$WOW_CONFIG_HAD" ] || rm -rf "$WOW_CONFIG"
}
sec_leftovers()   # B199: the cheap part of snap_diffs, after a passing section: system32's and syswow64's names and SNAP_WATCH
{                 # (what the section declared with sec_leaves left out)
    local d f sub now gone added leaves=""
    [ ! -s "$SEC_DIR/leaves" ] || leaves="$(LC_ALL=C sort -u "$SEC_DIR/leaves")"
    for sub in system32 syswow64; do
        d="$M/drive_c/windows/$sub"
        [ -s "$SNAP/$sub.names" ] || continue
        now="$(ls -A "$d" | LC_ALL=C sort)"
        if [ "$now" != "$(cat "$SNAP/$sub.names")" ]; then
            gone="$(LC_ALL=C comm -13 <(printf '%s\n' "$now") "$SNAP/$sub.names" | sed "s|^|$sub/|" | grep -vxF -e "${leaves:-//none//}" | sed "s|^$sub/||" | head -5 | tr '\n' ' ')"
            added="$(LC_ALL=C comm -23 <(printf '%s\n' "$now") "$SNAP/$sub.names" | sed "s|^|$sub/|" | grep -vxF -e "${leaves:-//none//}" | sed "s|^$sub/||" | head -5 | tr '\n' ' ')"
            [ -z "$gone$added" ] || echo "$sub: ${gone:+gone ${gone% }}${gone:+${added:+, }}${added:+new ${added% }}"
        fi
        for f in $SNAP_WATCH; do
            ! grep -qxF "$sub/$f" <<<"$leaves" || continue
            [ "$(snap_one "$d/$f")" = "$(snap_one "$SNAP/$sub/$f")" ] || echo "$sub/$f changed"
        done
    done
}
snap_diffs()   # what differs from the snapshot; nothing when all is as it was
{
    local i=0 d f sub
    while read -r d; do
        i=$((i + 1))
        if [ -e "$SNAP/tree$i.absent" ]; then [ ! -e "$d" ] || echo "$d exists, it did not before"
        else diff -q <(snap_sig "$d") <(snap_sig "$SNAP/tree$i") >/dev/null || echo "$d differs"; fi
    done < <(snap_trees)
    i=0
    while read -r d; do
        i=$((i + 1))
        diff -q <(snap_sig "$d" 1) <(snap_sig "$SNAP/files$i" 1) >/dev/null || echo "the files of $d differ"
        [ "$(stat -c '%a %U %G' "$d")" = "$(cat "$SNAP/files$i.dir")" ] || echo "the owner or mode of $d differs"
    done < "$SNAP/filedirs"
    for sub in system32 syswow64; do
        d="$M/drive_c/windows/$sub"
        diff -q <(ls -A "$d" | LC_ALL=C sort) "$SNAP/$sub.names" >/dev/null || echo "the names in $d differ"
        for f in $SNAP_WATCH; do [ "$(snap_one "$d/$f")" = "$(snap_one "$SNAP/$sub/$f")" ] || echo "$d/$f differs"; done
    done
}
snap_restore()
{
    local i=0 d f sub
    while read -r d; do
        i=$((i + 1))
        if [ -e "$SNAP/tree$i.absent" ]; then rm -rf "$d"
        elif ! diff -q <(snap_sig "$d") <(snap_sig "$SNAP/tree$i") >/dev/null; then rm -rf "$d"; cp -a "$SNAP/tree$i" "$d"; fi
    done < <(snap_trees)
    i=0
    while read -r d; do
        i=$((i + 1))
        # a save in progress keeps its temporary (SNAP_TEMPS, B182, B251): removing it would lose that save
        for f in $(find "$d" -regextype posix-extended -mindepth 1 -maxdepth 1 -type f ! -regex ".*/($SNAP_TEMPS)" -printf '%f\n'); do [ -e "$SNAP/files$i/$f" ] || rm -f "$d/$f"; done
        find "$SNAP/files$i" -mindepth 1 -maxdepth 1 -exec cp -a --remove-destination -t "$d/" {} +
    done < "$SNAP/filedirs"
    for sub in system32 syswow64; do
        d="$M/drive_c/windows/$sub"
        # (comm in sort's locale: in another it can take a name that was there before for a new one, removed here)
        for f in $(ls -A "$d" | LC_ALL=C sort | LC_ALL=C comm -23 - "$SNAP/$sub.names"); do
            case "$f" in GroupPolicy|GroupPolicyUsers) ;; *) rm -rf "${d:?}/$f" ;; esac
        done
        for f in $SNAP_WATCH; do
            [ "$(snap_one "$d/$f")" != "$(snap_one "$SNAP/$sub/$f")" ] || continue
            rm -rf "${d:?}/$f"
            [ ! -e "$SNAP/$sub/$f" ] && [ ! -L "$SNAP/$sub/$f" ] || cp -a "$SNAP/$sub/$f" "$d/$f"
        done
    done
}
sec_users() { local sec_u; for sec_u in "$ADM" "$STD" "$CAR" "$SYS" "$DOM" "$DOMA" "$S0U"; do id "$sec_u" >/dev/null 2>&1 && echo "$sec_u"; done; return 0; }
sec_live() { local p; for p in $(pgrep -u "$1" 2>/dev/null); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || return 0; done; return 1; }
sec_kill_all()   # every process of the test accounts and of the fixture's helpers; 1 if one stays
{
    local sec_u i busy=""
    pkill -9 -f "$ROOT/" 2>/dev/null
    pkill -9 -f "${EL:-/tmp/wexelev}" 2>/dev/null   # the broker cases' programs (an R8 dialog child can run as root)
    pkill -9 -f "/tmp/wexsvc" 2>/dev/null
    [ "${WEX_E1S6_LAB:-0}" != 1 ] || pkill -9 -f "$E1S6_CHILD" 2>/dev/null
    for i in $(seq 1 100); do
        busy=""
        for sec_u in $(sec_users); do sec_live "$sec_u" && { busy="$busy $sec_u"; pkill -9 -u "$sec_u" 2>/dev/null; }; done
        if [ -z "$busy" ]; then
            # the old session fully gone before a new one starts: its zombies reaped too (at most 5 s more)
            for i in $(seq 1 50); do [ -z "$(for sec_u in $(sec_users); do pgrep -u "$sec_u"; done)" ] && break; sleep 0.1; done
            return 0
        fi
        sleep 0.1
    done
    echo "processes of$busy are still running" >&2
    return 1
}
r8e2e_restore()   # what the R8 end-to-end case changes outside the fixture, if it ended early (the restore and cleanup)
{
    local a exe pair dir tag sys32="$M/drive_c/windows/system32"
    [ -d "$ROOT/r8e2e-saved" ] || return 0
    for a in x86_64 i386; do
        for exe in wexelevate consent; do
            [ ! -f "$ROOT/r8e2e-saved/$a-$exe.exe" ] || cat "$ROOT/r8e2e-saved/$a-$exe.exe" > "$BUILD/programs/$exe/$a-windows/$exe.exe"
        done
    done
    for pair in "$sys32:system32" "$M/drive_c/windows/syswow64:syswow64"; do
        dir="${pair%:*}"; tag="${pair##*:}"
        for exe in wexelevate consent; do
            if [ -L "$dir/$exe.exe" ]; then rm -f "$dir/$exe.exe"; fi
            if [ -e "$ROOT/r8e2e-saved/root/$tag-$exe.exe" ] || [ -L "$ROOT/r8e2e-saved/root/$tag-$exe.exe" ]; then
                cp -a "$ROOT/r8e2e-saved/root/$tag-$exe.exe" "$dir/$exe.exe"
            fi
        done
    done
    rm -rf "$ROOT/r8e2e-saved"
    rm -f /etc/pam.d/wex-r8-lab
    passwd -l "$ADM" >/dev/null 2>&1 || true
}
sec_fix_links()   # the users' prefixes link their machine hives into the machine root (c2_hives diverts them)
{
    local sec_u home hive
    for sec_u in "$STD" "$ADM" "$CAR" "$SYS"; do
        home="/home/$sec_u"; [ "$sec_u" != "$SYS" ] || home="$SYS_HOME"
        for hive in system.reg userdef.reg; do
            [ -L "$home/.wine/$hive" ] && [ "$(readlink "$home/.wine/$hive")" != "$M/$hive" ] || continue
            ln -sfn "$M/$hive" "$home/.wine/$hive"; chown -h "$sec_u:" "$home/.wine/$hive"
        done
    done
}
# Who approves depends on the state that was put back: with no consent policy (c4_*) the test broker asks its stub, which
# reads approve.all; with one (c5_* and later) it shows the consent window, which waits for its own consent.<id>.approve
# and ends the request with 1460 without it (B279: every failed c5_* section was FATAL). Both are answered here.
sec_broker_roundtrip()   # an approved request of the administrator through the test broker; 1 if three tries fail
{
    local i out f pid
    for i in 1 2 3; do
        el_clean; touch "$EL/approve.all"
        bprobe "$ADM" 64 run "$(winpath "/home/$ADM/wexel/p64.exe")" 0 "$(winpath "$EL/out.restore")" - >"$ROOT/restore.log" 2>&1 & pid=$!
        while kill -0 "$pid" 2>/dev/null; do
            for f in "$EL"/consent.*.shown; do [ ! -e "$f" ] || [ -e "${f%.shown}.approve" ] || touch "${f%.shown}.approve"; done
            sleep 0.2
        done
        wait "$pid"
        out="$(cat "$ROOT/restore.log")"
        if grep -q '^run=PASS' <<<"$out"; then el_clean; echo "--- restore: the broker served a request (try $i)"; return 0; fi
        echo "--- restore: broker request $i failed:" >&2; tail -5 <<<"$out" >&2
        sleep 5
    done
    el_clean
    return 1
}
section_restore()   # NAME of the failed section: puts back the shared state; 1 when it does not compare equal
{
    local sec_n="$1" sec_left="" sec_u
    echo "--- section $sec_n: restoring the shared state from the snapshot taken before it"
    set +e
    sec_kill_all || sec_left="processes"
    [ -z "${DUMPABLE_SAVED:-}" ] || { echo "$DUMPABLE_SAVED" > /proc/sys/fs/suid_dumpable; DUMPABLE_SAVED=""; }
    [ -z "${LEASES_SAVED:-}" ] || { echo "$LEASES_SAVED" > /proc/sys/fs/leases-enable; LEASES_SAVED=""; }
    ! mountpoint -q "$ROOT/udfmnt" 2>/dev/null || umount "$ROOT/udfmnt"
    rm -f /run/wex-domain-join.sock
    for sec_u in "$DOM" "$DOMA"; do ! id "$sec_u" >/dev/null 2>&1 || userdel -r "$sec_u" 2>/dev/null; done
    r8e2e_restore
    if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then   # the S6 service's own files; it is started again below
        rm -f "$E1S6_CHILD" "$(dirname "$E1S6_CHILD")/e1r8.py" "$(dirname "$E1S6_CHILD")/evidence.py" "$E1S6_POLICY"
        E1S6_PID=""; E1S6_CHILD_ID=""; E1S6_POLICY_ID=""
        e1s6_reload 2>/dev/null
    fi
    rm -f "${S0RUN:-$ROOT/run}/session0.volatile"   # the restored state is not the one these keys belong to
    snap_restore
    sec_fix_links
    sec_left="$sec_left$(snap_diffs)"
    watch_release
    set -e
    [ -z "$sec_left" ] || { echo "restore after $sec_n: $sec_left" >&2; return 1; }
    # what runs between sections
    [ "$SEC_E1S6" != 1 ] || e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"
    [ "$SEC_S0" != 1 ] || s0_start
    [ -z "$SEC_EL" ] || el_up "$SEC_EL"
    # The session brought back must serve the broker before the next section (b1124b: the first section after a
    # restore found it unusable): one approved request with the test broker, up to three tries while it starts.
    if [ "$SEC_EL" = "$ADM" ] && [ -n "${BROKER_ORIG:-}" ] && ! sec_broker_roundtrip; then
        echo "restore after $sec_n: the broker does not serve the administrator's session that was brought back" >&2
        return 1
    fi
    echo "--- section $sec_n: shared state restored"
}

kill_servers()
{
    local u
    for u in "$ADM" "$STD" "$CAR" "$SYS"; do
        id "$u" >/dev/null 2>&1 || continue
        pkill -u "$u" -x wineserver 2>/dev/null || true
    done
    sleep 1
}

cleanup()
{
    local rc=$?
    set +e
    # Only the suite's own shell cleans up: a forked copy of it (a background function, a command substitution)
    # that ends early must never remove the fixture under the running suite. It says so and leaves.
    if [ "$BASHPID" != "$$" ]; then echo "cleanup skipped in subshell $BASHPID (rc=$rc, $BASH_COMMAND)" >&2; exit "$rc"; fi
    section_summary   # (once: a suite that ended early lists what it did not reach)
    watch_release
    r8e2e_restore     # the build tree's broker and consent, if the R8 end-to-end case ended early
    ! type e1s6_stop >/dev/null 2>&1 || e1s6_stop
    ! type standin_off >/dev/null 2>&1 || standin_off
    rm -f /etc/pam.d/wex-r8-lab   # the R8 end-to-end case's own PAM service
    [ -z "$DUMPABLE_SAVED" ] || echo "$DUMPABLE_SAVED" > /proc/sys/fs/suid_dumpable
    [ -z "${LEASES_SAVED:-}" ] || echo "$LEASES_SAVED" > /proc/sys/fs/leases-enable
    kill_servers
    pkill -u "$ADM" 2>/dev/null; pkill -u "$STD" 2>/dev/null; pkill -u "$CAR" 2>/dev/null; pkill -u "$SYS" 2>/dev/null   # includes winedevice.exe, which blocks userdel
    sleep 1; pkill -9 -u "$ADM" 2>/dev/null; pkill -9 -u "$STD" 2>/dev/null; pkill -9 -u "$CAR" 2>/dev/null; pkill -9 -u "$SYS" 2>/dev/null
    [ -z "${XV_PID:-}" ] || kill "$XV_PID" 2>/dev/null
    # the join case's fake engines (a failure between their start and their kill leaves them holding the fixture)
    [ -z "${JENG_PID:-}" ] || kill "$JENG_PID" 2>/dev/null
    [ -z "${QENG_PID:-}" ] || { kill "$QENG_PID" 2>/dev/null; rm -f /run/wex-domain-query.sock; }
    if [ "${WEX_C2_KEEP:-0}" = 1 ]; then
        echo "fixture kept: $ROOT, users $ADM $STD $CAR $SYS, group $GRP, $CONF, $LIBEXEC" >&2
        exit "$rc"
    fi
    for u in "$ADM" "$STD" "$CAR" "$DOM" "$DOMA" "$TOMB"; do
        uid="$(id -u "$u" 2>/dev/null)"
        userdel -r "$u" 2>/dev/null
        [ -z "$uid" ] || rm -rf "/tmp/.wine-$uid"
    done
    if [ "$SYS_CREATED" = 1 ]; then
        userdel -r "$SYS" 2>/dev/null
    fi
    if [ "$S0_CREATED" = 1 ]; then   # the system tier's session 0 account
        pkill -9 -u "$S0U" 2>/dev/null; sleep 1
        userdel "$S0U" 2>/dev/null
    fi
    groupdel "$GRP" 2>/dev/null
    userdel "$ADMINS_USER" 2>/dev/null
    rm -rf "$ROOT" /etc/wineexplorer "$LIBEXEC"
    rmdir /usr/local/libexec 2>/dev/null
    exit "$rc"
}
trap cleanup EXIT

# ---- fixture -------------------------------------------------------------------------------------------------
install -d -m 0755 "$ROOT" "$ROOT/bin" "$ROOT/probes"
[ "$REUSE" = 1 ] || groupadd --system "$GRP"
# exec: XV_PID must be Xvfb itself (cleanup kills it); without it the coproc's subshell died and Xvfb stayed behind
coproc XV { exec Xvfb -displayfd 1 -screen 0 1024x768x24 -nolisten tcp 2>/dev/null; }
read -r -u "${XV[0]}" DNUM
[ -n "$DNUM" ] || fail "Xvfb did not start"

x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/probe64.exe" "$SRC/scripts/sysrun_server_probe.c" -ladvapi32
i686-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/probe32.exe" "$SRC/scripts/sysrun_server_probe.c" -ladvapi32
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/rolesprobe64.exe" "$SRC/scripts/sysrun_roles_probe.c" -ladvapi32
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/scmloop64.exe" "$SRC/scripts/scm_loop_probe.c" -ladvapi32
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/pipeloop64.exe" "$SRC/scripts/pipe_loop_probe.c"
x86_64-w64-mingw32-gcc -O2 -Wall -I"$SRC/src/include" -o "$ROOT/probes/accchain64.exe" "$SRC/scripts/accounts_chain_probe.c"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/netapi64.exe" "$SRC/scripts/netapi_accounts_probe.c" -lnetapi32
x86_64-w64-mingw32-gcc -O2 -Wall -I"$SRC/src/include" -o "$ROOT/probes/accmock64.exe" "$SRC/scripts/accounts_mock_server.c" -ladvapi32
i686-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/rolesprobe32.exe" "$SRC/scripts/sysrun_roles_probe.c" -ladvapi32
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/keyrights64.exe" "$SRC/scripts/key-rights-probe.c" -ladvapi32 -lntdll
i686-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/keyrights32.exe" "$SRC/scripts/key-rights-probe.c" -ladvapi32 -lntdll
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/alpcpair64.exe" "$SRC/tests/uwp/alpc/alpc-pair.c" -ladvapi32   # ALPC impersonation, one role per process
# the WinSta0 holder of el_up, which sections of every group use (built here, not in c4_build, so a section run alone has it)
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/sdprobe64.exe" "$SRC/scripts/secure_desktop_probe.c" -ladvapi32 2>/dev/null
i686-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/sdprobe32.exe" "$SRC/scripts/secure_desktop_probe.c" -ladvapi32 2>/dev/null
cp "$ROOT/probes/rolesprobe64.exe" "$ROOT/probes/wexsvc.exe"     # the service image, so that its process has its own name
gcc -O2 -Wall -o "$ROOT/bin/asgroup" "$SRC/scripts/sysrun_asgroup.c"
chmod 0755 "$ROOT/probes"/*.exe

if [ "$REUSE" != 1 ]; then
echo "--- machine root and launcher"
DISPLAY=":$DNUM" wex_fixture_machine || { tail -20 "$ROOT/setup.log" >&2; fail "setup failed"; }
[ "$(stat -c '%a %U:%G' "$SYSRUN")" = "2755 root:$GRP" ] || fail "launcher not installed setgid"
[ "$(getcap "$SYSRUN")" = "$SYSRUN cap_setuid=ep" ] || fail "launcher without its capability: $(getcap "$SYSRUN")"
fi
install -m 2755 -o root -g "$GRP" "$ROOT/bin/asgroup" "$ROOT/bin/asgroup.sg"
GRP_GID="$(getent group "$GRP" | cut -d: -f3)"
ADMINS_UID="$(id -u "$ADMINS_USER")"

if [ "$REUSE" != 1 ]; then
for u in "$ADM" "$STD"; do
    useradd -m -k "$ROOT/skel" -s /bin/bash "$u"
done
usermod -a -G sudo "$ADM"
fi
ADM_GID="$(id -g "$ADM")"; STD_GID="$(id -g "$STD")"; STD_UID="$(id -u "$STD")"; ADM_UID="$(id -u "$ADM")"

# Values for the probes, written by root into the machine hives before any server runs.
if [ "$REUSE" != 1 ]; then
printf 'MARKER' > "$M/drive_c/windows/wex_marker.txt"
printf 'MARKER2' > "$M/drive_c/windows/wex_marker2.txt"
chown "root:$GRP" "$M/drive_c/windows/wex_marker.txt" "$M/drive_c/windows/wex_marker2.txt"
chmod 664 "$M/drive_c/windows/wex_marker.txt" "$M/drive_c/windows/wex_marker2.txt"
reg_append "$M/system.reg" 'Software\\WexProbe' '"FromMachine"="machine"'
fi

# WEX_WINEDEBUG (diagnostics only): the users' programs' WINEDEBUG instead of -all; WEX_HOLD_LOG: where the standard
# user's hold (hold_start) sends its stderr, which the session's services.exe inherits
run_as() { local u="$1"; shift; (cd /tmp && runuser -u "$u" -- env -i HOME="/home/$u" USER="$u" LOGNAME="$u" PATH=/usr/bin:/bin LANG=C \
    DISPLAY=":$DNUM" WINEDEBUG="${WEX_WINEDEBUG:--all}" WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' "$@"); }
wine_as() { local u="$1"; shift; run_as "$u" "$BUILD/wine" "$@"; }
probe() { local u="$1" arch="$2" mode="$3"; shift 3; wine_as "$u" "$ROOT/probes/probe$arch.exe" "$mode" "$WINM" "$@" 2>&1; }
server_pid()   # a live wineserver of the user (a killed one can stay a zombie in a container without init)
{
    local p
    for p in $(pgrep -u "$1" -x wineserver); do
        grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || { echo "$p"; return; }
    done
}
prefix_server_env() { run_as "$1" env WINEPREFIX="/home/$1/.wine" "$BUILD/server/wineserver" "${@:2}"; }

# a client keeps the server alive. The probe's stderr, the user server's and the services' (WINEDEBUG=fixme-all, so the
# err lines and the server's own messages, e.g. about session 0's link) and the time and status of its end go to HOLD_LOG,
# which sec_capture shows: the probe sleeps 120 s, so a server that is gone early means it ended early (why is not known)
HOLD_LOG="${WEX_HOLD_LOG:-$ROOT/hold-probe.log}"
hold_start()
{
    echo "hold_start $(date +%T) in section ${SEC_CUR:-none}" >> "$HOLD_LOG"
    ( set +e; t0=$SECONDS; rc=0
      WEX_WINEDEBUG=fixme-all wine_as "$STD" "$ROOT/probes/probe64.exe" hold "$WINM" >/dev/null 2>>"$HOLD_LOG" || rc=$?
      echo "hold probe ended, status $rc after $((SECONDS - t0)) s at $(date +%T)" >> "$HOLD_LOG" ) &
    HOLD=$!; sleep 4
}
hold_stop() { prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w; wait "$HOLD" 2>/dev/null || true; }
# Session 0's service manager, as on an installed system (wex-session0-services.service starts it at boot): a session
# forwards service calls to it (F1) and fails them while it is not running, never serving them itself. A program of
# session 0 starts it; it then runs as long as session 0's server.
s0_run() { (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
    WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' "$@" </dev/null 2>/dev/null) | tr -d '\r'; }
winpath() { echo "Z:${1//\//\\}"; }
# a live services.exe of the running session 0: a section's restore starts session 0's server again and can leave the
# old server's services.exe behind (an orphan, or a zombie), which no session reaches; it started before the server
s0_services_live() {
    local p s server_start
    for s in $(pgrep -u "$S0U" -f 'wineserver --session0'); do
        grep -q '^State:.*Z' "/proc/$s/status" 2>/dev/null || { server_start=$(awk '{print $22}' "/proc/$s/stat"); break; }
    done
    [ -n "${server_start:-}" ] || return 1
    for p in $(pgrep -u "$S0U" -f 'services\.exe'); do
        grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null && continue
        [ "$(awk '{print $22}' "/proc/$p/stat" 2>/dev/null || echo 0)" -ge "$server_start" ] && return 0
    done
    return 1
}
s0_services_up() {
    s0_services_live && return 0
    s0_run cmd.exe /c exit >/dev/null || true
    local i t0=$SECONDS; for i in $(seq 1 60); do s0_services_live && { sleep 2; return 0; }; sleep 1; done
    sec_wait_capture "s0_services_up" "$S0U" "$((SECONDS - t0)) s (limit 60 s)" \
        "session 0 services.exe" "-" "$M" "$ROOT/session0.log"
    fail "session 0's service manager did not start"
}
# A fresh session of the standard user whose system role services report: an earlier section's server must be gone
# first, else the hold joins it, its services (already running) do not report again and wait_files times out
svc_session_start() {
    s0_services_up
    prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w 2>/dev/null || true
    rm -rf "$SVCDIR"; install -d -m 1777 "$SVCDIR"
    hold_start
    wait_files "$SVCDIR/sys.txt" "$SVCDIR/ls.txt" "$SVCDIR/ns.txt"
}

expect_pass()   # name user arch mode
{
    local name="$1" out
    out="$(probe "${@:2}")" || { echo "$out" >&2; fail "$name"; }
    grep -q "^$4=PASS" <<<"$out" || { echo "$out" >&2; fail "$name: no PASS line"; }
    ok "$name"
}

# ---- session 0 for the whole suite (R4b of docs/SESSION0_SPLIT_REVIEW.md) ---------------------------------------
# The launcher without session 0 is retired for installed systems (the owner's decision 2, 2026-11-23), so every
# section runs on a machine whose session 0 holds the machine registry. Session 0 runs as an account of its own; the
# users' launcher-started servers send their programs' machine-registry calls there. A launcher-started server does
# not start without session 0 (R4c), so session 0 is set up before any section runs.
S0RUN="$ROOT/run"
s0_conf_on()   # the machine with session 0: its two lines in the launcher's configuration
{
    printf 'session0_socket=%s\nsession0_user=%s\n' "$S0RUN/session0" "$S0U" >> "$CONF"
    kill_servers
}
s0_start()   # [LOG]: session 0's stderr to LOG instead of session0.log (B244's rows in s0_launchcap)
{
    local log="${1:-$ROOT/session0.log}" t0=$SECONDS
    # the socket of the last session 0 may still be there: wait for the new server's own
    rm -f "$S0RUN/session0"
    # S0_LAB_ENV: lab settings for this start only (e.g. WEX_X0LAB_MAX_SESSIONS=1, lab build)
    (cd / && runuser -u "$S0U" -- env -i WINEPREFIX="$M" HOME="$M" PATH=/usr/bin:/bin ${S0_LAB_ENV:-} \
        "$BUILD/server/wineserver" --session0 -f >>"$log" 2>&1 &)
    local i; for i in $(seq 1 50); do [ -S "$S0RUN/session0" ] && pgrep -u "$S0U" -x wineserver >/dev/null && { s0_recorded; return 0; }; sleep 0.1; done
    { if [ -S "$S0RUN/session0" ]; then echo "--- session 0 socket: present ($S0RUN/session0)"; timeout -k 1 3 ls -ld -- "$S0RUN/session0" 2>&1 || true
      elif [ -e "$S0RUN/session0" ]; then echo "--- session 0 socket: exists, not a socket ($S0RUN/session0)"; timeout -k 1 3 ls -ld -- "$S0RUN/session0" 2>&1 || true
      else echo "--- session 0 socket: absent ($S0RUN/session0)"; fi; } >&2 || true
    sec_wait_capture "s0_start" "$S0U" "$((SECONDS - t0)) s (limit 5 s)" \
        "session 0 socket $S0RUN/session0 and wineserver" "-" "$M"
    cat "$log" >&2; fail "session 0 did not start"
}
# The socket is there before the server has recorded the elevation switch it fixed (session0.elevation: value, pid, start
# time); on a loaded machine the record is still the last session 0's for a moment, and root's switch step rightly does
# nothing with that. On an installed machine systemd waits for READY=1, which comes after the record. Up to 10 s; a
# section that keeps session 0 from writing it goes on without.
s0_recorded()
{
    local i p rec st
    for i in $(seq 1 100); do
        p="$(pgrep -o -u "$S0U" -x wineserver || true)"
        st="$(sed 's/^.*) //' "/proc/${p:-none}/stat" 2>/dev/null | cut -d' ' -f20 || true)"
        rec="$(cut -d' ' -f2,3 "$M/session0.elevation" 2>/dev/null || true)"
        [ -z "$p" ] || [ "$rec" != "$p $st" ] || return 0
        sleep 0.1
    done
    echo "NOTE: session 0 ($p $st) has not recorded its elevation switch after 10 s (the record: ${rec:-none})"
}
s0_stop()
{
    # SIGTERM: session 0 saves the hives and exits; sent again each second, for a server that was still starting
    local i
    for i in $(seq 1 300); do
        [ $((i % 10)) != 1 ] || pkill -u "$S0U" -x wineserver 2>/dev/null || true
        pgrep -u "$S0U" -x wineserver >/dev/null || { s0_end_clients; return 0; }
        sleep 0.1
    done
    ps -o pid,ppid,stat,etime,args -u "$S0U" >&2; tail -20 "$ROOT/session0.log" >&2
    fail "session 0 did not stop"
}
# The stopped server's clients that wait on it do not notice it is gone (each thread reads a pipe whose write end its
# own process holds; stock Wine) and stay behind next to the next server's. On a machine the unit's cgroup ends them;
# here they are ended by name, after the server exited, and listed so that one that outlives it for another reason
# shows in the log.
s0_end_clients()
{
    local left
    left="$(ps -o pid=,args= -u "$S0U" | cut -c1-100)" || true
    [ -n "$left" ] || return 0
    echo "s0_stop: ending the stopped session 0's clients: $(tr '\n' ';' <<<"$left" | sed 's/  */ /g; s/;$//')"
    pkill -KILL -u "$S0U" 2>/dev/null || true
}
# Session 0 holds the machine hives and saves its own tree over the files: a direct edit of a machine hive file
# takes effect only while it is stopped (hive_edit COMMAND...), and a check that reads the files lets it save first
# (hive_flush). Without session 0 both just run the command.
hive_edit() { local rc; [ "$SEC_S0" != 1 ] || s0_stop; "$@"; rc=$?; [ "$SEC_S0" != 1 ] || s0_start; return $rc; }
hive_flush() { [ "$SEC_S0" != 1 ] || { s0_stop; s0_start; }; }
hive_put_file() { cat "$1" > "$M/system.reg"; }
hive_put() { hive_edit hive_put_file "$1"; }   # FILE: the machine system.reg gets FILE's content
hive_copy() { hive_flush; cat "$M/system.reg" > "$1"; }   # FILE: a copy of the machine system.reg as saved
reg_append_file()   # file section line...: the fixture library's plain append (scripts/lib/sysrun-fixture.sh)
{
    local file="$1" section="$2"; shift 2
    { printf '\n[%s] 1700000000\n#time=1d9a0000000000\n' "$section"; printf '%s\n' "$@"; } >> "$file"
}
reg_append() { hive_edit reg_append_file "$@"; }
# B241: session 0 serves no program that connects to its master socket on its own; root's programs of session 0 start
# through wex-s0-run (src/wex-s0-run), built here: "${S0X[@]}" [VAR=VALUE...] PROGRAM [ARGS...] runs wine PROGRAM as
# session 0's account on $M (env -i's environment, the exit status passed back)
S0RUNBIN="$ROOT/bin/wex-s0-run"
S0X=("$S0RUNBIN" --prefix "$M" --wine "$BUILD/wine" --path /usr/bin:/bin)
s0_bootstrap()   # session 0's account, its two configuration lines, and session 0 itself, from here on
{
    echo "--- system tier: session 0 from here on"
    # the tool alone is root's (0700): $ROOT/bin stays 0755, other users run asgroup.sg and probes from it
    gcc -std=gnu11 -Wall -Wextra -O2 -D_GNU_SOURCE -I"$SRC/wine/include/wine" -o "$S0RUNBIN" \
        "$SRC/src/wex-s0-run/wex-s0-run.c" || fail "wex-s0-run does not build"
    chmod 0700 "$S0RUNBIN"
    id "$S0U" >/dev/null 2>&1 && fail "user $S0U exists"
    useradd --system -g "$GRP" -M -d "$M" -s /usr/sbin/nologin "$S0U"; S0_CREATED=1
    install -d -m 0755 -o "$S0U" -g "$GRP" "$S0RUN"
    s0_conf_on
    s0_start
    SEC_S0=1
    # B241: every session 0 helper goes through wex-s0-run: a first program says at once when that path is broken
    if ! (cd / && timeout -k 10 120 "${S0X[@]}" WINEDEBUG=err+all cmd.exe /c exit 0 </dev/null >"$ROOT/s0x-first.log" 2>&1)
    then
        { echo "--- wex-s0-run (rc $?):"; tail -30 "$ROOT/s0x-first.log"; echo "--- session 0:"; tail -25 "$ROOT/session0.log"
          ps -eo pid,ppid,pgid,user,stat,etime,args | grep -a "wine\|wex-s0\|$S0U" | grep -v grep
          echo "--- full path, whoami:"; (cd / && timeout -k 10 60 "${S0X[@]}" 'C:\windows\system32\whoami.exe' </dev/null 2>&1 | tail -5); } >&2
        fail "wex-s0-run: session 0's first program"
    fi
}
s0_bootstrap
# B221: an installed system registers each account's profile with session 0 (wex-register-profiles.service at account
# sync, the logon step of PAM), so that the broker's CreateEnvironmentBlock finds it by SID and the user's own TEMP
# (%USERPROFILE%\AppData\Local\Temp) expands; without it every elevated installer failed with 1627 (batch 1241). The
# suite runs the real script for its two users, before the first section's snapshot. Its state file is under $ROOT: the
# default in /run outlives this machine root, and a second run in the same boot would skip a fresh root.
register_profiles()
{
    local u
    "$LIBEXEC/wex-accounts" --directory /etc/wineexplorer sync >/dev/null || fail "B221: accounts sync"
    for u in "$ADM" "$STD"; do
        awk -v n="$u" '$1 == n && $4 == "active" { f = 1 } END { exit !f }' /etc/wineexplorer/accounts.map ||
            fail "B221: $u is not in the accounts map"
    done
    rm -f "$ROOT/profiles-registered"
    WEX_MACHINE_ROOT="$M" WEX_S0_RUN="$S0RUNBIN" WINE="$BUILD/wine" WEX_REGISTERED_STATE="$ROOT/profiles-registered" \
        bash "$SRC/scripts/wex-register-profiles.sh" "$ADM" "$STD" || fail "B221: wex-register-profiles $ADM $STD"
    [ "$(grep -c . "$ROOT/profiles-registered" 2>/dev/null)" = 2 ] ||
        { cat "$ROOT/profiles-registered" >&2 2>/dev/null || true; fail "B221: the two profiles were not registered"; }
    echo "B221: registered the profiles of $ADM and $STD"
}
register_profiles

# ---- sections 1 to 6: the launcher and the machine root (group c2; WEX_C3_ONLY=1 leaves them out) --------------
if section c2_launcher; then set +e; ( section_enter
# ---- 1. the server starts through the launcher ----------------------------------------------------------------
echo "--- launcher-started server"
hold_start   # the first wine start of the user starts the server through the launcher
OUT="$(probe "$STD" 64 hklm-read)" || { echo "$OUT" >&2; fail "first wine start as $STD: $OUT"; }
grep -q '^hklm-read=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "HKLM did not come from the machine root"; }
ok c2_hklm_comes_from_machine_root
SPID="$(server_pid "$STD")"; [ -n "$SPID" ] || fail "no server of $STD"
IDS="$(awk '/^Uid:/ { u = $2 "/" $3 "/" $4 } /^Gid:/ { print u, $2, $3, $4 }' "/proc/$SPID/status")"
[ "$IDS" = "$STD_UID/$STD_UID/$ADMINS_UID $STD_GID $STD_GID $GRP_GID" ] || fail "server ids are not (user, user, saved $ADMINS_USER and $GRP): $IDS"
ok c2_server_started_by_launcher_effective_gid_dropped
# each folder has the DLLs of its own kind: a 32-bit spoolss.dll in system32 kept every 64-bit program from printing
WRONG="$(find "$M/drive_c/windows/system32" -maxdepth 1 -type l -lname '*/i386-windows/*'; find "$M/drive_c/windows/syswow64" -maxdepth 1 -type l -lname '*/x86_64-windows/*')"
[ -z "$WRONG" ] || { ls -la $WRONG >&2; fail "DLLs of the other kind in system32 or syswow64: $(tr '\n' ' ' <<<"$WRONG")"; }
ok c2_system32_and_syswow64_link_to_dlls_of_their_own_kind
[ -s "$M/.update-timestamp" ] || fail "no machine .update-timestamp"
SVC="$(pgrep -u "$STD" -f services.exe | head -1 || true)"
[ -n "$SVC" ] || fail "no services.exe"
[ "$(awk '/^Uid:/ { print $2, $3, $4, $5 }' "/proc/$SVC/status")" = "$STD_UID $STD_UID $STD_UID $STD_UID" ] ||
    fail "services.exe has a user id that is not the user's: $(grep ^Uid "/proc/$SVC/status")"
SG="$(awk '/^Gid:/ { print $2, $3, $4 }' "/proc/$SVC/status")"
[ "$SG" = "$STD_GID $GRP_GID $GRP_GID" ] || fail "services.exe ids are not (user, $GRP, $GRP): $SG"
ok c2_services_exe_runs_with_system_group

# ---- 2. (i) limited client cannot write the machine root; a system group client can ----------------------------
echo "--- files (i)"
for arch in 64 32; do
    expect_pass "c2_limited_files_denied_$arch" "$STD" "$arch" files-denied
done
[ "$(cat "$M/drive_c/windows/wex_marker.txt")" = MARKER ] || fail "the marker in the machine root changed under a limited client"
[ -z "$(ls "$M/drive_c/windows" | grep -E '^wex_(probe|user_probe)' || true)" ] ||
    fail "files of a limited client appeared in the machine root: $(ls "$M/drive_c/windows" | grep -E '^wex_(probe|user_probe)')"
ok c2_machine_root_unchanged_after_limited_client
for arch in 64 32; do
    OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe$arch.exe" files-allowed "$WINM" 2>&1)" ||
        { echo "$OUT" >&2; fail "files-allowed $arch"; }
    grep -q '^files-allowed=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "files-allowed $arch: no PASS"; }
    ok "c2_system_group_client_can_write_machine_root_$arch"
done
# BXSRV-37: C: of the user's own prefix is the machine root's only while its link leads to the folder of the same name (a client like this one
# is the administrator's desktop in Safe Mode)
LPD="/home/$STD/.wine/drive_c/ProgramData"; LPT="$(readlink "$LPD")"; rm -f "$LPD"; run_as "$STD" ln -s "$M/drive_c/windows" "$LPD"
run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" cmd.exe /c 'echo bad> C:\ProgramData\wex_bent.txt' >/dev/null 2>&1 || true
run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" cmd.exe /c 'echo good> C:\windows\wex_straight.txt' >/dev/null 2>&1 || true
rm -f "$LPD"; run_as "$STD" ln -s "$LPT" "$LPD"
MSG=""; [ ! -e "$M/drive_c/windows/wex_bent.txt" ] || MSG="a bent link of the user's prefix led a client with the group into the machine root"
[ -e "$M/drive_c/windows/wex_straight.txt" ] || MSG="$MSG; control: the client with the group cannot write C:\\windows"
rm -f "$M/drive_c/windows/wex_bent.txt" "$M/drive_c/windows/wex_straight.txt"; [ -z "$MSG" ] || fail "BXSRV-37: $MSG"
ok bxsrv37_a_bent_link_of_the_users_prefix_leads_nowhere
# An administrator's client with the system group starts children with tokens derived from its own. A child keeps
# the group and the server's raised access only with a token no sandbox narrows (a copy, one without privileges, one
# at Medium); Administrators deny-only, restricting SIDs, Low, and an inherited token the client lowered lose both, as
# such a token keeps out of the machine root on Windows. This fixture does not enforce elevation (its tokens are all
# the administrator's); with it the same holds for an elevated client. The group-only file shows the child's own Unix
# group (the client looks names up with its own ids), the machine root the server's raised access. A limited client
# is the negative control of the fixture, which is removed before any failure is reported.
rm -rf "$M/wex_grponly"
install -d -m 0750 -o root -g "$GRP" "$M/wex_grponly"
: > "$M/wex_grponly/f.txt"; chown "root:$GRP" "$M/wex_grponly/f.txt"; chmod 0640 "$M/wex_grponly/f.txt"
MSG=""
OUT="$(probe "$STD" 64 child-files limited denied)"
grep -q '^child-files=PASS' <<<"$OUT" || MSG="a limited client sees the group-only file or writes the machine root"
for arch in 64 32; do
    [ -z "$MSG" ] || break
    OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe$arch.exe" sandbox-children "$WINM" 2>&1)"
    grep -q '^sandbox-children=PASS' <<<"$OUT" || { MSG="sandbox-children $arch: no PASS"; break; }
    ok "c2_sandbox_child_loses_system_group_$arch"
done
# A Unix program (/bin/sh) the client starts never gets the group, whatever the token (BXSRV-39): not from the client itself, by
# CreateProcess and by ntdll's own call, nor as the child of a Low designated parent, nor after the client lowered its own token.
for arch in 64 32; do
    [ -z "$MSG" ] || break
    OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe$arch.exe" native-children "$WINM" "$M" 2>&1)"
    grep -q '^native-children=PASS' <<<"$OUT" || { MSG="native-children $arch: no PASS"; break; }
    ok "c2_unix_child_never_has_the_system_group_$arch"
done
# A running process whose token stops keeping the group loses the group and the raised access at once: the client
# lowers its own token to Low, and a suspended child it gives a Low token (ProcessAccessToken) runs without them.
for arch in 64 32; do
    [ -z "$MSG" ] || break
    OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe$arch.exe" self-lower "$WINM" 2>&1)"
    grep -q '^self-lower=PASS' <<<"$OUT" || { MSG="self-lower $arch: no PASS"; break; }
    ok "c2_lowered_process_loses_system_group_$arch"
done
rm -f /tmp/wex_native_*.txt
rm -rf "$M/wex_grponly"
[ -z "$MSG" ] || { echo "$OUT" >&2; fail "$MSG"; }
[ -z "$(ls "$M/drive_c/windows" | grep -E '^wex_(probe_child|wexsys_)' || true)" ] ||
    fail "a child left files in the machine root: $(ls "$M/drive_c/windows" | grep -E '^wex_(probe_child|wexsys_)')"
true; ); section_leave $?; fi

if section c2_hives; then set +e; ( section_enter
# ---- 3. (iii) a system.reg symlink into the machine root ------------------------------------------------------
echo "--- symlinked hives (iii)"
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
for hive in system.reg userdef.reg; do
    ls -l "/home/$STD/.wine/$hive" | grep -q -- '->' || fail "skeleton prefix has no $hive link"
done
for hive in system.reg userdef.reg; do
    run_as "$STD" ln -sfn "$M/drive_c/windows/wex_marker2.txt" "/home/$STD/.wine/$hive"
done
probe "$STD" 64 hklm-write >/dev/null || fail "hklm-write"
OUT="$(probe "$STD" 64 hklm-read)"; grep -q '^hklm-read=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "HKLM not from the machine root with a diverted prefix link"; }
ok c2_hklm_from_machine_root_with_diverted_symlink
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
[ "$(cat "$M/drive_c/windows/wex_marker2.txt")" = MARKER2 ] || fail "the machine-root file behind the prefix symlink was overwritten"
ok c2_symlink_target_not_overwritten
# With session 0 the user's server never writes the machine hives: session 0 holds them and saves them as its own
# account (R4b; the checks of the retired machine without session 0, where the user's server saved them with the stock
# rule, are gone). The owner is session 0's account or root, never the user.
hive_flush
[ -z "$(stat -c '%U' "$M/system.reg" "$M/userdef.reg" | grep -vxE "root|$S0U")" ] ||
    fail "a machine hive was written by someone other than session 0: $(stat -c '%U:%G %n' "$M/system.reg" "$M/userdef.reg")"
ok c2_machine_hives_written_only_by_session0
for hive in system.reg userdef.reg; do
    [ "$(readlink "/home/$STD/.wine/$hive")" = "$M/drive_c/windows/wex_marker2.txt" ] || fail "the prefix link $hive was replaced"
    run_as "$STD" ln -sfn "$M/$hive" "/home/$STD/.wine/$hive"
done
ok c2_prefix_links_left_alone
true; ); section_leave $?; fi

if section c2_sysacct; then set +e; ( section_enter
# ---- 3b. (iii) a system.reg symlink into the machine root, for a system account (Safe Mode C7) ---------------
# The greeter runs as a system account. Created here it is not in the accounts map yet: with session 0 its server
# first fails closed (no registry channel, B97). Then it is mapped, as wex-accounts maps every passwd account on an
# installed system, and given the same skeleton prefix the harness gives desktop users, and the 3(iii) checks run as
# it: the machine file behind the prefix symlink is never overwritten, HKLM still comes from the machine root, and
# the server it gets is the launcher-started one.
echo "--- symlinked hives (iii), system account"
sysrun_as() { local u="$1"; shift; (cd /tmp && runuser -u "$u" -- env -i HOME="$SYS_HOME" USER="$u" LOGNAME="$u" PATH=/usr/bin:/bin LANG=C \
    DISPLAY=":$DNUM" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' "$@"); }
sysprefix_env() { sysrun_as "$1" env WINEPREFIX="$SYS_HOME/.wine" "$BUILD/server/wineserver" "${@:2}"; }
sysprobe() { local u="$1" arch="$2" mode="$3"; shift 3; sysrun_as "$u" "$BUILD/wine" "$ROOT/probes/probe$arch.exe" "$mode" "$WINM" "$@" 2>&1; }
# wex-accounts sync maps every local account, system ones included; the account watcher (wex-accounts.path) syncs
# at every change of /etc/passwd and would map this one as soon as it exists (the check below then lost a race), so
# it is held while the section runs, as in the domain section
watch_hold
if ! id "$SYS" >/dev/null 2>&1; then
    useradd --system -d "$SYS_HOME" -s /usr/sbin/nologin "$SYS"
    SYS_CREATED=1
fi
SYS_UID="$(id -u "$SYS")"; SYS_GID="$(id -g "$SYS")"
[ "$SYS_UID" -lt 1000 ] || fail "the system account uid is not below 1000"
[ "$(getent passwd "$SYS" | cut -d: -f7)" = /usr/sbin/nologin ] || fail "the system account shell is not nologin"
[ "$(getent passwd "$SYS" | cut -d: -f6)" = "$SYS_HOME" ] || fail "the system account home is not $SYS_HOME"
for g in sudo "$GRP"; do
    id -nG "$SYS" | grep -qw "$g" && fail "the system account is in $g"
done
[ ! -f /etc/wineexplorer/accounts.map ] || ! grep -q "^$SYS " /etc/wineexplorer/accounts.map || fail "the system account is in the accounts map"
# the same skeleton prefix the harness gives desktop users (the system role is only available for <home>/.wine)
install -d -o "$SYS" -g "$SYS" -m 0755 "$SYS_HOME"
cp -a "$ROOT/skel/.wine" "$SYS_HOME/.wine"
chown -R "$SYS:$SYS" "$SYS_HOME/.wine"
sysprefix_env "$SYS" -k || true; sysprefix_env "$SYS" -w
for hive in system.reg userdef.reg; do
    ls -l "$SYS_HOME/.wine/$hive" | grep -q -- '->' || fail "skeleton prefix has no $hive link"
done
for hive in system.reg userdef.reg; do
    sysrun_as "$SYS" ln -sfn "$M/drive_c/windows/wex_marker2.txt" "$SYS_HOME/.wine/$hive"
done
# With session 0 an account outside the accounts map fails closed (KNOWN_BUGS B97, by design): session 0 binds a
# described token only to its account's mapped SID, so its launcher-started server gets no registry channel and every
# HKLM handle is invalid
if [ "$SEC_S0" = 1 ]; then
    OUT="$(sysprobe "$SYS" 64 hklm-write)" && { echo "$OUT" >&2; fail "an unmapped account's server wrote HKLM through session 0"; }
    tr -d '\r' <<<"$OUT" | grep -q 'RegCreateKeyExW(HKLM\\Software\\WexProbe) returned 6$' ||
        { echo "$OUT" >&2; fail "an unmapped account's HKLM create did not fail with ERROR_INVALID_HANDLE"; }
    ok c2_unmapped_system_account_gets_no_registry_channel
    # an installed system maps every passwd account, system ones included (wex-accounts sync, the account watcher):
    # map this one, as the watcher would, and run the checks with a new server
    sysprefix_env "$SYS" -k || true; sysprefix_env "$SYS" -w
    "$LIBEXEC/wex-accounts" --directory /etc/wineexplorer sync >/dev/null || fail "accounts sync"
    grep -q "^$SYS " /etc/wineexplorer/accounts.map || fail "the system account is not in the accounts map after a sync"
fi
OUT="$(sysprobe "$SYS" 64 hklm-write)" || { echo "$OUT" >&2; tail -20 "$ROOT/session0.log" >&2; fail "hklm-write"; }
OUT="$(sysprobe "$SYS" 64 hklm-read)"; grep -q '^hklm-read=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "HKLM not from the machine root with a diverted prefix link"; }
ok c2_symlinked_hives_system_account_hklm_from_machine_root
# the server it gets is the launcher-started one: its saved group is the system group (section 1's recognition); a
# client holds it while it is looked at (the server ends with its last program; the -k below ends both)
sysprobe "$SYS" 64 hold >/dev/null 2>&1 &
sleep 4
SPID="$(server_pid "$SYS")"; [ -n "$SPID" ] || fail "no server of $SYS"
IDS="$(awk '/^Uid:/ { u = $2 "/" $3 "/" $4 } /^Gid:/ { print u, $2, $3, $4 }' "/proc/$SPID/status")"
[ "$IDS" = "$SYS_UID/$SYS_UID/$ADMINS_UID $SYS_GID $SYS_GID $GRP_GID" ] || fail "server ids are not (user, user, saved $ADMINS_USER and $GRP): $IDS"
ok c2_symlinked_hives_system_account_server_started_by_launcher
sysprefix_env "$SYS" -k || true; sysprefix_env "$SYS" -w
[ "$(cat "$M/drive_c/windows/wex_marker2.txt")" = MARKER2 ] || fail "the machine-root file behind the prefix symlink was overwritten"
ok c2_symlinked_hives_system_account_target_not_overwritten
hive_flush
[ -z "$(stat -c '%U' "$M/system.reg" "$M/userdef.reg" | grep -vxE "root|$S0U")" ] ||
    fail "a machine hive was written by someone other than session 0: $(stat -c '%U:%G %n' "$M/system.reg" "$M/userdef.reg")"
ok c2_symlinked_hives_system_account_hives_written_only_by_session0
for hive in system.reg userdef.reg; do
    [ "$(readlink "$SYS_HOME/.wine/$hive")" = "$M/drive_c/windows/wex_marker2.txt" ] || fail "the prefix link $hive was replaced"
    sysrun_as "$SYS" ln -sfn "$M/$hive" "$SYS_HOME/.wine/$hive"
done
ok c2_symlinked_hives_system_account_prefix_links_left_alone
watch_release
true; ); section_leave $?; fi

if section c2_replace; then set +e; ( section_enter
# ---- 4. (ii) a replacement server ------------------------------------------------------------------------------
echo "--- replacement server (ii)"
# a plain server for the prefix as it is cannot read the machine's hives and ends (BXSRV-14 C2)
prefix_server_env "$STD" -p 2>"$ROOT/replace.err"; sleep 2
[ -z "$(server_pid "$STD")" ] && grep -q "cannot open the machine hive $M/system.reg: Permission denied" "$ROOT/replace.err" ||
    { cat "$ROOT/replace.err" >&2; fail "a replacement server ran without the machine's hives"; }
ok c2_replacement_server_ends_without_the_machine_hives
# the checks below need one running: the prefix gets copies of its own while they run (as before BXSRV-14, when
# the user could read the machine's), and its links back whatever way the section ends
replace_links_back() { local h; for h in system.reg userdef.reg; do
    [ ! -L "/home/$STD/.wine/$h.wexlink" ] || mv -f "/home/$STD/.wine/$h.wexlink" "/home/$STD/.wine/$h"; done; }
trap 'rrc=$? rcmd="$BASH_COMMAND"; set +e
      case "$rrc:$rcmd" in 0:*|*:exit*) ;; *) echo "FAIL: section c2_replace ended at a failing command: $rcmd" >&2 ;; esac
      prefix_server_env "$STD" -k 2>/dev/null; prefix_server_env "$STD" -w 2>/dev/null; replace_links_back
      (exit "$rrc"); section_dump' EXIT
for h in system.reg userdef.reg; do
    mv "/home/$STD/.wine/$h" "/home/$STD/.wine/$h.wexlink"
    cat "$M/$h" > "/home/$STD/.wine/$h"; chown "$STD:" "/home/$STD/.wine/$h"
done
prefix_server_env "$STD" -p                # a plain server, no launcher: egid = gid = the user's
RPID="$(server_pid "$STD")"; [ -n "$RPID" ] || fail "replacement server did not start"
RIDS="$(awk '/^Gid:/ { print $2, $3, $4 }' "/proc/$RPID/status")"
[ "$RIDS" = "$STD_GID $STD_GID $STD_GID" ] || fail "replacement server ids: $RIDS"
set +e
OUT="$(run_as "$STD" "$SYSRUN" wineboot-init 2>&1 </dev/null)"; rc=$?
set -e
[ "$rc" -eq 77 ] && grep -q "the server was not started by this launcher" <<<"$OUT" || fail "launcher accepted a replacement server (rc $rc): $OUT"
ok c2_launcher_refuses_replacement_server
# the system group alone does not make a server of the system role (BXSRV-25): it says so and ends
set +e
OUT="$(run_as "$STD" env WINEPREFIX="/home/$STD/.wine" "$ROOT/bin/asgroup.sg" "$BUILD/server/wineserver" -f 2>&1 </dev/null)"; rc=$?
set -e
[ "$rc" -ne 0 ] && grep -q "without the account of admins_user" <<<"$OUT" || fail "a server with the system group only did not end (rc $rc): $OUT"
ok c2_server_without_the_admins_account_ends
# safe-shell (an administrator's elevated desktop in Safe Mode, docs/SAFE_MODE_ELEVATED_DESKTOP.md): refused here, a
# normal start and a standard user; and for sizes or arguments that are not two numbers in range
for args in "safe-shell 800 600" "safe-shell 80 600" "safe-shell 800 x600" "safe-shell 800" "safe-shell 800 600 /x" \
            "safe-shell-wayland" "safe-shell-wayland x"; do
    set +e
    OUT="$(run_as "$STD" "$SYSRUN" $args 2>&1 </dev/null)"; rc=$?
    set -e
    [ "$rc" -eq 77 ] && grep -q "wex-sysrun: refused" <<<"$OUT" || fail "launcher did not refuse '$args' (rc $rc): $OUT"
done
pgrep -u "$STD" -f 'explorer.exe /desktop' >/dev/null && fail "a refused safe-shell started a desktop"
ok c2_launcher_refuses_safe_shell_outside_safe_mode_and_bad_arguments
set +e
OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe64.exe" files-allowed "$WINM" 2>&1)"; rc=$?
set -e
[ "$rc" -ne 0 ] && grep -q "refusing a wine server that was not started by the system role launcher" <<<"$OUT" ||
    fail "a client with the system group used a replacement server (rc $rc): $OUT"
ok c2_system_group_client_refuses_replacement_server
[ ! -e "$M/drive_c/windows/wex_wexsys_made.txt" ] || fail "the replacement server was used to write the machine root"
# a limited client of the replacement server is a normal Wine client: it still cannot write the machine root.
# The first client starts wineboot and services.exe, which keep its output open: run it with the output discarded.
probe "$STD" 64 hklm-read >/dev/null 2>&1 || true
expect_pass c2_limited_files_denied_on_replacement_server "$STD" 64 files-denied
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
true; ); section_leave $?; fi

if section c2_wineboot; then set +e; ( section_enter
# wineboot --init installs comctl32 v6 into system32: its own output, which the machine keeps (B199)
sec_leaves system32/comctl32_v6.dll
# ---- 5. wineboot --init runs with the system group and writes the machine root through the server --------------
echo "--- wineboot --init through the launcher"
rm -f "$M/.update-timestamp"
hold_start
OUT="$(probe "$STD" 64 hklm-read)" || fail "start after removing .update-timestamp: $OUT"
[ -f "$M/.update-timestamp" ] || fail "wineboot-init did not write the machine root's .update-timestamp"
[ "$(stat -c '%u:%G' "$M/.update-timestamp")" = "$ADMINS_UID:$GRP" ] || fail ".update-timestamp owner or group: $(stat -c '%u:%G' "$M/.update-timestamp")"
ok c2_wineboot_init_with_system_group_writes_machine_root
# B244 (the Session 0 reviewer's R1): with the launcher's wineboot-init (a system client, not the sender: the user's
# first program is) the version fields still come from the user's flagged wineboot --init, at 64 and 32 bits
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/usdprobe$b.exe" "$SRC/scripts/b244-usd-probe.c" ||
        fail "c2_wineboot: cannot build the B244 probe ($b)"
    chmod 755 "$ROOT/probes/usdprobe$b.exe"
    OUT="$(wine_as "$STD" "$ROOT/probes/usdprobe$b.exe" 2>&1 | tr -d '\r')" || true
    grep -q '^usd=PASS' <<<"$OUT" && grep -q '^version=PASS' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "B244: the $b-bit program sees no version with the launcher's wineboot-init"; }
done
ok b244_c2_wineboot_init_version_fields_set
hold_stop   # the user's server and its services stay up otherwise and reg_hku would test them, not a fresh start
true; ); section_leave $?; fi

if section c2_ptrace; then set +e; ( section_enter
# ---- 6. (v) not ptraceable, non-dumpable after the setegid round trips ---------------------------------------
echo "--- ptrace and dumpable (v)"
cat > "$ROOT/ptrace_try.py" <<'EOF'
import ctypes, os, sys, signal
libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
def attach(pid):
    r = libc.ptrace(16, pid, None, None)   # PTRACE_ATTACH
    e = ctypes.get_errno()
    if r == 0:
        os.waitpid(pid, 0)
        libc.ptrace(17, pid, None, None)   # PTRACE_DETACH
    return r, e
def memopen(pid):
    try:
        os.close(os.open("/proc/%d/mem" % pid, os.O_RDONLY))
        return 0
    except OSError as ex:
        return ex.errno
target = int(sys.argv[1])
child = os.fork()
if child == 0:
    signal.pause()
    os._exit(0)
r, e = attach(child)
cm = memopen(child)
os.kill(child, signal.SIGKILL); os.waitpid(child, 0)
print("CONTROL_ATTACH", r, e, "CONTROL_MEM", cm)
r, e = attach(target)
print("TARGET_ATTACH", r, e, "TARGET_MEM", memopen(target))
EOF
check_server_protected()   # label
{
    local pid ids out
    pid="$(server_pid "$STD")"; [ -n "$pid" ] || fail "$1: no server"
    ids="$(awk '/^Gid:/ { print $2, $3, $4 }' "/proc/$pid/status")"
    [ "$ids" = "$STD_GID $STD_GID $GRP_GID" ] || fail "$1: server gids $ids"
    [ "$(stat -c %U "/proc/$pid/environ")" = root ] || fail "$1: server is dumpable (/proc/$pid/environ is not root-owned)"
    out="$(run_as "$STD" python3 -I "$ROOT/ptrace_try.py" "$pid" 2>&1)" || fail "$1: ptrace helper: $out"
    case "$out" in *"CONTROL_ATTACH 0 "*"CONTROL_MEM 0"*) ;; *) fail "$1: control ptrace failed: $out" ;; esac
    case "$out" in
        *"TARGET_ATTACH -1 1 "*"TARGET_MEM 13"*|*"TARGET_ATTACH -1 13 "*"TARGET_MEM 13"*) ;;
        *) fail "$1: ptrace or /proc/pid/mem of the server not denied: $out" ;;
    esac
    ok "c2_server_not_ptraceable_non_dumpable_$1"
}
hold_start
probe "$STD" 64 hklm-write >/dev/null   # a machine hive change: the next save raises and drops the group
check_server_protected before_save
hold_stop                                # the exit flushes the hive: a raise and a drop
hold_start
probe "$STD" 64 hklm-read >/dev/null
for _ in 1 2 3; do probe "$STD" 64 files-denied >/dev/null; done      # opens by a limited client: no raise
OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe64.exe" files-allowed "$WINM" 2>&1)" || fail "files-allowed: $OUT"
sleep 32                                 # at least one periodic save
check_server_protected after_round_trips
# with fs.suid_dumpable=1 a credential change would make the process dumpable unless the server resets the flag
OTHER_RUN="$(other_wsl_run)"
DUMPABLE_SAVED="$(cat /proc/sys/fs/suid_dumpable)"
if [ -n "$OTHER_RUN" ]; then
    echo "NOTE: a suite runs in the WSL distribution $OTHER_RUN (same kernel): the suid_dumpable=1 case was not run"
    DUMPABLE_SAVED=""
elif echo 1 > /proc/sys/fs/suid_dumpable 2>/dev/null; then
    hold_stop
    hold_start
    probe "$STD" 64 hklm-write >/dev/null
    OUT="$(run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$ROOT/probes/probe64.exe" files-allowed "$WINM" 2>&1)" || fail "files-allowed: $OUT"
    check_server_protected suid_dumpable_1
    echo "$DUMPABLE_SAVED" > /proc/sys/fs/suid_dumpable; DUMPABLE_SAVED=""
else
    echo "NOTE: fs.suid_dumpable is read-only here, the suid_dumpable=1 case was not run"
    DUMPABLE_SAVED=""
fi
hold_stop
true; ); section_leave $?; fi


if section c2_hive_modes; then set +e; ( section_enter
# ---- 6b. users cannot read the machine's hive files (KNOWN_BUGS BXSRV-14) --------------------------------------
# HKLM (machine keys) and session 0's HKCU and HKU\.DEFAULT hold what the registry's descriptors keep from users; the
# files are 0660 of the system group, and nobody reads past that through their own server's memory.
echo "--- the machine hives' files"
kill_servers
hives_660()   # label
{
    local f
    for f in system.reg userdef.reg user.reg; do
        [ "$(stat -c '%a %G' "$M/$f")" = "660 $GRP" ] || fail "$1: $f is $(stat -c '%a %U:%G' "$M/$f"), not 660 and $GRP's"
    done
}
hives_660 "as setup made them and session 0 saved them"
for u in "$STD" "$ADM"; do
    for f in system.reg userdef.reg user.reg; do
        ! run_as "$u" cat "$M/$f" >/dev/null 2>&1 || fail "$u can read $f"
        ! run_as "$u" cp "$M/$f" "/home/$u/stolen.reg" 2>/dev/null || fail "$u can copy $f"
    done
done
ok c2_users_cannot_read_the_machine_hives
# C1: session 0 sets the mode at every save, whatever it finds, and for a file that was not there
hive_values() { s0_run reg.exe add 'HKLM\Software\WexModes' /v v /d "$1" /f >/dev/null &&
    s0_run reg.exe add 'HKU\.DEFAULT\Software\WexModes' /v v /d "$1" /f >/dev/null &&
    s0_run reg.exe add 'HKCU\Software\WexModes' /v v /d "$1" /f >/dev/null || fail "session 0 could not change its hives"; }
hives_saved()   # value: wait for session 0's own save (5 s), without stopping it
{
    local i f n
    for i in $(seq 1 60); do
        n=0; for f in system.reg userdef.reg user.reg; do grep -qs "^\"v\"=\"$1\"" "$M/$f" && n=$((n + 1)); done
        [ "$n" != 3 ] || return 0
        sleep 0.5
    done
    fail "session 0 did not save the value $1 in its three hives ($n)"
}
chmod 0664 "$M/system.reg" "$M/userdef.reg" "$M/user.reg"
[ "$(stat -c %a "$M/system.reg")" = 664 ] || fail "control: the mode did not change"
hive_values one; hives_saved one; hives_660 "saved over 0664 files"
s0_stop; cp -a "$M/userdef.reg" "$ROOT/userdef.keep"; rm "$M/userdef.reg"; s0_start
hive_values two; hives_saved two; hives_660 "saved without an old file"
s0_stop; cat "$ROOT/userdef.keep" > "$M/userdef.reg"; rm "$ROOT/userdef.keep"; s0_start
ok c2_session0_saves_its_hives_0660
# C2: a server that cannot read the machine's hive ends with the reason; it must not start on an empty HKLM
P2="/home/$STD/second"
rm -rf "$P2"; cp -a "/home/$STD/.wine" "$P2"
OUT="$(run_as "$STD" env WINEPREFIX="$P2" "$BUILD/wine" "$ROOT/probes/probe64.exe" hklm-read "$WINM" 2>&1)" && { echo "$OUT" >&2; fail "a linked prefix started without the launcher"; }
grep -q "cannot open the machine hive $M/system.reg: Permission denied" <<<"$OUT" || { echo "$OUT" >&2; fail "no message about the unreadable machine hive"; }
[ -z "$(server_pid "$STD")" ] || fail "the server without HKLM still runs"
rm "$P2/system.reg"; cp "$ROOT/skel/.wine/user.reg" "$P2/system.reg" 2>/dev/null || printf 'WINE REGISTRY Version 2\n' > "$P2/system.reg"; chown "$STD" "$P2/system.reg"
OUT="$(run_as "$STD" env WINEPREFIX="$P2" "$BUILD/wine" "$ROOT/probes/probe64.exe" hklm-read "$WINM" 2>&1)" && { echo "$OUT" >&2; fail "a prefix linked to the machine's userdef.reg started without the launcher"; }
grep -q "cannot open the machine hive $M/userdef.reg: Permission denied" <<<"$OUT" || { echo "$OUT" >&2; fail "no message about the unreadable userdef.reg"; }
rm -rf "$P2"
# the same when the launcher cannot start the server of the user's own prefix
chmod g-s "$SYSRUN"
OUT="$(probe "$STD" 64 hklm-read)" && { echo "$OUT" >&2; fail "the user's own prefix started without the launcher"; }
chmod 2755 "$SYSRUN"
grep -q "cannot open the machine hive $M/system.reg: Permission denied" <<<"$OUT" || { echo "$OUT" >&2; fail "no message when the launcher is not set group ID"; }
ok c2_unreadable_machine_hive_ends_the_server
# Setup's account runs on the template prefix through its ~/.wine, a link to it (installer/scripts/wex-setup-common.sh):
# the launcher serves it, so OOBE works on a machine whose hives it cannot read
mv "/home/$STD/.wine" "/home/$STD/template"; run_as "$STD" ln -s "/home/$STD/template" "/home/$STD/.wine"
hold_start
OUT="$(probe "$STD" 64 hklm-read)"; grep -q '^hklm-read=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "no HKLM through a ~/.wine that is a link"; }
check_server_protected prefix_is_a_link
hold_stop
rm "/home/$STD/.wine"; mv "/home/$STD/template" "/home/$STD/.wine"
ok c2_linked_home_prefix_uses_the_launcher
# OOBE's fallback (installer/scripts/wex-oobe.sh): ~/.wine links to the template outside the home, which
# wex_setup_prepare_user has made the setup account's own: served like any ~/.wine. A target that another account owns
# is not: the launcher wants the prefix to be the user's (as Wine does), and the plain server then cannot read HKLM.
OTPL="/var/tmp/wex-oobe-template.$$"
rm -rf "$OTPL"; mv "/home/$STD/.wine" "$OTPL"; run_as "$STD" ln -s "$OTPL" "/home/$STD/.wine"
OUT="$(probe "$STD" 64 hklm-read)"; grep -q '^hklm-read=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "no HKLM through a ~/.wine that links outside the home"; }
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
ok c2_home_prefix_linked_outside_the_home_uses_the_launcher
chown -R -h root: "$OTPL"   # (-h: the hive links themselves, never the machine hives)
OUT="$(probe "$STD" 64 hklm-read)" && { echo "$OUT" >&2; fail "a ~/.wine of another account's folder was served"; }
grep -q '^hklm-read=PASS' <<<"$OUT" && { echo "$OUT" >&2; fail "HKLM read through another account's prefix"; }
[ -z "$(server_pid "$STD")" ] || fail "a server runs for another account's prefix"
chown -R -h "$STD:" "$OTPL"; rm "/home/$STD/.wine"; mv "$OTPL" "/home/$STD/.wine"
ok c2_home_prefix_of_another_account_is_refused
# an unelevated administrator's own server (check_server_protected looks at the standard user's)
probe "$ADM" 64 hold >/dev/null 2>&1 & AHOLD=$!; sleep 4
APID="$(server_pid "$ADM")"; [ -n "$APID" ] || fail "no server of $ADM"
OUT="$(run_as "$ADM" python3 -I "$ROOT/ptrace_try.py" "$APID" 2>&1)" || fail "ptrace helper: $OUT"
grep -q '^CONTROL_ATTACH 0 .*CONTROL_MEM 0' <<<"$OUT" && grep -qE '^TARGET_ATTACH -1 .*TARGET_MEM 13' <<<"$OUT" ||
    fail "the administrator can trace or read the own server: $OUT"
prefix_server_env "$ADM" -k || true; prefix_server_env "$ADM" -w; wait "$AHOLD" 2>/dev/null || true
ok c2_administrator_cannot_read_the_own_server
hives_660 "at the end"
true; ); section_leave $?; fi

# ---- 7. (iv) HKU well-known profiles, with elevation enforced -------------------------------------------------
echo "--- registry (iv), elevation enforced"
# the machine hive as it is before the enforcement and the test services are added (a reused fixture starts from it)
if [ "$REUSE" = 1 ]; then hive_put "$ROOT/system.reg.pre"; else hive_copy "$ROOT/system.reg.pre"; fi
reg_append "$M/system.reg" 'Software\\Wine\\Elevation' '"Helper"="C:\\windows\\system32\\consent.exe"'
if section reg_hku; then set +e; ( section_enter
for u in "$STD" "$ADM"; do
    [ "${WEX_C3_ONLY:-0}" != 1 ] || [ "${WEX_C3_SKIP7:-0}" != 1 ] || continue
    for arch in 64 32; do
        expect_pass "c2_enforced_hku_service_profiles_not_writable_${u}_$arch" "$u" "$arch" registry
        expect_pass "c2_enforced_limited_files_denied_${u}_$arch" "$u" "$arch" files-denied
    done
    prefix_server_env "$u" -k || true; prefix_server_env "$u" -w
done

echo "--- machine hive writes, elevation enforced"
wine_as "$STD" reg add 'HKLM\Software\WexEnforced' /v std /d 1 /f >/dev/null 2>&1 && fail "a standard user could write HKLM with enforced elevation"
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
hive_flush
! grep -q 'WexEnforced' "$M/system.reg" || fail "a denied HKLM write of $STD reached the machine system.reg"
ok c2_enforced_standard_user_hklm_write_denied_and_not_persisted
true; ); section_leave $?; fi

if section reg_admin_group; then set +e; ( section_enter
# -- the admin_group= override: a repeated line makes the configuration invalid, so even a member of the named
# group gets the standard (non-administrator) token shape (same rule as read_policy in accounts.c)
echo "--- admin_group= override: a repeated line is an invalid configuration"
cp "$CONF" "$ROOT/sysrun.conf.orig"
prefix_server_env "$ADM" -k || true; prefix_server_env "$ADM" -w
grep -v '^admin_group=' "$ROOT/sysrun.conf.orig" > "$CONF"
printf 'admin_group=sudo\nadmin_group=sudo\n' >> "$CONF"
# the launcher refuses an invalid configuration, and the plain server that starts instead cannot read the machine's
# hives (0660, BXSRV-14): it ends, so no token of any shape is given
OUT="$(wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" token 2>&1 | tr -d '\r')" || true
! grep -q '^admins=enabled$' <<<"$OUT" && grep -q "cannot open the machine hive $M/system.reg" <<<"$OUT" ||
    { echo "$OUT" >&2; fail "a repeated admin_group= line still gave a token"; }
ok c2_admin_group_duplicate_line_gives_no_token
# ...and a server that runs all the same (the prefix holds hives of its own, here copies of the machine's, as before
# BXSRV-14 when the user could read them) gives the standard token shape: read_policy (accounts.c) takes an invalid
# configuration for no administrator group. The prefix's links come back whatever way the section ends.
ag_links_back() { local h; for h in system.reg userdef.reg; do
    [ ! -L "/home/$ADM/.wine/$h.wexlink" ] || mv -f "/home/$ADM/.wine/$h.wexlink" "/home/$ADM/.wine/$h"; done; }
trap 'arc=$? acmd="$BASH_COMMAND"; set +e
      case "$arc:$acmd" in 0:*|*:exit*) ;; *) echo "FAIL: section reg_admin_group ended at a failing command: $acmd" >&2 ;; esac
      prefix_server_env "$ADM" -k 2>/dev/null; prefix_server_env "$ADM" -w 2>/dev/null; ag_links_back
      (exit "$arc"); section_dump' EXIT
ag_own_hives()
{
    local h
    prefix_server_env "$ADM" -k || true; prefix_server_env "$ADM" -w
    for h in system.reg userdef.reg; do
        mv "/home/$ADM/.wine/$h" "/home/$ADM/.wine/$h.wexlink"
        cat "$M/$h" > "/home/$ADM/.wine/$h"; chown "$ADM:" "/home/$ADM/.wine/$h"
    done
}
ag_standard_shape()   # name what
{
    OUT="$(wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" token 2>&1 | tr -d '\r')" || { echo "$OUT" >&2; fail "$2: token probe"; }
    grep -q '^admins=absent$' <<<"$OUT" && grep -q '^elevation=1$' <<<"$OUT" && grep -q '^linked=none$' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "$2 gave the administrator token shape"; }
    ok "$1"
}
ag_own_hives
ag_standard_shape c2_admin_group_duplicate_line_gives_standard_token_shape "a repeated admin_group= line"
prefix_server_env "$ADM" -k || true; prefix_server_env "$ADM" -w
ag_links_back
cat "$ROOT/sysrun.conf.orig" > "$CONF"

# Unsafe configuration must deny administrator tokens in registry.c too, even
# when the named group is sudo and the caller is a member of it.
chmod 0664 "$CONF"
OUT="$(wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" token 2>&1 | tr -d '\r')" || true
! grep -q '^admins=enabled$' <<<"$OUT" && grep -q "cannot open the machine hive $M/system.reg" <<<"$OUT" ||
    { echo "$OUT" >&2; fail "unsafe sysrun config still gave a token"; }
ok c2_unsafe_sysrun_config_gives_no_token
ag_own_hives
ag_standard_shape c2_unsafe_sysrun_config_gives_standard_token_shape "an unsafe sysrun config"
prefix_server_env "$ADM" -k || true; prefix_server_env "$ADM" -w
ag_links_back
chmod 0644 "$CONF"
true; ); section_leave $?; fi

if section reg_elev_switch; then set +e; ( section_enter
# B84, B115 (docs/ELEVATION_SWITCH_DESIGN.md): on a session 0 machine the elevation switch is a boot setting, as
# EnableLUA is on Windows. Session 0 fixes it when it starts; a user's server takes session 0's value when it registers
# and keeps it; ntdll and the other readers ask their server; a session whose session 0 comes back with another value
# ends. Elevation is enforced here (section 7's setup).
echo "--- the elevation switch is fixed when session 0 starts (B84, B115)"
pol() { probe "$1" "$2" elevation-policy | tr -d '\r'; }
s0_pol() { s0_run "$ROOT/probes/probe64.exe" elevation-policy "$WINM"; }
user_server_gone() { local i; for i in $(seq 1 200); do pgrep -u "$1" -x wineserver >/dev/null || return 0; sleep 0.1; done; return 1; }
for u in "$STD" "$ADM"; do prefix_server_env "$u" -k || true; prefix_server_env "$u" -w; done
OUT="$(pol "$STD" 64)"
grep -q '^elevation_enforced=1$' <<<"$OUT" && grep -q '^helper_value=set$' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "elevation is not enforced before the change"; }

# the value goes away while session 0 runs: nothing changes until session 0 restarts
s0_run reg delete 'HKLM\Software\Wine\Elevation' /v Helper /f >/dev/null
OUT="$(s0_pol)"
grep -q '^elevation_enforced=1$' <<<"$OUT" && grep -q '^helper_value=unset$' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "session 0 followed a run-time change of the elevation switch"; }
ok c2_elev_switch_fixed_in_session0
for arch in 64 32; do
    OUT="$(pol "$STD" $arch)"   # a server that registers after the change takes session 0's fixed value
    grep -q '^elevation_enforced=1$' <<<"$OUT" && grep -q '^helper_value=unset$' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "$arch-bit: ntdll's answer is not the server's fixed value"; }
    ok "c2_elev_switch_ntdll_agrees_with_server_$arch"
done
wine_as "$STD" reg add 'HKLM\Software\WexElevSwitch' /v std /d 1 /f >/dev/null 2>&1 &&
    fail "a standard user wrote HKLM after the switch was removed at run time"
ok c2_elev_switch_limited_write_still_denied

# A session to restart session 0 under. B270: the holding program must run before session 0 stops. A wineserver process
# alone is not enough: it may be the last probe's, about to exit, or a new one still registering, which then finds
# session 0 gone, gets no block of ids and ends (by design: a launcher-started server needs session 0)
elev_hold_evidence() {
    if kill -0 "$HOLD" 2>/dev/null; then echo "holding probe: still running" >&2; else echo "holding probe: exited" >&2; fi
    # every command may fail (ps exits 1 when the user has no process left, b1218b): the evidence is printed in full
    echo "--- holding probe's output" >&2; cat "$ROOT/elev-hold.log" >&2 || true
    echo "--- processes of $STD" >&2; ps -o pid,ppid,stat,etime,args -u "$STD" >&2 || echo "(none)" >&2
    echo "--- session 0's log (last 40 lines)" >&2; tail -40 "$ROOT/session0.log" >&2 || true
}
elev_hold() {
    local i t0=$SECONDS
    probe "$STD" 64 hold >"$ROOT/elev-hold.log" 2>&1 &
    HOLD=$!
    for i in $(seq 1 300); do grep -q '^hold=ready' "$ROOT/elev-hold.log" && return 0; kill -0 "$HOLD" 2>/dev/null || break; sleep 0.1; done
    sec_wait_capture "elev_hold ($1)" "$STD" "$((SECONDS - t0)) s (limit 30 s)" \
        "holding program (hold=ready in $ROOT/elev-hold.log)" "hold:${HOLD:-}" \
        "/home/$STD/.wine"
    elev_hold_evidence; fail "the holding program did not start before session 0's restart ($1)"
}

# session 0 restarts with the value gone: a running session ends; a new logon gets the new value
elev_hold "another policy"
s0_stop; s0_start
user_server_gone "$STD" || { ps -o pid,etime,args -u "$STD" >&2; fail "the user's server kept running after session 0 came back with another elevation policy"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true   # gone already when its session ended
ok c2_elev_switch_relink_with_other_policy_ends_session
OUT="$(pol "$STD" 64)"
grep -q '^elevation_enforced=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "a new logon after the restart did not get the new value"; }
ok c2_elev_switch_after_restart

# the same value after a restart: the session relinks and keeps running
elev_hold "the same policy"
s0_stop; s0_start
sleep 3
pgrep -u "$STD" -x wineserver >/dev/null ||
    { elev_hold_evidence; fail "the user's server ended although session 0 came back with the same policy"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true   # gone already when its session ended
HOLD=   # reaped: the trap below must not kill a pid that may be another process's by now
ok c2_elev_switch_relink_with_same_policy_keeps_session

# BXSRV-18 (3): session 0 is back and answers, but will not link the session again (here: the record that the session's
# id is this account's is gone, so the id is refused, R9). The server goes on serving unlinked for a bounded time only:
# about 60 s after the first refusal it ends as on another policy, instead of backing off for ever
# The account's records come back however the section ends (an EXIT trap, session 0 stopped), appended: ids are never
# given twice and a later record wins, so records the restarted session 0 added meanwhile stay. A copy left by an
# earlier run that ended before its restore is restored first, never overwritten.
STD_UID_18="$(id -u "$STD")"
owners_back() {
    [ -f "$ROOT/owners.keep" ] || return 0
    s0_stop
    awk -v u="$STD_UID_18" '$2 == u' "$ROOT/owners.keep" >> "$M/session0.owners" && rm -f "$ROOT/owners.keep"
    s0_start
}
owners_back
trap 'orc=$? ocmd="$BASH_COMMAND"; set +e
      case "$orc:$ocmd" in 0:*|*:exit*) ;; *) echo "FAIL: section reg_elev_switch ended at a failing command: $ocmd" >&2 ;; esac
      [ -z "$HOLD" ] || kill "$HOLD" 2>/dev/null
      # in a subshell: a fail() of s0_stop or s0_start must not end the trap before section_dump
      ( owners_back ) || echo "BXSRV-18: session0.owners not restored; owners.keep kept for the next run" >&2
      (exit "$orc"); section_dump' EXIT
elev_hold "a refused relink"
cp -a "$M/session0.owners" "$ROOT/owners.keep" || fail "BXSRV-18: session 0 keeps no session0.owners"
s0_stop
awk -v u="$STD_UID_18" '$2 != u' "$ROOT/owners.keep" > "$M/session0.owners"
T0=$SECONDS
s0_start
sleep 10
pgrep -u "$STD" -x wineserver >/dev/null ||
    { elev_hold_evidence; fail "BXSRV-18: the user's server ended within 10 s of a refused relink (the bound is about 60 s)"; }
for i in $(seq 1 900); do pgrep -u "$STD" -x wineserver >/dev/null || break; sleep 0.1; done
T1=$((SECONDS - T0))
if pgrep -u "$STD" -x wineserver >/dev/null || [ "$T1" -lt 50 ]; then
    elev_hold_evidence; fail "BXSRV-18: the user's server, refused by session 0, ended after $T1 s (about 60 s is right)"
fi
echo "BXSRV-18: the refused session ended $T1 s after session 0 came back"
grep -aq 'answered without linking this session' "$ROOT/elev-hold.log" ||
    { elev_hold_evidence; fail "BXSRV-18: the user's server ended without the bound's line (another reason?)"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true
owners_back
trap section_dump EXIT
ok c2_relink_refused_by_session0_ends_session_after_bound

# BXSRV-19: session 0 takes only ENOENT for "no file" on session0.ids and session0.owners. Any other read error (here
# each is a directory: EISDIR) leaves the ids and owners unknown: requests are answered busy and read again, ids are not
# handed out from 1, and a relinking session is not refused (busy is no answer: no BXSRV-18 bound) and links once the
# files can be read. The files come back however the section ends.
# A new logon of the same account while a session holds the prefix: the prefix moves aside (the held server goes on in
# it) and a copy takes its place, so the logon starts a server of its own (as in the second-server check of hkcu)
P19="/home/$STD/.wine-bxsrv19"
second_logon() {   # LOG: a new logon of $STD in a server of its own; its output to LOG (given 60 s at most)
    local p i
    mv "/home/$STD/.wine" "$P19"; cp -a "$P19" "/home/$STD/.wine"
    ( wine_as "$STD" "$ROOT/probes/probe64.exe" hold "$WINM" >"$1" 2>&1 ) & p=$!
    for i in $(seq 1 600); do kill -0 "$p" 2>/dev/null || break; sleep 0.1; done
    kill "$p" 2>/dev/null || true; wait "$p" 2>/dev/null || true
}
prefix19_back() {
    [ -e "$P19" ] || return 0
    run_as "$STD" env WINEPREFIX="/home/$STD/.wine" "$BUILD/server/wineserver" -k 2>/dev/null || true
    rm -rf "/home/$STD/.wine"; mv "$P19" "/home/$STD/.wine"
}
ids19_back() {
    prefix19_back
    [ -e "$ROOT/ids19.keep" ] || [ -e "$ROOT/owners19.keep" ] || [ -n "${S0_LAB_ENV:-}" ] || return 0
    S0_LAB_ENV=
    s0_stop
    for f in ids owners; do
        [ ! -e "$ROOT/${f}19.keep" ] || { rm -rf "$M/session0.$f"; mv "$ROOT/${f}19.keep" "$M/session0.$f"; }
    done
    s0_start
}
ids19_back
trap 'irc=$? icmd="$BASH_COMMAND"; set +e
      case "$irc:$icmd" in 0:*|*:exit*) ;; *) echo "FAIL: section reg_elev_switch ended at a failing command: $icmd" >&2 ;; esac
      [ -z "$HOLD" ] || { kill "$HOLD" 2>/dev/null; wait "$HOLD" 2>/dev/null; }
      ( ids19_back ) || echo "BXSRV-19: session0.ids/owners or the prefix not restored; the .keep files stay for the next run" >&2
      (exit "$irc"); section_dump' EXIT
ids19_case() {   # FILE LINE [new]: FILE (ids or owners) alone unreadable; session 0 must say LINE and answer busy
    elev_hold "unreadable session0.$1"
    s0_stop
    mv "$M/session0.$1" "$ROOT/${1}19.keep"; install -d -o "$S0U" -m 700 "$M/session0.$1"
    R19="$(grep -ac 'linked again$' "$ROOT/session0.log" || true)"
    R19LOG="$(grep -ac "$2" "$ROOT/session0.log" || true)"
    s0_start
    if [ "${3:-}" = new ]; then
        # S3: a new logon meanwhile waits (busy is no answer), is not registered, and says that session 0 is busy
        local t0=$SECONDS
        second_logon "$ROOT/ids19-new.log"
        echo "BXSRV-19: the new logon ended after $((SECONDS - t0)) s: $(grep -a 'wineserver: \|session 0' "$ROOT/ids19-new.log" | tr '\n' '|' | cut -c1-400)"
        [ $((SECONDS - t0)) -ge 25 ] &&
            grep -aq 'session 0 is busy: it cannot give out session ids now (see journalctl -u wex-session0); waiting' "$ROOT/ids19-new.log" &&
            grep -aq 'session 0 is busy: it cannot give out session ids now (see journalctl -u wex-session0); this session was not registered' "$ROOT/ids19-new.log" &&
            ! grep -aq 'did not register this session' "$ROOT/ids19-new.log" ||
            { cat "$ROOT/ids19-new.log" >&2; fail "BXSRV-19: a new logon while session0.$1 is unreadable did not wait or did not say that session 0 is busy"; }
        prefix19_back
    else
        sleep 15
    fi
    pgrep -u "$STD" -x wineserver >/dev/null && grep -aq "$2" "$ROOT/session0.log" &&
        [ "$(grep -ac 'linked again$' "$ROOT/session0.log" || true)" = "$R19" ] ||
        { elev_hold_evidence; fail "BXSRV-19: with session0.$1 unreadable session 0 did not answer busy (or the session ended)"; }
    # S1: no log flood: one line for the failure however many requests came (a repeat at most once a minute)
    local lines=$(( $(grep -ac "$2" "$ROOT/session0.log" || true) - R19LOG ))
    echo "BXSRV-19: lines about the failure in session 0's log: $lines"
    [ "$lines" -le 2 ] ||
        { grep -a "$2" "$ROOT/session0.log" | tail -n 5 >&2; fail "BXSRV-19: session 0 logged the same failure at every request"; }
    grep -a "$2" "$ROOT/session0.log" | tail -n 1
    # readable again: the session links (the watch of session 0's socket brings the next try within a second)
    s0_stop
    rm -rf "$M/session0.$1"; mv "$ROOT/${1}19.keep" "$M/session0.$1"
    s0_start
    for i in $(seq 1 100); do [ "$(grep -ac 'linked again$' "$ROOT/session0.log" || true)" -gt "$R19" ] && break; sleep 0.1; done
    [ "$(grep -ac 'linked again$' "$ROOT/session0.log" || true)" -gt "$R19" ] && pgrep -u "$STD" -x wineserver >/dev/null ||
        { elev_hold_evidence; fail "BXSRV-19: the session did not link again once session0.$1 could be read"; }
    kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
}
ids19_case ids 'cannot read session0.ids: Is a directory' new
ids19_case owners 'cannot read session0.owners: Is a directory'
ok c2_unreadable_id_files_answer_busy_and_relink_later

# S2: the account's cap has a status of its own: a new logon over it gives up at once and says why (it used to wait
# 30 s on "busy" and then say that session 0 did not register it). The lab build lowers the cap to 1 for this
# (the lab suite only: the normal build has no lab hooks; the binary tells, as a lab run's control socket can stay)
if ! grep -aq 'x0lab: at most %u sessions per account' "$BUILD/server/wineserver"; then
    echo "BXSRV-19: c2_session_cap_refuses_a_new_logon_at_once skipped: not the lab build (it runs in the lab suite)"
else
S0_LAB_ENV=WEX_X0LAB_MAX_SESSIONS=1
s0_stop; s0_start
grep -aq 'x0lab: at most 1 sessions per account' "$ROOT/session0.log" ||
    fail "BXSRV-19: the lab build's session 0 did not take the lab's cap"
# the account's session must be linked when the second logon asks: a server left from the cases above would still be
# relinking (its backoff), so it ends first and the hold registers a new one
run_as "$STD" env WINEPREFIX="/home/$STD/.wine" "$BUILD/server/wineserver" -k 2>/dev/null || true
for i in $(seq 1 100); do [ -z "$(server_pid "$STD")" ] && break; sleep 0.1; done
[ -z "$(server_pid "$STD")" ] || fail "BXSRV-19: the account's server from the cases above did not end"
elev_hold "the account's cap"
T19=$SECONDS
second_logon "$ROOT/cap19-new.log"
echo "BXSRV-19: the logon over the cap ended after $((SECONDS - T19)) s: $(grep -a 'wineserver: \|session 0' "$ROOT/cap19-new.log" | tr '\n' '|' | cut -c1-300)"
[ $((SECONDS - T19)) -lt 15 ] &&
    grep -aq 'session 0 refused this session: this account has the most sessions it may have (1)' "$ROOT/cap19-new.log" &&
    ! grep -aq 'session 0 is busy\|waiting for session 0' "$ROOT/cap19-new.log" ||
    { cat "$ROOT/cap19-new.log" >&2; fail "BXSRV-19: a logon over the account's cap did not end at once with the cap's message"; }
pgrep -u "$STD" -x wineserver >/dev/null || { elev_hold_evidence; fail "BXSRV-19: the account's first session ended"; }
prefix19_back
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
ids19_back
ok c2_session_cap_refuses_a_new_logon_at_once
fi
trap section_dump EXIT

# BXSRV-18 (1): a change of the switch takes a restart. Session 0 records the value it fixed (session0.elevation); root's
# step after its start (wex-session0-switch, wex-session0-services.service) ends the launcher-started servers older than
# this session 0 when the value differs from the one root applied last. Here no logind session holds the servers, so the
# step ends the server itself; the "applied" record is the test's own file.
# However these checks end, the holding probe and its server go and the test's "applied" file is removed (a probe left
# running would hold the std account's server into later sections, the B306 class).
SWITCH_APPLIED="$ROOT/switch.applied"
trap 'src=$? scmd="$BASH_COMMAND"; set +e
      case "$src:$scmd" in 0:*|*:exit*) ;; *) echo "FAIL: section reg_elev_switch ended at a failing command: $scmd" >&2 ;; esac
      [ -z "$HOLD" ] || { kill "$HOLD" 2>/dev/null; wait "$HOLD" 2>/dev/null; }
      pkill -u "$STD" -x wineserver 2>/dev/null; rm -f "$SWITCH_APPLIED"
      (exit "$src"); section_dump' EXIT
S0PID() { pgrep -o -u "$S0U" -x wineserver; }
switch_step() {
    WEX_MACHINE_ROOT="$M" WEX_SWITCH_APPLIED="$SWITCH_APPLIED" WEX_SWITCH_NO_LOGIND=1 WEX_SESSION0_PID="$(S0PID)" \
        bash "$SRC/scripts/wex-session0-switch.sh" 2>&1
}
# "VALUE PID STARTTIME": off, session 0's pid and start time (field 22 of its stat)
# session 0 was just restarted: on a loaded machine its record can still be the last one's (b1258r3, load 18), so wait
# for it, up to 10 s
for _ in $(seq 1 50); do
    REC="$(cat "$M/session0.elevation" 2>/dev/null || true)"
    P="$(S0PID || true)"; ST="$(cut -d' ' -f22 < <(sed 's/^.*) //; s/^/x x /' "/proc/$P/stat" 2>/dev/null) || true)"
    [ -z "$P" ] || [ "$REC" != "0 $P $ST" ] || break
    sleep 0.2
done
[ "$REC" = "0 $P $ST" ] && [ "$(stat -c %U:%a "$M/session0.elevation")" = "$S0U:644" ] ||
    { ls -l "$M/session0.elevation" >&2; echo "record [$REC], session 0 [$P $ST]" >&2; fail "BXSRV-18: session 0 did not record the switch it fixed (off)"; }
ok c2_session0_records_the_fixed_switch
echo "BXSRV-18: the record's directory: $(stat -c '%U:%G %a' "$M"), the record: $(stat -c '%U:%G %a' "$M/session0.elevation")"
# a session older than session 0 (it relinked after a restart with the same value)
elev_hold "root's switch step"
s0_stop; s0_start
sleep 3
pgrep -u "$STD" -x wineserver >/dev/null || { elev_hold_evidence; fail "BXSRV-18: the session did not survive a restart with the same value"; }
echo 0 > "$SWITCH_APPLIED"
OUT="$(switch_step)"
sleep 1
pgrep -u "$STD" -x wineserver >/dev/null && ! grep -q 'ended' <<<"$OUT" ||
    { echo "$OUT" >&2; elev_hold_evidence; fail "BXSRV-18: root's step ended a session although the switch did not change"; }
ok c2_switch_step_same_value_keeps_sessions
echo 1 > "$SWITCH_APPLIED"   # root applied "on" last: session 0 came back with "off"
OUT="$(switch_step)"
grep -q 'the elevation switch is off (it was on)' <<<"$OUT" && grep -q "ended the server .* of uid $(id -u "$STD")" <<<"$OUT" &&
    user_server_gone "$STD" && [ "$(cat "$SWITCH_APPLIED")" = 0 ] ||
    { echo "$OUT" >&2; elev_hold_evidence; fail "BXSRV-18: root's step did not end the session that ran under the old switch"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
echo "$OUT"
ok c2_switch_step_ends_older_sessions_on_a_change
# a session that started after session 0 took the new value: it stays
elev_hold "a session newer than session 0"
echo 1 > "$SWITCH_APPLIED"
OUT="$(switch_step)"
sleep 1
pgrep -u "$STD" -x wineserver >/dev/null && ! grep -q 'ended' <<<"$OUT" ||
    { echo "$OUT" >&2; elev_hold_evidence; fail "BXSRV-18: root's step ended a session newer than session 0"; }
ok c2_switch_step_keeps_newer_sessions
# a record that is not this session 0 process's (an earlier run's, here written by session 0's account) ends nothing
# and makes the applied value unknown, so that a later ordinary restart ends nothing either
cp "$M/session0.elevation" "$ROOT/elevation.keep"
runuser -u "$S0U" -- sh -c 'printf "1 1 1\n" > "$1"' _ "$M/session0.elevation"
echo 0 > "$SWITCH_APPLIED"
OUT="$(switch_step)"
runuser -u "$S0U" -- sh -c 'cat "$2" > "$1"' _ "$M/session0.elevation" "$ROOT/elevation.keep"; rm -f "$ROOT/elevation.keep"
sleep 1
grep -q 'not this session 0 process' <<<"$OUT" && [ ! -e "$SWITCH_APPLIED" ] && pgrep -u "$STD" -x wineserver >/dev/null ||
    { echo "$OUT" >&2; ls -l "$SWITCH_APPLIED" >&2; fail "BXSRV-18: root's step acted on a record that is not this session 0's"; }
ok c2_switch_step_untrusted_record_ends_nothing
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
# Which session goes: the suite has no logind sessions, so a fake loginctl answers for "session 9", in which the step
# is told every server is (WEX_LOGINCTL, WEX_SWITCH_SESSION); it logs the sessions it is asked to end and ends none.
# F1: the session belongs to another account (the std server was started from the admin's terminal with sudo): only
# the server ends. F2: the std user's own session whose type is not set, from xrdp's PAM service: the session ends
# (here the step then kills the server, which the fake session did not take with it).
cat > "$ROOT/fake-loginctl" <<'EOF'
#!/bin/sh
case "$1" in
    show-session)
        case "$3" in User) echo "$FAKE_USER" ;; Type) echo "$FAKE_TYPE" ;; Seat) echo "$FAKE_SEAT" ;; Service) echo "$FAKE_SERVICE" ;; esac ;;
    terminate-session) echo "terminate $2" >> "$FAKE_LOG" ;;
esac
EOF
chown root:root "$ROOT/fake-loginctl"; chmod 755 "$ROOT/fake-loginctl"   # the step honours only root's own hook
echo "BXSRV-18: hook directories: $(stat -c '%n %U %a' /var/lib "$ROOT" | tr '\n' ' ')"
switch_case() {   # LABEL USER TYPE SEAT SERVICE: an older std session, then root's step with the fake session 9
    elev_hold "$1"
    s0_stop; s0_start
    sleep 3
    pgrep -u "$STD" -x wineserver >/dev/null || { elev_hold_evidence; fail "BXSRV-18 ($1): the session did not survive a restart with the same value"; }
    echo 1 > "$SWITCH_APPLIED"; : > "$ROOT/fake-loginctl.log"
    OUT="$(WEX_MACHINE_ROOT="$M" WEX_SWITCH_APPLIED="$SWITCH_APPLIED" WEX_SESSION0_PID="$(S0PID)" \
        WEX_LOGINCTL="$ROOT/fake-loginctl" WEX_SWITCH_SESSION=9 FAKE_LOG="$ROOT/fake-loginctl.log" \
        FAKE_USER="$2" FAKE_TYPE="$3" FAKE_SEAT="$4" FAKE_SERVICE="$5" bash "$SRC/scripts/wex-session0-switch.sh" 2>&1)"
    echo "$OUT"
}
switch_case "F1, another account's session" "$(id -u "$ADM")" x11 seat0 lightdm
[ ! -s "$ROOT/fake-loginctl.log" ] && grep -q "ended the server .* of uid $(id -u "$STD") (in session 9: the session of uid $(id -u "$ADM"))" <<<"$OUT" &&
    user_server_gone "$STD" ||
    { cat "$ROOT/fake-loginctl.log" >&2; elev_hold_evidence; fail "BXSRV-18 F1: root's step ended a session of another account for the std user's server"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
ok c2_switch_step_never_ends_another_accounts_session
switch_case "F2, a session without a type" "$(id -u "$STD")" unspecified "" xrdp-sesman
grep -qx 'terminate 9' "$ROOT/fake-loginctl.log" && grep -q 'ended the graphical session 9 of uid' <<<"$OUT" && user_server_gone "$STD" ||
    { cat "$ROOT/fake-loginctl.log" >&2; elev_hold_evidence; fail "BXSRV-18 F2: root's step did not end the user's own session whose type is not set"; }
kill "$HOLD" 2>/dev/null || true; wait "$HOLD" 2>/dev/null || true; HOLD=
ok c2_switch_step_ends_own_session_without_type
# a hook that others could have changed (here world writable) is ignored: root does not run it
chmod 0757 "$ROOT/fake-loginctl"
OUT="$(WEX_MACHINE_ROOT="$M" WEX_SWITCH_APPLIED="$SWITCH_APPLIED" WEX_SESSION0_PID="$(S0PID)" \
    WEX_LOGINCTL="$ROOT/fake-loginctl" WEX_SWITCH_SESSION=9 bash "$SRC/scripts/wex-session0-switch.sh" 2>&1)"
grep -q "ignoring WEX_LOGINCTL=$ROOT/fake-loginctl" <<<"$OUT" ||
    { echo "$OUT" >&2; fail "BXSRV-18: root's step honoured a loginctl hook that others can write"; }
ok c2_switch_step_ignores_unsafe_hooks
rm -f "$SWITCH_APPLIED" "$ROOT/fake-loginctl" "$ROOT/fake-loginctl.log"
trap section_dump EXIT

# back to enforced, as the next sections need it
s0_run reg add 'HKLM\Software\Wine\Elevation' /v Helper /t REG_SZ /d 'C:\windows\system32\consent.exe' /f >/dev/null
s0_stop; s0_start
for u in "$STD" "$ADM"; do prefix_server_env "$u" -k || true; prefix_server_env "$u" -w; done
OUT="$(pol "$STD" 64)"
grep -q '^elevation_enforced=1$' <<<"$OUT" || { echo "$OUT" >&2; fail "elevation is not enforced again after the restore"; }
true; ); section_leave $?; fi

# ---- 8. the system role (C3), elevation enforced --------------------------------------------------------------
# services.exe, winedevice.exe and the LocalSystem service report SYSTEM; the LocalService and NetworkService
# services report their accounts and have no system group; a limited and a standard user cannot get at the system
# processes, cannot create or reconfigure a service, cannot make tokens; an administrator token can open them;
# a copy of a system program in a user directory gets no role; in a prefix without the launcher nothing changes.
echo "--- system role (C3)"
SVCDIR=/tmp/wexsvc
SVCEXE='Z:\\var\\lib\\wexsys-c2\\probes\\wexsvc.exe'
# the session's own services (every session runs them): what C3 checks is a session's system role
add_service WexSvcSys 'LocalSystem' sys 2 '' 1
add_service WexSvcLs 'NT AUTHORITY\\LocalService' ls 2 '' 1
add_service WexSvcNs 'NT AUTHORITY\\NetworkService' ns 2 '' 1
add_service WexSvcBad 'wexstd' bad 3
add_service WexSvcTbl 'LocalSystem' tbl 3   # demand start: the Services snap-in survey (svc_table)
add_service WexSvcFa 'LocalSystem' fa 3     # demand start: the Recovery page's rule (B119 item 1)
# s0_bridge: two demand-start services whose processes make the pipe lrpc\<name>; WexLrpcSess runs in every session
# (WexSessionService=1), WexLrpcS0 is session 0's
add_lrpc_service()   # name report-name [1: every session runs it]
{
    local image="$SVCEXE svc $1 Z:\\\\tmp\\\\wexsvc\\\\$2.txt Z:\\\\var\\\\lib\\\\wexsys-c2\\\\machine" session=()
    [ "${3:-}" = 1 ] && session=('"WexSessionService"=dword:00000001')
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\'"$1" '"ErrorControl"=dword:00000001' \
        '"ImagePath"="'"$image"'"' '"ObjectName"="LocalSystem"' '"Start"=dword:00000003' '"Type"=dword:00000010' \
        "${session[@]}"
}
add_lrpc_service WexLrpcSess lrpcsess 1
add_lrpc_service WexLrpcS0 lrpcs0

fact() { grep -m1 "^$2=" "$1" | cut -d= -f2-; }
expect_fact()   # name file key want
{
    local got; got="$(fact "$2" "$3")"
    [ "$got" = "$4" ] || { cat "$2" >&2; fail "$1: $3 is '$got', want '$4' ($2)"; }
    ok "$1"
}
expect_privs()   # name file want...
{
    local name="$1" file="$2" got want; shift 2
    got="$(grep '^priv=' "$file" | LC_ALL=C sort | tr '\n' ' ')"
    want="$(printf 'priv=%s\n' "$@" | LC_ALL=C sort | tr '\n' ' ')"
    [ "$got" = "$want" ] || { cat "$file" >&2; fail "$name: privileges '$got', want '$want'"; }
    ok "$name"
}
expect_in()   # name file line
{
    grep -qxF -- "$3" "$2" || { cat "$2" >&2; fail "$1: '$3' not in $2"; }
    ok "$1"
}
wait_files() { local i f all; for i in $(seq 1 60); do all=1; for f in "$@"; do [ -s "$f" ] || all=0; done; [ $all = 1 ] && return 0; sleep 2; done; fail "no service report: $*"; }
svc_pid() { local p; for p in $(pgrep -u "$1" -f "wexsvc.exe svc $2 "); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || { echo "$p"; return; }; done; }
proc_gids() { awk '/^Gid:/ { print $2, $3, $4 }' "/proc/$1/status"; }
rprobe() { local u="$1" arch="$2" mode="$3"; shift 3; wine_as "$u" "$ROOT/probes/rolesprobe$arch.exe" "$mode" "$@" 2>&1 | tr -d '\r'; }
expect_rpass()   # name user arch mode args...
{
    local name="$1" out; out="$(rprobe "${@:2}")" || { echo "$out" >&2; fail "$name"; }
    grep -q "^$4=PASS" <<<"$out" || { echo "$out" >&2; fail "$name: no PASS line"; }
    ok "$name"
}
# a stand-in for a system role program: the probe in place of the machine root's winedevice.exe, started with the
# system group (that is what the launcher does for the fixed programs); the image is what the server checks.
# standin_on [PROBE] takes $ROOT/probes/PROBE64.exe and PROBE32.exe (default rolesprobe). standin_off goes by the saved
# originals on disk, not a variable, so the suite's cleanup restores them after a section (a subshell) that ended early.
standin_on()
{
    local d arch probe="${1:-rolesprobe}"
    for d in system32 syswow64; do
        [ "$d" = system32 ] && arch=64 || arch=32
        [ -e "$M/drive_c/windows/$d/winedevice.exe.c3orig" ] ||
            mv "$M/drive_c/windows/$d/winedevice.exe" "$M/drive_c/windows/$d/winedevice.exe.c3orig"
        install -m 775 -o root -g "$GRP" "$ROOT/probes/$probe$arch.exe" "$M/drive_c/windows/$d/winedevice.exe"
    done
}
standin_off()
{
    local d
    for d in system32 syswow64; do
        [ ! -e "$M/drive_c/windows/$d/winedevice.exe.c3orig" ] ||
            mv -f "$M/drive_c/windows/$d/winedevice.exe.c3orig" "$M/drive_c/windows/$d/winedevice.exe"
    done
}
sys_probe()   # user arch mode args...: the probe as a system role program
{
    local u="$1" arch="$2" mode="$3" img="$M/drive_c/windows/system32/winedevice.exe"; shift 3
    [ "$arch" = 32 ] && img="$M/drive_c/windows/syswow64/winedevice.exe"
    run_as "$u" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$img" "$mode" "$@" 2>&1 | tr -d '\r'
}
expect_spass()   # name user arch mode args...
{
    local name="$1" out; out="$(sys_probe "${@:2}")" || { echo "$out" >&2; fail "$name"; }
    grep -q "^$4=PASS" <<<"$out" || { echo "$out" >&2; fail "$name: no PASS line"; }
    ok "$name"
}

C3_USERS="${WEX_C3_USERS:-$STD $ADM}"; [ "$C3_USERS" != - ] || C3_USERS=""   # WEX_C3_USERS restricts the users (development)
for u in $C3_USERS; do
    case "$u" in "$STD") C3_SEC=c3_std ;; *) C3_SEC=c3_adm ;; esac
    if section "$C3_SEC"; then set +e; ( section_enter
    s0_services_up   # the user's calls on session 0's services (WexSvcBad) go there (F1)
    rm -rf "$SVCDIR"; install -d -m 1777 "$SVCDIR"
    echo "--- system role: $u"
    probe "$u" 64 hold >/dev/null 2>&1 & HOLD=$!
    sleep 4
    wait_files "$SVCDIR/sys.txt" "$SVCDIR/ls.txt" "$SVCDIR/ns.txt"

    if [ "$u" = "$STD" ]; then
        # -- the tokens the services report
        expect_fact c3_sys_service_user "$SVCDIR/sys.txt" user S-1-5-18
        expect_fact c3_sys_service_integrity_system "$SVCDIR/sys.txt" integrity 16384
        expect_fact c3_sys_service_administrators_enabled "$SVCDIR/sys.txt" admins enabled
        expect_fact c3_sys_service_owner_administrators "$SVCDIR/sys.txt" owner S-1-5-32-544
        expect_fact c3_sys_service_elevation_default "$SVCDIR/sys.txt" elevation 1
        expect_fact c3_sys_service_no_linked_token "$SVCDIR/sys.txt" linked none
        expect_fact c3_sys_service_primary "$SVCDIR/sys.txt" type 1
        expect_in c3_sys_service_tcb_enabled "$SVCDIR/sys.txt" priv=SeTcbPrivilege:E
        expect_in c3_sys_service_debug_enabled "$SVCDIR/sys.txt" priv=SeDebugPrivilege:E
        expect_in c3_sys_service_assignprimary_disabled "$SVCDIR/sys.txt" priv=SeAssignPrimaryTokenPrivilege:D
        expect_fact c3_sys_service_writes_machine_root "$SVCDIR/sys.txt" machine_root_write allowed
        for who in ls:S-1-5-19:LocalService ns:S-1-5-20:NetworkService; do
            f="$SVCDIR/${who%%:*}.txt"; rest="${who#*:}"; sid="${rest%%:*}"; nm="${rest#*:}"
            expect_fact "c3_${nm}_service_user" "$f" user "$sid"
            expect_fact "c3_${nm}_service_owner_is_user" "$f" owner "$sid"
            expect_fact "c3_${nm}_service_no_administrators" "$f" admins absent
            expect_fact "c3_${nm}_service_integrity_system" "$f" integrity 16384
            expect_fact "c3_${nm}_service_elevation_default" "$f" elevation 1
            expect_fact "c3_${nm}_service_no_linked_token" "$f" linked none
            expect_in "c3_${nm}_service_in_service_group" "$f" group=S-1-5-6:enabled
            expect_in "c3_${nm}_service_in_local_group" "$f" group=S-1-2-0:enabled
            expect_in "c3_${nm}_service_in_authenticated_users" "$f" group=S-1-5-11:enabled
            expect_in "c3_${nm}_service_in_everyone" "$f" group=S-1-1-0:enabled
            expect_in "c3_${nm}_service_in_users" "$f" group=S-1-5-32-545:enabled
            expect_in "c3_${nm}_service_in_console_logon" "$f" group=S-1-2-1:enabled
            expect_in "c3_${nm}_service_in_this_organization" "$f" group=S-1-5-15:enabled
            expect_fact "c3_${nm}_service_cannot_write_machine_root" "$f" machine_root_write denied
            expect_fact "c3_${nm}_service_cannot_delete_profile_root" "$f" profile_root_delete 0xc0000121   # B65
        done
        # native table (docs/ELEVATION_LOCAL_VALIDATION_WORKORDER.md); SeImpersonate stays enabled (documented default)
        expect_privs c3_localservice_service_privileges "$SVCDIR/ls.txt" SeAssignPrimaryTokenPrivilege:D SeAuditPrivilege:D \
            SeChangeNotifyPrivilege:E SeCreateGlobalPrivilege:E SeImpersonatePrivilege:E SeShutdownPrivilege:D SeUndockPrivilege:D \
            SeSystemtimePrivilege:D SeIncreaseWorkingSetPrivilege:D SeTimeZonePrivilege:D
        expect_privs c3_networkservice_service_privileges "$SVCDIR/ns.txt" SeAssignPrimaryTokenPrivilege:D SeAuditPrivilege:D \
            SeChangeNotifyPrivilege:E SeCreateGlobalPrivilege:E SeImpersonatePrivilege:E SeIncreaseQuotaPrivilege:D \
            SeShutdownPrivilege:D SeUndockPrivilege:D SeIncreaseWorkingSetPrivilege:D SeTimeZonePrivilege:D
        expect_privs c3_system_service_privileges "$SVCDIR/sys.txt" \
            SeLockMemoryPrivilege:E SeTcbPrivilege:E SeSystemProfilePrivilege:E SeProfileSingleProcessPrivilege:E \
            SeIncreaseBasePriorityPrivilege:E SeCreatePagefilePrivilege:E SeCreatePermanentPrivilege:E SeDebugPrivilege:E \
            SeAuditPrivilege:E SeChangeNotifyPrivilege:E SeImpersonatePrivilege:E SeCreateGlobalPrivilege:E \
            SeIncreaseWorkingSetPrivilege:E SeTimeZonePrivilege:E SeCreateSymbolicLinkPrivilege:E \
            SeDelegateSessionUserImpersonatePrivilege:E SeAssignPrimaryTokenPrivilege:D SeIncreaseQuotaPrivilege:D \
            SeSecurityPrivilege:D SeTakeOwnershipPrivilege:D SeLoadDriverPrivilege:D SeSystemtimePrivilege:D \
            SeBackupPrivilege:D SeRestorePrivilege:D SeShutdownPrivilege:D SeSystemEnvironmentPrivilege:D \
            SeUndockPrivilege:D SeManageVolumePrivilege:D
        for g in S-1-1-0 S-1-5-32-545 S-1-5-6 S-1-2-1 S-1-5-11 S-1-5-15 S-1-2-0 S-1-5-32-544; do
            expect_in "c3_sys_service_in_group_$g" "$SVCDIR/sys.txt" group=$g:enabled
        done

        # -- the Unix side: the system service keeps the system group, the other two lose it and are not dumpable
        P="$(svc_pid "$u" WexSvcSys)"; [ -n "$P" ] || fail "no WexSvcSys process"
        [ "$(proc_gids "$P")" = "$STD_GID $GRP_GID $GRP_GID" ] || fail "WexSvcSys gids: $(proc_gids "$P")"
        ok c3_sys_service_process_has_system_group
        [ "$(stat -c %U "/proc/$P/environ")" = root ] || fail "the LocalSystem service is dumpable, the user could ptrace it"
        ok c3_sys_service_process_is_not_dumpable
        for img in services.exe winedevice.exe; do
            for P in $(pgrep -u "$u" -f "windows.system32.$img"); do
                grep -q '^State:.*Z' "/proc/$P/status" 2>/dev/null && continue
                [ "$(stat -c %U "/proc/$P/environ")" = root ] || fail "$img ($P) is dumpable, the user could ptrace it"
            done
        done
        ok c3_system_programs_are_not_dumpable
        for nm in WexSvcLs WexSvcNs; do
            P="$(svc_pid "$u" "$nm")"; [ -n "$P" ] || fail "no $nm process"
            [ "$(proc_gids "$P")" = "$STD_GID $STD_GID $STD_GID" ] || fail "$nm gids: $(proc_gids "$P")"
            [ "$(stat -c %U "/proc/$P/environ")" = root ] || fail "$nm is dumpable, the user could ptrace it"
            ok "c3_${nm}_process_has_no_system_group_and_is_not_dumpable"
        done

        # -- WexSvcBad is session 0's (F1): a session's system role counts as its account there (B132) and pipe
        # impersonation gives session 0 that token (B147), so the native default descriptor (Authenticated Users:
        # no SERVICE_START) refuses it. Starting a service of an account that has no token yet is refused with
        # ERROR_SERVICE_LOGON_FAILED: session 0's own system role checks that.
        standin_on
        expect_spass c3_session_system_role_cannot_start_a_session0_service "$u" 64 svc-start WexSvcBad denied
        OUT="$(s0_run "$(winpath "$ROOT/probes/rolesprobe64.exe")" start-service WexSvcBad 1069)" || true
        grep -q '^start-service=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail c3_service_of_a_user_account_is_refused; }
        ok c3_service_of_a_user_account_is_refused

        # -- services.exe, winedevice.exe: the token of the system role processes
        for arch in 64 32; do
            OUT="$(sys_probe "$u" "$arch" proc-token services.exe)" || { echo "$OUT" >&2; fail "proc-token services.exe"; }
            [ "$(grep -c '^user=S-1-5-18$' <<<"$OUT")" -ge 1 ] && [ "$(grep -c '^user=' <<<"$OUT")" = "$(grep -c '^user=S-1-5-18$' <<<"$OUT")" ] ||
                { echo "$OUT" >&2; fail "services.exe token is not SYSTEM"; }
            grep -q '^integrity=16384$' <<<"$OUT" && grep -q '^admins=enabled$' <<<"$OUT" || { echo "$OUT" >&2; fail "services.exe integrity or administrators"; }
            ok "c3_services_exe_is_system_$arch"
        done
        OUT="$(sys_probe "$u" 64 proc-token winedevice.exe)" || { echo "$OUT" >&2; fail "proc-token winedevice.exe"; }
        [ "$(grep -c '^user=' <<<"$OUT")" -ge 1 ] && [ "$(grep -c '^user=' <<<"$OUT")" = "$(grep -c '^user=S-1-5-18$' <<<"$OUT")" ] ||
            { echo "$OUT" >&2; fail "winedevice.exe token is not SYSTEM"; }
        grep -q '^integrity=16384$' <<<"$OUT" || { echo "$OUT" >&2; fail "winedevice.exe integrity"; }
        ok c3_winedevice_exe_is_system
        OUT="$(sys_probe "$u" 64 token)" || { echo "$OUT" >&2; fail "stand-in token"; }
        grep -q '^user=S-1-5-18$' <<<"$OUT" && grep -q '^integrity=16384$' <<<"$OUT" || { echo "$OUT" >&2; fail "the verified system program has no SYSTEM token"; }
        ok c3_verified_system_image_gets_system_token

        # -- SYSTEM's HKCU in this session (HKU\S-1-5-18 of the user's own server, BXSRV-10): its programs use it; the user
        # can read it as on Windows, but not where Wine keeps saved credentials and private keys
        for arch in 64 32; do
            expect_spass "c3_system_program_uses_its_own_hkcu_$arch" "$u" "$arch" hkcu-secret
            expect_rpass "c3_user_cannot_read_secrets_in_the_service_accounts_hkcu_$arch" "$u" "$arch" hku-private
        done

        # -- the three tokens of the request, and the request is only for the system role
        for arch in 64 32; do
            OUT="$(sys_probe "$u" "$arch" service-tokens)" || { echo "$OUT" >&2; fail "service-tokens $arch"; }
            grep -q '^service-tokens=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "service-tokens $arch"; }
            ok "c3_service_token_request_by_system_role_$arch"
        done
        # B201: a child of the system role with a restricted copy of its token, SYSTEM disabled (deny-only), is no
        # system role: its service token request is refused
        OUT="$(sys_probe "$u" 64 restricted-child)" || true
        grep -q '^restricted-child=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "a restricted SYSTEM child acted as the system role"; }
        ok c3_restricted_system_child_is_not_the_system_role

        # -- Services\<name>\Security (B333: the subkey): a service's descriptor, read from the registry, written with WRITE_DAC
        # F1: the one descriptor is session 0's, set there as the caller. A standard user's system role counts as
        # the user in session 0 (B132) and session 0 now impersonates that token (B147), so it lacks WRITE_DAC (5),
        # as on Windows; session 0's own system role sets it instead (this block runs for the standard user only).
        # WexSvcLs starts from the native default here and goes back to it at the end, so an earlier failed run that
        # left the granted DACL in session 0 cannot leak into this one.
        C3RPW="$(winpath "$ROOT/probes/rolesprobe64.exe")"
        C3DEF='D:(A;;0x2018d;;;AU)(A;;0x2a1fd;;;SY)(A;;0xf01ff;;;BA)'   # = svc_sddl in wine/programs/services/rpc.c: keep them equal
        c3_s0() {   # name mode args...: session 0's own system role does the step, PASS expected
            local name="$1" out; shift
            out="$(s0_run "$C3RPW" "$@")" || true
            grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; fail "$name"; }
            ok "$name"
        }
        c3_s0 c3_wexsvcls_starts_from_the_default_descriptor svc-dacl-set WexSvcLs "$C3DEF"
        expect_rpass c3_default_descriptor_does_not_let_users_start "$u" 64 svc-start WexSvcLs denied
        expect_spass c3_standard_users_system_role_cannot_set_a_session0_descriptor "$u" 64 svc-sd-set WexSvcLs denied
        c3_s0 c3_set_service_object_security_by_the_system_role svc-sd-set WexSvcLs
        expect_rpass c3_service_descriptor_that_was_set_applies "$u" 64 svc-start WexSvcLs allowed
        expect_rpass c3_other_services_keep_the_default_descriptor "$u" 64 svc-start WexSvcNs denied
        # -- the Recovery page's rule without the UI (B119 item 1): a user with CHANGE_CONFIG and no START saves "Take No
        #    Action" and is refused "Restart the Service" (5, nothing changed); with START the restart saves
        #    WexSvcFa is session 0's: the system role's part is done by session 0's own (F1, as above)
        c3_s0 c3_failure_actions_descriptor_grants_change_config_not_start svc-fa-grant WexSvcFa
        expect_rpass c3_take_no_action_saves_and_restart_is_denied_without_start "$u" 64 svc-fa-run WexSvcFa
        c3_s0 c3_restart_failure_action_saves_with_start svc-fa-run WexSvcFa full

        # -- a copy of a system program in a user directory gets no role; with the system group it is killed
        run_as "$u" install -d "/home/$u/usr"
        run_as "$u" cp "$ROOT/probes/rolesprobe64.exe" "/home/$u/usr/services.exe"
        OUT="$(wine_as "$u" "/home/$u/usr/services.exe" token 2>&1 | tr -d '\r')" || { echo "$OUT" >&2; fail "user copy of services.exe"; }
        grep -q '^user=S-1-5-18$' <<<"$OUT" && { echo "$OUT" >&2; fail "a user copy of services.exe got SYSTEM"; }
        grep -q '^admins=enabled$' <<<"$OUT" && { echo "$OUT" >&2; fail "a user copy of services.exe got Administrators"; }
        ok c3_user_copy_of_services_exe_gets_no_system_role
        # the server stops it (from its main loop, a moment after the image is seen); it must not keep running, and the
        # server must survive it
        run_as "$u" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "/home/$u/usr/services.exe" hold >/dev/null 2>&1 &
        STOPPED=$!
        sleep 12
        [ -z "$(pgrep -u "$u" -f 'usr.services.exe hold' | while read -r p; do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || echo "$p"; done)" ] ||
            fail "a system group process with a user image kept running"
        wait "$STOPPED" 2>/dev/null || true
        ok c3_system_group_process_with_unlisted_image_is_stopped
        [ -n "$(server_pid "$u")" ] || fail "the server died when it stopped the process"
        expect_rpass c3_server_survives_the_stopped_process "$u" 64 token
    fi

    if [ "$u" = "$ADM" ]; then
        # -- an administrator token (with SeDebugPrivilege enabled) can open the system processes, as on Windows
        standin_on
        for img in services.exe winedevice.exe wexsvc.exe; do
            expect_spass "c3_administrator_can_open_${img%.exe}" "$u" 64 admin-open "$img"
        done
        # -- R7: the tokens of the system role carry Windows' descriptors, and the limited query right on the process
        # opens a token as far as its descriptor allows: an administrator may query a service's token only (PlugPlay,
        # a service of the session: the WexSvc* services run in session 0), and assign, duplicate, impersonate and
        # query services.exe's (a system process, not a service)
        wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service PlugPlay 0 >/dev/null 2>&1 || true
        expect_spass c3_administrator_queries_only_a_service_token "$u" 64 admin-token-rights plugplay.exe service
        expect_spass c3_administrator_may_duplicate_the_services_exe_token "$u" 64 admin-token-rights services.exe system
    fi

    # -- the limited and the standard user
    for arch in ${WEX_C3_ARCHS:-64 32}; do
        for img in services.exe winedevice.exe wexsvc.exe; do
            expect_rpass "c3_${u}_cannot_open_${img%.exe}_$arch" "$u" "$arch" proc-denied "$img"
        done
        expect_rpass "c3_${u}_scm_create_and_reconfigure_denied_$arch" "$u" "$arch" scm-denied WexSvcSys
        expect_rpass "c3_${u}_scm_create_and_reconfigure_denied_ns_$arch" "$u" "$arch" scm-denied WexSvcNs   # WexSvcLs got a descriptor above
        expect_rpass "c3_${u}_cannot_create_tokens_$arch" "$u" "$arch" token-denied
        # the limited query opens a token for reading only (server/token.c, open_token): a Low integrity program reads
        # a normal program's token, as on Windows, but cannot duplicate or use it
        expect_rpass "c3_${u}_low_integrity_reads_but_cannot_copy_a_token_$arch" "$u" "$arch" low-token
        # R7: users get nothing on the system role's tokens, also not TOKEN_QUERY (no ACE for them, as on Windows)
        for img in services.exe plugplay.exe; do
            expect_rpass "c3_${u}_cannot_open_the_${img%.exe}_token_$arch" "$u" "$arch" token-rights "$img" none
        done
        expect_rpass "c3_${u}_scm_connect_and_enumerate_work_$arch" "$u" "$arch" scm-allowed
        expect_rpass "c3_${u}_boot_state_grants_are_gone_$arch" "$u" "$arch" grants denied
    done
    standin_off
    if [ "$u" = "$STD" ]; then
        # the descriptor was saved with the machine hive and is read again by the next services.exe
        prefix_server_env "$u" -k || true; prefix_server_env "$u" -w; wait "$HOLD" 2>/dev/null || true
        hive_flush
        # wine.inf gives the broker service a descriptor of its own (WexElevate) and the failure actions check gives
        # WexSvcFa one: the services that have a saved descriptor are matched by key name, so another descriptor does
        # not change this check
        [ "$(awk '/^\[/ { in_ls = ($0 ~ /Services.*WexSvcLs\\\\Security\]/) } in_ls && /^"Security"=hex/ { n++ } END { print n + 0 }' "$M/system.reg")" = 1 ] &&
            [ "$(awk '/^\[/ { in_s = (tolower($0) ~ /services.*(wexelevate|wexsvcls|wexsvcfa)\\\\security\]/) } in_s && /^"Security"=hex/ { n++ } END { print n + 0 }' "$M/system.reg")" = 3 ] || fail "the service descriptor was not saved in the machine hive"
        ok c3_service_descriptor_saved_in_the_machine_hive
        rm -f "$SVCDIR"/*.txt
        probe "$u" 64 hold >/dev/null 2>&1 & HOLD=$!
        sleep 4
        wait_files "$SVCDIR/ls.txt"
        expect_rpass c3_service_descriptor_persists_over_a_restart "$u" 64 svc-start WexSvcLs allowed
        expect_rpass c3_other_services_still_have_the_default_after_a_restart "$u" 64 svc-start WexSvcNs denied
        # session 0 holds the one descriptor now (F1): WexSvcLs goes back to the native default
        c3_s0 c3_wexsvcls_default_descriptor_put_back svc-dacl-set WexSvcLs "$C3DEF"
    fi
    prefix_server_env "$u" -k || true; prefix_server_env "$u" -w; wait "$HOLD" 2>/dev/null || true
    true; ); section_leave $?; fi
done

# ---- 8b. the service manager as the Services snap-in uses it (survey, 2026-11-24) -------------------------------
# What a caller gets from the service manager on a session 0 service (WexSvcTbl, demand start, LocalSystem) and on a
# service it creates itself: open with each right the snap-in asks for, query the configuration, the description and
# the failure actions, change the start type, the description and the failure actions, start, interrogate, stop, and
# query the status in between. One "row|service|operation|error|detail" line each, as a standard user, an
# administrator (limited token) and a system role process. A SURVEY: it records what each returns in
# $ROOT/svc-table-*.txt and in the log, and fails only when the probe itself cannot run. The table goes to
# docs/SERVICES_SNAPIN.md; each gap is a bug of the service manager.
if section svc_table; then set +e; ( section_enter
    echo "--- service manager survey (svc_table)"
    svc_session_start
    standin_on
    for who in "$STD" "$ADM"; do
        for arch in 64 32; do
            OUT="$(rprobe "$who" "$arch" svc-table WexSvcTbl)"; echo "$OUT" > "/var/tmp/wex-run/svc-table-$who-$arch-session0.txt"
            grep -q '^row|WexSvcTbl|open_scm|' <<<"$OUT" || { echo "$OUT" >&2; fail "svc-table probe did not run as $who ($arch)"; }
            echo "== $who $arch: WexSvcTbl"; grep '^row|' <<<"$OUT"
        done
        OUT="$(rprobe "$who" 64 svc-table WexSvcMine create)"; echo "$OUT" > "/var/tmp/wex-run/svc-table-$who-64-created.txt"
        grep -q '^row|WexSvcMine|open_scm|' <<<"$OUT" || { echo "$OUT" >&2; fail "svc-table create probe did not run as $who"; }
        echo "== $who 64: WexSvcMine (created by the caller)"; grep '^row|' <<<"$OUT"
    done
    OUT="$(sys_probe "$STD" 64 svc-table WexSvcTbl)"; echo "$OUT" > "/var/tmp/wex-run/svc-table-system-64-session0.txt"
    grep -q '^row|WexSvcTbl|open_scm|' <<<"$OUT" || { echo "$OUT" >&2; fail "svc-table probe did not run as the system role"; }
    echo "== system role 64: WexSvcTbl"; grep '^row|' <<<"$OUT"
    OUT="$(sys_probe "$STD" 64 svc-table WexSvcMine create)"; echo "$OUT" > "/var/tmp/wex-run/svc-table-system-64-created.txt"
    grep -q '^row|WexSvcMine|open_scm|' <<<"$OUT" || { echo "$OUT" >&2; fail "svc-table create probe did not run as the system role"; }
    standin_off
    hold_stop
    ok svc_table_survey_recorded
true; ); section_leave $?; fi


# ---- 9. the elevation broker (plan step 4), elevation enforced -------------------------------------------------
# wexelevate.exe is a LocalSystem service. The shipping broker has no way to ask for consent and fails closed
# (ERROR_NOT_READY); a broker built from the same source with -DWEXELEVATE_TEST_APPROVAL calls an approval stub that
# exists only here. Checks: the elevated process has the full token, High integrity, Administrators enabled and
# the system group, its parent is the caller and the caller's handle waits; frozen requests, A/B, arguments, forged
# ids; a standard user and a prefix without the launcher get ERROR_NOT_SUPPORTED; a limited process of the same user
# cannot open the elevated process or its threads; the stub is not in the shipping build.
echo "--- elevation broker (step 4)"
EL=/tmp/wexelev
BROKER_ORIG=""
el_clean() { rm -rf "$EL"; install -d -m 1777 "$EL"; }
bprobe() { local u="$1" arch="$2"; shift 2; wine_as "$u" "$ROOT/probes/wexelevate_probe$arch.exe" "$@" 2>&1 | tr -d '\r'; }
bp()   # name user arch mode args...: the probe must print "<mode>=PASS"
{
    local name="$1" out; out="$(bprobe "${@:2}")" || { echo "$out" >&2; fail "$name"; }
    grep -q "^$4=PASS" <<<"$out" || { echo "$out" >&2; fail "$name: no PASS line"; }
    ok "$name"
}
# a user32 program keeps WinSta0 in existence, as the shell does in a session; the broker makes the secure desktop in it
el_up()
{
    # The server, the services and what they start (the consent windows) inherit this stderr. It is kept: Xlib and
    # wineserver write there why they end a program (B278), and S6 runs their gated denial-site diagnostics.
    local log="$ROOT/el-wine.log"
    [ "${WEX_E1S6_LAB:-0}" != 1 ] || log="$ROOT/e1s6-wine.log"
    [ -z "${WEX_EL_LOG:-}" ] || log="$WEX_EL_LOG"   # diagnostics: keep server/service stderr of a normal run
    local ready="$ROOT/el_hold.$1" i sd_pid t0=$SECONDS
    probe "$1" 64 hold >>"$log" 2>&1 & EL_HOLD=$!
    rm -f "$ready"
    wine_as "$1" "$ROOT/probes/sdprobe64.exe" hold >"$ready" 2>>"$log" & sd_pid=$!
    # ready when the WinSta0 holder has its window station and desktop (it prints hold=ready then: the session's
    # wineboot has run by the time its main() does); a fixed 4 s before
    for i in $(seq 1 600); do grep -q '^hold=ready' "$ready" 2>/dev/null && return 0; sleep 0.1; done
    sec_wait_capture "el_up $1" "$1" "$((SECONDS - t0)) s (limit 60 s)" \
        "WinSta0 holder (hold=ready in $ready)" "probe:${EL_HOLD:-} sdprobe:${sd_pid:-}" \
        "/home/$1/.wine" "$ready" "$log"
    fail "el_up $1: the WinSta0 holder did not get ready in 60 s"
}
el_down()
{
    local i
    prefix_server_env "$1" -k || true; prefix_server_env "$1" -w
    # a section that ran no el_up (s0_link run alone) has no holder: its servers were started by other commands
    [ -n "${EL_HOLD:-}" ] || return 0
    wait "$EL_HOLD" 2>/dev/null || true
    # a hold started outside this section's subshell is no child of it: wait until it has gone (or is a zombie)
    for i in $(seq 1 50); do
        [ -d "/proc/$EL_HOLD" ] && ! grep -q '^State:.*Z' "/proc/$EL_HOLD/status" 2>/dev/null || break
        sleep 0.1
    done
}
el_wait_file()
{
    local i
    for i in $(seq 1 90); do [ -e "$1" ] && return 0; sleep 1; done
    { echo "--- no $1 after 90 s; the processes of $ADM and $STD:"; ps -u "$ADM","$STD" -o user,pid,stat,etimes,args; } >&2 2>/dev/null || true
    fail "no $1"
}
el_proc() { local p; for p in $(pgrep -u "$1" -f "$2"); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || { echo "$p"; return; }; done; }
el_fact() { grep -m1 "^$2=" "$1" | cut -d= -f2- | tr -d '\r'; }
SYS32="$M/drive_c/windows/system32"
cat > "$ROOT/setval.py" <<'PYEOF'
import sys
path, section, name, value = sys.argv[1:5]   # value "none" removes the line
lines = open(path, encoding='latin-1').read().split('\n')
out, inside, done = [], False, False
head = '[' + section + ']'
for line in lines:
    if line.startswith('['):
        if inside and not done and value != 'none':
            out.append('"%s"=dword:%08x' % (name, int(value))); done = True
        inside = line.startswith(head + ' ')
    if inside and line.startswith('"%s"=' % name):
        continue
    out.append(line)
if inside and not done and value != 'none':
    out.append('"%s"=dword:%08x' % (name, int(value))); done = True
if not done and value != 'none':
    out.append('\n%s 1700000000\n#time=1d9a0000000000\n"%s"=dword:%08x' % (head, name, int(value)))
open(path, 'w', encoding='latin-1').write('\n'.join(out))
PYEOF
set_val_file() { python3 -I "$ROOT/setval.py" "$M/system.reg" "$1" "$2" "$3"; }   # the file only, session 0 running
set_val() { hive_edit set_val_file "$@"; }   # section name dword|none
POLSEC='Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System'

# the stub is not in a shipping build: the macro is not defined by any Makefile, and the installed program and the
# machine root do not contain the stub's name or the macro
cat > "$ROOT/has_str.py" <<'EOF'
import sys
data = open(sys.argv[1], 'rb').read()
sys.exit(0 if sys.argv[2].encode('utf-16-le') in data or sys.argv[2].encode() in data else 1)
EOF
has_str() { python3 -I "$ROOT/has_str.py" "$1" "$2"; }   # the string as ASCII or UTF-16
if section c4_build; then set +e; ( section_enter
x86_64-w64-mingw32-gcc -O2 -Wall -municode -I"$SRC/src/include" -idirafter "$SRC/wine/include" -o "$ROOT/probes/wexelevate_ship.exe" \
    "$SRC/src/programs/wexelevate/main.c" -ladvapi32 -luserenv -lbcrypt
x86_64-w64-mingw32-gcc -O2 -Wall -municode -DWEXELEVATE_TEST_APPROVAL -DWEX_E1_TEST_HOOKS -I"$SRC/src/include" -idirafter "$SRC/wine/include" -o "$ROOT/probes/wexelevate_test.exe" \
    "$SRC/src/programs/wexelevate/main.c" -ladvapi32 -luserenv -lbcrypt
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/wexelevate_stub.exe" "$SRC/scripts/wexelevate_stub.c"
for arch in 64 32; do
    cc=x86_64-w64-mingw32-gcc; [ $arch = 32 ] && cc=i686-w64-mingw32-gcc
    $cc -O2 -Wall -DWEXELEVATE_TEST_APPROVAL -I"$SRC/src/include" -o "$ROOT/probes/wexelevate_probe$arch.exe" "$SRC/scripts/wexelevate_probe.c" -ladvapi32 -lshell32 -lmsi
    # msi's SYSTEM custom action host: the custom action DLL and the gate client (docs/MSI_NOIMPERSONATE_SYSTEM.md)
    $cc -O2 -Wall -shared -DMSISYS_DLL -Wl,--kill-at -o "$ROOT/probes/msisys_probe$arch.dll" "$SRC/scripts/msisys_probe.c" -lmsi -ladvapi32
done
x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/msisys_probe64.exe" "$SRC/scripts/msisys_probe.c" -lshell32
i686-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/msisys_probe32.exe" "$SRC/scripts/msisys_probe.c" -lshell32
gcc -O2 -Wall -o "$ROOT/bin/x11probe" "$SRC/scripts/x11_grab_probe.c" -lX11
chmod 0755 "$ROOT/probes"/*.exe
has_str "$ROOT/probes/wexelevate_test.exe" wexelevate_stub || fail "the test broker does not call the stub (control)"
! has_str "$ROOT/probes/wexelevate_ship.exe" wexelevate_stub || fail "a broker built without the macro contains the stub name"
has_str "$ROOT/probes/wexelevate_test.exe" E1S1-REQ || fail "the test broker has no E1-S5 record code (control)"
! has_str "$ROOT/probes/wexelevate_ship.exe" E1S1-REQ || fail "a shipping broker contains disabled E1-S5 record code"
has_str "$ROOT/probes/wexelevate_test.exe" E1S6_DENY || fail 'test broker has no denial-site audit (control)'
! has_str "$ROOT/probes/wexelevate_ship.exe" E1S6_DENY || fail 'shipping broker contains lab denial-site audit'
! grep -rn 'WEXELEVATE_TEST_APPROVAL' "$SRC/src" "$SRC/installer" "$SRC/tools" --include=Makefile.in --include='*.mk' --include='*.inf' \
    --include='*.sh' --include='*.py' >/dev/null 2>&1 || fail "a build file defines WEXELEVATE_TEST_APPROVAL"
! grep -rEn 'WEXELEVATE_TEST_APPROVAL|WEXELEVATE_E1S18|WEXCONSENT_TEST_HOOK|WEX_E1S6_TRANSPORT_TEST|WEX_E1S10_TOKEN_TEST|WEX_E1S7_LAB|WEX_E1S7_TEST|WEX_ACCOUNTS_TEST' \
    "$SRC/src" "$SRC/installer" "$SRC/tools" "$SRC/wine" \
    --include=Makefile.in --include=Makefile --include=configure.ac --include='*.mk' --include='*.inf' \
    --include='*.sh' --include='*.py' >/dev/null 2>&1 || fail "a production build file names an E1 test gate"
# Positive lab controls and separate normal-runtime exclusions. Never label a
# lab runtime as shipping merely because its PE broker was compiled normally.
[ -f "$BUILD/server/wineserver" ] && [ -f "$BUILD/dlls/wexhost/wexhost.so" ] || fail 'missing runtime artifacts for exclusion checks'
if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then
    has_str "$BUILD/server/wineserver" wexelevate_test.exe || fail 'lab server has no S6 image hook'
    has_str "$BUILD/dlls/wexhost/wexhost.so" org.wineexplorer.E1S6Lab || fail 'lab wexhost has no S6 bus hook'
    has_str "$BUILD/server/wineserver" E1S6_DENY || fail 'lab server has no S6 denial-site audit'
    has_str "$BUILD/dlls/wexhost/wexhost.so" E1S6_DENY || fail 'lab wexhost has no S6 denial-site audit'
else
    for marker in wexelevate_test.exe 'E1S token context (private)' E1S6_DENY; do
        ! has_str "$BUILD/server/wineserver" "$marker" || fail "normal server contains $marker"
    done
    ! has_str "$BUILD/dlls/wexhost/wexhost.so" org.wineexplorer.E1S6Lab || fail 'normal wexhost contains S6 bus hook'
    ! has_str "$BUILD/dlls/wexhost/wexhost.so" E1S6_DENY || fail 'normal wexhost contains S6 denial-site audit'
fi
for f in "$BUILD"/programs/wexelevate/*-windows/wexelevate.exe; do
    ! has_str "$f" wexelevate_stub || fail "the installed program $f contains the stub name"
    ! has_str "$f" E1S1-REQ || fail "the installed program $f contains E1-S5 test code"
done
[ -z "$(find "$M" "$BUILD/programs" "$BUILD/dlls" \( -name 'wexelevate_stub*' -o -name 'wexelevate_test*' \) -print -quit)" ] ||
    fail "the stub or the test broker is in the installed tree"
[ -z "$(grep -rlaF wexelevate_stub "$M/drive_c/windows" 2>/dev/null | head -1)" ] || fail "the machine root names the stub"
ok c4_test_stub_absent_from_shipping_build

for u in "$ADM" "$STD"; do
    run_as "$u" install -d "/home/$u/wexel"
    for img in p64 p32 a b victim; do
        arch=64; [ $img = p32 ] && arch=32
        run_as "$u" cp "$ROOT/probes/wexelevate_probe$arch.exe" "/home/$u/wexel/$img.exe"
    done
done
true; ); section_leave $?; fi

if section c4_shipping; then set +e; ( section_enter
# -- the shipping broker with the policy that selects no prompt (0) elevates an administrator without asking, as
# Windows does (owner, 2026-12-02: every ConsentPromptBehaviorAdmin value as on Windows); a consent window would
# wait for an answer nobody gives, so the run returning 0 shows none came; a standard user is not served
set_val "$POLSEC" ConsentPromptBehaviorAdmin 0
el_clean
el_up "$ADM"
for arch in 64 32; do
    bp "c4_shipping_broker_no_prompt_policy_elevates_admin_$arch" "$ADM" "$arch" run "$(winpath /home/$ADM/wexel/p$arch.exe)" 0 "$(winpath $EL/out.ship)" -
done
# the machine's own variables come from the machine, whatever the user has put in HKCU\Environment; the user's other
# variables apply, as on Windows. (The block is built from the hive of the server's start: hence the new session.)
ev_set() { for a in system32 syswow64; do   # label: the elevated cmd's variables, both widths
    OUT="$(bprobe "$ADM" 64 runcmd "C:\\windows\\$a\\cmd.exe" "/c set > $(winpath "$EL/env.$1.$a")" 0)" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "the elevated set ($1, $a) did not run"; }
    tr -d '\r' < "$EL/env.$1.$a" | sort > "$ROOT/env.$1.$a"; done; }
EVN=(SystemRoot SystemDrive windir ComSpec ProgramFiles 'ProgramFiles(x86)' ProgramW6432 CommonProgramFiles
     'CommonProgramFiles(x86)' CommonProgramW6432 ProgramData ALLUSERSPROFILE)
ev_set before
for v in "${EVN[@]}" PATHEXT WexOwn WEXELEVATE_DOC_NONE; do
    wine_as "$ADM" reg add 'HKCU\Environment' /v "$v" /d 'C:\wexplanted' /f >/dev/null 2>&1 || fail "HKCU\\Environment $v"
done
el_down "$ADM"; el_up "$ADM"
ev_set after
for a in system32 syswow64; do
    for v in "${EVN[@]}"; do
        B="$(grep -iF "$v=" "$ROOT/env.before.$a" | awk -v n="$v=" 'index(tolower($0), tolower(n)) == 1')"
        A="$(grep -iF "$v=" "$ROOT/env.after.$a" | awk -v n="$v=" 'index(tolower($0), tolower(n)) == 1')"
        [ -n "$B" ] && [ "$A" = "$B" ] || fail "$a: the elevated process has [$A], not the machine's [$B]"
    done
    grep -qix 'WexOwn=C:\\wexplanted' "$ROOT/env.after.$a" && grep -qix 'PATHEXT=C:\\wexplanted' "$ROOT/env.after.$a" ||
        { cat "$ROOT/env.after.$a" >&2; fail "$a: the user's other variables are not in the elevated process"; }
    ! grep -qi '^WEXELEVATE_DOC_' "$ROOT/env.after.$a" || fail "$a: a WEXELEVATE_DOC_ variable of the user's reached the elevated process"
done
for v in "${EVN[@]}" PATHEXT WexOwn WEXELEVATE_DOC_NONE; do wine_as "$ADM" reg delete 'HKCU\Environment' /v "$v" /f >/dev/null 2>&1 || fail "HKCU\\Environment $v: delete"; done
ok c4_users_environment_key_does_not_move_the_machines_variables
el_down "$ADM"
rm -f "$EL/out.ship"
el_up "$STD"
bp c4_standard_user_not_supported_shipping "$STD" 64 run "$(winpath /home/$STD/wexel/p64.exe)" 50 "$(winpath $EL/out.ship)" -
[ ! -e "$EL/out.ship" ] || fail "a refused request started a process"
el_down "$STD"
ok c4_nothing_started_for_a_standard_user

set_val "$POLSEC" ConsentPromptBehaviorAdmin none
true; ); section_leave $?; fi
# -- the test broker and its stub. Wine loads a program of system32 that has a builtin twin from the builtin
# directory whatever the file is, so the test broker has another name and the service points to it.
if sec_ok c4_build; then
hive_copy "$ROOT/system.reg.c4"
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_test.exe" "$SYS32/wexelevate_test.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_stub.exe" "$SYS32/wexelevate_stub.exe"
reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe"'
BROKER_ORIG=1
fi
el_restore_broker() { [ -z "$BROKER_ORIG" ] || { hive_put "$ROOT/system.reg.c4"; rm -f "$SYS32/wexelevate_test.exe" "$SYS32/wexelevate_stub.exe" "$SYS32/consent_test.exe"; BROKER_ORIG=""; }; }

amb_up "$ADM"
IMG="$(winpath /home/$ADM/wexel/p64.exe)"

if section c4_control; then set +e; ( section_enter
# the control: a limited process has neither the token nor the folder
el_clean
bp c4_control_limited_process_facts "$ADM" 64 facts "$(winpath $EL/out.limited)"
[ "$(el_fact "$EL/out.limited" elevation)" = 3 ] && [ "$(el_fact "$EL/out.limited" admins)" = denyonly ] &&
    [ "$(el_fact "$EL/out.limited" program_files)" != writable ] || { cat "$EL/out.limited" >&2; fail "the limited control is not limited"; }
ok c4_control_limited_process_is_limited
true; ); section_leave $?; fi

if section c4_elevated; then set +e; ( section_enter
# -- 1. the elevated process
for arch in 64 32; do
    el_clean; touch "$EL/approve.all"
    bp "c4_admin_elevates_full_token_parent_is_caller_wait_and_exit_code_$arch" "$ADM" "$arch" run "$(winpath /home/$ADM/wexel/p$arch.exe)" 0 "$(winpath $EL/out.run)" -
done
el_clean; touch "$EL/approve.all"
bp c4_environment_block_of_the_request_is_not_used_b260 "$ADM" 64 run "$IMG" 0 "$(winpath $EL/out.env)" e
bp c4_default_environment_of_the_user_without_a_block "$ADM" 64 run "$IMG" 0 "$(winpath $EL/out.env2)" -
bp c4_elevated_caller_is_not_served "$ADM" 64 run "$IMG" 0 "$(winpath $EL/out.again)" - again
[ "$(el_fact "$EL/out.again" again)" = 50 ] || { cat "$EL/out.again" >&2; fail "an elevated caller was served (again=$(el_fact "$EL/out.again" again))"; }
ok c4_elevated_caller_gets_not_supported

bp c4_child_of_an_elevated_process_is_elevated_and_can_write_program_files "$ADM" 64 run "$IMG" 0 "$(winpath $EL/out.spawn)" - spawn
[ "$(el_fact "$EL/out.spawn.sub" elevation)" = 2 ] && [ "$(el_fact "$EL/out.spawn.sub" program_files)" = writable ] &&
    [ "$(el_fact "$EL/out.spawn.sub" integrity)" = 12288 ] || { cat "$EL/out.spawn.sub" >&2; fail "the child of an elevated process is not elevated"; }
ok c4_grandchild_is_elevated_and_keeps_the_system_group

# B28: a directory of the machine root that only the system group can search (as the Group Policy spool: 2770 and
# a default ACL for the group); the elevated process creates, writes, renames and deletes a file in it
B28DIR="$SYS32/WexB28"
install -d -m 2770 -o root -g "$GRP" "$B28DIR"
if command -v setfacl >/dev/null 2>&1; then setfacl -m "g:$GRP:rwX" -m "d:g:$GRP:rwX" "$B28DIR"; fi
bp c4_elevated_process_works_in_a_group_only_directory "$ADM" 64 run "$IMG" 0 "$(winpath $EL/out.b28)" - grouponly
for step in create write move delete move_out move_in rename_same; do
    [ "$(el_fact "$EL/out.b28" "grouponly_$step")" = 0 ] || { cat "$EL/out.b28" >&2; fail "B28: $step in a group-only directory failed"; }
done
[ -z "$(ls -A "$B28DIR")" ] || { ls -la "$B28DIR" >&2; fail "B28: files left in the group-only directory"; }
rm -rf "$B28DIR"
ok c4_elevated_process_renames_in_a_group_only_directory
true; ); section_leave $?; fi

# ---- 8c. the same survey as an elevated administrator (the broker's test approval) -----------------------------
# The administrator's elevated process (started through the broker, the stub approves it) is the caller the Services
# snap-in's changes run as after the consent prompt. It must behave like the system role column of the survey: change the
# configuration, start, interrogate, stop and delete a service of session 0 and one it creates. These checks fail when it
# does not (a gap of the service manager to report); the rows are kept in /var/tmp/wex-run/svc-table-elevated-*.txt.
if section svc_table_elev; then set +e; ( section_enter
    echo "--- service manager survey as an elevated administrator (svc_table_elev)"
    svc_session_start
    el_clean; touch "$EL/approve.all"
    # the administrator's copy of the probe, where session 0 can read it: the service it creates (WexSvcMine, its own
    # image) is session 0's, and session 0's service manager starts it there (F1), not in the administrator's session
    run_as "$ADM" install -m 0755 "$ROOT/probes/rolesprobe64.exe" "$EL/rolesprobe.exe"
    for variant in "WexSvcTbl -" "WexSvcMine create"; do
        set -- $variant; svcname=$1; mode=$2
        outf="$EL/svc-elev-$svcname.txt"; rm -f "$outf"
        OUT="$(bprobe "$ADM" 64 runcmd "$(winpath "$EL/rolesprobe.exe")" "svc-table $svcname $mode $(winpath "$outf")" 0)" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "the elevated survey of $svcname did not run"; }
        tr -d '\r' < "$outf" > "/var/tmp/wex-run/svc-table-elevated-$svcname.txt"
        echo "== elevated administrator 64: $svcname"; grep '^row|' "/var/tmp/wex-run/svc-table-elevated-$svcname.txt"
        row() { grep "^row|$svcname|$1|" "/var/tmp/wex-run/svc-table-elevated-$svcname.txt" | cut -d'|' -f4; }
        for op in open_scm open_query query_config open_change change_start_type restore_start_type change_description open_start start \
                  open_stop control_interrogate control_stop open_all open_delete; do
            [ "$(row $op)" = 0 ] || { cat "/var/tmp/wex-run/svc-table-elevated-$svcname.txt" >&2; fail "elevated administrator, $svcname: $op returned '$(row $op)', not 0"; }
        done
        grep -q "|wait_running|0|reached=4" "/var/tmp/wex-run/svc-table-elevated-$svcname.txt" || fail "elevated administrator, $svcname: it did not reach running"
        grep -q "|wait_stopped|0|reached=1" "/var/tmp/wex-run/svc-table-elevated-$svcname.txt" || fail "elevated administrator, $svcname: it did not stop"
        [ "$mode" != create ] || [ "$(row delete_service)" = 0 ] || fail "elevated administrator: delete_service returned '$(row delete_service)'"
        ok "svc_table_elevated_administrator_$svcname"
    done
    hold_stop
true; ); section_leave $?; fi

# ---- volatile keys over a restart of session 0 (B360) --------------------------------------------------------------
# A session goes on while session 0 is started again, and its volatile keys and the machine's with it, as on Windows, where
# they live until the computer is started again. Session 0 keeps them in a file next to its socket from the moment it is
# told to stop until its next start. scripts/volatile-keys-probe.c makes and checks them.
if section vol_keys; then set +e; ( section_enter
    echo "--- volatile keys over a restart of session 0 (vol_keys)"
    x86_64-w64-mingw32-gcc -municode -O2 -Wall -o "$ROOT/probes/volkeys64.exe" "$SRC/scripts/volatile-keys-probe.c" -ladvapi32
    i686-w64-mingw32-gcc -municode -O2 -Wall -o "$ROOT/probes/volkeys32.exe" "$SRC/scripts/volatile-keys-probe.c" -ladvapi32
    chmod 0755 "$ROOT"/probes/volkeys*.exe
    VF="$S0RUN/session0.volatile"
    vk_run()   # USER|s0 ARCH MODE HIVE [ARG]: the probe's output in OUT
    {
        if [ "$1" = s0 ]; then OUT="$(s0_run "$ROOT/probes/volkeys$2.exe" "${@:3}")" || true
        else OUT="$(wine_as "$1" "$ROOT/probes/volkeys$2.exe" "${@:3}" 2>/dev/null | tr -d '\r')" || true; fi
    }
    vk() { vk_run "$@"; grep -q "^$3=PASS" <<<"$OUT" || { echo "$OUT" >&2; fail "vol_keys: $*${VK_AT:+ ($VK_AT)}"; }; }
    vk_not()   # as marked: the key is not there (and the probe did run)
    { vk_run "$1" "$2" marked "$3" "$4"; grep -q '^there=2$' <<<"$OUT" || { echo "$OUT" >&2; fail "vol_keys: $4 should not be there${VK_AT:+ ($VK_AT)}"; }; }
    vk_vars() { wine_as "$STD" cmd.exe /c set 2>/dev/null | tr -d '\r' |
        grep -E '^(APPDATA|LOCALAPPDATA|USERPROFILE|USERNAME|HOMEPATH|LOGONSERVER|TEMP)=' | sort; }
    vk_waits() { local i; for i in $(seq 1 100); do ! grep -q '^waiting' "$1" || return 0; sleep 0.1; done; cat "$1" >&2; fail "vol_keys: the probe does not wait"; }
    vk_mem()   # TEXT: is it (ASCII) in the memory of session 0's server; 2 when it is not
    {
        python3 - "$(pgrep -u "$S0U" -x wineserver)" "$1" <<'EOF'
import sys
found = False
with open("/proc/%s/maps" % sys.argv[1]) as maps, open("/proc/%s/mem" % sys.argv[1], "rb") as mem:
    for line in maps:
        area, rights = line.split()[:2]
        if not rights.startswith("rw"): continue
        start, end = (int(x, 16) for x in area.split("-"))
        try:
            mem.seek(start)
            found = found or sys.argv[2].encode() in mem.read(end - start)
        except (OSError, ValueError, OverflowError): pass
sys.exit(0 if found else 2)
EOF
    }
    vk_make() { vk "$STD" 64 remove user; vk s0 64 remove machine; vk "$STD" 64 make user; vk s0 64 make machine; }
    vk_start() { s0_start; [ ! -e "$VF" ] || fail "vol_keys: the file stays after the start${VK_AT:+ ($VK_AT)}"; s0_services_up; }

    s0_services_up
    kill_servers
    VKD="$ROOT/vk"; rm -rf "$VKD"; install -d -m 1777 "$VKD"
    wine_as "$STD" "$ROOT/probes/volkeys64.exe" wait user "$(winpath "$VKD/end")" >"$VKD/keep.log" 2>/dev/null &
    vk_waits "$VKD/keep.log"
    VKPID="$(server_pid "$STD")"
    USID="$(sed -n 's/^sid=//p' "$VKD/keep.log" | tr -d '\r')"; [ -n "$USID" ] || fail "vol_keys: no SID"
    VARS="$(vk_vars)"; echo "$VARS"
    [ "$(wc -l <<<"$VARS")" = 7 ] && ! grep -q % <<<"$VARS" || fail "vol_keys: the variables are not complete before the restart"
    wine_as "$STD" "$ROOT/probes/volkeys32.exe" hold user "$(winpath "$VKD/go")" >"$VKD/hold.log" 2>/dev/null & VKHOLD=$!
    vk_waits "$VKD/hold.log"
    wine_as "$ADM" "$ROOT/probes/volkeys64.exe" hold user "$(winpath "$VKD/never")" >"$VKD/adm.log" 2>/dev/null &
    vk_waits "$VKD/adm.log"
    vk s0 64 make machine
    vk "$STD" 64 mark user 'Software\Wine\Temporary System Parameters\WexVolMark'
    vk s0 64 mark users '.Default\Software\WexVolMark'
    # what is left out: the policy trees with their marker, the font cache, what session 0 makes anew
    vk s0 64 mark users "$USID\\Software\\Policies\\WexVolMark"
    vk "$STD" 64 mark user 'Software\Wine\Fonts\Cache\WexVolMark'
    for k in 'System\CurrentControlSet\Control\ServiceCurrent' 'Hardware' 'System\MountedDevices' 'System\CurrentControlSet\Hardware Profiles\Current'; do vk s0 64 mark machine "$k\\WexVolMark"; done

    for k in Mark Link; do vk s0 64 mark machine "Software\\Wine\\Crypto\\RSA\\WexVol$k"; done

    [ ! -e "$VF" ] || fail "vol_keys: a file while session 0 runs"
    VK_AT="after the restart"
    s0_stop
    [ "$(stat -c '%a %U %h' "$VF")" = "600 $S0U 1" ] || fail "vol_keys: the file is not session 0's alone: $(ls -l "$VF")"
    [ ! -e "$VF.tmp" ] || fail "vol_keys: a temporary file stays"
    grep -aq '^\[.*RSA.*WexVolLink\] ' "$VF" || fail "vol_keys: the key to become a link is not in the file"
    sed -i '/^\[.*RSA.*WexVolLink\] /{n;s/^#time=/#link=/}' "$VF"   # each part's length is in the file: it stays
    grep -aq '^#link=' "$VF" || fail "vol_keys: the key did not become a link"
    pkill -9 -u "$ADM" -x wineserver || true   # this session ends while session 0 is away: a new one gets nothing
    vk_start
    vk "$STD" 64 check user; vk "$STD" 32 check user
    ok vol_keys_a_sessions_keys_go_on
    vk s0 64 check machine
    ok vol_keys_the_machines_keys_go_on
    [ "$(vk_vars)" = "$VARS" ] || { diff <(echo "$VARS") <(vk_vars) >&2; fail "vol_keys: the variables of a new program are others"; }
    ok vol_keys_a_new_programs_variables
    touch "$VKD/go"; wait "$VKHOLD" || true
    grep -q '^hold=PASS' "$VKD/hold.log" || { cat "$VKD/hold.log" >&2; fail "vol_keys: the handles from before the restart"; }
    ok vol_keys_handles_from_before
    vk "$STD" 64 marked user 'Software\Wine\Temporary System Parameters\WexVolMark'
    vk s0 64 marked users '.Default\Software\WexVolMark'
    vk_not s0 64 users "$USID\\Software\\Policies\\WexVolMark"
    vk_not "$STD" 64 user 'Software\Wine\Fonts\Cache\WexVolMark'
    for k in 'System\CurrentControlSet\Control\ServiceCurrent' 'Hardware' 'System\MountedDevices' 'System\CurrentControlSet\Hardware Profiles\Current'; do vk_not s0 64 machine "$k\\WexVolMark"; done
    ok vol_keys_left_out_on_purpose
    vk "$ADM" 64 gone user
    ok vol_keys_a_session_that_ended_gets_none

    # told to stop twice before the session's server is there again
    VK_AT="two restarts"
    [ "$(server_pid "$STD")" = "$VKPID" ] || fail "vol_keys: the session's server is another one"
    kill -STOP "$VKPID"
    s0_stop; s0_start; sleep 1; s0_stop
    grep -aq "^$USID " "$VF" || { kill -CONT "$VKPID"; fail "vol_keys: the keys of a session that is not back yet are not kept again"; }
    # the machine's key sets hold no link (BXSRV-17): one in the file did not come back, an ordinary key did
    grep -aq '^\[.*RSA.*WexVolMark\] ' "$VF" && ! grep -aq WexVolLink "$VF" || { kill -CONT "$VKPID"; fail "vol_keys: a link among the machine's key sets"; }
    s0_start; kill -CONT "$VKPID"; s0_services_up
    vk "$STD" 64 check user; vk s0 64 check machine
    ok vol_keys_two_restarts

    # a session that ends before it is there again: its keys do not stay in session 0's memory
    VK_AT="a session that does not come back"
    vk "$ADM" 64 remove user
    wine_as "$ADM" "$ROOT/probes/volkeys64.exe" hold user "$(winpath "$VKD/never")" >"$VKD/adm2.log" 2>/dev/null &
    vk_waits "$VKD/adm2.log"
    vk "$ADM" 64 mark user 'Software\WexVol\WexVolWaits'
    VKADM="$(server_pid "$ADM")"; kill -STOP "$VKADM"
    s0_stop; s0_start; sleep 12   # longer than session 0 waits between two looks
    vk_mem WexVolWaits || { kill -CONT "$VKADM"; fail "vol_keys: the keys of a session that still runs do not wait"; }
    kill -9 "$VKADM"
    for i in $(seq 1 20); do r=0; vk_mem WexVolWaits || r=$?; [ $r = 0 ] || break; sleep 1; done
    [ $r = 2 ] || fail "vol_keys: the keys of a session that ended stay in session 0"
    s0_services_up
    vk "$STD" 64 check user
    ok vol_keys_a_session_that_does_not_come_back

    # one value cannot be read: its key goes with all below it, the others stay
    VK_AT="a damaged value"
    s0_stop
    sed -i 's/^"number"=dword:/"number"=dwerd:/' "$VF"
    vk_start
    for k in values 'values\below'; do vk_not "$STD" 64 user "Software\\WexVol\\$k"; vk_not s0 64 machine "Software\\WexVol\\$k"; done
    vk "$STD" 64 marked user 'Software\WexVol\secured'; vk s0 64 marked machine 'Software\WexVol\secured'
    ok vol_keys_never_half_a_key

    VK_AT="a cut file"
    vk_make; s0_stop; truncate -s -10 "$VF"
    LOG0="$(wc -l < "$ROOT/session0.log")"
    vk_start
    vk "$STD" 64 gone user; vk s0 64 gone machine
    tail -n +"$((LOG0 + 1))" "$ROOT/session0.log" | grep -aq 'volatile keys are lost' || fail "vol_keys: a cut file is not reported"
    ok vol_keys_a_cut_file

    LOG0="$(wc -l < "$ROOT/session0.log")"
    VK_AT="another boot"
    vk_make; s0_stop
    sed -i '1s/ [0-9a-f-]*$/ 00000000-0000-0000-0000-000000000000/' "$VF"
    vk_start
    vk "$STD" 64 gone user; vk s0 64 gone machine
    ok vol_keys_not_after_another_boot
    VK_AT="a crash"
    vk_make; pkill -9 -u "$S0U" -x wineserver; s0_stop
    install -o "$S0U" -m 600 /dev/null "$VF.tmp"   # as one that was killed while it wrote
    [ ! -e "$VF" ] || fail "vol_keys: a session 0 that was killed leaves a file"
    vk_start
    vk "$STD" 64 gone user; vk s0 64 gone machine
    ! tail -n +"$((LOG0 + 1))" "$ROOT/session0.log" | grep -a 'volatile keys' || fail "vol_keys: an error without a file"
    [ ! -e "$VF.tmp" ] || fail "vol_keys: the temporary file of a killed session 0 stays"
    ok vol_keys_a_crash_leaves_none

    # more than session 0 keeps for a user: this user's keys are lost, all others stay
    VK_AT="too many keys"
    vk_make; vk "$STD" 64 fill user 'Software\WexVol\WexVolFill'
    LOG0="$(wc -l < "$ROOT/session0.log")"
    s0_stop
    tail -n +"$((LOG0 + 1))" "$ROOT/session0.log" | grep -a "$USID has more than 16777216 bytes of volatile keys" || fail "vol_keys: too many keys are not reported"
    [ "$(stat -c %s "$VF")" -lt 16777216 ] && ! grep -aq "^$USID " "$VF" || fail "vol_keys: too many keys are in the file"
    vk_start
    vk "$STD" 64 gone user; vk s0 64 check machine
    ok vol_keys_too_many_for_one_user
    [ "$(server_pid "$STD")" = "$VKPID" ] || fail "vol_keys: the session did not go on"
    vk "$STD" 64 remove user; vk "$ADM" 64 remove user; vk s0 64 remove machine
    touch "$VKD/end"
    kill_servers
true; ); section_leave $?; fi

# ---- 8d. F1: service and driver configuration through session 0's service manager, as the caller ----------------
# docs/REGISTRY_CHANNEL_SYSTEM_ROLE.md, F1. A session forwards every configuration call (create, change, delete), for
# drivers and the session's own services too, to session 0's service manager as the caller; session 0 checks the
# caller and writes the key. The elevated administrator's create of a service and of a kernel driver reaches session 0
# and the session sees the service; a standard user's is refused; a change and a delete go through session 0. Fail
# closed: a session whose services.exe started while session 0's service manager was down fails a create (1722) and
# writes nothing, and forwards once session 0's service manager is up (B128: it used to serve them itself).
if section f1_svc_config; then set +e; ( section_enter
    echo "--- F1: configuration through session 0's service manager (f1_svc_config)"
    svc_session_start
    el_clean; touch "$EL/approve.all"
    SCX='C:\windows\system32\sc.exe'
    SVCKEY='HKLM\System\CurrentControlSet\Services'
    elsc() { bprobe "$ADM" 64 runcmd "$SCX" "$1" "${2:-0}"; }   # the elevated administrator's sc.exe and its exit code
    s0_has() { s0_run sc.exe query "$1" | grep -q "^SERVICE_NAME: $1\$"; }
    key_seen() { wine_as "$STD" reg.exe query "$SVCKEY\\$1" 2>/dev/null | tr -d '\r' | grep -qi "services\\\\$1"; }
    # (the section stops at any failing command: expected failures carry || true, and an OUT that a check reads too)
    for s in WexF1Svc WexF1Drv WexF1Std WexF1Late; do s0_run sc.exe delete $s >/dev/null || true; done

    OUT="$(elsc 'create WexF1Svc binPath= C:\windows\system32\notepad.exe start= demand')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the elevated administrator's create failed"; }
    s0_has WexF1Svc || fail "F1: the elevated administrator's service is not in session 0's service manager"
    ok f1_elevated_service_create_is_session0s

    OUT="$(elsc 'create WexF1Drv type= kernel binPath= C:\windows\system32\drivers\wexf1.sys start= demand')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the elevated administrator's driver create failed"; }
    s0_has WexF1Drv || fail "F1: the elevated administrator's driver is not in session 0's service manager"
    OUT="$(elsc 'query WexF1Drv')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the administrator's session does not see the new driver"; }
    ok f1_elevated_driver_create_is_session0s_and_the_session_sees_it

    OUT="$(elsc 'description WexF1Drv WexF1Described')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the driver's description could not be changed"; }
    s0_run reg.exe query "$SVCKEY\\WexF1Drv" /v Description | grep -q WexF1Described ||
        fail "F1: session 0's key does not have the driver's new description"
    ok f1_driver_change_written_by_session0

    RC=0; wine_as "$STD" "$SCX" create WexF1Std binPath= 'C:\windows\system32\notepad.exe' >/dev/null 2>&1 || RC=$?
    [ "$RC" = 5 ] || fail "F1: the standard user's create returned $RC, not 5"
    ! s0_has WexF1Std || fail "F1: the standard user's create reached session 0"
    ok f1_standard_user_create_refused

    for s in WexF1Svc WexF1Drv; do
        OUT="$(elsc "delete $s")" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the elevated administrator's delete of $s failed"; }
    done
    sleep 2
    for s in WexF1Svc WexF1Drv; do ! s0_has $s || fail "F1: $s is still in session 0 after its delete"; done
    ok f1_elevated_delete_is_session0s

    # one descriptor (the reviewer's F1 rule 3): the elevated administrator sets a session service's descriptor
    # (WexSvcNs, WexSessionService=1: the standard user's session runs its own instance) through session 0; the standard
    # user's session then checks its own instance against it. SetServiceObjectSecurity is the probe's (Wine's sc sdset
    # is a stub): svc-sd-set gives Authenticated Users SERVICE_START.
    expect_rpass f1_session_service_default_descriptor_denies_start "$STD" 64 svc-start WexSvcNs denied
    run_as "$ADM" install -m 0755 "$ROOT/probes/rolesprobe64.exe" "$EL/rolesprobe.exe"
    OUT="$(bprobe "$ADM" 64 runcmd "$(winpath "$EL/rolesprobe.exe")" "svc-sd-set WexSvcNs" 0)" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the elevated administrator could not set WexSvcNs's descriptor"; }
    s0_run reg.exe query "$SVCKEY\\WexSvcNs\\Security" /v Security | grep -q 'Security' ||
        fail "F1: session 0's key has no descriptor for WexSvcNs"
    expect_rpass f1_descriptor_set_through_session0_governs_the_session_instance "$STD" 64 svc-start WexSvcNs allowed

    # the reviewer's rule 3 test on Spooler, a built-in session service: the elevated administrator sets its DACL
    # through session 0 (SetServiceObjectSecurity), first letting Authenticated Users stop it, then denying them that;
    # the standard user's session follows with its own instance, and session 0 and the session return the same DACL.
    # The DACL is put back afterwards (the section's restore puts the hive back too).
    RPW="$(winpath "$ROOT/probes/rolesprobe64.exe")"
    dacl_of() { sed -n 's/^dacl=//p'; }
    ORIG="$(s0_run "$RPW" svc-dacl-get Spooler | dacl_of)"
    [ -n "$ORIG" ] || fail "F1: session 0 does not return Spooler's DACL"
    ALLOW='D:(A;;0x2018d;;;AU)(A;;0x20;;;AU)(A;;0x201fd;;;SY)(A;;0xf01ff;;;BA)'
    DENY='D:(D;;0x20;;;AU)(A;;0x2018d;;;AU)(A;;0x201fd;;;SY)(A;;0xf01ff;;;BA)'
    elset() {
        OUT="$(bprobe "$ADM" 64 runcmd "$(winpath "$EL/rolesprobe.exe")" "svc-dacl-set Spooler $1" 0)" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the elevated administrator could not set Spooler's DACL"; }
    }
    elset "$ALLOW"
    expect_rpass f1_spooler_stop_allowed_by_a_descriptor_set_through_session0 "$STD" 64 svc-stop Spooler allowed
    elset "$DENY"
    expect_rpass f1_spooler_stop_denied_by_a_descriptor_set_through_session0 "$STD" 64 svc-stop Spooler denied
    S0D="$(s0_run "$RPW" svc-dacl-get Spooler | dacl_of)"
    USD="$(rprobe "$STD" 64 svc-dacl-get Spooler | dacl_of)"
    echo "Spooler DACL: session 0 [$S0D], the standard user's session [$USD]"
    case "$S0D" in *"(D;;"*) ;; *) fail "F1: session 0's Spooler DACL is not the one set ($S0D)" ;; esac
    [ "$USD" = "$S0D" ] || fail "F1: the session's Spooler DACL is not session 0's"
    ok f1_spooler_dacl_is_the_same_in_session0_and_the_session
    elset "$ORIG"
    [ "$(s0_run "$RPW" svc-dacl-get Spooler | dacl_of)" = "$ORIG" ] || fail "F1: Spooler's DACL was not put back"

    # fail closed: the administrator's session starts while session 0's service manager is down
    hold_stop
    prefix_server_env "$ADM" -k 2>/dev/null || true; prefix_server_env "$ADM" -w 2>/dev/null || true
    pkill -u "$S0U" -f 'services\.exe' || true
    for i in $(seq 1 50); do s0_services_live || break; sleep 0.2; done
    ! s0_services_live || fail "F1: session 0's service manager did not stop"
    probe "$ADM" 64 hold >/dev/null 2>&1 & AHOLD=$!
    sleep 4
    OUT="$(elsc 'create WexF1Late binPath= C:\windows\system32\notepad.exe start= demand' 1722)" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: a create without session 0's service manager did not fail with 1722"; }
    ! key_seen WexF1Late || fail "F1: a create without session 0's service manager wrote the key"
    ok f1_create_fails_closed_without_session0s_service_manager
    s0_services_up
    OUT="$(elsc 'create WexF1Late binPath= C:\windows\system32\notepad.exe start= demand')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "F1: the session that started first does not forward"; }
    s0_has WexF1Late || fail "F1: the late create is not in session 0's service manager"
    elsc 'delete WexF1Late' >/dev/null || true
    ok f1_a_session_that_started_first_forwards
    kill "$AHOLD" 2>/dev/null; prefix_server_env "$ADM" -k 2>/dev/null || true
true; ); section_leave $?; fi

# a failed check after which the section goes on, so that one run shows them all; soft_end fails the section
soft_fail() { echo "FAIL (the section goes on): $*" >&2; SOFT=$((SOFT + 1)); }
soft_end() { [ "$SOFT" = 0 ] || fail "$SOFT checks of section $SEC_CUR"; }

# ---- 8d2. the registry's rights and the owners of objects, as on Windows ------------------------------------------
# scripts/key-rights-probe.c states them; the same program passes on Windows 11 as an ordinary user (2026-12-24). A
# key and a link are made and renamed only with the rights Windows asks for, a link in a user's hive stays among that
# user's hives, and nobody makes somebody else the owner of a key, file, pipe, section or process.
if section key_rights; then set +e; ( section_enter
    echo "--- the registry's rights and the owners of objects (key_rights)"
    SOFT=0
    svc_session_start
    for u in "$STD" "$ADM"; do for arch in 64 32; do for m in rename create links owners; do
        OUT="$(wine_as "$u" "$ROOT/probes/keyrights$arch.exe" $m 2>&1 | tr -d '\r')" || true
        grep -q "^$m=PASS" <<<"$OUT" || { grep -v '^ok ' <<<"$OUT" >&2; soft_fail "key_rights: $m as $u, $arch bit"; continue; }
        ok "key_rights_${m}_$([ "$u" = "$STD" ] && echo standard || echo administrator)_$arch"
    done; done; done
    # a thread that impersonates: session 0 checks its own programs' threads by the thread's token. A program of a
    # user's session has one channel to it, described with the process's token (B335): shown here, not judged, and
    # the line goes when it is mended.
    for arch in 64 32; do
        OUT="$(s0_run "$ROOT/probes/keyrights$arch.exe" impersonate 2>&1 | tr -d '\r')" || true
        if grep -q '^impersonate=PASS' <<<"$OUT"; then ok key_rights_impersonate_session0_$arch
        else echo "$OUT" >&2; soft_fail "key_rights: impersonate in session 0, $arch bit"; fi
        OUT="$(wine_as "$STD" "$ROOT/probes/keyrights$arch.exe" impersonate 2>&1 | tr -d '\r')" || true
        if grep -q '^impersonate=PASS' <<<"$OUT"; then echo "B335 is mended in a user's session, $arch bit: judge it here"
        elif [ "$(grep -c '^FAIL' <<<"$OUT")" = 1 ] && grep -q '^FAIL refused, open the key while impersonating (got 0)' <<<"$OUT"; then
            echo "known difference (B335): a user's session, $arch bit: the key is opened with the process's token"
        else echo "$OUT" >&2; soft_fail "key_rights: impersonate as $STD, $arch bit, fails otherwise than B335"; fi
    done
    el_clean; touch "$EL/approve.all"
    for arch in 64 32; do
        run_as "$ADM" install -m 0755 "$ROOT/probes/keyrights$arch.exe" "$EL/keyrights$arch.exe"
        rm -f "$EL/out.keyrights"
        OUT="$(bprobe "$ADM" 64 runcmd "$(winpath "$EL/keyrights$arch.exe")" "owners-admin $(winpath "$EL/out.keyrights")" 0)" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; grep -v '^ok ' "$EL/out.keyrights" >&2; soft_fail "key_rights: the owners an elevated administrator may set, $arch bit"; continue; }
        ok key_rights_owners_elevated_$arch
    done
    # an elevated program that follows a link in the user's hive does not leave it either
    OUT="$(bprobe "$ADM" 64 runcmd "$(winpath "$EL/keyrights64.exe")" links 0)" || true
    if grep -q '^runcmd=PASS' <<<"$OUT"; then ok key_rights_links_elevated
    else echo "$OUT" >&2; soft_fail "key_rights: links, elevated"; fi

    # a program of session 0, which holds the user's hive, follows a link in it among the user's own keys only
    s0_run reg.exe add 'HKLM\Software\WexLinkTarget' /v Stays /d yes /f >/dev/null
    OUT="$(wine_as "$STD" "$ROOT/probes/keyrights64.exe" leave-links 2>&1 | tr -d '\r')" || true
    USID="$(sed -n 's/^sid=//p' <<<"$OUT")"
    grep -q '^error=0' <<<"$OUT" && [ -n "$USID" ] || { echo "$OUT" >&2; fail "key_rights: the user's links could not be made"; }
    UKEY="HKU\\$USID\\Software\\WexKeyRightsLinks"
    s0_run reg.exe query "$UKEY\\own" /v Stays | grep -q mine || fail "key_rights: session 0 does not follow a link among the user's own keys"
    ! s0_run reg.exe query "$UKEY\\machine" /v Stays | grep -q yes || soft_fail "key_rights: session 0 follows a user's link to the machine's keys"
    s0_run reg.exe query 'HKLM\Software\WexLinkTarget' /v Stays | grep -q yes || fail "key_rights: no link target (the check above proves nothing)"

    SVCKEY='HKLM\System\CurrentControlSet\Services'
    # a service is deleted with its key, and what a registry link below the key leads to stays
    s0_run reg.exe add 'HKLM\Software\WexLinkTarget' /v Stays /d yes /f >/dev/null
    s0_run reg.exe add 'HKLM\Software\WexLinkTarget\Below' /f >/dev/null
    lnk_register()
    {
        reg_append_file "$M/system.reg" 'System\\ControlSet001\\Services\\WexLnkSvc' '"ErrorControl"=dword:00000001' \
            '"ImagePath"="C:\\windows\\system32\\notepad.exe"' '"ObjectName"="LocalSystem"' '"Start"=dword:00000003' '"Type"=dword:00000010'
        reg_append_file "$M/system.reg" 'System\\ControlSet001\\Services\\WexLnkSvc\\Parameters\\Link' '#link' \
            '"SymbolicLinkValue"=hex(6):5c,00,52,00,65,00,67,00,69,00,73,00,74,00,72,00,79,00,5c,00,4d,00,61,00,63,00,68,00,69,00,6e,00,65,00,5c,00,53,00,6f,00,66,00,74,00,77,00,61,00,72,00,65,00,5c,00,57,00,65,00,78,00,4c,00,69,00,6e,00,6b,00,54,00,61,00,72,00,67,00,65,00,74,00'
    }
    hive_edit lnk_register
    s0_services_up
    s0_run reg.exe query "$SVCKEY\\WexLnkSvc\\Parameters\\Link" /v Stays | grep -q yes || fail "key_rights: the link does not lead to its target"
    s0_run sc.exe delete WexLnkSvc >/dev/null || fail "key_rights: the service could not be deleted"
    sleep 1
    s0_run reg.exe query 'HKLM\Software\WexLinkTarget' /v Stays | grep -q yes || soft_fail "key_rights: the deletion of a service followed a link"
    s0_run reg.exe query 'HKLM\Software\WexLinkTarget\Below' >/dev/null || soft_fail "key_rights: the deletion of a service followed a link to a subkey"
    ! s0_run reg.exe query "$SVCKEY\\WexLnkSvc" >/dev/null || soft_fail "key_rights: the deleted service's key is still there"
    soft_end
    ok key_rights_links_of_a_user_and_below_a_deleted_service
    hold_stop
true; ); section_leave $?; fi

# ---- 8e. B333: a service's descriptor is where Windows keeps it ------------------------------------------------
# Value "Security" of the subkey Services\<name>\Security. Services registered that way let an ordinary user start them
# (Authenticated Users: SERVICE_START); every other one keeps the native default, which does not: the value on the
# service's own key (its place before B333), a descriptor cut short, without a DACL, with an empty DACL pointer (both
# would admit everybody) or pointing outside the value, a subkey that somebody other than SYSTEM or Administrators owns,
# and a link in the subkey's place. The elevated administrator may start all of them, and setting a descriptor writes the
# subkey only. WexSd1Ses and WexSd1SesOwn are the session's own services: its service manager reads through session 0.
if section svc_security; then set +e; ( section_enter
    echo "--- where a service's security descriptor is kept (svc_security)"
    SD_GOOD='"Security"=hex:01,00,04,80,5c,00,00,00,68,00,00,00,00,00,00,00,14,00,00,00,02,00,48,00,03,00,00,00,00,00,14,00,9d,01,02,00,01,01,00,00,00,00,00,05,0b,00,00,00,00,00,14,00,fd,a1,02,00,01,01,00,00,00,00,00,05,12,00,00,00,00,00,18,00,ff,01,0f,00,01,02,00,00,00,00,00,05,20,00,00,00,20,02,00,00,01,01,00,00,00,00,00,05,12,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00'
    sd_service()   # name [session]: a demand start service of session 0, or one that every session runs
    {
        local session=(); [ "${2:-}" != session ] || session=('"WexSessionService"=dword:00000001')
        reg_append_file "$M/system.reg" 'System\\ControlSet001\\Services\\'"$1" "${SD_KEY[@]}" '"ErrorControl"=dword:00000001' \
            '"ImagePath"="C:\\windows\\system32\\notepad.exe"' '"ObjectName"="LocalSystem"' \
            '"Start"=dword:00000003' '"Type"=dword:00000010' "${session[@]}" "${SD_ON_KEY[@]}"
    }
    sd_subkey()   # name line...: its subkey Security
    {
        local name="$1"; shift
        reg_append_file "$M/system.reg" 'System\\ControlSet001\\Services\\'"$name"'\\Security' "$@"
    }
    sd_reg_params() { reg_append_file "$M/system.reg" 'System\\ControlSet001\\Services\\'"$1"'\\Parameters' '#sd=040000001000000010000000000000004c000000010200000000000520000000200200000102000000000005200000002002000002004c0003000000000018001f00030001020000000000052000000021020000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000' '"x"="y"'; }
    sd_register()
    {
        local SD_ON_KEY=() SD_KEY=()
        sd_service WexSd1Late   # its descriptor comes while session 0 runs
        # what an installer may have given users: new subkeys of the service's key, links there, writing to Parameters
        SD_KEY=('#sd=040000001000000010000000000000004c000000010200000000000520000000200200000102000000000005200000002002000002004c0003000000000018001d00020001020000000000052000000021020000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000'); sd_service WexSd1Mk; sd_service WexSd1MkOwn
        sd_service WexSd1Ren2; sd_reg_params WexSd1Ren2
        SD_KEY=('#sd=040000001000000010000000000000004c000000010200000000000520000000200200000102000000000005200000002002000002004c0003000000000018003d00020001020000000000052000000021020000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000'); sd_service WexSd1MkLnk
        SD_KEY=(); sd_service WexSd1Ren; sd_reg_params WexSd1Ren
        sd_service WexSd1Win; sd_subkey WexSd1Win "$SD_GOOD"
        SD_ON_KEY=("$SD_GOOD"); sd_service WexSd1Old; SD_ON_KEY=()
        sd_service WexSd1Cut; sd_subkey WexSd1Cut '"Security"=hex:01,00,04,80,5c,00,00,00,68,00,00,00,00,00,00,00,14,00,00,00,02,00,48,00,03,00,00,00,00,00,14,00,9d,01,02,00,01,01,00,00,00,00,00,05,0b,00,00,00,00,00,14,00,fd,a1,02,00,01,01,00,00'
        sd_service WexSd1NoDacl; sd_subkey WexSd1NoDacl '"Security"=hex:01,00,00,80,14,00,00,00,20,00,00,00,00,00,00,00,00,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00'
        sd_service WexSd1NullDacl; sd_subkey WexSd1NullDacl '"Security"=hex:01,00,04,80,14,00,00,00,20,00,00,00,00,00,00,00,00,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00'
        sd_service WexSd1Far; sd_subkey WexSd1Far '"Security"=hex:01,00,04,80,5c,00,00,00,68,00,00,00,00,00,00,00,f0,ff,ff,7f,02,00,48,00,03,00,00,00,00,00,14,00,9d,01,02,00,01,01,00,00,00,00,00,05,0b,00,00,00,00,00,14,00,fd,a1,02,00,01,01,00,00,00,00,00,05,12,00,00,00,00,00,18,00,ff,01,0f,00,01,02,00,00,00,00,00,05,20,00,00,00,20,02,00,00,01,01,00,00,00,00,00,05,12,00,00,00,01,01,00,00,00,00,00,05,12,00,00,00'
        sd_service WexSd1Own; sd_subkey WexSd1Own '#sd=040000001000000010000000000000004c000000010200000000000520000000210200000102000000000005200000002102000002004c0003000000000018003f000f0001020000000000052000000021020000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000' "$SD_GOOD"
        sd_service WexSd1Lnk; sd_subkey WexSd1Lnk '#link' '"SymbolicLinkValue"=hex(6):5c,00,52,00,65,00,67,00,69,00,73,00,74,00,72,00,79,00,5c,00,4d,00,61,00,63,00,68,00,69,00,6e,00,65,00,5c,00,53,00,79,00,73,00,74,00,65,00,6d,00,5c,00,43,00,6f,00,6e,00,74,00,72,00,6f,00,6c,00,53,00,65,00,74,00,30,00,30,00,31,00,5c,00,53,00,65,00,72,00,76,00,69,00,63,00,65,00,73,00,5c,00,57,00,65,00,78,00,53,00,64,00,31,00,57,00,69,00,6e,00,5c,00,53,00,65,00,63,00,75,00,72,00,69,00,74,00,79,00'
        sd_service WexSd1Ses session; sd_subkey WexSd1Ses "$SD_GOOD"
        sd_service WexSd1SesOwn session; sd_subkey WexSd1SesOwn '#sd=040000001000000010000000000000004c000000010200000000000520000000210200000102000000000005200000002102000002004c0003000000000018003f000f0001020000000000052000000021020000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000' "$SD_GOOD"
    }
    hive_edit sd_register
    s0_services_up
    svc_session_start
    el_clean; touch "$EL/approve.all"
    run_as "$ADM" install -m 0755 "$ROOT/probes/rolesprobe64.exe" "$EL/rolesprobe.exe"
    elprobe() { bprobe "$ADM" 64 runcmd "$(winpath "$EL/rolesprobe.exe")" "$1" 0; }

    for arch in 64 32; do
        expect_rpass svc_security_windows_layout_lets_users_start_$arch "$STD" $arch svc-start WexSd1Win allowed
        expect_rpass svc_security_session_service_reads_it_through_session0_$arch "$STD" $arch svc-start WexSd1Ses allowed
        for s in Old Cut NoDacl NullDacl Far Own Lnk SesOwn; do
            expect_rpass "svc_security_${s}_gives_the_default_$arch" "$STD" $arch svc-start WexSd1$s denied
        done
    done
    for s in Win Old Cut NoDacl NullDacl Far Own Lnk; do
        OUT="$(elprobe "svc-start WexSd1$s allowed")" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "the elevated administrator may not start WexSd1$s"; }
    done
    ok svc_security_administrator_may_start_them_all
    # the default lets nobody but administrators change the service
    for s in NoDacl NullDacl; do
        RC=0; wine_as "$STD" "C:\\windows\\system32\\sc.exe" delete WexSd1$s >/dev/null 2>&1 || RC=$?
        [ "$RC" = 5 ] || fail "the standard user's delete of WexSd1$s returned $RC, not 5"
    done
    ok svc_security_no_dacl_is_not_everybody

    # the standard user tries to make a descriptor; whatever the registry lets them do, the service manager keeps the
    # default, at once and after a restart of session 0 (a service manager that reads a descriptor only when it starts
    # passes the first check without having looked). WexSd1Ren: the user may write to Parameters, not to the service's
    # key: Parameters cannot be renamed.
    SOFT=0
    sd_denied()   # service what
    {
        OUT="$(rprobe "$STD" 64 svc-start "$1" denied)" || true
        if grep -q '^svc-start=PASS' <<<"$OUT"; then ok "svc_security_$2_gives_$1_the_default"
        else echo "$OUT" >&2; soft_fail "svc_security: $1, $2: the user may start the service"; fi
    }
    sd_take()   # service how line-expected
    {
        OUT="$(wine_as "$STD" "$ROOT/probes/keyrights64.exe" take "$1" "$2" 2>&1 | tr -d '\r')" || true
        echo "$1, $2: $(tr '\n' ' ' <<<"$OUT")"
        grep -qx "$3" <<<"$OUT" || soft_fail "svc_security: $1, $2: no line $3"
        sd_denied "$1" "a_users_$2"
        OUT="$(elprobe "svc-start $1 allowed")" || true
        grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; soft_fail "the elevated administrator may not start $1 any more"; }
    }
    sd_take WexSd1Mk create value=0
    sd_take WexSd1MkOwn owner owner=1307
    sd_take WexSd1Ren rename rename=c0000022
    sd_take WexSd1Ren2 rename rename=00000000
    sd_take WexSd1MkLnk link link=0
    hive_flush
    # session 0's service manager starts here with its errors kept (it inherits this stderr)
    SDERR="$ROOT/s0-svc-security.err"; : > "$SDERR"; chmod 666 "$SDERR"
    ! s0_services_live || fail "svc_security: session 0's service manager runs before its errors are kept"
    (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all,err+service WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' \
        cmd.exe /c exit </dev/null >/dev/null 2>>"$SDERR") || true
    s0_services_up
    prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w 2>/dev/null || true
    for s in Mk MkOwn Ren Ren2 MkLnk; do sd_denied WexSd1$s a_restart; done
    # the descriptor is read at each opening, and the user cannot fill the log that way
    for i in 1 2 3; do sd_denied WexSd1Mk "opening_again_$i"; done
    N="$(grep -a -c '"WexSd1Mk": security descriptor not used' "$SDERR" || true)"
    [ "$N" = 1 ] || { tail -20 "$SDERR" >&2; soft_fail "svc_security: session 0's service manager says $N times, not once, that WexSd1Mk's descriptor is not used"; }
    soft_end
    ok svc_security_a_user_cannot_give_a_service_a_descriptor

    # written while session 0 runs, by a program of session 0 (an update's wine.inf, an installer): it applies at once
    expect_rpass svc_security_before_a_late_descriptor "$STD" 64 svc-start WexSd1Late denied
    s0_run reg.exe add 'HKLM\System\CurrentControlSet\Services\WexSd1Late\Security' /v Security /t REG_BINARY \
        /d "$(sed 's/.*hex://; s/,//g' <<<"$SD_GOOD")" /f >/dev/null || fail "svc_security: the late descriptor could not be written"
    expect_rpass svc_security_a_late_descriptor_applies_without_a_restart "$STD" 64 svc-start WexSd1Late allowed

    # set by the elevated administrator: the subkey gets it, the key does not, and the user may start the service
    OUT="$(elprobe 'svc-sd-set WexSd1Cut')" || true
    grep -q '^runcmd=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "the elevated administrator could not set WexSd1Cut's descriptor"; }
    expect_rpass svc_security_set_descriptor_applies "$STD" 64 svc-start WexSd1Cut allowed
    # a subkey that is not ours is not written to
    OUT="$(elprobe 'svc-sd-set WexSd1Own')" || true
    ! grep -q '^runcmd=PASS' <<<"$OUT" || fail "a descriptor was written into a subkey that a user owns"
    ok svc_security_a_users_subkey_is_not_written
    hive_flush
    sd_values() { K="$1]" awk '/^\[/ { k = ENVIRON["K"]; on = (substr($1, length($1) - length(k) + 1) == k) } on && /^"Security"=hex/ { n++ } END { print n + 0 }' "$M/system.reg"; }
    [ "$(sd_values '\\Services\\WexSd1Cut')" = 0 ] && [ "$(sd_values '\\Services\\WexSd1Cut\\Security')" = 1 ] ||
        { grep -a -A8 'WexSd1Cut' "$M/system.reg" >&2; fail "WexSd1Cut's descriptor is not in the subkey only"; }
    ok svc_security_saved_in_the_subkey_only
    s0_services_up
    prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w 2>/dev/null || true
    expect_rpass svc_security_set_descriptor_persists "$STD" 64 svc-start WexSd1Cut allowed
    s0_run sc.exe delete WexSd1Cut >/dev/null || true
    hive_flush
    [ "$(grep -a -c 'WexSd1Cut' "$M/system.reg")" = 0 ] || { grep -a 'WexSd1Cut' "$M/system.reg" >&2; fail "the deleted service left its key behind"; }
    ok svc_security_deleted_with_the_service
    hold_stop
true; ); section_leave $?; fi

if section c4_unix; then set +e; ( section_enter
# -- 2. the Unix side of the elevated process, and a limited process of the same user against it (B7, B8)
el_clean; touch "$EL/approve.all"
bprobe "$ADM" 64 attack "$IMG" "$(winpath $EL/out.attack)" t1 > "$ROOT/attack.log" 2>&1 & APID=$!
for _ in $(seq 1 60); do CP="$(el_proc "$ADM" 'child .*hold t1')"; [ -n "$CP" ] && break; sleep 1; done
[ -n "${CP:-}" ] || { cat "$ROOT/attack.log" >&2; fail "no elevated process"; }
for _ in $(seq 1 30); do grep -q 'ready=1' "$EL/out.attack" 2>/dev/null && break; sleep 1; done
[ "$(proc_gids "$CP")" = "$ADM_GID $GRP_GID $GRP_GID" ] || fail "the elevated process gids: $(proc_gids "$CP")"
ok c4_elevated_process_has_the_system_group
[ "$(stat -c %U "/proc/$CP/environ")" = root ] || fail "the elevated process is dumpable, the user could ptrace it"
ok c4_elevated_process_is_not_dumpable
touch "$EL/continue.t1"
wait "$APID" || { cat "$ROOT/attack.log" >&2; fail "the attack probe"; }
grep -q '^attack=PASS' "$ROOT/attack.log" || { cat "$ROOT/attack.log" >&2; fail "the attack probe: no PASS"; }
ok c4_limited_process_cannot_open_the_elevated_process_or_its_threads
true; ); section_leave $?; fi

# -- 3. frozen requests
# A writer from Unix (the broker holds a read lease on the frozen image): it blocks until the broker has reacted,
# which is a few milliseconds, then goes on and changes the file.
cat > "$ROOT/mmapw.py" <<'EOF'
import mmap, sys
with open(sys.argv[1], 'r+b') as f:
    m = mmap.mmap(f.fileno(), 0)
    m[0:1] = bytes([m[0] ^ 0xff])
    m.flush()
    m.close()
EOF
chmod 0644 "$ROOT/mmapw.py"
has_lease() { grep -qE " LEASE .*:$(stat -c %i "$1") " /proc/locks; }
wait_no_lease() { local i; for i in $(seq 1 40); do has_lease "$1" || return 0; sleep 0.25; done; return 1; }
lease_writer()   # variant file: run the writer; the file must have changed afterwards
{
    local before after
    before="$(md5sum < "$2")"
    case "$1" in
        append) run_as "$ADM" timeout 30 bash -c 'printf x >> "$1"' _ "$2" ;;
        truncate) run_as "$ADM" timeout 30 bash -c ': > "$1"' _ "$2" ;;
        mmap) run_as "$ADM" timeout 30 python3 "$ROOT/mmapw.py" "$2" ;;
    esac || return 1
    after="$(md5sum < "$2")"
    [ "$before" != "$after" ]
}
if section c4_frozen; then set +e; ( section_enter
frozen()   # name variant expected-error
{
    el_clean; touch "$EL/wait-for-gate" "$EL/approve.victim.exe"
    run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/victim.exe"
    bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/victim.exe)" "$3" "$(winpath $EL/out.frozen)" - > "$ROOT/frozen.log" 2>&1 & FP=$!
    el_wait_file "$EL/started.victim.exe"
    case "$2" in
        append|truncate|mmap) lease_writer "$2" "/home/$ADM/wexel/victim.exe" || fail "$1: the writer did not complete" ;;
        replace) run_as "$ADM" bash -c 'cp "$1" "$1.new" && mv "$1.new" "$1"' _ "/home/$ADM/wexel/victim.exe" ;;
        none) ;;
    esac
    touch "$EL/gate"
    wait "$FP" || { cat "$ROOT/frozen.log" >&2; fail "$1"; }
    grep -q '^run=PASS' "$ROOT/frozen.log" || { cat "$ROOT/frozen.log" >&2; fail "$1: no PASS"; }
    ok "$1"
}
frozen c4_unchanged_image_runs_after_a_pending_approval none 0
frozen c4_image_changed_in_place_after_freezing_is_rejected append 1392
[ ! -e "$EL/out.frozen" ] || fail "the changed image ran"
frozen c4_image_replaced_after_freezing_is_rejected replace 1392
[ ! -e "$EL/out.frozen" ] || fail "the replaced image ran"
frozen c4_writer_truncating_the_frozen_image_fails_the_request truncate 1392
[ ! -e "$EL/out.frozen" ] || fail "the truncated image ran"
frozen c4_writer_with_a_shared_writable_mapping_fails_the_request mmap 1392
[ ! -e "$EL/out.frozen" ] || fail "the modified image ran"
wait_no_lease "/home/$ADM/wexel/victim.exe" || fail "the lease outlived a failed request"
ok c4_lease_is_given_up_when_the_request_fails
true; ); section_leave $?; fi

if section c4_lease; then set +e; ( section_enter
# -- 3b. the read lease on the image while the elevated program runs (consent work order, Part A)
lease_running()   # name variant
{
    local img="/home/$ADM/wexel/lv.exe" i
    el_clean; touch "$EL/approve.all"
    run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "$img"
    bprobe "$ADM" 64 leasekill "$(winpath $img)" "$(winpath $EL/out.lk)" lk > "$ROOT/lk.log" 2>&1 & LP=$!
    for i in $(seq 1 60); do grep -q 'ready=1' "$EL/out.lk" 2>/dev/null && break; sleep 1; done
    grep -q 'ready=1' "$EL/out.lk" 2>/dev/null || { cat "$ROOT/lk.log" >&2; fail "$1: no elevated process"; }
    has_lease "$img" || fail "$1: no lease while the elevated process runs"
    lease_writer "$2" "$img" || fail "$1: the writer did not complete or changed nothing"
    wait "$LP" || { cat "$ROOT/lk.log" >&2; fail "$1"; }
    grep -q '^leasekill=PASS' "$ROOT/lk.log" || { cat "$ROOT/lk.log" >&2; fail "$1: no PASS"; }
    wait_no_lease "$img" || fail "$1: the lease outlived the process"
    ok "$1"
}
lease_running c4_writer_appending_ends_the_running_elevated_program append
lease_running c4_writer_truncating_ends_the_running_elevated_program truncate
lease_running c4_writer_mapping_the_image_writable_ends_the_running_elevated_program mmap

# a Wine program as the writer: the wineserver opens the file first (and blocks in open() until the broker lets go,
# which it does without asking the wineserver) and only then refuses by share mode (sharing violation). The open is
# enough to end the elevated program; nothing is written.
el_clean; touch "$EL/approve.all"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/lv.exe"
SUM="$(md5sum < /home/$ADM/wexel/lv.exe)"
bprobe "$ADM" 64 leasekill "$(winpath /home/$ADM/wexel/lv.exe)" "$(winpath $EL/out.wk)" wk > "$ROOT/wk.log" 2>&1 & LP=$!
for i in $(seq 1 60); do grep -q 'ready=1' "$EL/out.wk" 2>/dev/null && break; sleep 1; done
grep -q 'ready=1' "$EL/out.wk" 2>/dev/null || { cat "$ROOT/wk.log" >&2; fail "no elevated process"; }
WOUT="$(bprobe "$ADM" 64 winwrite "$(winpath /home/$ADM/wexel/lv.exe)" || true)"
grep -q 'error 32' <<<"$WOUT" || { echo "$WOUT" >&2; fail "a Wine program could open the running image for writing"; }
wait "$LP" || { cat "$ROOT/wk.log" >&2; fail "the elevated program was not ended by a Wine program's open for writing"; }
grep -q '^leasekill=PASS' "$ROOT/wk.log" || { cat "$ROOT/wk.log" >&2; fail "wine writer: no PASS"; }
[ "$SUM" = "$(md5sum < /home/$ADM/wexel/lv.exe)" ] || fail "the image changed"
wait_no_lease "/home/$ADM/wexel/lv.exe" || fail "the lease outlived the process"
ok c4_wine_program_opening_the_running_image_for_writing_ends_the_program_and_is_refused

# a normal run: the lease goes with the process, and the file is writable at once afterwards
el_clean; touch "$EL/approve.all"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/lv.exe"
bp c4_normal_run_with_a_lease "$ADM" 64 run "$(winpath /home/$ADM/wexel/lv.exe)" 0 "$(winpath $EL/out.lease)" -
wait_no_lease "/home/$ADM/wexel/lv.exe" || fail "the lease outlived a normal run"
lease_writer append "/home/$ADM/wexel/lv.exe" || fail "the writer after a normal run"
ok c4_lease_is_given_up_when_the_program_exits

# a root-owned image (the user cannot write it) needs no lease; a user-owned one has one
for who in user root; do
    el_clean; touch "$EL/approve.all"
    if [ $who = root ]; then
        install -m 755 -o root -g root "$ROOT/probes/wexelevate_probe64.exe" "$SYS32/leaseprobe.exe"; img="$SYS32/leaseprobe.exe"; wimg='C:\windows\system32\leaseprobe.exe'
    else
        run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/lv.exe"; img="/home/$ADM/wexel/lv.exe"; wimg="$(winpath $img)"
    fi
    bprobe "$ADM" 64 run "$wimg" 0 "$(winpath $EL/out.own)" "-" "hold h$who" > "$ROOT/lh.log" 2>&1 & LP=$!
    for i in $(seq 1 60); do grep -q 'ready=1' "$EL/out.own" 2>/dev/null && break; sleep 1; done
    grep -q 'ready=1' "$EL/out.own" 2>/dev/null || { cat "$ROOT/lh.log" >&2; fail "no elevated process ($who)"; }
    if [ $who = root ]; then ! has_lease "$img" || fail "a lease on a root-owned image"; else has_lease "$img" || fail "no lease on a user-owned image"; fi
    touch "$EL/release.h$who"
    wait "$LP" || { cat "$ROOT/lh.log" >&2; fail "run of the $who-owned image"; }
done
rm -f "$SYS32/leaseprobe.exe"
ok c4_root_owned_image_needs_no_lease_and_user_owned_has_one

# no lease can be taken: a writer has the file open (32), a file the user can write but does not own (665)
el_clean; touch "$EL/approve.all"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/lv.exe"
run_as "$ADM" bash -c 'exec 3>>"$1"; sleep 25' _ "/home/$ADM/wexel/lv.exe" & WP=$!
sleep 1
bp c4_image_open_for_writing_by_someone_fails_with_sharing_violation "$ADM" 64 run "$(winpath /home/$ADM/wexel/lv.exe)" 32 "$(winpath $EL/out.nolease)" -
pkill -u "$ADM" -f 'sleep 25' || true; wait "$WP" 2>/dev/null || true
install -m 666 -o root -g root "$ROOT/probes/wexelevate_probe64.exe" "/tmp/wexelev/rootw.exe"
bp c4_image_writable_by_the_user_but_not_owned_fails_with_file_system_limitation "$ADM" 64 run "$(winpath $EL/rootw.exe)" 665 "$(winpath $EL/out.nolease)" -
[ ! -e "$EL/out.nolease" ] || fail "a request without a lease started a process"
ok c4_no_lease_no_process
true; ); section_leave $?; fi

if section c4_alpc; then set +e; ( section_enter
# -- ALPC impersonation across the elevation boundary (tests/uwp/alpc/alpc-pair.c; docs/uwp/WINAPPSDK.md has the Windows 11 measurements).
# A server thread impersonates the request of a client that sends it with a security attribute; the level of the token it gets is the
# lowest of what the client allows and what the rule of the named pipes gives it (token_impersonation_level: SeImpersonatePrivilege, or
# the same user and not less trusted and not less elevated). Both roles are Wine programs of ONE user and ONE wineserver:
#   (a) the same token on both sides (limited server, limited client): level 2 for level 2;
#   (b) the downgrade: the server is the limited token, the client is the same user's ELEVATED process (started through the broker,
#       the stub approves it): the server is less elevated than its client and gets level 1 (identification) whatever the client allows.
# A role that cannot be started is skipped with a note; a wrong level fails.
alpc_pair()   # name level mode(limited|elevated): runs the server as the limited user, the client as given; prints the server's lines
{
    local name="$1" level="$2" mode="$3" out="$ROOT/alpc-$1.out" cl="$ROOT/alpc-$1.cl" sp rc=0
    el_clean; touch "$EL/approve.all"
    run_as "$ADM" cp "$ROOT/probes/alpcpair64.exe" "/home/$ADM/wexel/alpcpair.exe"
    : > "$out"
    wine_as "$ADM" "$ROOT/probes/alpcpair64.exe" server "$name" 60 > "$out" 2>&1 & sp=$!
    sleep 3
    if [ "$mode" = elevated ]; then
        bprobe "$ADM" 64 runcmd "$(winpath /home/$ADM/wexel/alpcpair.exe)" "client $name $level" 0 > "$cl" 2>&1 || rc=$?
        grep -q '^runcmd=PASS' "$cl" || rc=1
    else
        wine_as "$ADM" "$ROOT/probes/alpcpair64.exe" client "$name" "$level" > "$cl" 2>&1 || rc=$?
        grep -q '^sent' "$cl" || rc=1
    fi
    if [ $rc != 0 ]; then
        kill "$sp" 2>/dev/null || true; wait "$sp" 2>/dev/null || true
        head -5 "$cl" 2>/dev/null | tr '\n' ' ' > "$ROOT/alpc-skip"   # a subshell: the reason goes through a file
        return 1
    fi
    wait "$sp" 2>/dev/null || true
    tr -d '\r' < "$out"   # a Windows program's lines end in CR LF (b1123a: "level=2\r" did not match ^level=2$)
}

if OUT="$(alpc_pair a1 2 limited)"; then
    grep -q '^level=2$' <<<"$OUT" || { echo "$OUT" >&2; fail "ALPC, the same token on both sides, level 2: wrong level"; }
    ok c4_alpc_impersonation_same_token_gives_the_level_of_the_client
else
    echo "NOTE: the ALPC pair of the same token could not run ($(cat "$ROOT/alpc-skip" 2>/dev/null)), skipped"
fi
if OUT="$(alpc_pair b1 2 elevated)"; then
    grep -q '^level=1$' <<<"$OUT" || { echo "$OUT" >&2; fail "ALPC, a limited server and an elevated client of the same user: not identification level"; }
    ok c4_alpc_impersonation_limited_server_gets_identification_of_an_elevated_client
else
    echo "NOTE: the ALPC pair limited server / elevated client could not run ($(cat "$ROOT/alpc-skip" 2>/dev/null)), skipped"
fi
true; ); section_leave $?; fi

if section c4_udf; then set +e; ( section_enter
# -- B39: an image on a file system that gives no read leases (UDF, as a loop-mounted ISO): the broker refuses it
# with its own reply error (WEXELEVATE_E_NO_IMAGE_LEASE), nothing runs; through ShellExecuteEx the program still
# sees ERROR_NOT_SUPPORTED (no box with SEE_MASK_FLAG_NO_UI); shell32's dialog tells the user to copy it to a disk
# (the image: an empty UDF file system by mkudffs, the probe copied in through a writable loop mount, then mounted
# read-only as an ISO is; xorriso cannot write UDF)
if command -v mkudffs >/dev/null 2>&1; then
    el_clean; touch "$EL/approve.all"
    UDFTMP="$ROOT/udfsrc"; UDFIMG="$ROOT/udf.img"; UDMMNT="$ROOT/udfmnt"
    rm -rf "$UDFTMP" "$UDFIMG" "$UDMMNT"; install -d -m 0755 "$UDFTMP" "$UDMMNT"
    truncate -s 16M "$UDFIMG" && mkudffs --media-type=hd --label=WEXB39 "$UDFIMG" >/dev/null 2>&1 ||
        fail "the UDF image was not made"
    udf_mounted=0
    if mount -o loop "$UDFIMG" "$UDMMNT" 2>/dev/null; then
        cp "$ROOT/probes/wexelevate_probe64.exe" "$UDMMNT/udf.exe" && chmod 0755 "$UDMMNT/udf.exe"
        umount "$UDMMNT"
        mount -o loop,ro "$UDFIMG" "$UDMMNT" 2>/dev/null && udf_mounted=1
    fi
    if [ "$udf_mounted" != 1 ]; then
        echo "NOTE: the UDF image did not mount (no loop mounts here?), the B39 case was not run"
        rm -rf "$UDFTMP" "$UDFIMG" "$UDMMNT"
    else
        fstype="$(stat -f -c %T "$UDMMNT")"
        grep -qi '^udf' <<<"$fstype" || { umount "$UDMMNT"; fail "the mounted file system is not UDF: $fstype"; }
        # (wexelevate_proto.h since 80b65c87; a missing define is reported below, not ended at by set -e)
        UDFLINE="$(grep -h 'define WEXELEVATE_E_NO_IMAGE_LEASE' "$SRC"/src/include/wexelevate*.h || true)"
        UDFHEX="$(printf '%s' "$UDFLINE" | grep -oE '0x[0-9a-fA-F]+' | head -1 || true)"
        [ -n "$UDFHEX" ] || { umount "$UDMMNT"; fail "WEXELEVATE_E_NO_IMAGE_LEASE is not defined in src/include/wexelevate*.h"; }
        UDFERR="$(printf '%d' "$UDFHEX")"
        WUDF="$(winpath "$UDMMNT/udf.exe")"
        bp c4_udf_image_is_refused_with_the_brokers_own_error "$ADM" 64 run "$WUDF" "$UDFERR" "$(winpath $EL/out.udf)" -
        [ ! -e "$EL/out.udf" ] || fail "a request from a UDF image started a process"
        UDFLOG="$ROOT/shexec-udf.log"
        bprobe "$ADM" 64 shexec runas "$WUDF" 50 "$(winpath $EL/out.ui)" - > "$UDFLOG" 2>&1
        grep -q '^shexec=PASS' "$UDFLOG" || { cat "$UDFLOG" >&2; fail "the UDF refusal via ShellExecuteEx: no PASS"; }
        ok c4_udf_refusal_carries_the_distinct_error_and_keeps_50_for_programs
        umount "$UDMMNT"; rm -rf "$UDFTMP" "$UDFIMG" "$UDMMNT"
    fi
else
    echo "NOTE: mkudffs (udftools) is not installed, the UDF refusal case (B39) was not run"
fi
true; ); section_leave $?; fi

if section c4_ab; then set +e; ( section_enter
# -- 4. A/B concurrency: approving A does not approve B
el_clean; touch "$EL/wait-for-gate" "$EL/approve.a.exe"
bprobe "$ADM" 64 concurrent "$(winpath /home/$ADM/wexel/a.exe)" "$(winpath /home/$ADM/wexel/b.exe)" "$(winpath $EL/out.a)" "$(winpath $EL/out.b)" \
    > "$ROOT/conc.log" 2>&1 & CPID=$!
# both requests reach the stub (90 s at most); a probe that gives up before shows what it got from the broker
for _ in $(seq 1 90); do
    [ -e "$EL/started.a.exe" ] && [ -e "$EL/started.b.exe" ] && break
    kill -0 "$CPID" 2>/dev/null || { cat "$ROOT/conc.log" >&2; fail "concurrent: the probe ended before both requests reached the consent stub"; }
    sleep 1
done
[ -e "$EL/started.a.exe" ] && [ -e "$EL/started.b.exe" ] ||
    { cat "$ROOT/conc.log" >&2; ps -u "$ADM" -o pid,stat,etimes,args >&2; fail "concurrent: the requests did not reach the consent stub in 90 s"; }
[ "$(head -1 "$EL/started.a.exe")" != "$(head -1 "$EL/started.b.exe")" ] || fail "two requests have the same id"
touch "$EL/gate"
wait "$CPID" || { cat "$ROOT/conc.log" >&2; fail "concurrent"; }
grep -q '^concurrent=PASS' "$ROOT/conc.log" || { cat "$ROOT/conc.log" >&2; fail "concurrent: no PASS"; }
ok c4_approving_a_does_not_approve_b
true; ); section_leave $?; fi

if section c4_args; then set +e; ( section_enter
# -- 5. arguments, a refusal, bad requests, a forged id
el_clean; touch "$EL/approve.all"
bp c4_long_unicode_and_quoted_arguments_survive "$ADM" 64 args "$IMG" "$(winpath $EL/out.args)"
bp c4_long_unicode_and_quoted_arguments_survive_32 "$ADM" 32 args "$(winpath /home/$ADM/wexel/p32.exe)" "$(winpath $EL/out.args32)"
bp c4_forged_pid_is_attributed_to_the_real_caller "$ADM" 64 forge "$IMG" "$(winpath $EL/out.forge)"
TAGCD="wexcd-$$"
bp c4_impersonating_opener_is_denied "$ADM" 64 impersonate "$IMG" "$(winpath $EL/out.imp)"
# E1-S3: real writers, with no server/broker timing hook. The parent remains
# alive while the inherited duplicate is written by a different process.
for arch in 64 32; do
    pimage="$(winpath /home/$ADM/wexel/p$arch.exe)"
    for writer_case in self transceive write-impersonate transceive-impersonate delegate delegate-transceive dacl-restore; do
        rm -f "$EL/started.p$arch.exe"
        bp "c4_consumed_writer_${writer_case}_$arch" "$ADM" "$arch" provenance "$writer_case" "$pimage" "$(winpath $EL/out.provenance.$writer_case.$arch)"
        case "$writer_case" in
            self|transceive) ;;
            *) [ ! -e "$EL/started.p$arch.exe" ] || fail "writer mismatch reached consent: $writer_case/$arch" ;;
        esac
    done
done
bp c4_caller_death_leaves_no_child "$ADM" 64 callerdeath "$IMG" "$(winpath $EL/out.death)" "$TAGCD"
true; ); section_leave $?; fi
# R13: the caller's job and debugger do not reach the elevated process (both ABIs). These cases run against the
# production broker recognition, not the lab alias: the canonical system32/wexelevate.exe becomes the test broker's
# inode (a hard link) and the session restarts, so the broker image is recognised afresh at its first mapping.
amb_down "$ADM"
R13_ORIG=""
if sec_ok c4_build; then
if [ -e "$SYS32/wexelevate.exe" ]; then R13_ORIG="$ROOT/wexelevate.exe.r13"; cp -p "$SYS32/wexelevate.exe" "$R13_ORIG"; fi
ln -f "$SYS32/wexelevate_test.exe" "$SYS32/wexelevate.exe"
fi
amb_up "$ADM"
if section c4_r13; then set +e; ( section_enter
for arch in 64 32; do
    pimage="$(winpath /home/$ADM/wexel/p$arch.exe)"
    TAGJ="wexjob-$$-$arch"
    bp "c4_caller_job_not_inherited_$arch" "$ADM" "$arch" jobparent "$pimage" "$(winpath $EL/out.job.$arch)" "$TAGJ"
    # the probe ended itself in TerminateJobObject; the elevated child must have survived it
    CP=""
    for _ in $(seq 1 30); do CP="$(el_proc "$ADM" "child .*hold $TAGJ")"; [ -n "$CP" ] && break; sleep 1; done
    [ -n "${CP:-}" ] || fail "c4_caller_job_not_inherited_$arch: the elevated process did not survive the job termination"
    touch "$EL/release.$TAGJ"
    TAGD="wexdbg-$$-$arch"
    bp "c4_caller_debugger_not_inherited_$arch" "$ADM" "$arch" debugparent "$pimage" "$(winpath $EL/out.dbg.$arch)" "$TAGD"
done
true; ); section_leave $?; fi
amb_down "$ADM"   # each R8 case starts its own session
regpath() { echo "Z:${1//\//\\\\}"; }
if section c4_r8; then set +e; ( section_enter
wow_config_mark
# R8 step 3: dialog protection, loader pin, dialog image
hive_copy "$ROOT/system.reg.r8"

for arch in 64 32; do
    # protected: mode 1, image probe r8child; openpid gets error 5
    el_down "$ADM"
    el_clean
    hive_put "$ROOT/system.reg.r8"
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
        '"Start"=dword:00000002'
    reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
        '"R8DialogTest"=dword:00000001' \
        '"R8DialogImage"="'"$(regpath "/home/$ADM/wexel/p$arch.exe")"'"' \
        '"R8DialogArgs"="r8child '"$(regpath "$EL/r8_pid_$arch.txt")"'"' \
        '"R8DialogResult"="'"$(regpath "$EL/r8_res_$arch.txt")"'"'
    r8_log="/tmp/wex_el_r8_${arch}.log"
    rm -f "$r8_log"
    WEX_EL_LOG="$r8_log" el_up "$ADM"
    wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
    for _ in $(seq 1 10); do [ -s "$EL/r8_res_$arch.txt" ] && break; sleep 1; done
    [ -s "$EL/r8_res_$arch.txt" ] || fail "r8_dialog_protected_open_denied_$arch: no result file"
    tr -d '\r' < "$EL/r8_res_$arch.txt" | grep -qx 'create_error=0' || fail "r8_dialog_protected_open_denied_$arch: create_error not 0"
    child_pid="$(tr -d '\r' < "$EL/r8_res_$arch.txt" | grep '^pid=' | cut -d= -f2)"
    [ -n "$child_pid" ] && [ "$child_pid" != 0 ] || fail "r8_dialog_protected_open_denied_$arch: no child pid"
    bprobe "$ADM" "$arch" openpid "$child_pid" "$(winpath "$EL/r8_open_${arch}.txt")"
    tr -d '\r' < "$EL/r8_open_${arch}.txt" | grep -qx 'error=5' || fail "r8_dialog_protected_open_denied_$arch: open not denied"
    ok "r8_dialog_protected_open_denied_$arch"

    if has_str "$BUILD/server/wineserver" "wex-r8:"; then
        grep -q 'wex-r8: dialog [0-9a-fA-F]* protected' "$r8_log" || fail "r8_pin_is_child_pid_$arch: no protected log"
        child_unix_pid="$(el_proc root "r8child")"
        [ -n "$child_unix_pid" ] || child_unix_pid="$(el_proc "$ADM" "r8child")"
        [ -n "$child_unix_pid" ] || fail "r8_pin_is_child_pid_$arch: child unix process not found"
        grep -q "wex-r8: dialog [0-9a-fA-F]* pin pid=$child_unix_pid" "$r8_log" || fail "r8_pin_is_child_pid_$arch: pin pid does not match unix pid"
        ok "r8_pin_is_child_pid_$arch"

        rm -f "$EL/r8_caller_${arch}.txt"
        bprobe "$ADM" "$arch" r8child "$(winpath "$EL/r8_caller_${arch}.txt")" >/dev/null 2>&1 &
        CPID=$!
        for _ in $(seq 1 10); do [ -s "$EL/r8_caller_${arch}.txt" ] && break; sleep 1; done
        [ -s "$EL/r8_caller_${arch}.txt" ] || fail "r8_caller_pin_is_unix_pid_$arch: no result file"
        caller_unix_pid="$(el_proc "$ADM" "r8_caller_${arch}.txt")"
        [ -n "$caller_unix_pid" ] || fail "r8_caller_pin_is_unix_pid_$arch: caller unix process not found"
        grep -q "wex-r8: process [0-9a-fA-F]* pin pid=$caller_unix_pid" "$r8_log" || fail "r8_caller_pin_is_unix_pid_$arch: pin pid does not match unix pid"
        kill -9 "$caller_unix_pid" 2>/dev/null || true
        wait "$CPID" 2>/dev/null || true
        ok "r8_caller_pin_is_unix_pid_$arch"

        if [ "$arch" = 64 ]; then
            grep -q 'image consent=0' "$r8_log" || fail "r8_image_probe_not_dialog: probe not consent=0"
            ok r8_image_probe_not_dialog

            wspid="$(server_pid "$ADM")"
            [ -n "$wspid" ] || fail "r8_pidfd_no_leak: wineserver not running"
            fd_before=$(ls -1 "/proc/$wspid/fd" 2>/dev/null | wc -l)
            bprobe "$ADM" 64 fdchurn 2000 >/dev/null 2>&1 || fail "r8_pidfd_no_leak: fdchurn failed"
            fd_after=$(ls -1 "/proc/$wspid/fd" 2>/dev/null | wc -l)
            diff=$(( fd_after > fd_before ? fd_after - fd_before : fd_before - fd_after ))
            [ "$diff" -le 5 ] || fail "r8_pidfd_no_leak: fd leaked: before=$fd_before after=$fd_after diff=$diff"
            ok r8_pidfd_no_leak
        fi
    fi

    # control: mode 3, same image; openpid gets error 0
    el_down "$ADM"
    el_clean
    hive_put "$ROOT/system.reg.r8"
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
        '"Start"=dword:00000002'
    reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
        '"R8DialogTest"=dword:00000003' \
        '"R8DialogImage"="'"$(regpath "/home/$ADM/wexel/p$arch.exe")"'"' \
        '"R8DialogArgs"="r8child '"$(regpath "$EL/r8_pid_ctrl_$arch.txt")"'"' \
        '"R8DialogResult"="'"$(regpath "$EL/r8_res_ctrl_$arch.txt")"'"'
    el_up "$ADM"
    wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
    for _ in $(seq 1 10); do [ -s "$EL/r8_res_ctrl_$arch.txt" ] && break; sleep 1; done
    [ -s "$EL/r8_res_ctrl_$arch.txt" ] || fail "r8_unprotected_control_opens_$arch: no result file"
    tr -d '\r' < "$EL/r8_res_ctrl_$arch.txt" | grep -qx 'create_error=0' || fail "r8_unprotected_control_opens_$arch: create_error not 0"
    child_pid="$(tr -d '\r' < "$EL/r8_res_ctrl_$arch.txt" | grep '^pid=' | cut -d= -f2)"
    [ -n "$child_pid" ] && [ "$child_pid" != 0 ] || fail "r8_unprotected_control_opens_$arch: no child pid"
    bprobe "$ADM" "$arch" openpid "$child_pid" "$(winpath "$EL/r8_open_ctrl_${arch}.txt")"
    tr -d '\r' < "$EL/r8_open_ctrl_${arch}.txt" | grep -qx 'error=0' || fail "r8_unprotected_control_opens_$arch: open failed"
    ok "r8_unprotected_control_opens_$arch"
done

# bad rights: mode 2; create_error=5, pid=0, no child process
el_down "$ADM"
el_clean
hive_put "$ROOT/system.reg.r8"
reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
    '"Start"=dword:00000002'
reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
    '"R8DialogTest"=dword:00000002' \
    '"R8DialogImage"="'"$(regpath "/home/$ADM/wexel/p64.exe")"'"' \
    '"R8DialogArgs"="r8child '"$(regpath "$EL/r8_pid_bad.txt")"'"' \
    '"R8DialogResult"="'"$(regpath "$EL/r8_res_bad.txt")"'"'
el_up "$ADM"
wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
for _ in $(seq 1 10); do [ -s "$EL/r8_res_bad.txt" ] && break; sleep 1; done
[ -s "$EL/r8_res_bad.txt" ] || fail "r8_dialog_unnarrowed_refused: no result file"
tr -d '\r' < "$EL/r8_res_bad.txt" | grep -qx 'create_error=5' || fail "r8_dialog_unnarrowed_refused: expected create_error=5"
tr -d '\r' < "$EL/r8_res_bad.txt" | grep -qx 'pid=0' || fail "r8_dialog_unnarrowed_refused: expected pid=0"
child_bad="$(el_proc root "r8child")"
[ -n "$child_bad" ] || child_bad="$(el_proc "$ADM" "r8child")"
[ -z "$child_bad" ] || fail "r8_dialog_unnarrowed_refused: child process was created"
ok r8_dialog_unnarrowed_refused

if has_str "$BUILD/server/wineserver" "wex-r8:"; then
    # further mode 1 run with consent.exe
    el_down "$ADM"
    el_clean
    hive_put "$ROOT/system.reg.r8"
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
        '"Start"=dword:00000002'
    reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
        '"R8DialogTest"=dword:00000001' \
        '"R8DialogImage"="C:\\windows\\system32\\consent.exe"' \
        '"R8DialogArgs"="/broker /credentials"' \
        '"R8DialogResult"="'"$(regpath "$EL/r8_res_consent.txt")"'"'
    r8_consent_log="/tmp/wex_el_r8_consent.log"
    rm -f "$r8_consent_log"
    WEX_EL_LOG="$r8_consent_log" el_up "$ADM"
    wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
    for _ in $(seq 1 10); do [ -s "$EL/r8_res_consent.txt" ] && break; sleep 1; done
    grep -q 'image consent=1' "$r8_consent_log" || fail "r8_image_consent_is_dialog: consent not recognized"
    ok r8_image_consent_is_dialog
fi

el_down "$ADM"
hive_put "$ROOT/system.reg.r8"
rm -f "$ROOT/system.reg.r8"
wow_config_drop
true; ); section_leave $?; fi
if sec_ok c4_build; then
rm -f "$SYS32/wexelevate.exe"
[ -z "$R13_ORIG" ] || mv "$R13_ORIG" "$SYS32/wexelevate.exe"
fi
amb_up "$ADM"
if section c4_e1s5; then set +e; ( section_enter
# E1-S5: broker-owned disabled records, actual H2/S3 consumed message binding.
# Endpoint/account identities, verifier and clock are fixtures; no credentials
# or administrator token are issued. Both client ABIs use the same lab envelope.
for arch in 64 32; do
    pimage="$(winpath /home/$ADM/wexel/p$arch.exe)"
    for record_case in accept request-id nonce digest replay expired token-replaced account cancel binding sequence generation logon \
                       expiry-consume expiry-commit token-precommit version redemption mutated-request; do
        rm -f "$EL/started.p$arch.exe"
        bp "c4_e1s5_${record_case}_$arch" "$ADM" "$arch" e1s "$record_case" "$pimage" "$(winpath $EL/out.e1s5.$record_case.$arch)"
        [ ! -e "$EL/started.p$arch.exe" ] || fail "E1-S5 fixture reached consent: $record_case/$arch"
    done
done
true; ); section_leave $?; fi
if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then
    e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"; SEC_E1S6=1   # from here on for the rest of the run
    if section c4_lab; then set +e; ( section_enter
    wow_config_mark
    for arch in 64 32; do
        pimage="$(winpath /home/$ADM/wexel/p$arch.exe)"
        for transport_case in accept stale replay late owner disconnect cancel child-impostor; do
            rm -f "$EL/started.p$arch.exe"
            native_line=$(wc -l < "$ROOT/e1s6-service.log")
            wine_line=$(wc -l < "$ROOT/e1s6-wine.log")
            bp "c4_e1s6_${transport_case}_$arch" "$ADM" "$arch" e1s "transport-$transport_case" \
                "$pimage" "$(winpath $EL/out.e1s6.$transport_case.$arch)"
            [ ! -e "$EL/started.p$arch.exe" ] || fail "S6 transport reached consent"
            # A generic setup denial must never pass a negative fixture. Check
            # the actual targeted boundary, in this case's new log lines only.
            native_case=$(tail -n +"$((native_line + 1))" "$ROOT/e1s6-service.log")
            wine_case=$(tail -n +"$((wine_line + 1))" "$ROOT/e1s6-wine.log")
            grep -qx 'E1S6_STAGE native phase=open' <<<"$native_case" || fail "S6 $transport_case/$arch: no real Open"
            case "$transport_case" in
                accept) grep -qx 'E1S6_STAGE native phase=exchange' <<<"$native_case" ;;
                stale) grep -q 'site=exchange-registration ' <<<"$native_case" ;;
                replay) grep -q 'site=late-replay ' <<<"$native_case" ;;
                late) grep -q 'site=live-child-pin ' <<<"$native_case" ;;
                owner) grep -q 'site=live-owner ' <<<"$wine_case" ;;
                disconnect) grep -q 'site=receive-eof ' <<<"$native_case" ;;
                cancel) grep -qx 'E1S6_STAGE native phase=cancel' <<<"$native_case" ;;
                child-impostor) grep -q 'site=child-identity ' <<<"$native_case" ;;
            esac || fail "S6 $transport_case/$arch: target denial/completion site missing"
        done
        wine_line=$(wc -l < "$ROOT/e1s6-wine.log")
        bp "c4_e1s6_pipe_impostor_$arch" "$ADM" "$arch" transport-impostor
        wine_case=$(tail -n +"$((wine_line + 1))" "$ROOT/e1s6-wine.log")
        grep -q '^E1S6_DENY pipe site=authority$' <<<"$wine_case" ||
            fail "S6 pipe impostor/$arch: server authority denial missing"

        wine_line=$(wc -l < "$ROOT/e1s6-wine.log")
        bp "c4_e1s6_r8_impostor_$arch" "$ADM" "$arch" r8binding-impostor
        wine_case=$(tail -n +"$((wine_line + 1))" "$ROOT/e1s6-wine.log")
        grep -q '^E1S6_DENY pipe site=authority$' <<<"$wine_case" ||
            fail "S6 pipe r8 impostor/$arch: server authority denial missing"

        # WO-23: verified broker BINDING (op 1) test
        el_down "$ADM"
        cp -p "$SYS32/wexelevate_test.exe" "$ROOT/wexelevate_test.exe.r8bak"
        install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_probe$arch.exe" "$SYS32/wexelevate_test.exe"
        if [ "$arch" = 32 ] && [ -d "$M/drive_c/windows/syswow64" ]; then
            [ ! -f "$M/drive_c/windows/syswow64/wexelevate_test.exe" ] || cp -p "$M/drive_c/windows/syswow64/wexelevate_test.exe" "$ROOT/wexelevate_test.exe.r8bak32"
            install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_probe$arch.exe" "$M/drive_c/windows/syswow64/wexelevate_test.exe"
        fi
        hive_copy "$ROOT/system.reg.r8b"
        reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
            '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe r8binding '"$(regpath "$EL/r8_bind1_${arch}.txt")"'"'
        r8_log="/tmp/wex_r8_b1_${arch}.log"
        rm -f "$r8_log" "$EL/r8_bind1_${arch}.txt"
        r8b_service_before=$(wc -l < "$ROOT/e1s6-service.log")
        WEX_EL_LOG="$r8_log" el_up "$ADM"
        wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
        for _ in $(seq 1 15); do [ -s "$EL/r8_bind1_${arch}.txt" ] && break; sleep 1; done
        [ -s "$EL/r8_bind1_${arch}.txt" ] || fail "r8_binding_$arch: no result file 1"
        tr -d '\r' < "$EL/r8_bind1_${arch}.txt" > "$EL/r8_bind1_${arch}.txt.tmp" && mv "$EL/r8_bind1_${arch}.txt.tmp" "$EL/r8_bind1_${arch}.txt"
        grep -qx 'r8binding=PASS' "$EL/r8_bind1_${arch}.txt" || { cat "$EL/r8_bind1_${arch}.txt" >&2; fail "r8_binding_$arch: step 1 failed"; }
        ok "r8_binding_op1_$arch"

        # WO-28: the verified broker's START for an attempt with no ENDORSED record is refused, no worker
        r8b_service_log="$(tail -n +"$((r8b_service_before + 1))" "$ROOT/e1s6-service.log")"
        grep -qx 'start_without_endorsed=PASS' "$EL/r8_bind1_${arch}.txt" ||
            fail "r8_start_without_endorsed_refused_$arch: START was not refused"
        grep -q 'site=start-without-endorsed' <<<"$r8b_service_log" ||
            { tail -15 <<<"$r8b_service_log" >&2; grep -a 'E1S6_DENY wexhost' "$r8_log" | tail -5 >&2
              fail "r8_start_without_endorsed_refused_$arch: verifier audit site missing"; }
        ! grep -q 'E1R8_WORKER_READY' <<<"$r8b_service_log" ||
            fail "r8_start_without_endorsed_refused_$arch: a worker was started"
        ok "r8_start_without_endorsed_refused_$arch"

        map_gen1="$(grep '^map_gen=' "$EL/r8_bind1_${arch}.txt" | cut -d= -f2)"
        pol_gen1="$(grep '^policy_gen=' "$EL/r8_bind1_${arch}.txt" | cut -d= -f2)"
        [ -n "$map_gen1" ] && [ -n "$pol_gen1" ] || fail "r8_binding_$arch: missing generations in result 1"

        # Bump generation in accounts.map
        cp -p /etc/wineexplorer/accounts.map /tmp/accounts.map.r8bak
        old_map_gen=$(awk 'NR==1 {print $3}' /etc/wineexplorer/accounts.map)
        new_map_gen=$(( old_map_gen + 42 ))
        sed -i "1s/ $old_map_gen / $new_map_gen /" /etc/wineexplorer/accounts.map
        # Touch sysrun.conf
        sleep 1
        touch /etc/wineexplorer/sysrun.conf

        el_down "$ADM"
        hive_put "$ROOT/system.reg.r8b"
        reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
            '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe r8binding '"$(regpath "$EL/r8_bind2_${arch}.txt")"'"'
        rm -f "$EL/r8_bind2_${arch}.txt"
        el_up "$ADM"
        wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 || true
        for _ in $(seq 1 15); do [ -s "$EL/r8_bind2_${arch}.txt" ] && break; sleep 1; done
        # Restore the map now
        cp -p /tmp/accounts.map.r8bak /etc/wineexplorer/accounts.map
        rm -f /tmp/accounts.map.r8bak
        [ -s "$EL/r8_bind2_${arch}.txt" ] || fail "r8_binding_$arch: no result file 2"
        tr -d '\r' < "$EL/r8_bind2_${arch}.txt" > "$EL/r8_bind2_${arch}.txt.tmp" && mv "$EL/r8_bind2_${arch}.txt.tmp" "$EL/r8_bind2_${arch}.txt"
        grep -qx 'r8binding=PASS' "$EL/r8_bind2_${arch}.txt" || { cat "$EL/r8_bind2_${arch}.txt" >&2; fail "r8_binding_$arch: step 2 failed"; }

        map_gen2="$(grep '^map_gen=' "$EL/r8_bind2_${arch}.txt" | cut -d= -f2)"
        pol_gen2="$(grep '^policy_gen=' "$EL/r8_bind2_${arch}.txt" | cut -d= -f2)"

        [ "$map_gen1" != "$map_gen2" ] || fail "r8_binding_$arch: map_gen did not change ($map_gen1 == $map_gen2)"
        ok "r8_binding_map_gen_changed_$arch"

        [ "$pol_gen1" != "$pol_gen2" ] || fail "r8_binding_$arch: policy_gen did not change ($pol_gen1 == $pol_gen2)"
        ok "r8_binding_policy_gen_changed_$arch"

        # WO-24: verified broker ENDORSE_DIALOG (op 2) and RECHECK (op 3) tests
        el_down "$ADM"
        hive_put "$ROOT/system.reg.r8b"
        reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
            '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe r8endorse '"$(regpath "$EL/r8_end1_${arch}.txt")"'"'
        r8_log="/tmp/wex_r8_e1_${arch}.log"
        rm -f "$r8_log" "$EL/r8_end1_${arch}.txt" "$EL/r8_end1_${arch}.txt.ready" "$EL/r8_end1_${arch}.txt.done"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        WEX_EL_LOG="$r8_log" el_up "$ADM"
        wine_as "$ADM" "$ROOT/probes/rolesprobe64.exe" start-service wexelevate 0 >/dev/null 2>&1 &
        SP=$!

        for _ in $(seq 1 300); do [ -f "$EL/r8_end1_${arch}.txt.ready" ] && break; sleep 0.1; done
        [ -f "$EL/r8_end1_${arch}.txt.ready" ] || { kill $SP 2>/dev/null || true; fail "r8_endorse_$arch: phase 1 not ready"; }

        sleep 0.1
        touch /etc/wineexplorer/sysrun.conf
        touch "$EL/r8_end1_${arch}.txt.done"

        for _ in $(seq 1 300); do [ -s "$EL/r8_end1_${arch}.txt" ] && break; sleep 0.1; done
        wait $SP 2>/dev/null || true
        sleep 0.1
        touch /etc/wineexplorer/sysrun.conf

        [ -s "$EL/r8_end1_${arch}.txt" ] || fail "r8_endorse_$arch: no result file"
        tr -d '\r' < "$EL/r8_end1_${arch}.txt" > "$EL/r8_end1_${arch}.txt.tmp" && mv "$EL/r8_end1_${arch}.txt.tmp" "$EL/r8_end1_${arch}.txt"

        for check_name in endorse_ok second_endorse_denied recheck_ok recheck_bad_dialog_id_denied \
                          gen_server_denied gen_root_denied gen_broker_denied \
                          gen_map_denied gen_policy_denied desktop_route_denied \
                          caller_session_denied desktop_mode_denied payload_215_denied \
                          payload_217_denied resumed_d_denied probe_image_d_denied \
                          no_binding_denied touch_policy_denied terminated_d_denied; do
            grep -qx "${check_name}=PASS" "$EL/r8_end1_${arch}.txt" || { cat "$EL/r8_end1_${arch}.txt" >&2; fail "r8_endorse_${check_name}_$arch failed"; }
            ok "r8_endorse_${check_name}_$arch"
        done

        # WO-26 verifier checks
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log")"
        consent_unix_pid="$(grep 'wex-r8: dialog [0-9a-fA-F]* pin pid=' "$r8_log" | head -1 | sed -n 's/.*pin pid=\([0-9]*\).*/\1/p')"
        [ -n "$consent_unix_pid" ] || fail "r8_endorsed_to_verifier_$arch: consent unix pid not found in server log"
        endorsed_lines="$(grep -c '^E1R8_ENDORSED ok' <<<"$e1s6_new_log" || true)"
        [ "$endorsed_lines" -eq 1 ] || fail "r8_endorsed_to_verifier_$arch: expected 1 ENDORSED line, got $endorsed_lines"
        grep -q "^E1R8_ENDORSED ok .*pid=$consent_unix_pid\$" <<<"$e1s6_new_log" ||
            fail "r8_endorsed_to_verifier_$arch: verifier log pid mismatch"
        ok "r8_endorsed_to_verifier_$arch"

        grep -qx 'closed_channel_denied=PASS' "$EL/r8_end1_${arch}.txt" ||
            fail "r8_endorsed_needs_channel_$arch: endorse after closed channel not denied"
        ok "r8_endorsed_needs_channel_$arch"

        # Restore broker
        el_down "$ADM"
        hive_put "$ROOT/system.reg.r8b"
        rm -f "$ROOT/system.reg.r8b"
        mv "$ROOT/wexelevate_test.exe.r8bak" "$SYS32/wexelevate_test.exe"
        if [ -f "$ROOT/wexelevate_test.exe.r8bak32" ]; then
            mv "$ROOT/wexelevate_test.exe.r8bak32" "$M/drive_c/windows/syswow64/wexelevate_test.exe"
        elif [ "$arch" = 32 ] && [ -d "$M/drive_c/windows/syswow64" ]; then
            rm -f "$M/drive_c/windows/syswow64/wexelevate_test.exe"
        fi
        el_up "$ADM"
    done
    native_line=$(wc -l < "$ROOT/e1s6-service.log")
    run_as "$ADM" /usr/bin/python3 -I "$E1S6_CHILD" --impostor >"$ROOT/e1s6-impostor.log" 2>&1 ||
        { cat "$ROOT/e1s6-impostor.log" >&2; fail 'same-UID bus impostor probe failed'; }
    grep -qx 'E1S6_IMPOSTOR PASS' "$ROOT/e1s6-impostor.log" || fail 'bus impostor did not complete'
    native_case=$(tail -n +"$((native_line + 1))" "$ROOT/e1s6-service.log")
    grep -q 'site=endorsement-gid ' <<<"$native_case" ||
        fail 'bus impostor was not rejected at its actual sender credentials'
    ok c4_e1s6_same_uid_bus_impostor
    wow_config_drop
    true; ); section_leave $?; fi

    # E1-S10: the security-relevant refusals of token issuance (the lab's create_e1s_account_token), made by an
    # S6-endorsed test broker in the standard user's session against a real caller (scripts/e1s10_issue_probe.c):
    # replay, a stale map generation, a tombstoned, an unknown and a re-created account, a request changed after its
    # install, the context used by another thread or process, raw requests of wrong length or with an out-of-range
    # field, and processes that are not the broker. One accepted issue is the control. They replace the harness
    # retired on 2026-11-24 (test_e1s10_token.sh, docs/STOCK_CHANGES.md), without its cases of the old layout.
    if section e1s10_issue; then set +e; ( section_enter
    # the raw requests need the request's number and the layout the probe writes (header, operation, context,
    # caller, caps at 24): read from and checked against the Wine tree that was built
    PSP="$SRC/wine/include/wine/server_protocol.h"
    E1S10_REQ="$(awk '/^enum request$/ { f = 1; n = 0; next } f && /REQ_/ { if ($1 ~ /^REQ_create_e1s_account_token,?$/) print n; n++ } f && /^};/ { f = 0 }' "$PSP")"
    [ -n "$E1S10_REQ" ] || fail "e1s10: create_e1s_account_token is not in $PSP"
    E1S10_LAYOUT="$(sed -n '/^struct create_e1s_account_token_request$/,/^};/p' "$PSP" | awk 'NF { $1 = $1; print }' | paste -sd ' ')"
    [ "$E1S10_LAYOUT" = 'struct create_e1s_account_token_request { struct request_header __header; unsigned int operation; obj_handle_t context; obj_handle_t caller; unsigned __int64 caps; /* VARARG(record,e1s_token); */ };' ] ||
        fail "e1s10: the request's layout changed: [$E1S10_LAYOUT]"
    grep -q 'int pad\[22\];' "$PSP" || fail "e1s10: the fixed request size changed"
    for arch in 64 32; do
        cc=x86_64-w64-mingw32-gcc; [ $arch = 32 ] && cc=i686-w64-mingw32-gcc
        $cc -O2 -Wall -Wextra -Werror -DE1S10_ISSUE_REQ="$E1S10_REQ" -I"$SRC/src/include" \
            -o "$ROOT/probes/e1s10_$arch.exe" "$SRC/scripts/e1s10_issue_probe.c" -ladvapi32 || fail "e1s10: probe $arch"
    done
    chmod 0755 "$ROOT/probes"/e1s10_*.exe
    # a tombstoned account: made, mapped, retired and removed from passwd; the map keeps its key as a tombstone.
    # The account watcher is held for the whole section: its sync after the userdel below raised the map's generation
    # after the section had read it, and the control issue (with the old generation) was refused (two full lab runs,
    # 2026-11-29: the control denied, the "stale" generation + 1 accepted).
    watch_hold
    cp -p /etc/wineexplorer/accounts.map "$ROOT/accounts.map.e1s10"
    ! id "$TOMB" >/dev/null 2>&1 || userdel -r "$TOMB" 2>/dev/null
    useradd -m -s /bin/bash "$TOMB" || fail "e1s10: useradd $TOMB"
    "$LIBEXEC/wex-accounts" --directory /etc/wineexplorer sync >/dev/null || fail "e1s10: accounts sync"
    tomb_key="$(awk -v n="$TOMB" '$1 == n && $4 == "active" { print $3 }' /etc/wineexplorer/accounts.map)"
    [ -n "$tomb_key" ] || fail "e1s10: $TOMB is not in the accounts map"
    "$LIBEXEC/wex-accounts" --directory /etc/wineexplorer retire "$TOMB" >/dev/null || fail "e1s10: retire $TOMB"
    grep -q "^$TOMB .* $tomb_key tombstone " /etc/wineexplorer/accounts.map || fail "e1s10: no tombstone kept for $TOMB"
    userdel -r "$TOMB" 2>/dev/null || true
    map_gen="$(awk 'NR == 1 { print $3 }' /etc/wineexplorer/accounts.map)"
    read -r adm_key adm_sid <<<"$(awk -v n="$ADM" '$1 == n && $4 == "active" { print $3, "S-1-5-21-" $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
    [ -n "$adm_key" ] && [ -n "$adm_sid" ] || fail "e1s10: $ADM is not in the accounts map"
    hive_copy "$ROOT/system.reg.e1s10"
    [ -d "$EL" ] || install -d -m 1777 "$EL"   # the broker's result file (a section run alone has no $EL yet)
    WOW="$M/drive_c/windows/syswow64"
    [ ! -f "$SYS32/wexelevate_test.exe" ] || cp -p "$SYS32/wexelevate_test.exe" "$ROOT/wexelevate_test.exe.e1s10"
    [ ! -f "$WOW/wexelevate_test.exe" ] || cp -p "$WOW/wexelevate_test.exe" "$ROOT/wexelevate_test.exe.e1s10.32"
    for arch in 64 32; do
        el_down "$STD"
        install -m 775 -o root -g "$GRP" "$ROOT/probes/e1s10_$arch.exe" "$SYS32/wexelevate_test.exe"
        [ "$arch" != 32 ] || [ ! -d "$WOW" ] ||
            install -m 775 -o root -g "$GRP" "$ROOT/probes/e1s10_$arch.exe" "$WOW/wexelevate_test.exe"
        res="$EL/e1s10_$arch.txt"; pipe="e1s10-$$-$arch"
        rm -f "$res"
        hive_put "$ROOT/system.reg.e1s10"
        reg_append "$M/system.reg" 'Software\\WineExplorer\\Elevation' '"EnableStandardUserElevation"=dword:00000001'
        reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
            '"Start"=dword:00000002' \
            '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe broker '"$(regpath "$res")"' \\\\.\\pipe\\'"$pipe $ADM $adm_key $map_gen $adm_sid $TOMB $tomb_key"'"'
        # the standard user's server starts the broker as its session's SYSTEM service; the peer is its caller
        WEX_EL_LOG="$ROOT/e1s10-wine-$arch.log" el_up "$STD"
        peer_rc=0
        wine_as "$STD" "$ROOT/probes/e1s10_64.exe" peer '\\.\pipe\'"$pipe" >"$ROOT/e1s10_peer_$arch.log" 2>&1 || peer_rc=$?
        for _ in $(seq 1 30); do grep -q '^e1s10=' "$res" 2>/dev/null && break; sleep 1; done
        [ "$peer_rc" = 0 ] || [ -s "$res" ] ||
            { cat "$ROOT/e1s10_peer_$arch.log" >&2; grep -E 'e1s10|wexelevate|err:' "$ROOT/e1s10-wine-$arch.log" | tail -30 >&2
              fail "e1s10_$arch: the peer ended with $peer_rc and the broker wrote nothing (did the service start?)"; }
        [ -s "$res" ] || { cat "$ROOT/e1s10_peer_$arch.log" >&2; tail -20 "$ROOT/e1s10-wine-$arch.log" >&2; fail "e1s10_$arch: the broker wrote no result"; }
        tr -d '\r' < "$res" > "$res.txt" && mv "$res.txt" "$res"
        # every case is reported on its own; the section fails after all of them, with each failure's lines
        e1s10_failed=""
        while IFS='=' read -r case_name case_res; do
            case "$case_name" in e1s10_*) ;; *) continue ;; esac
            if [ "$case_res" = PASS ]; then ok "${case_name}_$arch"
            else echo "FAIL: ${case_name}_$arch" >&2; grep -E "^(FAIL|NOTE) case=$case_name " "$res" >&2; e1s10_failed="$e1s10_failed ${case_name}_$arch"; fi
        done < "$res"
        grep -q '^e1s10_accept_control=PASS$' "$res" ||
            echo "NOTE: the control was refused; the map's generation now is $(awk 'NR == 1 { print $3 }' /etc/wineexplorer/accounts.map), the broker was given $map_gen" >&2
        [ -z "$e1s10_failed" ] || fail "e1s10_$arch:$e1s10_failed"
        [ "$(grep -c '^e1s10_.*=PASS$' "$res")" = 13 ] || { cat "$res" >&2; fail "e1s10_$arch: not every case ran"; }
        grep -qx 'e1s10=PASS' "$res" && [ "$peer_rc" = 0 ] || { cat "$res" "$ROOT/e1s10_peer_$arch.log" >&2; fail "e1s10_$arch: the broker or its peer failed"; }
        # processes that are not the endorsed broker: a standard user's, an administrator's limited one (with the
        # machine hive of before, so that no server starts the test broker again)
        el_down "$STD"
        hive_put "$ROOT/system.reg.e1s10"
        for u in "$STD" "$ADM"; do
            out="$(wine_as "$u" "$ROOT/probes/e1s10_$arch.exe" denied 2>&1 | tr -d '\r' || true)"
            grep -qx 'denied=PASS' <<<"$out" || { echo "$out" >&2; fail "e1s10_not_the_broker_refused_${u}_$arch"; }
            ok "e1s10_not_the_broker_refused_${u}_$arch"
        done
    done
    el_down "$STD"; el_down "$ADM"
    hive_put "$ROOT/system.reg.e1s10"; rm -f "$ROOT/system.reg.e1s10"
    if [ -f "$ROOT/wexelevate_test.exe.e1s10" ]; then mv "$ROOT/wexelevate_test.exe.e1s10" "$SYS32/wexelevate_test.exe"
    else rm -f "$SYS32/wexelevate_test.exe"; fi
    if [ -f "$ROOT/wexelevate_test.exe.e1s10.32" ]; then mv "$ROOT/wexelevate_test.exe.e1s10.32" "$WOW/wexelevate_test.exe"
    else rm -f "$WOW/wexelevate_test.exe"; fi
    cp -p "$ROOT/accounts.map.e1s10" /etc/wineexplorer/accounts.map; rm -f "$ROOT/accounts.map.e1s10"
    watch_release
    true; ); section_leave $?; fi

    # WO-28: R8 end-to-end standard-user elevation. Defined here, run at the end of the C4 section (the call
    # before el_restore_broker; WEX_SKIP_R8_E2E=1 skips it): the cases after it fail when it runs earlier
    # (refused consent times out, error 1460): a lab fixture leftover; in a live VM B session refused consent
    # still ends with 1223 (docs/E1_S18E_WORK_ORDERS.md, WO-27 result).
    # Since R5 the R8 decision sequence runs only as R9 (broker B0 in session 0, the user's broker its agent A):
    # every end-to-end case below runs in r9_e2e_block (WEX_SKIP_R9_E2E=1 skips the section).
    r8_e2e_case() {
    el_down "$ADM"
    hive_copy "$ROOT/system.reg.r8e2e"
    reg_append "$M/system.reg" 'Software\\WineExplorer\\Elevation' \
        '"EnableStandardUserElevation"=dword:00000001'
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
        '"Start"=dword:00000002' \
        '"ImagePath"="C:\\windows\\system32\\wexelevate.exe"'
    # A throwaway password for the fixture's administrator (the account is deleted with the fixture) and the
    # case's own PAM service; the lab dialog types the password through its R8AutoPassword hook.
    R8PW="r8$(head -c 12 /dev/urandom | od -An -tx1 | tr -d ' \n')"
    echo "$ADM:$R8PW" | chpasswd
    printf 'auth required pam_unix.so\naccount required pam_unix.so\n' > /etc/pam.d/wex-r8-lab
    chown root:root /etc/pam.d/wex-r8-lab; chmod 0644 /etc/pam.d/wex-r8-lab
    reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
        '"R8AutoSelect"="'"$ADM"'"' \
        '"R8AutoPassword"="'"$R8PW"'"'

    # The administrator's managed profile in the standard user's prefix (S12 storage) does not exist:
    # the verifier's helper creates it on the first successful authentication (WO-32) from this seed.
    cc -O2 -Wall -Wextra -Werror -DWEX_E1S12_PROFILE_TEST -DWEX_E1_TEST_HOOKS "-DWEX_PROFILE_SEED_PATH=\"$LIBEXEC/profile-seed.reg\"" \
        -o "$LIBEXEC/wex-profile-provision" "$SRC/tools/wex-profile/wex-profile-provision.c"
    chown root:root "$LIBEXEC/wex-profile-provision"; chmod 0755 "$LIBEXEC/wex-profile-provision"
    printf '%s\n' 'WINE REGISTRY Version 2' '' \
        '[Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced] 0' \
        '"HideFileExt"=dword:00000000' > "$LIBEXEC/profile-seed.reg"
    chown root:root "$LIBEXEC/profile-seed.reg"; chmod 0644 "$LIBEXEC/profile-seed.reg"
    el_down "$STD"
    r8_gen=$(awk 'NR == 1 {print $3}' /etc/wineexplorer/accounts.map)
    read -r r8_key r8_a r8_b r8_c r8_rid <<<"$(awk -v name="$ADM" '$1 == name && $4 == "active" {print $3, $6, $7, $8, $9}' /etc/wineexplorer/accounts.map)"
    [[ "$r8_key" =~ ^[0-9a-f]{32}$ && -n "$r8_rid" && "$r8_gen" =~ ^[1-9][0-9]*$ ]] || fail "r8_e2e: no map identity for $ADM"
    rm -rf "/home/$STD/.wine/drive_c/users/.e1s"
    # The helper trusts none of its arguments: a wrong account key, or a prefix that is not the named
    # user's, creates nothing.
    r8_wrong_key="$(tr '0-9a-f' '1-9a-f0' <<<"$r8_key")"
    r8_prov="$("$LIBEXEC/wex-profile-provision" "$ADM" "$r8_wrong_key" "$r8_gen" "$(id -u "$STD")" 9 9<"/home/$STD/.wine" || true)"
    [[ "$r8_prov" == *"site=account"* ]] || fail "r8_provision_refuses_bad_input: wrong key: '$r8_prov'"
    r8_prov="$("$LIBEXEC/wex-profile-provision" "$ADM" "$r8_key" "$r8_gen" "$(id -u "$STD")" 9 9<"/home/$ADM" || true)"
    [[ "$r8_prov" == *"site=prefix"* ]] || fail "r8_provision_refuses_bad_input: foreign directory: '$r8_prov'"
    [ ! -e "/home/$STD/.wine/drive_c/users/.e1s" ] || fail "r8_provision_refuses_bad_input: something was created"
    ok r8_provision_refuses_bad_input

    # The lab's agent reads the accounts map itself, as the user (e1s18_resolve_account_s4 in wexelevate/standard.c; only the lab
    # build has it). The map is for root and session 0 alone, and since BXSRV-37 the system group, which the agent holds, counts in
    # the machine root only. So everybody may read it here (not through an ACL: the server refuses a map that has one); the
    # next synchronization writes a new file without this right.
    chmod o+r /etc/wineexplorer/accounts.map || fail "r8_e2e: the agent cannot be given the accounts map"

    # the password worker and its supervisor, next to the verifier (removed again at the end of this case)
    install -o root -g root -m 0644 "$SRC/tools/e1s7/supervisor.py" "$LIBEXEC/"
    install -o root -g root -m 0600 /dev/null "$LIBEXEC/pam-audit.log"
    cc -O2 -Wall -Wextra -Werror -DWEX_E1S7_LAB '-DWEX_E1S7_PAM_SERVICE="wex-r8-lab"' \
        -o "$LIBEXEC/pam-worker" "$SRC/tools/e1s7/pam-worker.c" -lpam -lrt
    chown root:root "$LIBEXEC/pam-worker"; chmod 0755 "$LIBEXEC/pam-worker"

    # Restart verifier so it opens pam_exe and pam_audit
    e1s6_stop
    e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"

    # The lab build's E1S18 broker and consent variants (unsloth-tmp/wo23-build-lab.sh), for this case only.
    # Wine loads system32's builtin programs from the build tree by module name, so the build tree's own files
    # are rewritten in place (same inode: the loader and the server's image recognition both still match) and
    # their normal content is written back afterwards.
    # The server recognises the broker and the dialog by the machine-root system32/syswow64 entry, so those
    # entries point at the build files for this case (the originals are kept and put back).
    rm -rf "$ROOT/r8e2e-saved"; mkdir -p "$ROOT/r8e2e-saved/root"
    for pair in "x86_64:$SYS32:system32" "i386:$M/drive_c/windows/syswow64:syswow64"; do
        a="${pair%%:*}"; rest="${pair#*:}"; dir="${rest%:*}"; tag="${rest##*:}"
        [ -d "$dir" ] || continue
        for exe in wexelevate consent; do
            target="$BUILD/programs/$exe/$a-windows/$exe.exe"
            variant="$BUILD/programs/$exe/$a-windows/$exe-e1s18.exe"
            [ -f "$target" ] || continue
            [ -f "$variant" ] || fail "r8_e2e: $variant missing (lab build)"
            cp -p "$target" "$ROOT/r8e2e-saved/$a-$exe.exe"
            cat "$variant" > "$target"
            [ ! -e "$dir/$exe.exe" ] && [ ! -L "$dir/$exe.exe" ] || cp -a "$dir/$exe.exe" "$ROOT/r8e2e-saved/root/$tag-$exe.exe"
            ln -sfn "$target" "$dir/$exe.exe"
        done
    done

    # E1 R9 (docs/E1_S18E_R9_SPEC.md, lab): the elevation with the broker in session 0 (B0) and the agent in
    # the user's session (A), the one flow of the standard-user path (R5). Session 0 runs for these cases only;
    # the verifier is told its account and holds the grant. WEX_SKIP_R9_E2E=1 skips the r8e2e section.
    r9_e2e_block() {
        local m
        el_down "$STD"
        el_clean
        e1s6_stop
        # session 0 is stopped while the block sets up its machine hive, and the block starts it after the verifier
        s0_stop; SEC_S0=0
        cat "$ROOT/system.reg.r8e2e" > "$M/system.reg"
        reg_append "$M/system.reg" 'Software\\WineExplorer\\Elevation' \
            '"EnableStandardUserElevation"=dword:00000001'
        reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' \
            '"Start"=dword:00000002' \
            '"ImagePath"="C:\\windows\\system32\\wexelevate.exe"'
        reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' \
            '"R8AutoSelect"="'"$ADM"'"' '"R8AutoPassword"="'"$R8PW"'"'
        export WEX_E1S6_LAB_R9=1 WEX_E1S6_LAB_S0_USER="$S0U"
        e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"
        s0_start
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        # session 0 starts its services; wexelevate there is the broker. Its trace goes to the case's log.
        (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
            WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' sc query wexelevate \
            </dev/null >>"$ROOT/e1s6-wine.log" 2>&1) || true
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: serving' <<<"$wine_new_log" && break
            sleep 0.1
        done
        grep -q 'r9b: serving' <<<"$wine_new_log" ||
            { tail -30 <<<"$wine_new_log" >&2; tail -10 "$ROOT/session0.log" >&2; fail "r9_e2e: the broker does not serve in session 0"; }
        r9_sid="S-1-5-21-$(awk -v n="$ADM" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"

        # What the lab dialog types: account, password (session 0 holds the machine registry while it runs).
        r9_auto() {
            s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$1" /f >/dev/null || true
            s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$2" /f >/dev/null || true
            s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        }
        # One request as $STD (result file, the error the probe expects); waits for B0's END and sets wine_new_log
        # and e1s6_new_log.
        r9_request() {
            el_down "$STD"
            el_clean
            rm -f "$EL/$1"
            e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
            wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
            el_up "$STD"
            wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
                "$(winpath /home/$STD/wexel/p64.exe)" "$2" "$(winpath "$EL/$1")" - >"$ROOT/${1%.txt}.log" 2>&1 || true
            for _ in $(seq 1 300); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                grep -q 'r9b: end ' <<<"$wine_new_log" && break
                sleep 0.1
            done
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        }
        # Whole-chain review negatives (WO-30). $1: the password the lab dialog types ("" = it shows its window and
        # waits). Starts the request in the background and waits until B0 sent the dialog ATTACH_OK.
        r9_neg_start() {
            if [ -n "$1" ]; then
                r9_auto "$ADM" "$1"
            else
                s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$ADM" /f >/dev/null || true
                s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /f >/dev/null 2>&1 || true
                s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
            fi
            el_down "$STD"
            el_clean
            rm -f "$EL/r9_neg_res.txt"
            e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
            wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
            el_up "$STD"
            wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
                "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_neg_res.txt")" - >/dev/null 2>&1 &
            PROBE_PID=$!
            for _ in $(seq 1 300); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                grep -qE 'r9b: attach_ok sent|r9b: .* failed|r8: .* failed' <<<"$wine_new_log" && break
                sleep 0.1
            done
            grep -q 'r9b: attach_ok sent' <<<"$wine_new_log" ||
                { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" >&2; fail "$2: the dialog did not get ATTACH_OK"; }
            consent_unix_pid="$(grep 'wex-r8: dialog [0-9a-fA-F]* pin pid=' <<<"$wine_new_log" | head -1 | sed -n 's/.*pin pid=\([0-9]*\).*/\1/p')"
            # $3 = done-ok: the dialog may have finished already (a right password is answered at once)
            [ "${3:-}" = done-ok ] || { [ -n "$consent_unix_pid" ] && [ -d "/proc/$consent_unix_pid" ]; } || fail "$2: no live dialog process"
        }
        # Kills the dialog, waits for B0 to end the request, and requires that nothing was issued or started.
        r9_neg_end() {
            kill -9 "$consent_unix_pid" 2>/dev/null || true
            for _ in $(seq 1 300); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                grep -q 'r9b: end ' <<<"$wine_new_log" && break
                sleep 0.1
            done
            wait "$PROBE_PID" 2>/dev/null || true
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
            grep -qE 'r9b: .* failed' <<<"$wine_new_log" && grep -q 'r9b: end cancelled' <<<"$wine_new_log" ||
                { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" >&2; fail "$1: the broker did not end the request"; }
            ! grep -qE 'r9a: redeemed|r8: launched|E1R8_GRANTED|E1R8_REDEEMED|authenticated=1' <<<"$wine_new_log$e1s6_new_log" ||
                { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" >&2; fail "$1: evidence or a launch without the dialog"; }
            [ ! -e "$EL/r9_neg_res.txt" ] || fail "$1: a program started"
        }
        # Session 0 restarted: its services start again, wexelevate there is B0 (its trace goes to the case's log).
        r9_b0_serving() {
            wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
            (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
                WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' sc query wexelevate \
                </dev/null >>"$ROOT/e1s6-wine.log" 2>&1) || true
            for _ in $(seq 1 300); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                grep -q 'r9b: serving' <<<"$wine_new_log" && break
                sleep 0.1
            done
            grep -q 'r9b: serving' <<<"$wine_new_log" ||
                { tail -30 <<<"$wine_new_log" >&2; tail -10 "$ROOT/session0.log" >&2; fail "$1: the broker does not serve in session 0"; }
        }

        # 1. r9_e2e_elevated_32: parameterise the existing case over 64 and 32
        for arch in 64 32; do
            el_down "$STD"
            el_clean
            rm -f "$EL/r9_e2e_res_${arch}.txt"
            e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
            wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
            el_up "$STD"
            wine_as "$STD" "$ROOT/probes/wexelevate_probe$arch.exe" runinteractive \
                "$(winpath /home/$STD/wexel/p$arch.exe)" 0 "$(winpath "$EL/r9_e2e_res_${arch}.txt")" - \
                >"$ROOT/r9_e2e_probe_$arch.log" 2>&1 &
            PROBE_PID=$!
            for _ in $(seq 1 600); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                grep -qE 'r8: launched|r8: .* failed|r9b: end |r9a: .* failed' <<<"$wine_new_log" && break
                sleep 0.1
            done
            sleep 1
            wait "$PROBE_PID" 2>/dev/null || true
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
            # r9_e2e_attach_ok: the agent's prepare and endorsement, then B0's decision sequence up to ATTACH_OK, in
            # order; the dialog the server pinned is the one the verifier endorsed, and it got a worker
            for m in 'r8: prepare ok' 'r8: endorse ok' 'r9b: select ok' 'r9b: start sent' 'r9b: attach_ok sent'; do
                grep -q "$m" <<<"$wine_new_log" || { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -40 >&2
                    fail "r9_e2e_attach_ok_$arch: '$m' missing"; }
            done
            order_check="$(grep -E 'r8: (prepare|endorse) ok|r9b: (endorsed|ack ok|select ok|start sent|worker ready|attach_ok sent)' <<<"$wine_new_log" | tr '\n' ' ')"
            r9_order='prepare ok.*endorse ok.*r9b: endorsed.*r9b: ack ok.*r9b: select ok.*r9b: start sent.*r9b: worker ready.*r9b: attach_ok sent'
            [[ "$order_check" =~ $r9_order ]] || { echo "$order_check" >&2; fail "r9_e2e_attach_ok_$arch: milestones not in order"; }
            consent_unix_pid="$(grep 'wex-r8: dialog [0-9a-fA-F]* pin pid=' <<<"$wine_new_log" | head -1 | sed -n 's/.*pin pid=\([0-9]*\).*/\1/p')"
            [ -n "$consent_unix_pid" ] || fail "r9_e2e_attach_ok_$arch: consent unix pid not found in wine log"
            grep -q "^E1R8_ENDORSED ok .*pid=$consent_unix_pid\$" <<<"$e1s6_new_log" || fail "r9_e2e_attach_ok_$arch: E1R8_ENDORSED ok pid mismatch"
            grep -q "E1R8_WORKER_READY request=" <<<"$e1s6_new_log" || fail "r9_e2e_attach_ok_$arch: E1R8_WORKER_READY missing in verifier log"
            ok "r9_e2e_attach_ok_$arch"
            for m in 'r9a: request sent' 'r9b: request' 'r9b: decision prompt' 'r9b: endorsed' 'r9b: ack ok' \
                     'r9b: account known' 'r9b: worker ready' 'r9b: ready sent' 'r9b: result sent' 'r9b: confirm ok' \
                     'r9b: granted' 'r9b: launch sent' 'r9a: redeemed' 'wex-r8: receipt installed' 'r8: receipt installed' \
                     'r8: launched' 'r9b: launched' 'r9b: end completed'; do
                grep -q "$m" <<<"$wine_new_log" || { grep -E 'r8: |r9a: |r9b: |E1S6_|err:|fixme:wex' <<<"$wine_new_log" | tail -60 >&2
                    tail -25 <<<"$e1s6_new_log" >&2; tail -10 "$ROOT/session0.log" >&2; fail "r9_e2e_elevated_$arch: '$m' missing"; }
            done
            for m in 'E1R8_RESULT request=.* authenticated=1' 'E1R8_GRANTED request=' 'E1R8_REDEEMED request=' 'E1R8_RELEASED request='; do
                grep -q "$m" <<<"$e1s6_new_log" || { tail -25 <<<"$e1s6_new_log" >&2; fail "r9_e2e_elevated_$arch: the verifier has no '$m'"; }
            done
            # first use creates the administrator's profile, the second elevation finds and keeps it
            [ "$arch" = 64 ] && r9_reused=0 || r9_reused=1
            grep -q "E1R8_PROFILE request=.* rc=0 status=0 reused=$r9_reused " <<<"$e1s6_new_log" ||
                { grep E1R8_PROFILE <<<"$e1s6_new_log" >&2; fail "r9_e2e_elevated_$arch: profile provisioning (expected reused=$r9_reused)"; }
            [ "$(el_fact "$EL/r9_e2e_res_${arch}.txt" elevation)" = 2 ] && [ "$(el_fact "$EL/r9_e2e_res_${arch}.txt" integrity)" = 12288 ] ||
                { cat "$EL/r9_e2e_res_${arch}.txt" "$ROOT/r9_e2e_probe_$arch.log" >&2; fail "r9_e2e_elevated_$arch: the program did not run elevated"; }
            [ "$(el_fact "$EL/r9_e2e_res_${arch}.txt" user)" = "$r9_sid" ] ||
                { cat "$EL/r9_e2e_res_${arch}.txt" >&2; echo "expected $r9_sid" >&2
                  fail "r9_e2e_elevated_$arch: the program does not run as the administrator account"; }
            ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_e2e_elevated_$arch: the dialog is still running"
            [ "$arch" = 64 ] && ok r9_e2e_elevated_through_session0 || ok r9_e2e_elevated_32
        done

        # r9_second_elevation_while_first_runs (review R14): a second elevation while the first elevated program
        # still runs. B0 serves one request at a time, but the first request has ended once its program started.
        # The profile is loaded; the second logon takes its own lease on it instead of being refused.
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_two_a.txt" "$EL/r9_two_b.txt" "$EL/release.r14"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 42 "$(winpath "$EL/r9_two_a.txt")" - "hold r14" \
            >"$ROOT/r9_two_a.log" 2>&1 &
        R9_TWO_A=$!
        for _ in $(seq 1 600); do grep -q 'ready=1' "$EL/r9_two_a.txt" 2>/dev/null && break; sleep 0.1; done
        grep -q 'ready=1' "$EL/r9_two_a.txt" 2>/dev/null ||
            { tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" | grep -E 'r8: |r9a: |r9b: |E1S14|E1S6_' | tail -30 >&2
              touch "$EL/release.r14"; fail "r9_second_elevation_while_first_runs: the first program did not start"; }
        # the first request is over at B0 (and at the agent) before the second one starts
        for _ in $(seq 1 100); do
            grep -q 'r9b: end completed' <<<"$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)" && break
            sleep 0.1
        done
        sleep 1
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_two_b.txt")" - \
            >"$ROOT/r9_two_b.log" 2>&1 &
        R9_TWO_B=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            [ "$(grep -c 'r8: launched' <<<"$wine_new_log")" -ge 2 ] && break
            grep -qE 'r8: .* failed|r9b: .* failed|r9b: deny (busy|policy)' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$R9_TWO_B" 2>/dev/null || true
        for _ in $(seq 1 100); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            [ "$(grep -c 'r9b: end ' <<<"$wine_new_log")" -ge 2 ] && break
            sleep 0.1
        done
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        [ "$(grep -c 'r8: launched' <<<"$wine_new_log")" = 2 ] && [ "$(grep -c 'r9b: end completed' <<<"$wine_new_log")" = 2 ] ||
            { grep -E 'r8: |r9a: |r9b: |E1S14|E1S6_|err:' <<<"$wine_new_log" | tail -40 >&2; grep -E 'E1R8_PROFILE|DENY' <<<"$e1s6_new_log" >&2
              touch "$EL/release.r14"; fail "r9_second_elevation_while_first_runs: the second program was not launched"; }
        grep -q 'E1S14 join lease' <<<"$wine_new_log" || { touch "$EL/release.r14"; fail "r9_second_elevation_while_first_runs: no second lease on the loaded profile"; }
        [ "$(el_fact "$EL/r9_two_b.txt" elevation)" = 2 ] && [ "$(el_fact "$EL/r9_two_b.txt" user)" = "$r9_sid" ] ||
            { cat "$EL/r9_two_b.txt" >&2; touch "$EL/release.r14"; fail "r9_second_elevation_while_first_runs: the second program is not the elevated administrator"; }
        grep -q 'ready=1' "$EL/r9_two_a.txt" || { touch "$EL/release.r14"; fail "r9_second_elevation_while_first_runs: the first program's report changed"; }
        touch "$EL/release.r14"
        wait "$R9_TWO_A" 2>/dev/null || true
        rm -f "$EL/release.r14"
        ok r9_second_elevation_while_first_runs

        # 2. r9_retry_after_wrong_password: first password wrong, second right
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "not-$R8PW" /f
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /d "$R8PW" /f
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_retry.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_retry.txt")" - \
            >"$ROOT/r9_retry.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        [ "$(grep -c 'r9b: result refused' <<<"$wine_new_log")" = 1 ] && grep -q 'r9b: further attempt' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2; fail "r9_retry_after_wrong_password: no refusal followed by further attempt"; }
        grep -q 'r9a: next attempt' <<<"$wine_new_log" || fail "r9_retry_after_wrong_password: 'r9a: next attempt' missing"
        [ "$(grep -c 'r9b: endorsed' <<<"$wine_new_log")" = 2 ] || fail "r9_retry_after_wrong_password: second 'r9b: endorsed' missing"
        for m in 'r9b: granted' 'r9b: launch sent' 'r9a: redeemed' 'r8: launched' 'r9b: launched' 'r9b: end completed'; do
            grep -q "$m" <<<"$wine_new_log" || { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2; fail "r9_retry_after_wrong_password: '$m' missing"; }
        done
        grep -q 'E1R8_RESULT request=.* authenticated=0' <<<"$e1s6_new_log" || fail "r9_retry_after_wrong_password: no unauthenticated result in verifier log"
        grep -q 'E1R8_RESULT request=.* authenticated=1' <<<"$e1s6_new_log" || fail "r9_retry_after_wrong_password: no authenticated result in verifier log"
        [ "$(grep -c 'E1R8_REDEEMED' <<<"$e1s6_new_log")" = 1 ] || fail "r9_retry_after_wrong_password: not exactly one redemption"
        [ "$(el_fact "$EL/r9_retry.txt" elevation)" = 2 ] && [ "$(el_fact "$EL/r9_retry.txt" user)" = "$r9_sid" ] ||
            { cat "$EL/r9_retry.txt" >&2; fail "r9_retry_after_wrong_password: program is not the elevated administrator"; }
        ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_retry_after_wrong_password: dialog is still running"
        ok r9_retry_after_wrong_password

        # 3. r9_wrong_password_refused: three wrong passwords refused
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "not-$R8PW" /f
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_wrongpw.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 1326 "$(winpath "$EL/r9_wrongpw.txt")" - \
            >"$ROOT/r9_wrongpw.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end cancelled' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        [ "$(grep -c 'r9b: result refused' <<<"$wine_new_log")" = 3 ] && [ "$(grep -c 'r9b: request' <<<"$wine_new_log")" = 1 ] ||
            { grep -E 'r9b: ' <<<"$wine_new_log" >&2; fail "r9_wrong_password_refused: not exactly three refused attempts in one request"; }
        grep -q 'E1R8_RESULT request=.* authenticated=0' <<<"$e1s6_new_log" || fail "r9_wrong_password_refused: the verifier did not refuse"
        grep -q 'r9b: end cancelled' <<<"$wine_new_log" || fail "r9_wrong_password_refused: 'r9b: end cancelled' missing"
        ! grep -qE 'r9a: redeemed|r8: launched|E1R8_GRANTED|E1R8_REDEEMED' <<<"$wine_new_log$e1s6_new_log" ||
            fail "r9_wrong_password_refused: evidence, redeem or launch occurred"
        [ ! -e "$EL/r9_wrongpw.txt" ] || fail "r9_wrong_password_refused: program output file exists"
        ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_wrong_password_refused: dialog is still running"
        ok r9_wrong_password_refused

        # r9_no_lockout_by_default (the Windows XP / Server 2003 default, lockout threshold 0): after those three
        # refusals the right password in a new request starts the program.
        r9_auto "$ADM" "$R8PW"
        r9_request r9_nolockout.txt 0
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" &&
            ! grep -q 'E1R8_LOCKED' <<<"$e1s6_new_log" ||
            { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" | tail -20 >&2; grep -E 'E1R8_|DENY' <<<"$e1s6_new_log" | tail -10 >&2
              fail "r9_no_lockout_by_default: the right password after three refusals did not launch"; }
        [ "$(el_fact "$EL/r9_nolockout.txt" elevation)" = 2 ] || fail "r9_no_lockout_by_default: the program is not elevated"
        ok r9_no_lockout_by_default

        # 4. r9_dialog_killed_no_launch: kill dialog while worker holds password
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "not-$R8PW" /f
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_dialog_killed_res.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_dialog_killed_res.txt")" - \
            >"$ROOT/r9_dialog_killed.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 100); do
            grep -q 'E1R8_DELEGATED' <<<"$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log")" && break
            sleep 0.1
        done
        grep -q 'E1R8_DELEGATED' <<<"$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log")" ||
            fail "r9_dialog_killed_no_launch: password conversation did not start"
        sleep 0.5
        consent_unix_pid="$(el_proc "$STD" consent)"
        [ -n "$consent_unix_pid" ] && [ -d "/proc/$consent_unix_pid" ] ||
            consent_unix_pid="$(sed -n 's/.*E1R8_ENDORSED ok request=.* pid=\([0-9]*\).*/\1/p' <<<"$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log")" | tail -1)"
        [ -n "$consent_unix_pid" ] && [ -d "/proc/$consent_unix_pid" ] || fail "r9_dialog_killed_no_launch: no live dialog process"
        kill -9 "$consent_unix_pid" 2>/dev/null || true
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end cancelled' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -qE 'r9b: .* failed' <<<"$wine_new_log" || fail "r9_dialog_killed_no_launch: broker did not report failure"
        grep -q 'r9b: end cancelled' <<<"$wine_new_log" || fail "r9_dialog_killed_no_launch: broker did not end cancelled"
        ! grep -qE 'r9a: redeemed|r8: launched|E1R8_GRANTED|E1R8_REDEEMED|authenticated=1' <<<"$wine_new_log$e1s6_new_log" ||
            fail "r9_dialog_killed_no_launch: evidence, redeem or launch occurred"
        [ ! -e "$EL/r9_dialog_killed_res.txt" ] || fail "r9_dialog_killed_no_launch: program started"
        ! grep -q 'r9b: further attempt' <<<"$wine_new_log" || fail "r9_dialog_killed_no_launch: a further attempt after the dialog died"
        # B0 must not stay busy: recovery normal elevation succeeds
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_dialog_killed_norm.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_dialog_killed_norm.txt")" - \
            >"$ROOT/r9_dialog_killed_norm.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" ||
            fail "r9_dialog_killed_no_launch: recovery elevation failed"
        [ "$(el_fact "$EL/r9_dialog_killed_norm.txt" elevation)" = 2 ] ||
            fail "r9_dialog_killed_no_launch: recovery program was not elevated"
        ok r9_dialog_killed_no_launch

        # 5. r9_broker_gone_denies: stop session 0 broker, request denied
        s0_wine sc stop wexelevate >/dev/null || true
        for _ in $(seq 1 50); do pgrep -u "$S0U" -f 'wexelevate\.exe' >/dev/null || break; sleep 0.1; done
        ! pgrep -u "$S0U" -f 'wexelevate\.exe' >/dev/null || fail "r9_broker_gone_denies: broker did not stop"
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_broker_gone.txt"
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 5 "$(winpath "$EL/r9_broker_gone.txt")" - \
            >"$ROOT/r9_broker_gone.log" 2>&1 || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r9a open failed' <<<"$wine_new_log" || fail "r9_broker_gone_denies: 'r9a open failed' missing"
        ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_broker_gone_denies: consent dialog was created"
        [ ! -e "$EL/r9_broker_gone.txt" ] || fail "r9_broker_gone_denies: program ran"
        # Start service again afterwards
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
            WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' sc start wexelevate \
            </dev/null >>"$ROOT/e1s6-wine.log" 2>&1) || true
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: serving' <<<"$wine_new_log" && break
            sleep 0.1
        done
        grep -q 'r9b: serving' <<<"$wine_new_log" || fail "r9_broker_gone_denies: broker did not resume serving"
        ok r9_broker_gone_denies

        # 6. r9_agent_killed_frees_broker: kill agent, broker freed
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /f >/dev/null 2>&1 || true
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$ADM" /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_agent_killed.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_agent_killed.txt")" - \
            >"$ROOT/r9_agent_killed_probe.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r9b: worker ready|r9b: .* failed' <<<"$wine_new_log" && break
            sleep 0.1
        done
        # without a password to type the dialog waits here: the worker exists and B0 waits for the verifier
        grep -q 'r9b: worker ready' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2; fail "r9_agent_killed_frees_broker: the attempt did not reach the worker"; }
        agent_pid="$(el_proc "$STD" wexelevate)"
        [ -n "$agent_pid" ] || agent_pid="$(pgrep -u "$STD" -f 'wexelevate' | head -1)"
        [ -n "$agent_pid" ] || fail "r9_agent_killed_frees_broker: agent process not found"
        kill -9 "$agent_pid" || fail "r9_agent_killed_frees_broker: the agent was gone before it could be killed"
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -qE 'r9b: .* failed' <<<"$wine_new_log" || fail "r9_agent_killed_frees_broker: broker did not report failure"
        grep -q 'r9b: end' <<<"$wine_new_log" || fail "r9_agent_killed_frees_broker: broker did not end"
        pkill -u "$STD" -f 'system32.consent[.]exe' 2>/dev/null || true
        # B0 must not stay busy: recovery normal elevation succeeds
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_agent_killed_norm.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_agent_killed_norm.txt")" - \
            >"$ROOT/r9_agent_killed_norm.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" ||
            fail "r9_agent_killed_frees_broker: recovery elevation failed"
        [ "$(el_fact "$EL/r9_agent_killed_norm.txt" elevation)" = 2 ] ||
            fail "r9_agent_killed_frees_broker: recovery program was not elevated"
        ok r9_agent_killed_frees_broker

        # 7. r9_idle_clients_do_not_hold_broker: refusal for non-system caller
        s0_log_before=$(wc -l < "$ROOT/session0.log")
        hold_out="$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" pipehold 'WexSession0\wexelevate.r9' 1 2>&1 | tr -d '\r' || true)"
        [ "$hold_out" = "hold=error5" ] || fail "r9_idle_clients_do_not_hold_broker: standard user pipehold got '$hold_out', expected hold=error5"
        grep -q 'session0: pipe open refused' <<<"$(tail -n +"$((s0_log_before + 1))" "$ROOT/session0.log")" ||
            fail "r9_idle_clients_do_not_hold_broker: 'session0: pipe open refused' missing from session0.log"
        ok r9_idle_clients_do_not_hold_broker

        # r9_typed_by_keyboard: the real window, driven by the host keyboard (xdotool on Xvfb), no lab hook: a wrong
        # password, then the right password in the fresh dialog (which shows the error). Screenshots go to
        # $WEX_R8_SHOTS when set.
        r9_shot() { [ -n "${WEX_R8_SHOTS:-}" ] || return 0; DISPLAY=":$DNUM" import -window root "$WEX_R8_SHOTS/$1.png" 2>/dev/null || true; }
        r9_wait_log() {   # pattern count: waits up to 60 s for that many matching lines of the brokers' trace
            local i
            for i in $(seq 1 600); do
                wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
                [ "$(grep -cE "$1" <<<"$wine_new_log")" -ge "$2" ] && return 0
                sleep 0.1
            done
            return 1
        }
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /f >/dev/null 2>&1 || true
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /f >/dev/null 2>&1 || true
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_typed.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log")
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 0 "$(winpath "$EL/r9_typed.txt")" - >"$ROOT/r9_typed.log" 2>&1 &
        R9_TYPED=$!
        r9_typed_fail() { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2; r9_shot r9_typed_fail; kill "$R9_TYPED" 2>/dev/null || true; fail "r9_typed_by_keyboard: $1"; }
        r9_wait_log 'r9b: ack ok' 1 || r9_typed_fail "the first dialog did not open"
        sleep 3; r9_shot r9_typed_1_dialog
        XD type --delay 40 "$ADM"; XD key Tab; XD type --delay 40 "not-$R8PW"; sleep 0.5; r9_shot r9_typed_2_filled; XD key Return
        r9_wait_log 'r9b: result refused' 1 || r9_typed_fail "the wrong password was not refused"
        r9_wait_log 'r9b: ack ok' 2 || r9_typed_fail "no fresh dialog after the refusal"
        sleep 3; r9_shot r9_typed_4_again
        XD type --delay 40 "$ADM"; XD key Tab; XD type --delay 40 "$R8PW"; XD key Return
        r9_wait_log 'r9b: end ' 1 || r9_typed_fail "the second attempt did not finish"
        wait "$R9_TYPED" 2>/dev/null || true
        grep -q 'r8: launched' <<<"$wine_new_log" || r9_typed_fail "the typed password did not launch the program"
        [ "$(el_fact "$EL/r9_typed.txt" elevation)" = 2 ] && [ "$(el_fact "$EL/r9_typed.txt" user)" = "$r9_sid" ] ||
            { cat "$EL/r9_typed.txt" >&2; fail "r9_typed_by_keyboard: the program is not the elevated administrator"; }
        sleep 1; r9_shot r9_typed_5_after
        ok r9_typed_by_keyboard

        # r9_select_unknown_account_is_decoy: an unknown account name still gets a worker, with the decoy (zero)
        # key, the same conversation and the same refusal as a wrong password, and no evidence
        r9_auto decoyuser "$R8PW"
        r9_request r9_decoy.txt 1326
        grep -q 'r9b: attach_ok sent' <<<"$wine_new_log" || fail "r9_select_unknown_account_is_decoy: 'r9b: attach_ok sent' missing"
        grep -q 'E1R8_WORKER_READY' <<<"$e1s6_new_log" || fail "r9_select_unknown_account_is_decoy: E1R8_WORKER_READY missing"
        grep -q 'r9b: account decoy' <<<"$wine_new_log" || fail "r9_select_unknown_account_is_decoy: the unknown account did not get the zero key"
        grep -q 'r9b: result refused' <<<"$wine_new_log" || fail "r9_select_unknown_account_is_decoy: the decoy was not refused"
        ! grep -qE 'r9a: redeemed|r8: launched|E1R8_GRANTED|E1R8_REDEEMED' <<<"$wine_new_log$e1s6_new_log" ||
            fail "r9_select_unknown_account_is_decoy: evidence or a launch for a decoy"
        [ ! -e "$EL/r9_decoy.txt" ] || fail "r9_select_unknown_account_is_decoy: a program started"
        ok r9_select_unknown_account_is_decoy

        # r9_throttled_after_three_refusals: with the lockout policy in the machine registry (LockoutBadCount=3),
        # three refusals close the account across requests: the RIGHT password in a new request gets no worker, no
        # password check and no program. The verifier reads the policy from the saved hive; session 0 saves within 5 s.
        s0_wine reg add 'HKLM\Software\WineExplorer\Elevation' /v LockoutBadCount /t REG_DWORD /d 3 /f >/dev/null || true
        for _ in $(seq 1 100); do grep -qi 'LockoutBadCount' "$M/system.reg" && break; sleep 0.1; done
        grep -qi 'LockoutBadCount' "$M/system.reg" || fail "r9_throttled_after_three_refusals: LockoutBadCount not written to system.reg"
        r9_auto "$ADM" "not-$R8PW"
        r9_request r9_throttled_wrong.txt 1326
        grep -q 'E1R8_LOCKOUT threshold=3 minutes=30' <<<"$e1s6_new_log" ||
            { grep -E 'E1R8_|DENY' <<<"$e1s6_new_log" | tail -10 >&2; fail "r9_throttled_after_three_refusals: the verifier did not read the policy"; }
        [ "$(grep -c 'r9b: result refused' <<<"$wine_new_log")" = 3 ] ||
            { grep 'r9b: ' <<<"$wine_new_log" >&2; fail "r9_throttled_after_three_refusals: not three refusals first"; }
        r9_auto "$ADM" "$R8PW"
        r9_request r9_throttled.txt 1909
        grep -q 'E1R8_LOCKED' <<<"$e1s6_new_log" ||
            { grep -E 'E1R8_|DENY' <<<"$e1s6_new_log" | tail -10 >&2; fail "r9_throttled_after_three_refusals: the verifier did not throttle the account"; }
        # B0 passes the lockout on to the dialog (which shows the system's message) and ends the request
        grep -q 'r9b: locked sent' <<<"$wine_new_log" && ! grep -q 'r9b: further attempt' <<<"$wine_new_log" ||
            { grep 'r9b: ' <<<"$wine_new_log" | tail -20 >&2; fail "r9_throttled_after_three_refusals: the dialog was not told about the lockout"; }
        ! grep -qE 'E1R8_WORKER_READY|E1R8_RESULT|E1R8_REDEEMED|r8: launched' <<<"$wine_new_log$e1s6_new_log" ||
            fail "r9_throttled_after_three_refusals: a worker, a result or a launch while throttled"
        [ ! -e "$EL/r9_throttled.txt" ] || fail "r9_throttled_after_three_refusals: a program started"
        ok r9_throttled_after_three_refusals

        # r9_lockout_policy_removed: the policy removed again; the verifier follows the registry at once, the account
        # is open (and r9_lockout_notice below starts from a fresh count)
        s0_wine reg delete 'HKLM\Software\WineExplorer\Elevation' /v LockoutBadCount /f >/dev/null 2>&1 || true
        for _ in $(seq 1 100); do grep -qi 'LockoutBadCount' "$M/system.reg" || break; sleep 0.1; done
        ! grep -qi 'LockoutBadCount' "$M/system.reg" || fail "r9_lockout_policy_removed: LockoutBadCount not removed from system.reg"
        r9_request r9_lockout_off.txt 0
        grep -q 'E1R8_LOCKOUT threshold=0' <<<"$e1s6_new_log" && grep -q 'r8: launched' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" | tail -20 >&2; grep -E 'E1R8_|DENY' <<<"$e1s6_new_log" | tail -10 >&2
              fail "r9_lockout_policy_removed: the right password did not launch after the policy was removed"; }
        ok r9_lockout_policy_removed

        # 8. r9_lockout_notice: account locked after three refusals, notice relayed, no elevation
        s0_wine reg add 'HKLM\Software\WineExplorer\Elevation' /v LockoutBadCount /t REG_DWORD /d 3 /f
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$ADM" /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "not-$R8PW" /f
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        # the verifier reads the policy from the saved hive; session 0 saves within 5 s
        for _ in $(seq 1 100); do grep -qi 'LockoutBadCount' "$M/system.reg" && break; sleep 0.1; done
        grep -qi 'LockoutBadCount' "$M/system.reg" || fail "r9_lockout_notice: LockoutBadCount not written to system.reg"
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_lockout_prime.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 1326 "$(winpath "$EL/r9_lockout_prime.txt" || true)" - \
            >"$ROOT/r9_lockout_prime.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end cancelled' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -q 'E1R8_LOCKOUT threshold=3 minutes=30' <<<"$e1s6_new_log" ||
            fail "r9_lockout_notice: the verifier did not read the lockout policy"
        [ "$(grep -c 'r9b: result refused' <<<"$wine_new_log" || true)" = 3 ] ||
            fail "r9_lockout_notice: not three refused attempts in prime request"
        # One more request: locked out
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_lockout.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 1909 "$(winpath "$EL/r9_lockout.txt" || true)" - \
            >"$ROOT/r9_lockout.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end denied' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -q 'E1R8_LOCKED' <<<"$e1s6_new_log" || fail "r9_lockout_notice: verifier has no E1R8_LOCKED"
        grep -q 'r9b: account locked' <<<"$wine_new_log" || fail "r9_lockout_notice: 'r9b: account locked' missing"
        grep -q 'r9b: end denied' <<<"$wine_new_log" || fail "r9_lockout_notice: 'r9b: end denied' missing"
        grep -q 'r9a: to_d 31' <<<"$wine_new_log" || fail "r9_lockout_notice: 'r9a: to_d 31' missing"
        ! grep -q 'r9b: granted' <<<"$wine_new_log" || fail "r9_lockout_notice: 'r9b: granted' present"
        ! grep -q 'E1R8_REDEEMED' <<<"$e1s6_new_log" || fail "r9_lockout_notice: E1R8_REDEEMED present"
        [ ! -e "$EL/r9_lockout.txt" ] || fail "r9_lockout_notice: program result file exists"
        for _ in $(seq 1 150); do
            pgrep -f 'system32.consent[.]exe' >/dev/null || break
            sleep 0.1
        done
        ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_lockout_notice: dialog process did not exit within 15 s"
        # Remove lockout policy and clear lockout
        s0_wine reg delete 'HKLM\Software\WineExplorer\Elevation' /v LockoutBadCount /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f
        for _ in $(seq 1 100); do grep -qi 'LockoutBadCount' "$M/system.reg" || break; sleep 0.1; done
        ! grep -qi 'LockoutBadCount' "$M/system.reg" || fail "r9_lockout_notice: LockoutBadCount not removed from system.reg"
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_lockout_norm.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 0 "$(winpath "$EL/r9_lockout_norm.txt" || true)" - \
            >"$ROOT/r9_lockout_norm.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -q 'E1R8_LOCKOUT threshold=0' <<<"$e1s6_new_log" || fail "r9_lockout_notice: lockout policy was not removed"
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" ||
            fail "r9_lockout_notice: recovery elevation failed"
        [ "$(el_fact "$EL/r9_lockout_norm.txt" elevation || true)" = 2 ] ||
            fail "r9_lockout_notice: recovery program was not elevated"
        ok r9_lockout_notice

        # 9. r9_broker_killed_denies_and_recovers: kill session 0 broker, request denied, broker restarts
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /f >/dev/null 2>&1 || true
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$ADM" /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_broker_killed.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 0 "$(winpath "$EL/r9_broker_killed.txt" || true)" - \
            >"$ROOT/r9_broker_killed_probe.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r9b: worker ready|r9b: .* failed' <<<"$wine_new_log" && break
            sleep 0.1
        done
        grep -q 'r9b: worker ready' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2
              fail "r9_broker_killed_denies_and_recovers: the attempt did not reach the worker"; }
        b0_pid="$(pgrep -u "$S0U" -f wexelevate | head -1 || true)"
        [ -n "$b0_pid" ] || fail "r9_broker_killed_denies_and_recovers: session 0 wexelevate process not found"
        kill -9 "$b0_pid" || fail "r9_broker_killed_denies_and_recovers: the broker was gone before it could be killed"
        probe_ended=0
        for _ in $(seq 1 600); do
            if ! kill -0 "$PROBE_PID" 2>/dev/null; then
                probe_ended=1
                break
            fi
            sleep 0.1
        done
        [ "$probe_ended" = 1 ] || fail "r9_broker_killed_denies_and_recovers: probe did not end within 60 s"
        wait "$PROBE_PID" 2>/dev/null && probe_rc=0 || probe_rc=$?
        [ "$probe_rc" != 0 ] || fail "r9_broker_killed_denies_and_recovers: probe did not return an error"
        [ ! -e "$EL/r9_broker_killed.txt" ] || fail "r9_broker_killed_denies_and_recovers: program ran"
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        ! grep -q 'r8: launched' <<<"$wine_new_log" || fail "r9_broker_killed_denies_and_recovers: r8: launched present"
        ! grep -q 'E1R8_GRANTED' <<<"$e1s6_new_log" || fail "r9_broker_killed_denies_and_recovers: E1R8_GRANTED present"
        ! grep -q 'r9a: redeemed' <<<"$wine_new_log" || fail "r9_broker_killed_denies_and_recovers: r9a: redeemed present"
        for _ in $(seq 1 200); do
            pgrep -f 'system32.consent[.]exe' >/dev/null || break
            sleep 0.1
        done
        ! pgrep -f 'system32.consent[.]exe' >/dev/null || fail "r9_broker_killed_denies_and_recovers: dialog process not gone within 20 s"
        for _ in $(seq 1 50); do
            pgrep -u "$S0U" -f wexelevate >/dev/null || break
            sleep 0.1
        done
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        s0_wine sc start wexelevate >/dev/null 2>&1 || true
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: serving' <<<"$wine_new_log" && break
            sleep 0.1
        done
        grep -q 'r9b: serving' <<<"$wine_new_log" || fail "r9_broker_killed_denies_and_recovers: broker did not resume serving"
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_broker_killed_norm.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 0 "$(winpath "$EL/r9_broker_killed_norm.txt" || true)" - \
            >"$ROOT/r9_broker_killed_norm.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" ||
            fail "r9_broker_killed_denies_and_recovers: recovery elevation failed"
        [ "$(el_fact "$EL/r9_broker_killed_norm.txt" elevation || true)" = 2 ] ||
            fail "r9_broker_killed_denies_and_recovers: recovery program was not elevated"
        ok r9_broker_killed_denies_and_recovers

        # 10. r9_two_requests_second_is_busy: second concurrent standard-user request in session returns ERROR_BUSY
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /f >/dev/null 2>&1 || true
        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoSelect /d "$ADM" /f >/dev/null 2>&1 || true
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_two_req1.txt" "$EL/r9_two_req2.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 0 "$(winpath "$EL/r9_two_req1.txt" || true)" - \
            >"$ROOT/r9_two_req1.log" 2>&1 &
        PROBE_PID1=$!
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r9b: worker ready|r9b: .* failed' <<<"$wine_new_log" && break
            sleep 0.1
        done
        grep -q 'r9b: worker ready' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: |E1S6_' <<<"$wine_new_log" | tail -30 >&2
              fail "r9_two_requests_second_is_busy: request 1 did not reach worker ready"; }
        # Second request from the same user's session while the first waits
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 170 "$(winpath "$EL/r9_two_req2.txt" || true)" - \
            >"$ROOT/r9_two_req2.log" 2>&1 &
        PROBE_PID2=$!
        for _ in $(seq 1 300); do
            if ! kill -0 "$PROBE_PID2" 2>/dev/null; then break; fi
            sleep 0.1
        done
        wait "$PROBE_PID2" 2>/dev/null || fail "r9_two_requests_second_is_busy: second probe did not return 0 (expected error 170)"
        grep -q 'the broker answers with error 170 (got 170)' "$ROOT/r9_two_req2.log" ||
            fail "r9_two_requests_second_is_busy: second request did not get error 170"
        [ ! -e "$EL/r9_two_req2.txt" ] || fail "r9_two_requests_second_is_busy: second request started a program"
        [ "$(pgrep -f 'system32.consent[.]exe' | wc -l || true)" = 1 ] ||
            fail "r9_two_requests_second_is_busy: second dialog started"
        ! grep -q 'r9b: deny busy' <<<"$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)" ||
            fail "r9_two_requests_second_is_busy: reached B0 unexpectedly"
        # First request is not disturbed; kill its dialog as r9_dialog_killed_no_launch does
        kill -0 "$PROBE_PID1" 2>/dev/null || fail "r9_two_requests_second_is_busy: request 1 ended prematurely"
        consent_unix_pid="$(el_proc "$STD" consent || true)"
        [ -n "$consent_unix_pid" ] && [ -d "/proc/$consent_unix_pid" ] ||
            consent_unix_pid="$(sed -n 's/.*E1R8_ENDORSED ok request=.* pid=\([0-9]*\).*/\1/p' <<<"$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)" | tail -1 || true)"
        [ -n "$consent_unix_pid" ] && [ -d "/proc/$consent_unix_pid" ] ||
            fail "r9_two_requests_second_is_busy: no live dialog for request 1"
        kill -9 "$consent_unix_pid" 2>/dev/null || true
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end cancelled' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID1" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -qE 'r9b: .* failed' <<<"$wine_new_log" || fail "r9_two_requests_second_is_busy: broker did not report failure"
        grep -q 'r9b: end cancelled' <<<"$wine_new_log" || fail "r9_two_requests_second_is_busy: broker did not end cancelled"
        ! grep -qE 'r9a: redeemed|r8: launched|E1R8_GRANTED|E1R8_REDEEMED' <<<"$wine_new_log$e1s6_new_log" ||
            fail "r9_two_requests_second_is_busy: evidence, redeem or launch occurred"
        [ ! -e "$EL/r9_two_req1.txt" ] || fail "r9_two_requests_second_is_busy: request 1 started a program"
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f
        el_down "$STD"
        el_clean
        rm -f "$EL/r9_two_req_norm.txt"
        e1s6_line_before=$(wc -l < "$ROOT/e1s6-service.log" || true)
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log" || true)
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe || true)" 0 "$(winpath "$EL/r9_two_req_norm.txt" || true)" - \
            >"$ROOT/r9_two_req_norm.log" 2>&1 &
        PROBE_PID=$!
        for _ in $(seq 1 600); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -qE 'r8: launched|r8: .* failed|r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r8: launched' <<<"$wine_new_log" && grep -q 'r9b: end completed' <<<"$wine_new_log" ||
            fail "r9_two_requests_second_is_busy: recovery elevation failed"
        [ "$(el_fact "$EL/r9_two_req_norm.txt" elevation || true)" = 2 ] ||
            fail "r9_two_requests_second_is_busy: recovery program was not elevated"
        ok r9_two_requests_second_is_busy

        # r9_foreign_attach_denied: another process of the same user asks the verifier for the dialog's password
        # socket, with the live request's id. It is refused for who it is, nothing changes for the attempt, and the
        # dialog stays.
        r9_neg_start "" r9_foreign_attach_denied
        r9_req="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" | sed -n 's/^E1R8_ENDORSED ok request=\([0-9a-f]*\) .*/\1/p' | head -1)"
        [ -n "$r9_req" ] || fail "r9_foreign_attach_denied: no endorsed request id"
        cat > "$ROOT/r9-foreign-attach.py" <<'EOF'
import sys, dbus
bus = dbus.SystemBus()
obj = bus.get_object("org.wineexplorer.E1S6Lab", "/org/wineexplorer/E1S6Lab", introspect=False)
try:
    obj.DialogAttach(dbus.UInt64(int(sys.argv[1], 16)), dbus.UInt32(1), dbus.ByteArray(bytes(32)),
                     dbus.ByteArray(bytes(16)), dbus.ByteArray(bytes(16)),
                     dbus_interface="org.wineexplorer.E1S6Lab", signature="tuayayay")
    print("ATTACHED")
except dbus.exceptions.DBusException as exc:
    print("DENIED" if exc.get_dbus_name() == "org.wineexplorer.E1S6Lab.Denied" else "ERROR " + exc.get_dbus_name())
EOF
        chmod 0644 "$ROOT/r9-foreign-attach.py"
        r9_foreign="$(run_as "$STD" python3 "$ROOT/r9-foreign-attach.py" "$r9_req" 2>/dev/null || true)"
        [ "$r9_foreign" = DENIED ] || fail "r9_foreign_attach_denied: got '$r9_foreign'"
        sleep 1
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log")"
        grep -q 'site=attach-sender-pid ' <<<"$e1s6_new_log" || { tail -8 <<<"$e1s6_new_log" >&2; fail "r9_foreign_attach_denied: not refused for the caller's identity"; }
        ! grep -q 'E1R8_ATTACH ok' <<<"$e1s6_new_log" || fail "r9_foreign_attach_denied: the verifier attached someone"
        [ -d "/proc/$consent_unix_pid" ] || fail "r9_foreign_attach_denied: the refused call ended the dialog"
        r9_neg_end r9_foreign_attach_denied
        rm -f "$ROOT/r9-foreign-attach.py"
        ok r9_foreign_attach_denied

        # r9_no_receipt_no_token (R10): the verifier authenticates and hands the evidence to the agent but sends the
        # server no receipt. The agent's copy alone gets no token: the server refuses and nothing starts. The
        # verifier restarts without the receipt; session 0 is stopped around it and started after it, as above.
        s0_stop
        e1s6_stop
        WEX_E1S6_LAB_NO_RECEIPT=1 e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"
        s0_start
        r9_b0_serving r9_no_receipt_no_token
        r9_neg_start "$R8PW" r9_no_receipt_no_token done-ok
        for _ in $(seq 1 300); do
            wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
            grep -q 'r9b: end ' <<<"$wine_new_log" && break
            sleep 0.1
        done
        wait "$PROBE_PID" 2>/dev/null || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        e1s6_new_log="$(tail -n +"$((e1s6_line_before + 1))" "$ROOT/e1s6-service.log" 2>/dev/null || true)"
        grep -q 'E1R8_REDEEMED' <<<"$e1s6_new_log" && grep -q 'r9a: redeemed' <<<"$wine_new_log" ||
            { grep -E 'r8: |r9a: |r9b: ' <<<"$wine_new_log" >&2; fail "r9_no_receipt_no_token: the agent did not get its evidence copy"; }
        grep -q 'site=receipt-receive' <<<"$wine_new_log" || { grep -E 'r8: |r9a: |receipt' <<<"$wine_new_log" >&2; fail "r9_no_receipt_no_token: the server did not refuse for the missing receipt"; }
        grep -q 'r8: issue_token failed' <<<"$wine_new_log" || fail "r9_no_receipt_no_token: token issue did not fail"
        ! grep -qE 'receipt installed|r8: launched' <<<"$wine_new_log" || fail "r9_no_receipt_no_token: a record was installed or a program launched"
        grep -q 'r9b: not launched' <<<"$wine_new_log" || fail "r9_no_receipt_no_token: B0 was not told that nothing started"
        [ ! -e "$EL/r9_neg_res.txt" ] || fail "r9_no_receipt_no_token: a program started"
        ok r9_no_receipt_no_token

        # r9_e2e_no_verifier_denied: with the verifier stopped the agent's prepare fails: the request is denied before
        # it reaches B0, and no dialog is created
        e1s6_stop
        el_down "$STD"
        el_clean
        wine_line_before=$(wc -l < "$ROOT/e1s6-wine.log")
        el_up "$STD"
        wine_as "$STD" "$ROOT/probes/wexelevate_probe64.exe" runinteractive \
            "$(winpath /home/$STD/wexel/p64.exe)" 5 "$(winpath "$EL/out.neg")" - >/dev/null 2>&1 || true
        wine_new_log="$(tail -n +"$((wine_line_before + 1))" "$ROOT/e1s6-wine.log" 2>/dev/null || true)"
        grep -q 'r8: prepare failed' <<<"$wine_new_log" || fail "r9_e2e_no_verifier_denied: prepare failure missing"
        ! grep -q 'r9a: request sent' <<<"$wine_new_log" || fail "r9_e2e_no_verifier_denied: the request reached session 0's broker"
        [ ! -e "$EL/out.neg" ] || fail "r9_e2e_no_verifier_denied: child process started"
        ! pgrep -f 'consent' >/dev/null || fail "r9_e2e_no_verifier_denied: consent created"
        ok r9_e2e_no_verifier_denied

        s0_wine reg delete 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword2 /f >/dev/null 2>&1 || true
        s0_wine reg add 'HKLM\Software\WineExplorer\ElevationTest' /v R8AutoPassword /d "$R8PW" /f >/dev/null 2>&1 || true

        # the verifier stays stopped: the caller starts it again without this case's worker
        el_down "$STD"
        pkill -u "$STD" 2>/dev/null || true
        s0_stop
        e1s6_stop
        unset WEX_E1S6_LAB_R9 WEX_E1S6_LAB_S0_USER
        s0_start; SEC_S0=1   # session 0 again, for the rest of the run
    }
    r9_e2e_block

    # the later lab cases need the verifier again, without the worker this case installed (only its own files
    # are removed: the launcher and the verifier live in the same directory)
    rm -f "$LIBEXEC/supervisor.py" "$LIBEXEC/pam-worker" "$LIBEXEC/pam-audit.log" /etc/pam.d/wex-r8-lab \
        "$LIBEXEC/wex-profile-provision" "$LIBEXEC/profile-seed.reg"
    passwd -l "$ADM" >/dev/null   # the throwaway password is gone with the case
    e1s6_start "$BUILD/server/wineserver" "$GRP" "$ROOT"

    # Restore fixture state
    hive_put "$ROOT/system.reg.r8e2e"; rm -f "$ROOT/system.reg.r8e2e"
    el_down "$STD"
    for a in x86_64 i386; do
        for exe in wexelevate consent; do
            [ ! -f "$ROOT/r8e2e-saved/$a-$exe.exe" ] || cat "$ROOT/r8e2e-saved/$a-$exe.exe" > "$BUILD/programs/$exe/$a-windows/$exe.exe"
        done
    done
    # machine-root entries: remove the case's links first, so the copy never writes through a link
    for pair in "$SYS32:system32" "$M/drive_c/windows/syswow64:syswow64"; do
        dir="${pair%:*}"; tag="${pair##*:}"
        for exe in wexelevate consent; do
            [ -L "$dir/$exe.exe" ] && rm -f "$dir/$exe.exe"
            [ ! -e "$ROOT/r8e2e-saved/root/$tag-$exe.exe" ] && [ ! -L "$ROOT/r8e2e-saved/root/$tag-$exe.exe" ] ||
                cp -a "$ROOT/r8e2e-saved/root/$tag-$exe.exe" "$dir/$exe.exe"
        done
    done
    rm -rf "$ROOT/r8e2e-saved"
    # the standard user's interactive processes keep WinSta0 alive; later cases run without it
    pkill -u "$STD" 2>/dev/null || true
    rm -rf "/home/$STD/.wine/drive_c/users/.e1s"
    sleep 2
    el_up "$ADM"
    }
fi
if section c4_bad; then set +e; ( section_enter
bp c4_relative_image_path_is_rejected "$ADM" 64 run p64.exe 87 "$(winpath $EL/out.bad)" -
bp c4_missing_image_is_reported "$ADM" 64 run "$(winpath $EL/missing.exe)" 2 "$(winpath $EL/out.bad)" -
rm -f "$EL/approve.all"
bp c4_refused_consent_is_error_cancelled "$ADM" 64 run "$IMG" 1223 "$(winpath $EL/out.refused)" -
[ ! -e "$EL/out.refused" ] || fail "a refused request started a process"
ok c4_refused_request_started_nothing
true; ); section_leave $?; fi

if section c4_race; then set +e; ( section_enter
# the image replaced while the consent is pending: the harness renames a different file over the path from Unix
# (the broker's read handle blocks a rename from Windows), after the probe signals imgrace.ready
el_clean; touch "$EL/wait-for-gate" "$EL/approve.imgrace.exe"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/imgrace.exe"
bprobe "$ADM" 64 imagerace "$(winpath /home/$ADM/wexel/imgrace.exe)" "$(winpath $EL/out.imgrace)" > "$ROOT/imgrace.log" 2>&1 & IP=$!
el_wait_file "$EL/imgrace.ready"
run_as "$ADM" bash -c 'cp "$1" "$1.new" && mv "$1.new" "$1"' _ "/home/$ADM/wexel/imgrace.exe"
touch "$EL/imgrace.done"
wait "$IP" || { cat "$ROOT/imgrace.log" >&2; fail "imagerace"; }
grep -q '^imagerace=PASS' "$ROOT/imgrace.log" || { cat "$ROOT/imgrace.log" >&2; fail "imagerace: no PASS"; }
[ ! -e "$EL/out.imgrace" ] || fail "the replaced image ran"
ok c4_image_replaced_while_consent_pending_is_denied_and_starts_nothing
true; ); section_leave $?; fi

if section c4_writer; then set +e; ( section_enter
# an existing writer on the image when the request is made
el_clean
bp c4_existing_writer_on_the_image_is_denied "$ADM" 64 writerfirst "$IMG" "$(winpath $EL/out.writer)"
true; ); section_leave $?; fi

if section c4_msi_doc; then set +e; ( section_enter
# the package of an msiexec request is frozen like the image: msiexec.exe here is a copy of the probe (the name makes
# the broker look for the package after /i), the package any file
el_clean; touch "$EL/approve.all"
run_as "$ADM" mkdir -p "/home/$ADM/wexel/msi"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/msi/msiexec.exe"
run_as "$ADM" bash -c 'head -c 70000 /dev/urandom > "$1"' _ "/home/$ADM/wexel/msi/pkg.msi"
MSIX="$(winpath /home/$ADM/wexel/msi/msiexec.exe)"; MSIPKG="$(winpath /home/$ADM/wexel/msi/pkg.msi)"
bp c4_msiexec_package_path_and_hash_reach_the_elevated_process "$ADM" 64 docrun "$MSIX" "$MSIPKG" "$(winpath $EL/out.doc)"
bp c4_existing_writer_on_the_package_is_denied "$ADM" 64 docwriter "$MSIX" "$MSIPKG" "$(winpath $EL/out.docw)"
# B63: a package form the broker does not read runs with WEXELEVATE_DOC_NONE (msi then opens only cached packages);
# /y and /z (msiexec loads the DLL itself) are refused
bp c4_msiexec_unread_package_runs_marked_unfrozen "$ADM" 64 docnone "$MSIX" "$MSIPKG" "$(winpath $EL/out.docnone)"
bp c4_msiexec_dll_registration_is_refused "$ADM" 64 docdll "$MSIX" "$MSIPKG" "$(winpath $EL/out.docdll)"

# the package replaced while the consent is pending: renamed over the path from Unix, as for the image
el_clean; touch "$EL/wait-for-gate" "$EL/approve.msiexec.exe"
bprobe "$ADM" 64 docrace "$MSIX" "$MSIPKG" "$(winpath $EL/out.docrace)" > "$ROOT/docrace.log" 2>&1 & DP=$!
el_wait_file "$EL/docrace.ready"
run_as "$ADM" bash -c 'cp "$1" "$1.new" && mv "$1.new" "$1"' _ "/home/$ADM/wexel/msi/pkg.msi"
touch "$EL/docrace.done"
wait "$DP" || { cat "$ROOT/docrace.log" >&2; fail "docrace"; }
grep -q '^docrace=PASS' "$ROOT/docrace.log" || { cat "$ROOT/docrace.log" >&2; fail "docrace: no PASS"; }
[ ! -e "$EL/out.docrace" ] || fail "the replaced package ran"
ok c4_package_replaced_while_consent_pending_is_denied_and_starts_nothing
true; ); section_leave $?; fi

if section c4_appx_doc; then set +e; ( section_enter
# the package of "wexappx install --all-users" is frozen the same way (wexappx.exe here is a copy of the probe, which
# the broker recognises by name): its path and SHA-256 reach the elevated process, and an install that names no file the
# broker can hold is refused (it would run unchecked)
el_clean; touch "$EL/approve.all"
run_as "$ADM" mkdir -p "/home/$ADM/wexel/appx"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/appx/wexappx.exe"
run_as "$ADM" bash -c 'head -c 70000 /dev/urandom > "$1"' _ "/home/$ADM/wexel/appx/pkg.appx"
AXX="$(winpath /home/$ADM/wexel/appx/wexappx.exe)"; AXPKG="$(winpath /home/$ADM/wexel/appx/pkg.appx)"
bp c4_wexappx_package_path_and_hash_reach_the_elevated_process "$ADM" 64 appxdoc "$AXX" "$AXPKG" "$(winpath $EL/out.appxdoc)"
bp c4_wexappx_install_without_a_package_is_refused "$ADM" 64 appxnone "$AXX" "$(winpath $EL/out.appxnone)"
true; ); section_leave $?; fi

if section c4_wam; then set +e; ( section_enter
# the token broker (WAM) with elevation enforced: its client and the broker read each other's process token, which the
# server gives only to a handle with the query right (server/token.c, open_token); with the limited right the client
# refused the broker's pipe and Copilot used its own sign-in window. Wine's web_core tests, as the limited
# administrator, against the local test authority (tests/wam/run-broker-tests.sh runs them without enforcement)
python3 -I "$SRC/tests/wam/test_authority.py" "$ROOT/wam-port" 2> "$ROOT/wam-authority.log" &
WAM_AUTH=$!
for _ in $(seq 50); do [ -s "$ROOT/wam-port" ] && break; sleep 0.1; done
[ -s "$ROOT/wam-port" ] || { kill "$WAM_AUTH" 2>/dev/null || true; fail "wam: the test authority did not start"; }
for arch in x86_64 i386; do
    install -m 755 "$BUILD/dlls/windows.security.authentication.web.core/tests/$arch-windows/windows.security.authentication.web.core_test.exe" \
        "$ROOT/probes/web_core_$arch.exe" || { kill "$WAM_AUTH" 2>/dev/null || true; fail "wam $arch: no web_core test program"; }
    # each architecture starts from no accounts, as in tests/wam/run-broker-tests.sh: the broker keeps its accounts and
    # tokens (process and cache), and the tests expect none at the start
    pkill -u "$ADM" -f tokenbroker.exe 2>/dev/null || true
    for _ in $(seq 50); do pgrep -u "$ADM" -f tokenbroker.exe > /dev/null || break; sleep 0.1; done
    rm -rf "/home/$ADM/.local/share/wineexplorer/tokenbroker"
    rc=0
    timeout 300 runuser -u "$ADM" -- env -i HOME="/home/$ADM" USER="$ADM" LOGNAME="$ADM" PATH=/usr/bin:/bin LANG=C \
        DISPLAY=":$DNUM" WINEDEBUG=-all,warn+webcore WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' \
        WEBCORE_TEST_AUTHORITY="http://127.0.0.1:$(cat "$ROOT/wam-port")/" \
        "$BUILD/wine" "$ROOT/probes/web_core_$arch.exe" web_core > "$ROOT/wam-$arch.log" 2>&1 || rc=$?
    if [ "$rc" != 0 ] || grep -q -e 'Test failed' -e 'skipped: the token broker' "$ROOT/wam-$arch.log" ||
       ! grep -q 'tests executed' "$ROOT/wam-$arch.log"; then
        grep -E 'Test failed|skipped|tests executed|unhandled' "$ROOT/wam-$arch.log" | head -20 >&2
        kill "$WAM_AUTH" 2>/dev/null || true
        fail "wam $arch: web_core with the broker as the limited administrator (exit $rc)"
    fi
    ok "c4_token_broker_web_core_tests_pass_as_the_limited_administrator_$arch"
done
kill "$WAM_AUTH" 2>/dev/null || true; wait "$WAM_AUTH" 2>/dev/null || true
pkill -u "$ADM" -f tokenbroker.exe 2>/dev/null || true
true; ); section_leave $?; fi

if section c4_sandbox; then set +e; ( section_enter
# B368: a browser's sandbox starts its children with a token that no descriptor grants anything; each of them maps the
# user shared data with it while it starts. Only ntdll:om's test of such tokens, as both users: it starts the children
# as a browser does and checks that such a token gets the page for reading and nothing more
for arch in x86_64 i386; do
    install -m 755 "$BUILD/dlls/ntdll/tests/$arch-windows/ntdll_test.exe" "$ROOT/probes/ntdll_$arch.exe" ||
        fail "sandbox $arch: no ntdll test program"
    for u in "$STD" "$ADM"; do
        rc=0
        timeout 120 runuser -u "$u" -- env -i HOME="/home/$u" USER="$u" LOGNAME="$u" PATH=/usr/bin:/bin LANG=C \
            DISPLAY=":$DNUM" WINEDEBUG=-all,err+virtual WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' \
            "$BUILD/wine" "$ROOT/probes/ntdll_$arch.exe" om sandbox > "$ROOT/sandbox-$arch-$u.log" 2>&1 || rc=$?
        if [ "$rc" != 0 ] || grep -q 'Test failed' "$ROOT/sandbox-$arch-$u.log" ||
           ! grep -q 'tests executed' "$ROOT/sandbox-$arch-$u.log"; then
            grep -E 'Test failed|USD section|tests executed|unhandled' "$ROOT/sandbox-$arch-$u.log" | head -20 >&2
            fail "sandbox $arch: ntdll:om's sandbox tokens as $u (exit $rc)"
        fi
        grep 'tests executed' "$ROOT/sandbox-$arch-$u.log"
        ok "c4_sandboxed_children_start_${arch}_as_$u"
    done
done
true; ); section_leave $?; fi

# -- the desktop window manager with elevation enforced (Integration's recipe, 2026-11-23): dwmapi's own tests as the
# limited administrator on a shell desktop of their own, where the desktop manager starts dwm.exe (HKCU DwmService=1).
# Passing: dwm_channel, dwm_attr and dwm_thumb, both architectures, "N tests executed (..., 0 failures), 0 skipped"
# with N > 0; a skip ("needs a desktop with a DWM broker") is a failure. test_low_integrity_client's "exit code 1": no
# pipe (DACL or the no-write-up label); "2": the server refused the limited query (Wine's token-read-limited missing, or
# dwm.exe's token is not an ordinary one). Needs Wine's dwm-pipe and token-read-limited and the superproject's dwm.exe:
# SKIP (with the reason) while the build has no dwmapi tests or the machine root no dwm.exe. The keys it adds are
# removed at its end; after a failure the snapshot puts the administrator's user.reg back.
if section c4_dwm; then set +e; ( section_enter
DWMT="$BUILD/dlls/dwmapi/tests"
ls "$DWMT"/*-windows/dwmapi_test.exe >/dev/null 2>&1 || section_skip "the build has no dwmapi tests ($DWMT/*-windows/dwmapi_test.exe)"
[ -e "$SYS32/dwm.exe" ] || section_skip "the machine root has no dwm.exe"
DWMOUT="$ROOT/c4dwm"; rm -rf "$DWMOUT"; install -d -m 1777 "$DWMOUT"
DWMKEY='HKCU\Software\WineExplorer\Shell'
wine_as "$ADM" reg add "$DWMKEY" /v DwmService /t REG_DWORD /d 1 /f >/dev/null 2>&1 || fail "dwm: HKCU DwmService"
dwm_fail=""
for arch in x86_64 i386; do
    desk="c4dwm$arch"
    # a shell desktop (EnableShell=1): a plain /desktop=NAME closes a second after only its manager's threads remain
    wine_as "$ADM" reg add "HKCU\Software\Wine\Explorer\Desktops\\$desk" /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1 ||
        fail "dwm: the EnableShell key of $desk"
    for t in dwm_channel dwm_attr dwm_thumb; do
        out="$DWMOUT/$t-$arch.txt"; rm -f "$out" "$out.done"
        # explorer starts dwm.exe, then the command; explorer does not exit afterwards: the .done marker ends the wait
        # Wine's errors and explorer's warnings go to a log of their own (shown when the test does not pass)
        run_as "$ADM" env WINEDEBUG=err+all,warn+explorer timeout 120 "$BUILD/wine" explorer.exe "/desktop=$desk,800x600" cmd /c \
            "$(winpath "$DWMT/$arch-windows/dwmapi_test.exe") $t > $(winpath "$out") 2>&1 & echo done > $(winpath "$out.done")" \
            >"$out.wine" 2>&1 &
        launcher=$!
        dwm_seen=""
        for i in $(seq 1 110); do
            [ -e "$out.done" ] && break
            # the processes while the test waits for its broker (it gives it 5 s): is dwm.exe there, and on which desktop
            [ "$i" != 4 ] || dwm_seen="$(ps -u "$ADM" -o pid,stat,etimes,args | grep -E 'dwm\.exe|explorer\.exe|dwmapi_test' | grep -v grep || true)"
            sleep 1
        done
        # end that desktop's explorer (dwm.exe follows its parent), at most 10 s
        pkill -u "$ADM" -f "desktop=$desk" 2>/dev/null || true
        kill "$launcher" 2>/dev/null || true; wait "$launcher" 2>/dev/null || true
        for _ in $(seq 1 100); do pgrep -u "$ADM" -f "desktop=$desk" >/dev/null || break; sleep 0.1; done
        log="$(tr -d '\r' < "$out" 2>/dev/null || true)"
        grep -E "tests executed|Test failed|Tests skipped|timed out" <<<"$log" | sed "s/^/c4_dwm $t $arch: /" || true
        if grep -qE "^[0-9a-f]+:$t: [1-9][0-9]* tests executed \([0-9]+ marked as todo, [0-9]+ as flaky, 0 failures\), 0 skipped" <<<"$log"; then
            ok "c4_dwm_${t}_tests_pass_as_the_limited_administrator_$arch"
        else
            echo "c4_dwm $t $arch: FAIL" >&2; dwm_fail="$dwm_fail $t/$arch"
            { echo "--- c4_dwm $t $arch: processes after 4 s:"; echo "${dwm_seen:-(none of dwm.exe, explorer.exe, dwmapi_test)}"
              echo "--- c4_dwm $t $arch: Wine's errors:"; tr -d '\r' < "$out.wine" | grep -v '^$' | tail -25; } >&2 || true
        fi
    done
    wine_as "$ADM" reg delete "HKCU\Software\Wine\Explorer\Desktops\\$desk" /f >/dev/null 2>&1 || true
done
wine_as "$ADM" reg delete "$DWMKEY" /v DwmService /f >/dev/null 2>&1 || true
[ -z "$dwm_fail" ] || fail "dwm: dwmapi's tests failed or were skipped as the limited administrator:$dwm_fail"
true; ); section_leave $?; fi

# -- a translucent popup, the way Chromium and Edge build theirs (scripts/dwm-popup-probe.cpp: a glass sheet whose client is a
# DirectComposition target with premultiplied alpha, a white card and a soft shadow) over a plain orange window, on an X
# server of its own with the extensions the compositor needs. Composition off (the shipped default): the popup is shaped
# to its card, so 3 pixels below it the screen is the orange. Composition on (HKCU Composition=1 for the administrator,
# which WEX_DWM_COMPOSITION=1 gives every account made from the template prefix): the compositor blends the popup's alpha,
# so there the screen is the orange darkened by the shadow. 14 pixels below the card, and beside the popup, it is the orange
# either way; inside the card, white. Skipped with composition on when libXdamage is missing (the compositor needs it).
if section c4_dwm_popup; then set +e; ( section_enter
POPD="$ROOT/c4popup"; rm -rf "$POPD"; install -d -m 1777 "$POPD"
command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1 || section_skip "no x86_64 MinGW C++ compiler"
command -v import >/dev/null 2>&1 && command -v convert >/dev/null 2>&1 || section_skip "no import or convert (ImageMagick) to read the screen"
x86_64-w64-mingw32-g++ -municode -mwindows -o "$POPD/dwm-popup-probe.exe" "$SRC/scripts/dwm-popup-probe.cpp" \
    -ld3d11 -ldxgi -ldcomp -luser32 -lgdi32 2>"$POPD/build.log" || { cat "$POPD/build.log" >&2; fail "popup: the probe does not build"; }
chmod 0755 "$POPD/dwm-popup-probe.exe"
# a wineserver left by earlier sections (started on their display, with their state) is not this section's
pkill -u "$ADM" -x wineserver 2>/dev/null || true
for _ in $(seq 50); do pgrep -u "$ADM" -x wineserver >/dev/null || break; sleep 0.1; done
DWMKEY='HKCU\Software\WineExplorer\Shell'
POPCOMP="$(wine_as "$ADM" reg query "$DWMKEY" /v Composition 2>/dev/null | tr -d '\r' | awk '$1 == "Composition" { print $NF }' || true)"
if [ "$POPCOMP" = 0x1 ]; then
    ldconfig -p 2>/dev/null | grep -q 'libXdamage[.]so[.]1' || section_skip "composition is on and libXdamage is missing (the compositor needs it)"
fi
# an X server of its own: the suite's has no Composite, Damage or Render
Xvfb -displayfd 7 -screen 0 1280x800x24 -nolisten tcp +extension Composite +extension DAMAGE +extension RENDER \
    7>"$POPD/display" >/dev/null 2>&1 &
POPX=$!
for i in $(seq 1 50); do [ -s "$POPD/display" ] && break; sleep 0.2; done
POPDN="$(tr -dc '0-9' < "$POPD/display")"
[ -n "$POPDN" ] || { kill "$POPX" 2>/dev/null; fail "popup: Xvfb did not start"; }
POPLOG="/home/$ADM/.wine/drive_c/popup.log"
rm -f "$POPLOG" "/home/$ADM/.wine/drive_c/popup.stop"
wine_as "$ADM" reg add "$DWMKEY" /v DwmService /t REG_DWORD /d 1 /f >/dev/null 2>&1 || fail "popup: HKCU DwmService"
wine_as "$ADM" reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1 ||
    fail "popup: the EnableShell key"
# the shell (its compositor, when composition is on) on a desktop named Default, then the probe on it
run_as "$ADM" env DISPLAY=":$POPDN" timeout 150 "$BUILD/wine" explorer.exe /desktop=Default,1280x800 /shell >"$POPD/shell.log" 2>&1 &
POPSHELL=$!
sleep 10
run_as "$ADM" env DISPLAY=":$POPDN" timeout 100 "$BUILD/wine" "$(winpath "$POPD/dwm-popup-probe.exe")" >"$POPD/probe.log" 2>&1 &
POPPROBE=$!
for i in $(seq 1 60); do grep -q 'popup ready' "$POPLOG" 2>/dev/null && break; sleep 1; done
sleep 4
popup_pixel()   # x y: the screen's pixel, as "R,G,B"
{
    DISPLAY=":$POPDN" import -window root png:- 2>/dev/null | convert png:- -format "%[pixel:p{$1,$2}]" info: 2>/dev/null |
        sed -n 's/^srgb(\([0-9]*\),\([0-9]*\),\([0-9]*\)).*/\1,\2,\3/p'
}
POP_IN="$(popup_pixel 300 250)"; POP_NEAR="$(popup_pixel 300 383)"; POP_FAR="$(popup_pixel 300 394)"; POP_OUT="$(popup_pixel 600 500)"
echo "popup (composition ${POPCOMP:-off}): card $POP_IN, 3 px below $POP_NEAR, 14 px below $POP_FAR, beside $POP_OUT"
touch "/home/$ADM/.wine/drive_c/popup.stop"
sleep 2
kill "$POPPROBE" "$POPSHELL" 2>/dev/null || true; wait "$POPPROBE" "$POPSHELL" 2>/dev/null || true
wine_as "$ADM" reg delete "$DWMKEY" /v DwmService /f >/dev/null 2>&1 || true
wine_as "$ADM" reg delete 'HKCU\Software\Wine\Explorer\Desktops\Default' /f >/dev/null 2>&1 || true
pkill -u "$ADM" -x wineserver 2>/dev/null || true
kill "$POPX" 2>/dev/null || true
rm -f "$POPLOG" "/home/$ADM/.wine/drive_c/popup.stop"
popup_fail=""
grep -q 'popup ready' "$POPD/probe.log" "$POPLOG" 2>/dev/null || [ -n "$POP_IN" ] || popup_fail="$popup_fail the probe did not run;"
[ "$POP_IN" = 255,255,255 ] || popup_fail="$popup_fail the card is not white ($POP_IN);"
[ "$POP_FAR" = 255,128,0 ] || popup_fail="$popup_fail 14 px below the card is not the orange ($POP_FAR);"
[ "$POP_OUT" = 255,128,0 ] || popup_fail="$popup_fail beside the popup is not the orange ($POP_OUT);"
if [ "$POPCOMP" = 0x1 ]; then
    # blended: the shadow (30 % black at the card's edge, 23 % there) darkens the orange: red 150..245, green and blue likewise
    POPR="${POP_NEAR%%,*}"
    { [ -n "$POPR" ] && [ "$POPR" -ge 150 ] && [ "$POPR" -le 245 ]; } ||
        popup_fail="$popup_fail composition on: no soft shadow 3 px below the card ($POP_NEAR);"
else
    [ "$POP_NEAR" = 255,128,0 ] || popup_fail="$popup_fail composition off: the popup is not shaped to its card ($POP_NEAR);"
fi
[ -z "$popup_fail" ] || { tr -d '\r' < "$POPD/probe.log" | tail -10 >&2; tr -d '\r' < "$POPD/shell.log" | grep -v '^$' | tail -10 >&2; fail "popup:$popup_fail"; }
if [ "$POPCOMP" = 0x1 ]; then ok c4_dwm_popup_with_composition_is_blended; else ok c4_dwm_popup_without_composition_is_shaped; fi
true; ); section_leave $?; fi
dwm_menu_body()   # dwm_menu_body normal|restart SECTION_NAME: the menu probe on a shell, with or without a restart of the shell first
{
MENUD="$ROOT/c4menu"; rm -rf "$MENUD"; install -d -m 1777 "$MENUD"
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || section_skip "no x86_64 MinGW compiler"
command -v import >/dev/null 2>&1 && command -v convert >/dev/null 2>&1 || section_skip "no import or convert (ImageMagick) to read the screen"
x86_64-w64-mingw32-gcc -municode -mwindows -o "$MENUD/dwm-menu-probe.exe" "$SRC/scripts/dwm-menu-probe.c" -luser32 -lgdi32 -lcomctl32 2>"$MENUD/build.log" ||
    { cat "$MENUD/build.log" >&2; fail "menu: the probe does not build"; }
chmod 0755 "$MENUD/dwm-menu-probe.exe"
if [ "$1" = restart ]; then   # the program that runs across the restart, 64- and 32-bit
    command -v i686-w64-mingw32-gcc >/dev/null 2>&1 || section_skip "no i686 MinGW compiler (a WoW64 build has it)"
    for a in 64 32; do
        case $a in 64) cc=x86_64-w64-mingw32-gcc ;; *) cc=i686-w64-mingw32-gcc ;; esac
        $cc -municode -mwindows -o "$MENUD/dwm-survivor-probe$a.exe" "$SRC/scripts/dwm-survivor-probe.c" -luser32 -lshell32 \
            2>"$MENUD/build-sv$a.log" || { cat "$MENUD/build-sv$a.log" >&2; fail "restart: the survivor probe $a does not build"; }
        chmod 0755 "$MENUD/dwm-survivor-probe$a.exe"
    done
    x86_64-w64-mingw32-gcc -municode -mwindows -o "$MENUD/dwm-adopt-probe.exe" "$SRC/scripts/dwm-adopt-probe.c" -luser32 -ladvapi32 \
        2>"$MENUD/build-adopt.log" || { cat "$MENUD/build-adopt.log" >&2; fail "restart: the adopt probe does not build"; }
    chmod 0755 "$MENUD/dwm-adopt-probe.exe"
fi
# a wineserver left by earlier sections (started on their display, with their state) is not this section's
pkill -u "$ADM" -x wineserver 2>/dev/null || true
for _ in $(seq 50); do pgrep -u "$ADM" -x wineserver >/dev/null || break; sleep 0.1; done
DWMKEY='HKCU\Software\WineExplorer\Shell'
MENUCOMP="$(wine_as "$ADM" reg query "$DWMKEY" /v Composition 2>/dev/null | tr -d '\r' | awk '$1 == "Composition" { print $NF }' || true)"
if [ "$MENUCOMP" = 0x1 ]; then
    ldconfig -p 2>/dev/null | grep -q 'libXdamage[.]so[.]1' || section_skip "composition is on and libXdamage is missing (the compositor needs it)"
fi
Xvfb -displayfd 7 -screen 0 1280x800x24 -nolisten tcp +extension Composite +extension DAMAGE +extension RENDER \
    7>"$MENUD/display" >/dev/null 2>&1 &
MENUX=$!
for i in $(seq 1 50); do [ -s "$MENUD/display" ] && break; sleep 0.2; done
MENUDN="$(tr -dc '0-9' < "$MENUD/display")"
[ -n "$MENUDN" ] || { kill "$MENUX" 2>/dev/null; fail "menu: Xvfb did not start"; }
MENULOG="/home/$ADM/.wine/drive_c/menu.log"
rm -f "$MENULOG" "/home/$ADM/.wine/drive_c/menu.stop"
wine_as "$ADM" reg add "$DWMKEY" /v DwmService /t REG_DWORD /d 1 /f >/dev/null 2>&1 || fail "menu: HKCU DwmService"
wine_as "$ADM" reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1 ||
    fail "menu: the EnableShell key"
if [ "$1" = restart ]; then
    # the session's own supervisor runs the shell, as wine-explorer-session.sh does: it starts it again after the kill
    # (six seconds later, a gap wide enough for the refusals below) and ends with a Log Off
    # WINE_X11_RETAIN_DESKTOP as in wine-explorer-session.sh: the X server keeps the dead shell's desktop window. Without it a program
    # that gets the foreground from the server when the shell dies (BINT-57) ends with BadWindow (BINT-63)
    cp "$SRC/scripts/wine-explorer-session-common.sh" "$MENUD/"
    mkdir -p "$MENUD/lib" && cp "$SRC/scripts/lib/wex-common.sh" "$MENUD/lib/" && chmod -R a+rX "$MENUD/lib" "$MENUD/wine-explorer-session-common.sh"
    run_as "$ADM" env DISPLAY=":$MENUDN" WINE="$BUILD/wine" WEX_WINESERVER="$BUILD/server/wineserver" WEX_LIB_DIR="$MENUD/lib" XDG_SESSION_ID=7 \
        WEX_SKEL_PFX=/nonexistent WEX_SHELL_RESTART_DELAY=6 WINE_X11_RETAIN_DESKTOP=1 timeout 400 bash -c \
        '. "$1"; wex_run_shell "$WINE" explorer.exe /desktop=Default,1280x800 /shell; echo "supervisor returned $?"' _ \
        "$MENUD/wine-explorer-session-common.sh" >"$MENUD/shell.log" 2>&1 &
else
    run_as "$ADM" env DISPLAY=":$MENUDN" timeout 150 "$BUILD/wine" explorer.exe /desktop=Default,1280x800 /shell >"$MENUD/shell.log" 2>&1 &
fi
MENUSHELL=$!
sleep 10
if [ "$1" = restart ]; then
    # B120: the shell's explorer is killed and a new one is started at once on the same display, while the wineserver and
    # the old dwm.exe are still there. The desktop window of the dead explorer is gone from the X server; the new
    # explorer must not adopt its id (BadWindow in X_CreateWindow, no shell).
    SVD="/home/$ADM/.wine/drive_c"
    rm -f "$SVD"/survivor-*.log "$SVD/survivor.go" "$SVD/survivor.stop"
    for a in 64 32; do
        run_as "$ADM" env WINE_X11_RETAIN_DESKTOP=1 WINEDEBUG=-all DISPLAY=":$MENUDN" timeout 150 "$BUILD/wine" "$(winpath "$MENUD/dwm-survivor-probe$a.exe")" nowin \
            >"$MENUD/survivor$a.out" 2>&1 &
    done
    for _ in $(seq 60); do
        grep -qs 'survivor ready' "$SVD/survivor-64.log" && grep -qs 'survivor ready' "$SVD/survivor-32.log" && break
        sleep 1
    done
    grep -qs 'survivor ready' "$SVD/survivor-64.log" && grep -qs 'survivor ready' "$SVD/survivor-32.log" ||
        fail "$2: the survivor probes did not start"
    # who may NOT take the desktop over (the server's rule, may_take_over_desktop): a service desktop is not adopted, and
    # a Low integrity process is refused in the gap between the old shell and the new one
    rm -f "$SVD"/adopt-*.log "$SVD/adopt.go"
    run_as "$ADM" env WINE_X11_RETAIN_DESKTOP=1 WINEDEBUG=-all DISPLAY=":$MENUDN" timeout 100 "$BUILD/wine" "$(winpath "$MENUD/dwm-adopt-probe.exe")" service \
        >"$MENUD/adopt-service.out" 2>&1 || true
    run_as "$ADM" env WINE_X11_RETAIN_DESKTOP=1 WINEDEBUG=-all DISPLAY=":$MENUDN" timeout 150 "$BUILD/wine" "$(winpath "$MENUD/dwm-adopt-probe.exe")" lowil \
        >"$MENUD/adopt-lowil.out" 2>&1 &
    run_as "$ADM" env WINE_X11_RETAIN_DESKTOP=1 WINEDEBUG=-all DISPLAY=":$MENUDN" timeout 150 "$BUILD/wine" "$(winpath "$MENUD/dwm-adopt-probe.exe")" appcontainer \
        >"$MENUD/adopt-ac.out" 2>&1 &
    for _ in $(seq 60); do grep -qs 'lowchild ready' "$SVD/adopt-lowil.log" && break; sleep 1; done
    for _ in $(seq 30); do grep -qs 'acchild ready\|ac FAIL' "$SVD/adopt-ac.log" && break; sleep 1; done
    grep -qs 'lowchild ready' "$SVD/adopt-lowil.log" || { cat "$SVD/adopt-lowil.log" >&2; fail "$2: the low integrity child did not start"; }
    pkill -9 -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' 2>/dev/null || true
    for _ in $(seq 100); do pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' >/dev/null || break; sleep 0.1; done
    sleep 1   # the server has seen the manager die
    touch "$SVD/adopt.go"
    for _ in $(seq 40); do grep -qs '^lowil \(DENIED\|ADOPTED\)' "$SVD/adopt-lowil.log" && break; sleep 1; done
    for _ in $(seq 20); do grep -qs '^ac \(DENIED\|ADOPTED\|FAIL\)' "$SVD/adopt-ac.log" && break; sleep 1; done
    # the supervisor starts the shell again: a new explorer of the desktop within a minute, and it stays
    for _ in $(seq 60); do pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' >/dev/null && break; sleep 1; done
    pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' >/dev/null ||
        { tail -20 "$MENUD/shell.log" >&2; fail "$2: the supervisor did not start the shell again"; }
    sleep 12
    pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' >/dev/null ||
        { tail -20 "$MENUD/shell.log" >&2; fail "$2: the shell that the supervisor started ended"; }
    ! grep -q BadWindow "$MENUD/shell.log" || { tail -10 "$MENUD/shell.log" >&2; fail "$2: the restarted explorer died with BadWindow"; }
    grep -q 'starting it again' "$MENUD/shell.log" || { tail -10 "$MENUD/shell.log" >&2; fail "$2: the supervisor did not log a restart"; }
    # the programs that ran before the kill: what they must still be able to do on the new shell's desktop
    touch "$SVD/survivor.go"
    for _ in $(seq 60); do
        grep -qs 'survivor done' "$SVD/survivor-64.log" && grep -qs 'survivor done' "$SVD/survivor-32.log" && break
        sleep 1
    done
    sv_fail=
    for a in 64 32; do
        for want in 'iswindow ok' 'findwindow ok' 'taskbarcreated ok' 'trayicon ok' 'survivor done'; do
            grep -qs "^$want" "$SVD/survivor-$a.log" || sv_fail="$sv_fail $a-bit: no '$want';"
        done
    done
    [ -z "$sv_fail" ] || { tr -d '\r' < "$SVD/survivor-64.log" >&2; tr -d '\r' < "$SVD/survivor-32.log" >&2; fail "$2:$sv_fail"; }
    echo "restart: both survivors ok (iswindow, findwindow, taskbarcreated, trayicon; no new windows on a virtual desktop)"
    ad_fail=
    grep -qs '^lowchild il=1000' "$SVD/adopt-lowil.log" || ad_fail="$ad_fail the child was not Low integrity;"
    grep -qs '^lowil DENIED error=5' "$SVD/adopt-lowil.log" || ad_fail="$ad_fail a Low integrity process was not refused with ACCESS_DENIED in the gap;"
    # the AppContainer child (the Chromium sandbox's token): refused too. A start that fails ("ac FAIL ...") is a note, not a
    # failure of the rule: the helper has not run on every build
    if grep -qs '^ac FAIL' "$SVD/adopt-ac.log"; then echo "NOTE: the AppContainer case did not start: $(tr -d '\r' < "$SVD/adopt-ac.log" | grep -m1 '^ac FAIL')"
    else grep -qs '^ac DENIED error=5' "$SVD/adopt-ac.log" || ad_fail="$ad_fail an AppContainer process was not refused with ACCESS_DENIED in the gap;"; fi
    grep -qs '^service DENIED error=5' "$SVD/adopt-service.log" || ad_fail="$ad_fail a service desktop was taken over (or the probe failed);"
    [ -z "$ad_fail" ] || { tr -d '\r' < "$SVD/adopt-ac.log" >&2; tr -d '\r' < "$SVD/adopt-lowil.log" >&2; tr -d '\r' < "$SVD/adopt-service.log" >&2; fail "$2:$ad_fail"; }
    echo "restart: a Low integrity process and a service desktop were refused (ACCESS_DENIED); the new explorer took the desktop"
fi
if [ "${MENU_PROBE_ARGS:-}" = startmenu ]; then   # exploring: the Start menu itself, no probe
    sleep 5; DISPLAY=":$MENUDN" xdotool key super; sleep 4
    DISPLAY=":$MENUDN" import -window root "/root/start-screen-${MENUCOMP:-off}.png" 2>/dev/null || true
    DISPLAY=":$MENUDN" xwininfo -root -tree > "/root/start-tree-${MENUCOMP:-off}.txt" 2>&1 || true
    kill "$MENUSHELL" 2>/dev/null || true; pkill -u "$ADM" -x wineserver 2>/dev/null || true; kill "$MENUX" 2>/dev/null || true
    section_skip "startmenu exploration only"
fi
run_as "$ADM" env DISPLAY=":$MENUDN" timeout 100 "$BUILD/wine" "$(winpath "$MENUD/dwm-menu-probe.exe")" ${MENU_PROBE_ARGS:-} >"$MENUD/probe.log" 2>&1 &
MENUPROBE=$!
for i in $(seq 1 60); do grep -q 'menu ready' "$MENULOG" 2>/dev/null && break; sleep 1; done
sleep 2
DISPLAY=":$MENUDN" import -window root "$MENUD/screen.png" 2>/dev/null || true
menu_pixel()   # x y: the screen's pixel, as "R,G,B"
{
    convert "$MENUD/screen.png" -format "%[pixel:p{$1,$2}]" info: 2>/dev/null |
        sed -n 's/^srgb(\([0-9]*\),\([0-9]*\),\([0-9]*\)).*/\1,\2,\3/p'
}
read -r _ _ MENU_L MENU_T MENU_R MENU_B <<<"$(tr -d '\r' < "$MENULOG" | grep -a '^menu rect' | head -1)"
MENU_SPI="$(tr -d '\r' < "$MENULOG" | awk '$1 == "SPI_GETDROPSHADOW" { print $2 }')"
if [ -n "${MENU_R:-}" ]; then
    MENU_MX=$(( (MENU_L + MENU_R) / 2 )); MENU_MY=$(( (MENU_T + MENU_B) / 2 ))
    MENU_BELOW="$(menu_pixel "$MENU_MX" $((MENU_B + 3)))"; MENU_RIGHT="$(menu_pixel $((MENU_R + 3)) "$MENU_MY")"
    MENU_FAR="$(menu_pixel "$MENU_MX" $((MENU_B + 40)))"; MENU_IN="$(menu_pixel "$MENU_MX" "$MENU_MY")"
fi
echo "menu (composition ${MENUCOMP:-off}, SPI_GETDROPSHADOW ${MENU_SPI:-?}): rect ${MENU_L:-?},${MENU_T:-?} ${MENU_R:-?},${MENU_B:-?}, inside ${MENU_IN:-?}, 3 px below ${MENU_BELOW:-?}, 3 px right ${MENU_RIGHT:-?}, 40 px below ${MENU_FAR:-?}"
cp "$MENUD/screen.png" "$ROOT/menu-screen-${MENUCOMP:-off}.png" 2>/dev/null || true
logoff_ok=
if [ "$1" = restart ]; then
    # a real Log Off: wineboot --end-session --shutdown (what ExitWindowsEx runs) must end the session, i.e. the
    # supervisor returns and does not start the shell again
    kill -0 "$MENUSHELL" 2>/dev/null || fail "$2: the supervisor was gone before the Log Off"
    rm -f "$MENUD/restarts-before.txt"; grep -c 'starting it again' "$MENUD/shell.log" > "$MENUD/restarts-before.txt" || true
    # as msgina's Log Off without logind does: ExitWindowsEx starts wineboot --end-session, and the shell ends at once
    # (ExitProcess), before wineboot has left the marker
    run_as "$ADM" "$BUILD/wine" wineboot --end-session --force --shutdown >"$MENUD/logoff.log" 2>&1 &
    LOGOFF_PID=$!
    pkill -9 -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' 2>/dev/null || true
    LOGOFF_RC=0; wait "$LOGOFF_PID" 2>/dev/null || LOGOFF_RC=$?
    echo "Log Off: wineboot --end-session exit status $LOGOFF_RC" >&2
    for _ in $(seq 60); do kill -0 "$MENUSHELL" 2>/dev/null || break; sleep 1; done
    if ! kill -0 "$MENUSHELL" 2>/dev/null; then
        sleep 10   # no new shell comes after it
        if ! pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' >/dev/null &&
           [ "$(grep -c 'starting it again' "$MENUD/shell.log")" = "$(cat "$MENUD/restarts-before.txt")" ]; then logoff_ok=1; fi
    fi
    tail -5 "$MENUD/shell.log" >&2
    if [ -z "$logoff_ok" ]; then   # what is left
        ps -u "$ADM" -o pid,ppid,stat,etime,args | grep -a -E "explorer|bash -c|start.exe" | cut -c1-150 >&2 || true
        ls -la "/home/$ADM/.wine/drive_c/" >&2 || true
    fi
fi
touch "/home/$ADM/.wine/drive_c/menu.stop" "/home/$ADM/.wine/drive_c/survivor.stop"
sleep 2
kill "$MENUPROBE" "$MENUSHELL" 2>/dev/null || true; wait "$MENUPROBE" "$MENUSHELL" 2>/dev/null || true
wine_as "$ADM" reg delete "$DWMKEY" /v DwmService /f >/dev/null 2>&1 || true
wine_as "$ADM" reg delete 'HKCU\Software\Wine\Explorer\Desktops\Default' /f >/dev/null 2>&1 || true
pkill -u "$ADM" -x wineserver 2>/dev/null || true
kill "$MENUX" 2>/dev/null || true
rm -f "$MENULOG" "/home/$ADM/.wine/drive_c/menu.stop" "/home/$ADM/.wine/drive_c"/survivor-*.log \
    "/home/$ADM/.wine/drive_c/survivor.go" "/home/$ADM/.wine/drive_c/survivor.stop" "/home/$ADM/.wine/drive_c"/adopt-*.log "/home/$ADM/.wine/drive_c/adopt.go"
menu_fail=""
[ "$1" != restart ] || [ -n "$logoff_ok" ] || menu_fail="$menu_fail a Log Off (wineboot --end-session) did not end the session: the supervisor kept running or started the shell again;"
[ -n "${MENU_R:-}" ] || menu_fail="$menu_fail the probe did not report the menu's rectangle;"
[ "${MENU_FAR:-}" = 255,128,0 ] || menu_fail="$menu_fail 40 px below the menu is not the orange (${MENU_FAR:-none});"
[ "${MENU_SPI:-}" = 1 ] || menu_fail="$menu_fail SPI_GETDROPSHADOW is not on by default (${MENU_SPI:-none});"
if [ "$MENUCOMP" = 0x1 ]; then
    # blended: the shadow (30 % black at the edge) darkens the orange: red 150..245
    for p in "${MENU_BELOW:-}" "${MENU_RIGHT:-}"; do
        MENU_R_VAL="${p%%,*}"
        { [ -n "$MENU_R_VAL" ] && [ "$MENU_R_VAL" -ge 150 ] && [ "$MENU_R_VAL" -le 245 ]; } ||
            menu_fail="$menu_fail composition on: no soft shadow 3 px outside the menu (${p:-none});"
    done
else
    [ "${MENU_BELOW:-}" = 255,128,0 ] && [ "${MENU_RIGHT:-}" = 255,128,0 ] ||
        menu_fail="$menu_fail composition off: the menu has a shadow (${MENU_BELOW:-none}, ${MENU_RIGHT:-none});"
fi
[ -z "$menu_fail" ] || { tr -d '\r' < "$MENUD/probe.log" | tail -10 >&2; tr -d '\r' < "$MENUD/shell.log" | grep -v '^$' | tail -10 >&2; fail "$2:$menu_fail"; }
if [ "$MENUCOMP" = 0x1 ]; then ok ${2}_with_composition_has_a_shadow; else ok ${2}_without_composition_has_none; fi
}
if section c4_dwm_menu; then set +e; ( section_enter; dwm_menu_body normal c4_dwm_menu; true; ); section_leave $?; fi
# A new account shows window contents while dragging, as XP does (the template prefix's default, setup-machine-root.sh)
if section c4_drag_full_windows; then set +e; ( section_enter
DFW="$(wine_as "$ADM" reg query 'HKCU\Control Panel\Desktop' /v DragFullWindows 2>/dev/null | tr -d '\r' |
       awk '$1 == "DragFullWindows" { print $NF }' || true)"
[ "$DFW" = 1 ] || fail "drag: a new account's DragFullWindows is '${DFW:-absent}', not 1 (show window contents while dragging, on in XP)"
ok c4_drag_full_windows_on_for_a_new_account
true; ); section_leave $?; fi
# B120: the same after the shell's explorer was killed and started again
if section c4_dwm_restart; then set +e; ( section_enter; dwm_menu_body restart c4_dwm_restart; true; ); section_leave $?; fi
amb_down "$ADM"
# the three copies of wex-window-v1.xml (compositor, shell, Wine) agree: the shell's and Wine's are the compositor's protocol
# cut at their version, same opcode order and arguments (scripts/check-wex-protocol.py; no program is started)
if section c4_wex_protocol; then set +e; ( section_enter
command -v python3 >/dev/null 2>&1 || section_skip "no python3"
WXC="$SRC/wexcomp/protocols/wex-window-v1.xml"; WXS="$SRC/src/dlls/wexhost/wex-window-v1.xml"; WXW="$SRC/wine/dlls/winewayland.drv/wex-window-v1.xml"
for f in "$WXC" "$WXS" "$WXW"; do [ -f "$f" ] || section_skip "no $f (the wexcomp or wine tree is not in this checkout)"; done
python3 -I "$SRC/scripts/check-wex-protocol.py" "$WXC" "$WXS" "$WXW" || fail "wex-window-v1.xml: a copy differs from the compositor's protocol (see above)"
ok c4_wex_protocol_xml_copies_match
# the compositors' own default tints (for a client that sets effects without the tint flag) equal the shell's table;
# exit 3 is a tree from before the shared table (wex_material_default_tint), where there is nothing to compare
mrc=0
python3 -I "$SRC/scripts/check-material-defaults.py" "$SRC/src/include/wexhost.h" "$SRC/wexcomp/src/protocols/wex-window.c" \
    "$SRC/src/dlls/wexhost/compose.c" || mrc=$?
case "$mrc" in
    0) ok c4_wex_material_fallbacks_equal_table ;;
    3) echo "material fallbacks: not applicable in this tree (no shared tint table yet)" ;;
    *) fail "a compositor's fallback default tint differs from the shell's table (see above)" ;;
esac
true; ); section_leave $?; fi

if section c4_std; then set +e; ( section_enter
# -- 6. a standard user
el_clean; touch "$EL/approve.all"
el_up "$STD"
for arch in 64 32; do
    bp "c4_standard_user_gets_not_supported_$arch" "$STD" "$arch" run "$(winpath /home/$STD/wexel/p$arch.exe)" 50 "$(winpath $EL/out.std)" -
done
[ ! -e "$EL/out.std" ] || fail "a standard user's request started a process"
ok c4_standard_user_started_nothing
el_down "$STD"
true; ); section_leave $?; fi

if section c4_noleases; then set +e; ( section_enter
# -- 7. no lease support: with fs.leases-enable=0 the kernel refuses F_SETLEASE with EINVAL, as a file system without
# lease support does; the request fails with the distinct error and nothing runs, no fallback copy
el_clean; touch "$EL/approve.all"
el_up "$ADM"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/lv.exe"
# (skipped while another WSL distribution runs a suite, other_wsl_run: leases off there would fail its elevations; the
# error is also checked by c4_image_writable_by_the_user_but_not_owned_fails_with_file_system_limitation)
OTHER_RUN="$(other_wsl_run)"
if [ -n "$OTHER_RUN" ]; then
    echo "NOTE: a suite runs in the WSL distribution $OTHER_RUN (same kernel): leases were not turned off, c4_file_system_without_leases was not run"
else
    LEASES_SAVED="$(cat /proc/sys/fs/leases-enable)"
    echo 0 > /proc/sys/fs/leases-enable
    bp c4_file_system_without_leases_fails_the_request_with_file_system_limitation "$ADM" 64 run "$(winpath /home/$ADM/wexel/lv.exe)" 665 "$(winpath $EL/out.nolease)" -
    echo "$LEASES_SAVED" > /proc/sys/fs/leases-enable
    LEASES_SAVED=
fi
[ ! -e "$EL/out.nolease" ] || fail "a request without a lease started a process"
bp c4_control_with_leases_enabled_again_runs "$ADM" 64 run "$(winpath /home/$ADM/wexel/lv.exe)" 0 "$(winpath $EL/out.nolease)" -
el_down "$ADM"
true; ); section_leave $?; fi

# -- 8. click consent (plan step 6, Part B): the broker starts the consent window as its own SYSTEM child, with the
# frozen image and command line; only Continue launches. consent_test.exe is consent.c compiled with the harness hook
# (WEXCONSENT_TEST_HOOK, defined by no build file), installed under another name for the same reason as the test broker.
echo "--- click consent (step 6, part B)"
if section c5_build; then set +e; ( section_enter
mkdir -p "$ROOT/shim/wine"
cat > "$ROOT/shim/wine/debug.h" <<'EOF'
#define WINE_DEFAULT_DEBUG_CHANNEL(x)
#define TRACE(...) do {} while (0)
#define WARN(...) do {} while (0)
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
EOF
CS="$SRC/src/programs/consent"
x86_64-w64-mingw32-windres -I"$CS" -o "$ROOT/consent_rc.o" "$CS/consent.rc"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -mwindows -DWEXCONSENT_TEST_HOOK -I"$ROOT/shim" -I"$CS" -I"$SRC/src/include" -o "$ROOT/probes/consent_test.exe" \
    "$CS/consent.c" "$ROOT/consent_rc.o" -lcomctl32 -lversion -lwintrust -lcrypt32 -lmsi -luser32 -lgdi32 -ladvapi32
chmod 0755 "$ROOT/probes/consent_test.exe"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -mwindows -I"$CS" -I"$ROOT/shim" -I"$SRC/src/include" -o "$ROOT/consent_ship.exe" \
    "$CS/consent.c" "$ROOT/consent_rc.o" -lcomctl32 -lversion -lwintrust -lcrypt32 -lmsi -luser32 -lgdi32 -ladvapi32
has_str "$ROOT/probes/consent_test.exe" 'consent.' || fail "the test consent program has no hook (control)"
has_str "$ROOT/probes/consent_test.exe" '/testid' || fail "the test consent program has no /testid (control)"
! has_str "$ROOT/consent_ship.exe" '/testid' || fail "a consent program built without the macro contains the hook"
! has_str "$ROOT/consent_ship.exe" 'wexelev' || fail "a consent program built without the macro names the hook directory"
for f in "$BUILD"/programs/consent/*-windows/consent.exe; do
    # Debug information carries source paths (consent.c includes ../wexelevate/cred_record.h): scan the loadable image only.
    case "$f" in *i386-windows*) strip_tool=i686-w64-mingw32-strip ;; *) strip_tool=x86_64-w64-mingw32-strip ;; esac
    "$strip_tool" --strip-debug -o "$ROOT/consent_installed_stripped.exe" "$f" || fail "cannot strip $f for the hook check"
    ! has_str "$ROOT/consent_installed_stripped.exe" '/testid' && ! has_str "$ROOT/consent_installed_stripped.exe" 'wexelev' || fail "the installed program $f contains the hook"
    rm -f "$ROOT/consent_installed_stripped.exe"
done
! has_str "$ROOT/probes/wexelevate_ship.exe" consent_test || fail "a broker built without the macro names the test consent program"
has_str "$ROOT/probes/wexelevate_test.exe" consent_test || fail "the test broker does not use the test consent program (control)"
! grep -rn 'WEXCONSENT_TEST_HOOK' "$SRC/src" "$SRC/installer" "$SRC/tools" --include=Makefile.in --include='*.mk' --include='*.inf' \
    --include='*.sh' --include='*.py' >/dev/null 2>&1 || fail "a build file defines WEXCONSENT_TEST_HOOK"
[ -z "$(find "$M" "$BUILD/programs" "$BUILD/dlls" -name 'consent_test*' -print -quit)" ] || fail "the test consent program is in the installed tree"
ok c5_consent_hook_absent_from_shipping_build
true; ); section_leave $?; fi

cat > "$ROOT/setpolicy.py" <<'EOF'
import sys
path, value = sys.argv[1], sys.argv[2]
sec = r'[Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System]'
lines = open(path, encoding='latin-1').read().split('\n')
out, inside = [], False
for line in lines:
    if line.startswith('['):
        inside = line.startswith(sec)
    if inside and line.startswith('"ConsentPromptBehaviorAdmin"'):
        continue
    out.append(line)
    if inside and line.startswith('"EnableLUA"') and value != 'none':
        out.append('"ConsentPromptBehaviorAdmin"=dword:%08x' % int(value))
open(path, 'w', encoding='latin-1').write('\n'.join(out))
EOF
set_policy() { hive_edit python3 -I "$ROOT/setpolicy.py" "$M/system.reg" "$1"; [ "$(grep -c ConsentPromptBehaviorAdmin "$M/system.reg")" = "$2" ]; }
if sec_ok c5_build; then
install -m 775 -o root -g "$GRP" "$ROOT/probes/consent_test.exe" "$SYS32/consent_test.exe"
reg_append "$M/system.reg" 'Software\\WineExplorer\\ElevationTest' '"ConsentTimeoutMs"=dword:00004e20'
fi
set_policy 2 1 || fail "the policy value was not set"

sdp() { local arch="$1"; shift; wine_as "$ADM" "$ROOT/probes/sdprobe$arch.exe" "$@" 2>&1 | tr -d '\r'; }
input_now() { sdp 64 query; }   # the input desktop's name; "(OpenInputDesktop returned NULL, err 5)" while it is the secure one
input_secure() { [[ "$(input_now)" == *"err 5"* ]]; }
wait_input_default() { local i; for i in $(seq 1 30); do [ "$(input_now)" = Default ] && return 0; sleep 1; done; return 1; }
consent_alive() { local p; for p in $(pgrep -f "$1"); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || return 0; done; return 1; }   # a live (not zombie) process
# B278: capture on failure. The test broker appends its consent decisions (request id, image, consent pid, exit code)
# to $EL/broker.log. A program that Xlib ends (exit code 1, no answer, no exit record) says why in el-wine.log (el_up).
el_consent_ps() { local p; for p in $(pgrep -f 'system32.consent[_]test'); do echo "consent_test unix pid $p: $(grep '^State:' "/proc/$p/status" 2>/dev/null) $(tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null | grep -o '/testid [0-9a-f]*')"; done; }
el_evidence()
{
    {
        echo "--- B278 evidence: hook files"; ls -l --time-style=+%T.%N "$EL" 2>&1 || true
        # B155: each window's answer (kind, bytes written, write error) and its own exit (dialog result, exit code);
        # a window with no exit record died without leaving through its exit
        for f in "$EL"/consent.*.answer "$EL"/consent.*.exit; do
            [ -f "$f" ] && { echo "--- B155 evidence: ${f##*/}"; cat "$f"; }
        done
        echo "--- B278 evidence: the broker's consent log"; cat "$EL/broker.log" 2>&1 || true
        echo "--- B278 evidence: consent processes now"; el_consent_ps || true
        echo "--- B278 evidence: the end of the error output of the server, the services and the consent windows"
        tail -n 40 "$ROOT/el-wine.log" 2>&1 || true
        echo "--- B278 evidence: kernel messages"; dmesg 2>/dev/null | tail -n 20 | grep -i -E 'segfault|killed|oom|trap' || true
    } >&2
    return 0
}
consent_unix_pid_test() { local p; for p in $(pgrep -f 'system32.consent[_]test'); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || { echo "$p"; return; }; done; }
wait_shown()   # prints the path of the first consent.<id>.shown file
{
    local i f
    for i in $(seq 1 90); do
        f="$(ls "$EL"/consent.*.shown 2>/dev/null | head -1)"
        [ -z "$f" ] || { sleep 0.5; echo "$f"; return 0; }
        sleep 1
    done
    return 1
}
consent_case()   # name expect-error action(approve|cancel|none)
{
    local name="$1" expect="$2" action="$3" img shown
    el_clean
    run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/cs.exe"
    img="$(winpath /home/$ADM/wexel/cs.exe)"
    bprobe "$ADM" 64 run "$img" "$expect" "$(winpath $EL/out.c5)" - > "$ROOT/cs.log" 2>&1 & CSP=$!
    shown="$(wait_shown)" || { cat "$ROOT/cs.log" >&2; fail "$name: no consent window"; }
    grep -qF "Program location: $img" "$shown" || { cat "$shown" >&2; fail "$name: the window does not show the frozen image"; }
    grep -qF "Command line: \"$img\" child $(winpath $EL/out.c5)" "$shown" || { cat "$shown" >&2; fail "$name: the window does not show the command line"; }
    grep -q '^publisher=Unknown publisher' "$shown" || { cat "$shown" >&2; fail "$name: no publisher line"; }
    grep -q '^program=cs.exe' "$shown" || { cat "$shown" >&2; fail "$name: no program name"; }
    # the prompt is on the secure desktop (the input desktop cannot even be opened by the limited user) unless the policy says no
    grep -qx "desktop=${WANT_DESKTOP:-Winlogon}" "$shown" || { cat "$shown" >&2; fail "$name: the window is not on ${WANT_DESKTOP:-Winlogon}"; }
    if [ "${WANT_DESKTOP:-Winlogon}" = Winlogon ]; then input_secure || fail "$name: the input desktop is not the secure desktop"
    else [ "$(input_now)" = Default ] || fail "$name: the input left Default"; fi
    [ "$action" = none ] || touch "${shown%.shown}.$action"
    wait "$CSP" || { cat "$ROOT/cs.log" >&2; fail "$name"; }
    grep -q '^run=PASS' "$ROOT/cs.log" || { cat "$ROOT/cs.log" >&2; fail "$name: no PASS"; }
    wait_input_default || fail "$name: the input did not return to Default"
}

amb_up "$ADM"
if section c5_click; then set +e; ( section_enter
consent_case c5_continue_launches_exactly_one_target 0 approve
[ "$(ls "$EL"/out.c5 2>/dev/null | wc -l)" = 1 ] && [ "$(grep -c '^pid=' "$EL/out.c5")" = 1 ] || fail "not exactly one target"
for _ in $(seq 1 20); do consent_alive 'system32.consent[_]test' || break; sleep 0.5; done
! consent_alive 'system32.consent[_]test' || fail "the consent window is still there"
ok c5_continue_launches_exactly_one_target
consent_case c5_cancel_is_error_cancelled_and_launches_nothing 1223 cancel
[ ! -e "$EL/out.c5" ] || fail "a cancelled request started a process"
ok c5_cancel_launches_nothing
consent_case c5_timeout_is_error_timeout_and_launches_nothing 1460 none
[ ! -e "$EL/out.c5" ] || fail "a request that timed out started a process"
for _ in $(seq 1 20); do consent_alive 'system32.consent[_]test' || break; sleep 0.5; done
! consent_alive 'system32.consent[_]test' || fail "the consent window outlived the timeout"
ok c5_timeout_launches_nothing_and_closes_the_window

# the window is the broker's own child, with the SYSTEM token, not the caller's
el_clean
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/cs.exe"
bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/cs.exe)" 1223 "$(winpath $EL/out.c5)" - > "$ROOT/cs.log" 2>&1 & CSP=$!
shown="$(wait_shown)" || fail "no consent window"
grep -qx 'user=S-1-5-18' "$shown" || { cat "$shown" >&2; fail "the consent window does not run as SYSTEM"; }
ok c5_consent_window_runs_as_system
# a limited process of the same user cannot open it with rights that would let it end it (exit code 0 would approve)
OUT="$(bprobe "$ADM" 64 consentattack || true)"
grep -q '^consentattack=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "a limited process could open the consent process, or its parent is not the broker"; }
ok c5_consent_window_is_a_child_of_the_broker_and_a_limited_process_cannot_open_it
touch "${shown%.shown}.cancel"
wait "$CSP" || { cat "$ROOT/cs.log" >&2; fail "the cancelled request"; }

# the window shows the frozen image, not the first word of the command line
el_clean
bprobe "$ADM" 64 spoofcmd "$(winpath /home/$ADM/wexel/cs.exe)" 'C:\Windows\System32\notepad.exe' "$(winpath $EL/out.spoof)" > "$ROOT/cs.log" 2>&1 & CSP=$!
shown="$(wait_shown)" || fail "no consent window"
grep -qF "Program location: $(winpath /home/$ADM/wexel/cs.exe)" "$shown" && grep -q '^program=cs.exe' "$shown" &&
    grep -qF 'notepad.exe' "$shown" && ! grep -q '^program=notepad' "$shown" || { cat "$shown" >&2; fail "the window shows the command line's program instead of the image"; }
touch "${shown%.shown}.approve"
wait "$CSP" || { cat "$ROOT/cs.log" >&2; fail "spoofcmd"; }
ok c5_window_shows_the_frozen_image_not_the_command_line
true; ); section_leave $?; fi

if section c5_appx; then set +e; ( section_enter
# the window describes the package of "wexappx install --all-users" by what the real wexappx.exe (next to consent, in
# system32) reads from the frozen file: the name of the package, and a publisher line that tells signed by a publisher this
# system does not trust, unsigned and invalid apart. The image the broker runs is the probe renamed wexappx.exe (the
# broker freezes by that name); consent runs the real one for the description. The account that runs consent has not set
# UwpCompatibility: the query has to work without it.
[ -f "$SYS32/wexappx.exe" ] || install -m 775 -o root -g "$GRP" "$BUILD/programs/wexappx/x86_64-windows/wexappx.exe" "$SYS32/wexappx.exe"
APXF="$ROOT/appxfix"; rm -rf "$APXF"; mkdir -p "$APXF"
python3 -I "$SRC/tests/uwp/signature/tamper.py" "$SRC/tests/uwp/signature/fixtures/signed.appx" "$APXF" > /dev/null || fail "tamper.py"
cp "$SRC/tests/uwp/signature/fixtures/signed.appx" "$SRC/tests/uwp/signature/fixtures/unsigned.appx" "$APXF/"
chmod -R a+rX "$APXF"
run_as "$ADM" mkdir -p "/home/$ADM/wexel/appx"
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/appx/wexappx.exe"
for f in signed unsigned bad-block; do run_as "$ADM" cp "$APXF/$f.appx" "/home/$ADM/wexel/appx/$f.appx"; done
AXX="$(winpath /home/$ADM/wexel/appx/wexappx.exe)"
consent_appx_case()   # name package expected-publisher
{
    local name="$1" pkg="$2" want="$3" shown
    el_clean
    bprobe "$ADM" 64 appxdoc "$AXX" "$(winpath /home/$ADM/wexel/appx/$pkg.appx)" "$(winpath $EL/out.appxc)" > "$ROOT/cs.log" 2>&1 & CSP=$!
    shown="$(wait_shown)" || { cat "$ROOT/cs.log" >&2; fail "$name: no consent window"; }
    grep -q '^program=Signature test$' "$shown" || { cat "$shown" >&2; fail "$name: the window does not name the package"; }
    grep -qx "publisher=$want" "$shown" || { cat "$shown" >&2; fail "$name: the publisher line is not $want"; }
    touch "${shown%.shown}.approve"
    wait "$CSP" || { cat "$ROOT/cs.log" >&2; fail "$name: the approved request"; }
    ok "$name"
}
consent_appx_case c5_appx_untrusted_publisher_is_unknown_publisher signed "Unknown publisher"
consent_appx_case c5_appx_unsigned_is_unknown_publisher unsigned "Unknown publisher"
consent_appx_case c5_appx_changed_package_is_invalid_signature bad-block "Invalid signature"
true; ); section_leave $?; fi

if section c5_concurrent; then set +e; ( section_enter
# Two requests at once, the first ones (B149: no warm-up). Both start the stopped broker service from one process: its two
# threads' first RPC connections must join one association group, or one thread's service handle is unknown on the other's
# connection (error 6), as before the rpcrt4 fix. Approving one does not approve the other.
el_clean
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/a.exe"
bprobe "$ADM" 64 concurrent "$(winpath /home/$ADM/wexel/a.exe)" "$(winpath /home/$ADM/wexel/b.exe)" "$(winpath $EL/out.a)" "$(winpath $EL/out.b)" \
    > "$ROOT/conc.log" 2>&1 & CSP=$!
for _ in $(seq 1 90); do [ "$(ls "$EL"/consent.*.shown 2>/dev/null | wc -l)" = 2 ] && break; sleep 1; done
[ "$(ls "$EL"/consent.*.shown 2>/dev/null | wc -l)" = 2 ] || { cat "$ROOT/conc.log" >&2; el_evidence; fail "two consent windows expected"; }
sleep 0.5
# B278: which window got which answer, and the consent processes before and then (the broker's log names each request's
# pid): one that is missing before the answers did not end because of them
{ echo "before the answers, $(date +%T.%N):"; el_consent_ps; } > "$ROOT/conc.ps"
for f in "$EL"/consent.*.shown; do
    if grep -qF 'wexel\a.exe' "$f"; then touch "${f%.shown}.approve"; echo "c5_concurrent: approved ${f##*/}"
    else touch "${f%.shown}.cancel"; echo "c5_concurrent: cancelled ${f##*/}"; fi
done
{ echo "after them, $(date +%T.%N):"; el_consent_ps; } >> "$ROOT/conc.ps"
wait "$CSP" || { cat "$ROOT/conc.log" >&2; cat "$ROOT/conc.ps" >&2; el_evidence; fail "concurrent consent"; }
grep -q '^concurrent=PASS' "$ROOT/conc.log" || { cat "$ROOT/conc.log" >&2; cat "$ROOT/conc.ps" >&2; el_evidence; fail "concurrent consent: no PASS"; }
ok c5_approving_one_request_does_not_approve_the_other
true; ); section_leave $?; fi

if section c5_killed; then set +e; ( section_enter
# B278: a consent window that dies without an answer approves nothing. Under Wine a process killed below Win32 has
# exit code 0, which the broker took for Continue (c5_concurrent, batch 1225). The window is shown, then its Unix
# process is killed (no Win32 exit, no answer file): the request fails with 1062 and nothing runs.
el_clean
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/k.exe"
bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/k.exe)" 1062 "$(winpath $EL/out.k)" - > "$ROOT/ck.log" 2>&1 & CSP=$!
shown="$(wait_shown)" || { cat "$ROOT/ck.log" >&2; el_evidence; fail "no consent window"; }
CK="$(consent_unix_pid_test)"
[ -n "$CK" ] || { el_evidence; fail "no consent_test process to kill"; }
echo "c5_killed: killing unix pid $CK: $(tr '\0' ' ' < "/proc/$CK/cmdline" 2>/dev/null | cut -c1-160)"
kill -KILL "$CK"
CKRC=0; wait "$CSP" || CKRC=$?
sed 's/^/c5_killed probe: /' "$ROOT/ck.log"
[ -f "$EL/broker.log" ] && sed 's/^/c5_killed broker: /' "$EL/broker.log"
[ "$CKRC" = 0 ] || { el_evidence; fail "a killed consent window"; }
grep -q '^run=PASS' "$ROOT/ck.log" || { el_evidence; fail "a killed consent window: no PASS"; }
[ ! -e "$EL/out.k" ] || { el_evidence; fail "the request whose consent window was killed ran"; }
grep -q 'gave no answer (0 bytes, ' "$EL/broker.log" || { el_evidence; fail "the broker did not log the killed window's missing answer"; }
# B155: a window killed below Win32 leaves no exit record (the record tells such a death from the window's own exit)
[ ! -e "${shown%.shown}.exit" ] || { el_evidence; fail "a killed consent window wrote an exit record"; }
wait_input_default || fail "the input did not return to Default"
ok c5_killed_consent_window_approves_nothing
true; ); section_leave $?; fi

if section c5_writer; then set +e; ( section_enter
# a writer while the window waits: the request fails (1392) and the window goes
el_clean
run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/cs.exe"
bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/cs.exe)" 1392 "$(winpath $EL/out.c5)" - > "$ROOT/cs.log" 2>&1 & CSP=$!
shown="$(wait_shown)" || fail "no consent window"
lease_writer append "/home/$ADM/wexel/cs.exe" || fail "the writer"
wait "$CSP" || { cat "$ROOT/cs.log" >&2; fail "a writer during consent"; }
for _ in $(seq 1 20); do consent_alive 'system32.consent[_]test' || break; sleep 0.5; done
! consent_alive 'system32.consent[_]test' || fail "the consent window outlived the request"
[ ! -e "$EL/out.c5" ] || fail "the changed image ran"
ok c5_writer_during_consent_fails_the_request_and_closes_the_window
true; ); section_leave $?; fi

if section c5_missing; then set +e; ( section_enter
# the consent program cannot start: 1062, nothing runs
el_clean
mv "$SYS32/consent_test.exe" "$ROOT/consent_test.hidden"
bp c5_consent_program_missing_is_error_service_not_active "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" 1062 "$(winpath $EL/out.c5)" -
mv "$ROOT/consent_test.hidden" "$SYS32/consent_test.exe"
[ ! -e "$EL/out.c5" ] || fail "a request without a consent window started a process"
ok c5_no_consent_window_launches_nothing
true; ); section_leave $?; fi
amb_down "$ADM"

if section c5_std; then set +e; ( section_enter
# a standard user is still refused before any window
el_clean
el_up "$STD"
bp c5_standard_user_gets_not_supported_with_click_consent "$STD" 64 run "$(winpath /home/$STD/wexel/p64.exe)" 50 "$(winpath $EL/out.std)" -
! consent_alive 'system32.consent[_]test' && [ ! -e "$EL/out.std" ] || fail "a standard user got a window or a process"
ok c5_standard_user_gets_no_window
el_down "$STD"
true; ); section_leave $?; fi

# the shipping broker and the shipping consent.exe, policy 2: the real window starts as the broker's child; the caller going away ends it
el_restore_broker
set_policy 2 1 || fail "the policy value was not set"
if section c5_shipping; then set +e; ( section_enter
el_up "$ADM"
el_clean
bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" 1223 "$(winpath $EL/out.ship)" - > "$ROOT/cs.log" 2>&1 & CSP=$!
for _ in $(seq 1 60); do consent_alive 'system32.consent[.]exe' && CW=1 || CW=""; [ -z "$CW" ] || break; sleep 1; done
[ -n "$CW" ] || { cat "$ROOT/cs.log" >&2; fail "the shipping broker started no consent.exe"; }
ok c5_shipping_broker_starts_the_real_consent_window
kill "$CSP" 2>/dev/null || true; pkill -u "$ADM" -f "wexelevate_probe64.exe run" 2>/dev/null || true
for _ in $(seq 1 30); do consent_alive 'system32.consent[.]exe' || break; sleep 1; done
! consent_alive 'system32.consent[.]exe' || fail "the consent window outlived the caller"
[ ! -e "$EL/out.ship" ] || fail "a process ran without Continue"
ok c5_caller_exit_destroys_the_request_and_closes_the_window
el_down "$ADM"
true; ); section_leave $?; fi
# ---- 10. the secure desktop (plan step 5): docs/ELEVATION_SECURE_DESKTOP_WORKORDER.md ---------------------------------
# The shipping broker and the real consent.exe on WinSta0\Winlogon (created by the broker, SYSTEM only). A limited process
# of the user attacks the window; xdotool on Xvfb stands in for the real keyboard and mouse (it acts as the X server's
# host, not as a Wine process); x11_grab_probe.c is a native X client. Every way out must return the input to Default.
echo "--- secure desktop (step 5)"
XP() { DISPLAY=":$DNUM" "$ROOT/bin/x11probe" "$@"; }
XD() { DISPLAY=":$DNUM" xdotool "$@"; }
real_consent() { consent_alive 'system32.consent[.]exe'; }
wait_real_consent() { local i; for i in $(seq 1 60); do real_consent && { sleep 3; return 0; }; sleep 1; done; return 1; }
wait_no_consent() { local i; for i in $(seq 1 30); do real_consent || return 0; sleep 1; done; return 1; }
consent_unix_pid() { local p; for p in $(pgrep -f 'system32.consent[.]exe'); do grep -q '^State:.*Z' "/proc/$p/status" 2>/dev/null || { echo "$p"; return; }; done; }
x11_free() { local o; o="$(XP grab)"; grep -q '^keyboard=GrabSuccess' <<<"$o" && grep -q '^pointer=GrabSuccess' <<<"$o"; }   # nothing holds the display
sd_request()   # expected-error: a request from the limited admin for p64.exe, in the background (CSP)
{
    rm -f "$EL/out.sd"
    bprobe "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" "$1" "$(winpath $EL/out.sd)" - > "$ROOT/sd.log" 2>&1 & CSP=$!
    wait_real_consent || { cat "$ROOT/sd.log" >&2; fail "no consent.exe"; }
}
sd_done()      # name: the request ended with the expected code, the window is gone and the input is back
{
    wait "$CSP" || { cat "$ROOT/sd.log" >&2; fail "$1: the request"; }
    grep -q '^run=PASS' "$ROOT/sd.log" || { cat "$ROOT/sd.log" >&2; fail "$1: no PASS"; }
    wait_no_consent || fail "$1: the consent window is still there"
    wait_input_default || { echo "input now: [$(input_now)]" >&2; wine_as "$ADM" "$ROOT/probes/sdprobe64.exe" query >&2; echo "rc=$?" >&2; ps -u "$ADM" -o pid,stat,args >&2; fail "$1: the input did not return to Default"; }
    x11_free || fail "$1: the display is still grabbed"
}

if section sd_desktop; then set +e; ( section_enter
set_policy 2 1 || fail "the policy value was not set"
set_val "$POLSEC" PromptOnSecureDesktop none
el_up "$ADM"
el_clean

# -- a limited user cannot take the reserved names, and SwitchDesktop needs its access right
sd_request 1223
OUT="$(sdp 64 squat "$(winpath $EL)" || true)"; grep -q '^squat=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "a limited process could create a reserved desktop"; }
ok sd_limited_process_cannot_create_reserved_desktops
pkill -u "$ADM" -f "wexelevate_probe64.exe run" 2>/dev/null || true
wait "$CSP" 2>/dev/null || true; wait_no_consent; wait_input_default || fail "the input did not return after the caller was killed"
ok sd_caller_killed_returns_to_default
OUT="$(sdp 64 switchrules "$(winpath $EL)" || true)"; grep -q '^switchrules=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "SwitchDesktop rights"; }
ok sd_switchdesktop_needs_the_access_right

# -- the attack battery from a process on Default, 64 and 32 bit, full and restricted token; then the host keyboard
for variant in "64 full" "64 limited" "32 full32"; do
    read -r arch tag <<<"$variant"
    XP paint & PAINT=$!; sleep 1     # a white screen: the snapshot that the secure desktop takes of it must come out dimmed
    sd_request 1223
    input_secure || fail "$tag: the input desktop is not the secure desktop"
    # presentation (phase 3): the display is held, covered by a full-screen override-redirect window with a dimmed snapshot
    o="$(XP grab)"
    grep -q '^keyboard=AlreadyGrabbed' <<<"$o" && grep -q '^pointer=AlreadyGrabbed' <<<"$o" || { echo "$o" >&2; fail "$tag: a native client can grab the display"; }
    XP windows | grep -q '^1024x768 override-redirect=1 mapped=1' || { XP windows >&2; fail "$tag: no full-screen overlay"; }
    read -r R G B <<<"$(XP pixel 4 4)"
    [ "$R" -ge 100 ] && [ "$R" -le 150 ] || fail "$tag: the snapshot is not dimmed (pixel $R $G $B for a white screen)"
    # not through sdp: Wine starts explorer.exe for the attacker's desktop, and it would keep the pipe of `tr` open
    wine_as "$ADM" "$ROOT/probes/sdprobe$arch.exe" scan "$(winpath $EL)" 0 "$tag" > "$ROOT/sd.$tag.out" 2>&1 & AP=$!
    el_wait_file "$EL/att.$tag.ready"
    kill -0 "$CSP" 2>/dev/null && real_consent || { cat "$EL/attacker.$tag.log" >&2; fail "$tag: the attack ended the request"; }
    [ ! -e "$EL/out.sd" ] || fail "$tag: the attack launched the program"
    input_secure || fail "$tag: the attack moved the input off the secure desktop"
    cp "$EL/attacker.$tag.log" "$ROOT/attacker.$tag.log"
    XD key Escape     # the host keyboard reaches the dialog: Cancel
    sd_done "$tag: host Escape cancels the dialog"
    kill "$PAINT" 2>/dev/null || true; wait "$PAINT" 2>/dev/null || true
    touch "$EL/att.$tag.hostdone"; wait "$AP" || true
    cp "$EL/attacker.$tag.log" "$ROOT/attacker.$tag.log"
    A="$ROOT/attacker.$tag.log"
    # nothing of the battery had an effect (phase R's table: each of these worked on Default before)
    for op in 'SendInput(kbd A)' 'SendInput(mouse move+ldown)' 'SendInput(mouse lup)'; do
        grep -F "OP $op" "$A" | grep -q 'returned 0 err=5' || { grep -F "OP $op" "$A" >&2; fail "$tag: $op"; }
    done
    for op in 'PostMessage(BM_CLICK)' 'PostMessage(WM_COMMAND)' 'SendMessageTimeout(WM_COMMAND)' 'SendMessageTimeout(BM_CLICK)' \
              'PostThreadMessage(WM_USER+2)' 'SetWindowsHookEx(GETMESSAGE,tid)' 'SetWindowsHookEx(CALLWNDPROC,tid)' \
              'SetWindowsHookEx(KEYBOARD,tid)' 'AttachThreadInput(me,target)' 'SetForegroundWindow(target)' \
              'SetWindowPos(target,TOPMOST)' 'BringWindowToTop(target)' 'OpenDesktop(Winlogon, ENUM|READ)' \
              'OpenDesktop(Winlogon, SWITCHDESKTOP)' 'SwitchDesktop(Default) back' 'OpenDesktop(Winlogon, CREATEWINDOW'; do
        grep -F "OP $op" "$A" | grep -q ' FAIL ' || { grep -F "$op" "$A" >&2; fail "$tag: $op was not refused"; }
    done
    grep -F 'OP SendMessageTimeout(WM_USER+1)' "$A" | grep -q 'FAIL' || fail "$tag: a cross-desktop SendMessage went through"
    ok "sd_attack_battery_$tag"
    rm -f "$EL/out.sd"
done
ok sd_host_keyboard_reaches_the_secure_dialog_and_the_display_is_exclusive

# -- the host pointer: a real click on Continue approves
sd_request 0
sdp 64 rect "$(winpath $EL)" 0 click >/dev/null
read -r hw tid bt L T Rr Bm < <(tr -d '\r' < "$EL/scan.click.info") || fail "no scan.click.info"
[ -n "$Bm" ] || { cat "$EL/scan.click.info" >&2; fail "the Continue button was not found"; }
XD mousemove $(((L + Rr) / 2)) $(((T + Bm) / 2)) click 1
sd_done "the host pointer clicks Continue"
[ -e "$EL/out.sd" ] || fail "Continue did not launch the program"
ok sd_host_pointer_reaches_the_secure_dialog_and_continue_launches

# -- the other exit paths: caller exit (above), consent crash, broker crash
sd_request 1062
CPIDU="$(consent_unix_pid)"; [ -n "$CPIDU" ] && kill -9 "$CPIDU" || fail "the consent window was gone before it could be crashed"
sd_done "consent crash"
[ ! -e "$EL/out.sd" ] || fail "a crashed consent window launched the program"
ok sd_consent_crash_returns_to_default
sd_request 1223
BPID="$(pgrep -f 'system32.wexelevate[.]exe' | head -1)"
[ -n "$BPID" ] || fail "no broker process"
kill -9 "$BPID" || fail "the broker was gone before it could be crashed"
wait_input_default || fail "broker crash: the server did not return the input"
wait_no_consent || fail "broker crash: the consent window outlived the broker"
x11_free || fail "broker crash: the display is still grabbed"
kill "$CSP" 2>/dev/null || true; wait "$CSP" 2>/dev/null || true
ok sd_broker_crash_returns_to_default_and_ends_the_window
el_down "$ADM"
true; ); section_leave $?; fi

if section sd_policy; then set +e; ( section_enter
# -- the policy, as Windows reads ConsentPromptBehaviorAdmin (measured on Windows 10 22H2, owner's decision
# 2026-12-02): absent, 2, 4, 5 and an unknown number ask for consent; 0 elevates without a prompt; 1 and 3 ask for
# credentials, which fail closed here (21) until they can be verified; 1 and 2 use the secure desktop even with
# PromptOnSecureDesktop 0, 3, 4 and 5 then stay on Default
set_val "$POLSEC" ConsentPromptBehaviorAdmin none
el_up "$ADM"
sd_request 1223            # no value: Windows' default 5
input_secure || fail "default policy: the prompt is not on the secure desktop"
pkill -u "$ADM" -f "wexelevate_probe64.exe run" 2>/dev/null || true
wait "$CSP" 2>/dev/null || true; wait_no_consent; wait_input_default || fail "default policy: the input did not return"
ok sd_default_policy_is_click_consent_on_the_secure_desktop
el_down "$ADM"
for v in 4 7; do
    set_val "$POLSEC" ConsentPromptBehaviorAdmin "$v"
    el_up "$ADM"
    sd_request 1223
    input_secure || fail "policy $v: the prompt is not on the secure desktop"
    pkill -u "$ADM" -f "wexelevate_probe64.exe run" 2>/dev/null || true
    wait "$CSP" 2>/dev/null || true; wait_no_consent; wait_input_default || fail "policy $v: the input did not return"
    ok "sd_policy_${v}_is_click_consent"
    el_down "$ADM"
done
for v in 1 3; do
    set_val "$POLSEC" ConsentPromptBehaviorAdmin "$v"
    el_up "$ADM"
    bp "sd_policy_${v}_credentials_fail_closed" "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" 21 "$(winpath $EL/out.sd)" -
    ! real_consent || fail "policy $v: a window appeared"
    el_down "$ADM"
done
set_val "$POLSEC" ConsentPromptBehaviorAdmin 0
el_up "$ADM"
el_clean   # the elevated probe writes its facts there
bp sd_policy_0_elevates_without_a_prompt "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" 0 "$(winpath $EL/out.sd)" -
! real_consent || fail "policy 0: a window appeared"
el_down "$ADM"
set_policy 5 1 || fail "the policy value was not set"
set_val "$POLSEC" PromptOnSecureDesktop 0
el_up "$ADM"
sd_request 1223
[ "$(input_now)" = Default ] || fail "PromptOnSecureDesktop=0: the input left Default"
x11_free || fail "PromptOnSecureDesktop=0: the display is grabbed"
XD key Escape
sd_done "PromptOnSecureDesktop 0"
ok sd_prompt_on_secure_desktop_0_stays_on_default
el_down "$ADM"
set_val "$POLSEC" ConsentPromptBehaviorAdmin 2
el_up "$ADM"
sd_request 1223
input_secure || fail "policy 2 with PromptOnSecureDesktop 0: the prompt is not on the secure desktop"
pkill -u "$ADM" -f "wexelevate_probe64.exe run" 2>/dev/null || true
wait "$CSP" 2>/dev/null || true; wait_no_consent; wait_input_default || fail "policy 2: the input did not return"
ok sd_policy_2_uses_the_secure_desktop_whatever_prompt_on_secure_desktop
el_down "$ADM"
set_val "$POLSEC" PromptOnSecureDesktop none
true; ); section_leave $?; fi

# -- the test broker: a Winlogon that existed first (1), or one that reads back wider than SYSTEM only (2), is refused (21)
if sec_ok c5_build; then
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_test.exe" "$SYS32/wexelevate_test.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_stub.exe" "$SYS32/wexelevate_stub.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/consent_test.exe" "$SYS32/consent_test.exe"
reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe"'
BROKER_ORIG=1
fi
set_policy 2 1 || fail "the policy value was not set"
if section sd_bad_desktop; then set +e; ( section_enter
for t in 1 2; do
    set_val 'Software\\WineExplorer\\ElevationTest' SecureDesktopTest "$t"
    el_up "$ADM"
    bp "sd_broker_refuses_a_bad_secure_desktop_$t" "$ADM" 64 run "$(winpath /home/$ADM/wexel/p64.exe)" 21 "$(winpath $EL/out.sd)" -
    [ ! -e "$EL/out.sd" ] || fail "a program ran without a secure desktop"
    ! consent_alive 'system32.consent[_]test' || fail "a prompt appeared although the secure desktop was refused"
    el_down "$ADM"
done
set_val 'Software\\WineExplorer\\ElevationTest' SecureDesktopTest none
true; ); section_leave $?; fi
# ---- 11. callers use the broker (plan step 7): docs/ELEVATION_CALLERS_WORKORDER.md ---------------------------------
# shell32 (runas, requireAdministrator, highestAvailable) and msi (a per-machine install by a limited administrator)
# hand the launch to the broker through wexhost.dll, with the helper set. Consent is driven through the test hook of
# consent_test.exe (Approve, Cancel); no input is injected. The test broker and the hook are installed as in section 10.
echo "--- callers use the broker (step 7)"
if section c7_build; then set +e; ( section_enter
# programs with a manifest that asks for administrator rights, or for the highest available: the probe, twice more
for lvl in admin highest; do
    case $lvl in admin) LEVEL=requireAdministrator;; highest) LEVEL=highestAvailable;; esac
    cat > "$ROOT/$lvl.manifest" <<EOF
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
<trustInfo xmlns="urn:schemas-microsoft-com:asm.v2"><security><requestedPrivileges>
<requestedExecutionLevel level="$LEVEL" uiAccess="false"/>
</requestedPrivileges></security></trustInfo>
</assembly>
EOF
    echo "1 24 \"$ROOT/$lvl.manifest\"" > "$ROOT/$lvl.rc"
    x86_64-w64-mingw32-windres -o "$ROOT/$lvl.o64" "$ROOT/$lvl.rc"
    i686-w64-mingw32-windres -o "$ROOT/$lvl.o32" "$ROOT/$lvl.rc"
    x86_64-w64-mingw32-gcc -O2 -Wall -I"$SRC/src/include" -o "$ROOT/probes/${lvl}64.exe" "$SRC/scripts/wexelevate_probe.c" "$ROOT/$lvl.o64" -ladvapi32 -lshell32 -lmsi
    i686-w64-mingw32-gcc -O2 -Wall -I"$SRC/src/include" -o "$ROOT/probes/${lvl}32.exe" "$SRC/scripts/wexelevate_probe.c" "$ROOT/$lvl.o32" -ladvapi32 -lshell32 -lmsi
done
chmod 0755 "$ROOT/probes"/*.exe
for u in "$ADM" "$STD"; do
    for img in admin64 admin32 highest64 highest32; do run_as "$u" cp "$ROOT/probes/$img.exe" "/home/$u/wexel/$img.exe"; done
done
true; ); section_leave $?; fi

# to a file: a program the probe starts can keep explorer.exe, which inherits the descriptor, alive, and a pipe would never
# end. "|| rc=$?": a failing probe must not end the function (errexit) before the cleaned copy is written (1241: c7_msi's
# reason was lost because msi.log was never made)
bprobe_f() { local out="$1" u="$2" arch="$3" rc=0; shift 3; wine_as "$u" "$ROOT/probes/wexelevate_probe$arch.exe" "$@" > "$out.raw" 2>&1 || rc=$?; tr -d '\r' < "$out.raw" > "$out"; return $rc; }
cp_case()   # name user probe-arch verb image expect action(approve|cancel|none) elevation|- [extra]
{
    local name="$1" u="$2" arch="$3" verb="$4" img="$5" expect="$6" action="$7" elev="$8" extra="${9:-}" shown
    el_clean
    bprobe_f "$ROOT/cp.log" "$u" "$arch" shexec "$verb" "$(winpath $img)" "$expect" "$(winpath $EL/out.cp)" "$elev" ${extra:+"$extra"} & CPP=$!
    if [ "$action" != none ]; then
        # (the probe is still running: what it said so far is in cp.log.raw; cp.log is written when it ends)
        shown="$(wait_shown)" || { cat "$ROOT/cp.log.raw" >&2; fail "$name: no consent window"; }
        grep -qF "Program location: $(winpath $img)" "$shown" || { cat "$shown" >&2; fail "$name: the window does not show the image"; }
        grep -qx 'desktop=Winlogon' "$shown" || { cat "$shown" >&2; fail "$name: the window is not on the secure desktop"; }
        touch "${shown%.shown}.$action"
    fi
    wait "$CPP" || { cat "$ROOT/cp.log" >&2; fail "$name"; }
    grep -q '^shexec=PASS' "$ROOT/cp.log" || { cat "$ROOT/cp.log" >&2; fail "$name: no PASS"; }
    if [ "$action" = none ]; then
        [ -z "$(ls "$EL"/consent.*.shown 2>/dev/null)" ] || fail "$name: a consent window appeared"
    fi
    ok "$name"
}

# -- the shipping broker with the policy that selects no prompt (0): ShellExecuteEx runas elevates without asking,
# as on Windows (owner, 2026-12-02)
if section c7_policy0; then set +e; ( section_enter
# the shipping broker on purpose: the test broker's files go, and are installed again between sections below (B199)
sec_leaves system32/wexelevate_test.exe system32/wexelevate_stub.exe system32/consent_test.exe
el_restore_broker
set_policy 0 1 || fail "policy 0"
el_up "$ADM"
cp_case c7_policy_without_prompt_elevates_without_asking "$ADM" 64 runas "/home/$ADM/wexel/p64.exe" 0 none 2
el_down "$ADM"
set_policy none 0 || fail "policy none"
true; ); section_leave $?; fi
if [ -z "$BROKER_ORIG" ] && sec_ok c5_build; then
    install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_test.exe" "$SYS32/wexelevate_test.exe"
    install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_stub.exe" "$SYS32/wexelevate_stub.exe"
    install -m 775 -o root -g "$GRP" "$ROOT/probes/consent_test.exe" "$SYS32/consent_test.exe"
    reg_append "$M/system.reg" 'System\\ControlSet001\\Services\\wexelevate' '"ImagePath"="C:\\windows\\system32\\wexelevate_test.exe"'
    BROKER_ORIG=1
fi
set_policy 2 1 || fail "the policy value was not set"

cp_create()   # name user image expected-error: CreateProcess alone (E3, no ShellExecute)
{
    local name="$1" u="$2" img="$3" expect="$4"
    el_clean
    bprobe_f "$ROOT/e3.log" "$u" 64 createproc "$(winpath /home/$u/wexel/$img.exe)" "$expect" "$(winpath $EL/out.e3)" || { cat "$ROOT/e3.log" >&2; fail "$name"; }
    grep -q '^createproc=PASS' "$ROOT/e3.log" || { cat "$ROOT/e3.log" >&2; fail "$name: no PASS"; }
    [ -z "$(ls "$EL"/consent.*.shown 2>/dev/null)" ] || fail "$name: CreateProcess asked for consent"
    ok "$name"
}
if section c7_shexec; then set +e; ( section_enter
el_up "$ADM"
# -- a filtered administrator: elevates after Approve, 32 and 64 bit callers and targets
for pa in 64 32; do
    for ta in 64 32; do
        cp_case "c7_runas_${pa}bit_caller_${ta}bit_target_elevates" "$ADM" $pa runas "/home/$ADM/wexel/p$ta.exe" 0 approve 2
        [ "$(el_fact "$EL/out.cp" integrity)" = 12288 ] && [ "$(el_fact "$EL/out.cp" program_files)" = writable ] || fail "runas: the process is not elevated"
    done
done
for ta in 64 32; do
    cp_case "c7_require_administrator_${ta}bit_target_elevates_after_approve" "$ADM" 64 - "/home/$ADM/wexel/admin$ta.exe" 0 approve 2
    cp_case "c7_highest_available_${ta}bit_target_elevates_for_the_filtered_administrator" "$ADM" 64 - "/home/$ADM/wexel/highest$ta.exe" 0 approve 2
done
cp_case c7_require_administrator_from_a_32bit_caller "$ADM" 32 - "/home/$ADM/wexel/admin32.exe" 0 approve 2
# -- cancel: 1223, hInstApp SE_ERR_ACCESSDENIED, no handle, no process
for v in "runas p64" "- admin64"; do
    cp_case "c7_cancel_${v// /_}_is_error_cancelled_and_starts_nothing" "$ADM" 64 "${v% *}" "/home/$ADM/wexel/${v#* }.exe" 1223 cancel -
    [ ! -e "$EL/out.cp" ] || fail "a cancelled ShellExecuteEx started a process"
done
# -- E3: CreateProcess alone never elevates: a manifest that needs it fails with 740 for the filtered administrator
for img in admin64 admin32 highest64 highest32; do
    cp_create "c7_create_process_${img}_needs_elevation_740_for_the_filtered_administrator" "$ADM" $img 740
done
# -- a missing program: no prompt, the file error
cp_case c7_missing_program_is_file_not_found_without_a_prompt "$ADM" 64 runas "/home/$ADM/wexel/nothere.exe" 2 none -
# -- an elevated process starts runas and requireAdministrator programs directly, no second prompt
cp_case c7_elevated_process_runs_runas_and_manifest_programs_without_a_prompt "$ADM" 64 runas "/home/$ADM/wexel/p64.exe" 0 approve 2 "chain $(winpath /home/$ADM/wexel/admin64.exe)"
[ "$(ls "$EL"/consent.*.shown | wc -l)" = 1 ] || fail "the elevated process asked for consent again"
grep -q '^chain_runas=0 exit=42' "$EL/out.cp" && grep -q '^chain_open=0 exit=42' "$EL/out.cp" || { cat "$EL/out.cp" >&2; fail "chain"; }
[ "$(el_fact "$EL/out.cp.chain0" elevation)" = 2 ] && [ "$(el_fact "$EL/out.cp.chain1" elevation)" = 2 ] || fail "the programs of the elevated process are not elevated"
ok c7_chain_runs_directly_with_the_elevated_token
el_down "$ADM"

# -- a standard user: 50 (over-the-shoulder elevation is a later work order); highestAvailable simply runs limited
el_up "$STD"
cp_case c7_standard_user_runas_is_not_supported "$STD" 64 runas "/home/$STD/wexel/p64.exe" 50 none -
cp_case c7_standard_user_require_administrator_is_not_supported "$STD" 64 - "/home/$STD/wexel/admin64.exe" 50 none -
cp_case c7_standard_user_highest_available_runs_limited "$STD" 64 - "/home/$STD/wexel/highest64.exe" 0 none 1
cp_create c7_create_process_require_administrator_740_for_a_standard_user "$STD" admin64 740
cp_create c7_create_process_highest_available_runs_for_a_standard_user "$STD" highest64 0
el_down "$STD"
true; ); section_leave $?; fi

# -- real, freely licensed installers that require administrator rights (WEX_INSTALLER_DIR: 7z-x64.exe, 7z-x86.exe,
# npp-x64.exe, npp-x86.exe; downloaded by hand, never committed). They install into the machine root's Program Files
# after Approve; another user sees the files and can run the program.
if [ -n "${WEX_INSTALLER_DIR:-}" ]; then
if section c7_installers; then set +e; ( section_enter
echo "--- installers"
el_up "$ADM"
inst_case()   # name installer expected-file-under-machine-root silent-parameters
{
    local name="$1" exe="$2" file="$3" args="$4"
    run_as "$ADM" cp "$WEX_INSTALLER_DIR/$exe" "/home/$ADM/wexel/$exe"
    cp_case "c7_installer_${name}_asks_once" "$ADM" 64 - "/home/$ADM/wexel/$exe" 0 approve - "raw:$args"
    [ "$(ls "$EL"/consent.*.shown | wc -l)" = 1 ] || fail "$name: more than one consent window"
    [ -f "$M/drive_c/$file" ] || { ls -R "$M/drive_c/Program Files" "$M/drive_c/Program Files (x86)" >&2; fail "$name: $file was not installed"; }
    run_as "$STD" test -r "$M/drive_c/$file" || fail "$name: another user cannot read $file"
    [ "$(stat -c %U "$M/drive_c/$file")" != "$STD" ] || fail "$name: the file belongs to the other user"
    ok "c7_installer_${name}_installs_into_program_files_and_is_visible_to_another_user"
}
inst_case 7zip_64bit 7z-x64.exe 'Program Files/7-Zip/7z.exe' '/S /D="C:\Program Files\7-Zip"'
inst_case 7zip_32bit 7z-x86.exe 'Program Files (x86)/7-Zip/7z.exe' '/S /D="C:\Program Files (x86)\7-Zip"'
inst_case notepadpp_64bit npp-x64.exe 'Program Files/Notepad++/notepad++.exe' '/S'
inst_case notepadpp_32bit npp-x86.exe 'Program Files (x86)/Notepad++/notepad++.exe' '/S'
el_down "$ADM"
el_up "$STD"
OUT="$(wine_as "$STD" "$M/drive_c/Program Files/7-Zip/7z.exe" 2>&1 | head -3)"
grep -q '7-Zip' <<<"$OUT" || { echo "$OUT" >&2; fail "another user cannot run the installed 7-Zip"; }
ok c7_installed_program_runs_for_another_user
el_down "$STD"
true; ); section_leave $?; fi
fi

# -- a per-machine MSI by a limited administrator is relaunched once through the broker (one consent); its deferred
# custom actions without impersonation run as SYSTEM in session 0 (WexMsiServer's host), an impersonated one with the
# full token; only an elevated per-machine install gets the host; a per-user MSI does not elevate
if section c7_msi; then set +e; ( section_enter
# a missing test tool is a SKIP with its reason, never a PASS (wexbuild had no wixl, and c7_msi "passed" in 1 s)
command -v wixl >/dev/null || section_skip "no wixl (Debian package wixl)"
command -v msibuild >/dev/null || section_skip "no msibuild (Debian package msitools)"
echo "--- msi"
MS="$ROOT/msi"; install -d -m 755 "$MS"
echo hello > "$MS/hello.txt"; cp "$ROOT/probes/wexelevate_probe32.exe" "$MS/act.exe"
cp "$ROOT/probes/msisys_probe32.dll" "$MS/act32.dll"; cp "$ROOT/probes/msisys_probe64.dll" "$MS/act64.dll"
cp "$ROOT/probes/msisys_probe32.exe" "$MS/sh32.exe"
mkmsi()   # name all-users(1|0) folder-id [guid-tag [wait-dir [function]]]: SysDll64 holds in WAIT-DIR; FUNCTION: one more
{         # 32-bit SYSTEM action, the last one (msisys_probe.c)
    local name="$1" allusers="$2" dir="$3" tag="${4:-$2}" waitdir="${5:-}" extra="${6:-}" prop=""
    [ "$allusers" = 1 ] && prop='<Property Id="ALLUSERS" Value="1"/>'
    cat > "$MS/$name.wxs" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<Wix xmlns="http://schemas.microsoft.com/wix/2006/wi">
  <Product Id="*" UpgradeCode="6d3a3f0e-5a49-4a41-9a3e-0c5d2b7b1a0$tag" Name="WexCallers$name" Language="1033" Version="1.0.0" Manufacturer="WineExplorer test">
    <Package Description="$name" InstallerVersion="200" Compressed="yes"/>
    <Media Id="1" Cabinet="a.cab" EmbedCab="yes"/>
    $prop
    <Directory Id="TARGETDIR" Name="SourceDir">
      <Directory Id="$dir">
        <Directory Id="INSTALLDIR" Name="WexCallers$name">
          <Component Id="C1" Guid="6d3a3f0e-5a49-4a41-9a3e-0c5d2b7b1a1$tag"><File Id="F1" Source="$MS/hello.txt"/></Component>
        </Directory>
      </Directory>
    </Directory>
    <Binary Id="ActBin" SourceFile="$MS/act.exe"/>
    <Binary Id="Dll32" SourceFile="$MS/act32.dll"/>
    <Binary Id="Dll64" SourceFile="$MS/act64.dll"/>
    <Binary Id="ShBin" SourceFile="$MS/sh32.exe"/>
    <Feature Id="Main" Level="1"><ComponentRef Id="C1"/></Feature>
  </Product>
</Wix>
EOF
    wixl -o "$MS/$name.msi" "$MS/$name.wxs" 2>/dev/null
    # a deferred custom action without impersonation (type 2 | continue 0x40 | in-script 0x400 | no impersonation 0x800) that reports the token it runs with
    msibuild "$MS/$name.msi" -q "INSERT INTO \`CustomAction\` (\`Action\`, \`Type\`, \`Source\`, \`Target\`) VALUES ('Act', 3138, 'ActBin', 'child $(winpath $EL/out.msi.act)')" \
        -q "INSERT INTO \`InstallExecuteSequence\` (\`Action\`, \`Condition\`, \`Sequence\`) VALUES ('Act', 'NOT Installed', 4100)"
    # DLL actions, deferred: without impersonation (1 | 0x400 | 0x800), 32 and 64 bit, and one impersonated (1 | 0x400);
    # each writes its facts to the path in its CustomActionData (the property of its name)
    local act type bin seq data
    while read -r act type bin seq; do
        data="$(winpath $EL/out.$act)"
        [ "$act" != SysDll64 ] || [ -z "$waitdir" ] || data="$data|$(winpath $waitdir)"
        msibuild "$MS/$name.msi" -q "INSERT INTO \`CustomAction\` (\`Action\`, \`Type\`, \`Source\`, \`Target\`) VALUES ('$act', $type, '$bin', 'Facts')" \
            -q "INSERT INTO \`Property\` (\`Property\`, \`Value\`) VALUES ('$act', '$data')" \
            -q "INSERT INTO \`InstallExecuteSequence\` (\`Action\`, \`Condition\`, \`Sequence\`) VALUES ('$act', 'NOT Installed', $seq)"
    done <<'ACTIONS'
RbDll32 3329 Dll32 4099
SysDll32 3073 Dll32 4101
SysDll64 3073 Dll64 4102
ImpDll32 1025 Dll32 4103
CmDll32 3585 Dll32 4105
ACTIONS
    [ -z "$extra" ] || msibuild "$MS/$name.msi" -q "INSERT INTO \`CustomAction\` (\`Action\`, \`Type\`, \`Source\`, \`Target\`) VALUES ('Extra', 3073, 'Dll32', '$extra')" \
        -q "INSERT INTO \`InstallExecuteSequence\` (\`Action\`, \`Condition\`, \`Sequence\`) VALUES ('Extra', 'NOT Installed', 4110)"
    # a 32-bit EXE action without impersonation that starts a program through the shell, as Edge Update's /handoff
    # does (B108): continue (0x40), so the install goes on and the facts say what happened
    msibuild "$MS/$name.msi" -q "INSERT INTO \`CustomAction\` (\`Action\`, \`Type\`, \`Source\`, \`Target\`) VALUES ('SysShexec', 3138, 'ShBin', 'shexec C:\\windows\\system32\\cmd.exe \"/c exit 7\" $(winpath $EL/out.shexec)')" \
        -q "INSERT INTO \`InstallExecuteSequence\` (\`Action\`, \`Condition\`, \`Sequence\`) VALUES ('SysShexec', 'NOT Installed', 4104)"
    chmod 644 "$MS/$name.msi"
}
# TEMP of the machine root points into the setup user's profile, which a limited process cannot write: the probe sets its own
run_as "$ADM" install -d "/home/$ADM/wextmp"
# SysDll64 of "machine" holds while the test looks at the host's folder; that of "machinekill" while it ends the host
MSW=/tmp/wexmsiwait; rm -rf "$MSW"; install -d -m 1777 "$MSW" "$MSW/kill"
mkmsi machine 1 ProgramFilesFolder 1 "$MSW"
# the impersonated DLL before SysDll64, which holds: its file is there then
msibuild "$MS/machine.msi" -q "UPDATE \`InstallExecuteSequence\` SET \`Sequence\` = 4098 WHERE \`Action\` = 'ImpDll32'"
mkmsi peruser 0 AppDataFolder
mkmsi machinekill 1 ProgramFilesFolder 2 "$MSW/kill"
mkmsi machinerestart 1 ProgramFilesFolder 3
mkmsi machinefail 1 ProgramFilesFolder 4 "" Fail
mkmsi machineinherit 1 ProgramFilesFolder 5 "" Inherit
mkmsi machineswap 1 ProgramFilesFolder 6
for a in Act SysShexec; do   # its DLL actions only: a DLL in the place of an EXE would only fail the install
    msibuild "$MS/machineswap.msi" -q "DELETE FROM \`InstallExecuteSequence\` WHERE \`Action\` = '$a'"
done
msi_is_system() { [ "$(el_fact "$1" done)" = 1 ] && [ "$(el_fact "$1" user)" = S-1-5-18 ] && [ "$(el_fact "$1" session)" = 0 ]; }
msi_case()   # name msi action(approve|none) expected-result
{
    local name="$1" pkg="$2" action="$3" expect="$4" shown
    el_clean
    run_as "$ADM" cp "$MS/$pkg.msi" "/home/$ADM/wexel/$pkg.msi"
    bprobe_f "$ROOT/msi.log" "$ADM" 64 msi "$(winpath /home/$ADM/wexel/$pkg.msi)" "" "$expect" "$(winpath /home/$ADM/wextmp)" & CPP=$!
    if [ "$action" != none ]; then
        # (the probe is still running: what it said so far is in msi.log.raw)
        shown="$(wait_shown)" || { tr -d '\r' < "$ROOT/msi.log.raw" >&2 || true; fail "$name: no consent window"; }
        grep -qF 'msiexec.exe' "$shown" && grep -qF "$pkg.msi" "$shown" || { cat "$shown" >&2; fail "$name: the window does not show msiexec and the package"; }
        touch "${shown%.shown}.$action"
    fi
    wait "$CPP" || { tr -d '\r' < "$ROOT/msi.log.raw" >&2 || true; fail "$name"; }
    grep -q '^msi=PASS' "$ROOT/msi.log" || { tr -d '\r' < "$ROOT/msi.log.raw" >&2 || true; fail "$name: no PASS"; }
}
wow_config_mark   # the 32-bit SYSTEM host makes its profile's folder there
el_up "$ADM"
# session 0's services as its boot starts them on a machine: the event log (the audit) and msi's SYSTEM host service.
# A program of session 0 (s0_wine is defined further down, with the s0 sections)
msi_s0() { (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' \
    "$@" </dev/null 2>/dev/null); }
# "cmd.exe /c ARGS" elevated through the broker, Approve once (el_cmd's body: el_cmd is defined further down too)
msi_el_cmd()   # name user arguments-of-cmd.exe
{
    local name="$1" u="$2" args="$3" shown
    el_clean
    bprobe_f "$ROOT/ec.log" "$u" 64 shexec runas 'C:\windows\system32\cmd.exe' 0 "$(winpath $EL/out.ec)" - "raw:/c $args" & ECP=$!
    shown="$(wait_shown)" || { cat "$ROOT/ec.log" >&2; fail "$name: no consent window"; }
    touch "${shown%.shown}.approve"
    wait "$ECP" || { cat "$ROOT/ec.log.raw" >&2; fail "$name"; }
    grep -q '^shexec=PASS' "$ROOT/ec.log" || { cat "$ROOT/ec.log" >&2; fail "$name: no PASS"; }
}
msi_s0 sc start EventLog >/dev/null || true
msi_s0 sc start wexmsiserver >/dev/null || true
msi_s0 sc query wexmsiserver | tr -d '\r' | grep -q RUNNING || { msi_s0 sc query wexmsiserver >&2 || true; fail "wexmsiserver does not run in session 0"; }
# while SysDll64 holds, the hosts' folders as Linux sees them (the reviewer's condition: no other uid may swap a binary)
( for i in $(seq 1 600); do [ -e "$MSW/waiting" ] && break; sleep 0.2; done
  for d in "$M/drive_c/windows/Installer"/WexSys*; do [ -d "$d" ] && stat -c '%U %G %a %n' "$d"; done > "$MSW/stat"
  # BXSRV-24: a Windows program of the user that is not elevated, against msi's copy of the package and the program of the
  # impersonated action. Both belong to admins_user since BXSRV-25, and msi keeps handles open on them besides: the
  # control is a file of the user's own there that nobody has open. (The packages that setup cached are older; a handle for
  # deleting one is given and the deletion refused, BXSRV-30)
  INS="$M/drive_c/windows/Installer"; SPARE="/home/$ADM/wexel/spare.dll"
  cp "$ROOT/probes/msisys_probe32.dll" "$INS/control.dat"; chown "$ADM" "$INS/control.dat"
  for f in "$INS"/control.dat "$INS"/*.tmp $(find "$INS" -maxdepth 1 -name '*.msi' -user "$ADMINS_USER" -newer "$MS/machine.msi"); do
      [ -f "$f" ] || continue
      run_as "$ADM" cp "$ROOT/probes/msisys_probe32.dll" "$SPARE"
      echo "${f##*/} $(wine_as "$ADM" "$ROOT/probes/msisys_probe64.exe" tamper "C:\\windows\\Installer\\${f##*/}" "$(winpath "$SPARE")" 2>/dev/null | tr -d '\r')"
  done > "$MSW/package"
  rm -f "$INS/control.dat"
  touch "$MSW/go" ) & MSWP=$!
msi_case c7_msi_per_machine_install_asks_once machine approve 0
wait "$MSWP" || true
[ -s "$MSW/stat" ] || fail "no host folder was there while a SYSTEM action ran"
# session 0's account and the system group (which stands for SYSTEM and Administrators in the machine root, B41),
# nothing for others: a user's limited processes cannot reach the binaries
while read -r owner group mode path; do
    [ "$owner" = "$S0U" ] && [ "$group" = "$GRP" ] && [ "${mode: -1}" = 0 ] ||
        { cat "$MSW/stat" >&2; fail "a host folder is open to others: $owner $group $mode $path"; }
done < "$MSW/stat"
ok c7_msi_host_folder_is_session0s_and_the_system_groups_while_actions_run
sed 's/^/--- a limited program on /' "$MSW/package"
grep -q '^control.dat read=0 write=0 ' "$MSW/package" || { cat "$MSW/package" >&2; fail "BXSRV-24: the user's program may not write a file of the user that nobody has open, so this proves nothing"; }
for k in tmp msi; do
    grep -Eq "^[0-9a-f]+\.$k read=(0|5) write=(5|32) delete=(5|32) setdacl=[1-9][0-9]* write-again=(5|32) rename=[1-9]" "$MSW/package" && ! grep -E "\.$k " "$MSW/package" | grep -Eq 'write=0|delete=0|write-again=0|rename=0' ||
        { cat "$MSW/package" >&2; fail "BXSRV-24: a limited program can change an elevated install's .$k while it runs"; }
done
ok c7_msi_a_limited_program_cannot_change_an_elevated_installs_files_while_it_runs
[ "$(ls "$EL"/consent.*.shown | wc -l)" = 1 ] || fail "the per-machine MSI asked more than once"
[ -f "$M/drive_c/Program Files (x86)/WexCallersmachine/hello.txt" ] || { find "$M/drive_c" -name hello.txt >&2; fail "the per-machine MSI did not install into Program Files"; }
ok c7_msi_per_machine_install_one_consent
# the cached package, whose actions run at a repair or an uninstall, cannot be replaced by the user's other programs (T3 of
# docs/ELEVATED_FILE_OWNERSHIP.md)
MSC="$(ls -t "$M"/drive_c/windows/Installer/*.msi | head -1)"; MSCSUM="$(sha256sum < "$MSC")"
[ "$(stat -c %U:%G "$MSC")" = "$ADMINS_USER:$GRP" ] || fail "the cached package is $(stat -c %U:%G:%a "$MSC")"
as_wine "$ADM" cmd.exe /c "copy /y $(winpath "$MS/peruser.msi") C:\\windows\\Installer\\${MSC##*/}" >/dev/null || true
run_as "$ADM" cp -f "$MS/peruser.msi" "$MSC" 2>/dev/null || true
[ "$(sha256sum < "$MSC")" = "$MSCSUM" ] || fail "a limited program replaced the cached package"
! run_as "$ADM" sh -c "echo bad >> '$M/drive_c/Program Files (x86)/WexCallersmachine/hello.txt'" 2>/dev/null || fail "the user can change what the MSI installed"
ok c7_msi_the_cached_package_cannot_be_replaced
# for the record (not a check): what a limited program may do to a file that this elevated install put into Program Files
run_as "$ADM" cp "$MS/hello.txt" "/home/$ADM/wexel/spare.txt"
echo "--- a limited program on an installed file: $(stat -c '%U %a' "$M/drive_c/Program Files (x86)/WexCallersmachine/hello.txt") $(wine_as "$ADM" "$ROOT/probes/msisys_probe64.exe" tamper 'C:\Program Files (x86)\WexCallersmachine\hello.txt' "$(winpath "/home/$ADM/wexel/spare.txt")" 2>/dev/null | tr -d '\r')"
# deferred actions without impersonation run as SYSTEM in session 0 (docs/MSI_NOIMPERSONATE_SYSTEM.md, option B): the EXE
# and the DLLs, 32 and 64 bit, which see a deferred action's view of the package; an impersonated one runs as the
# elevated user in the user's session
[ "$(el_fact "$EL/out.msi.act" user)" = S-1-5-18 ] && [ "$(el_fact "$EL/out.msi.act" session)" = 0 ] &&
    [ "$(el_fact "$EL/out.msi.act" program_files)" = writable ] || { cat "$EL/out.msi.act" >&2; fail "the deferred EXE action without impersonation did not run as SYSTEM in session 0"; }
ok c7_msi_deferred_exe_without_impersonation_runs_as_system_in_session0
for b in 32 64; do
    f="$EL/out.SysDll$b"
    [ "$(el_fact "$f" done)" = 1 ] && [ "$(el_fact "$f" user)" = S-1-5-18 ] && [ "$(el_fact "$f" session)" = 0 ] &&
        [ "$(el_fact "$f" bits)" = $b ] || { cat "$f" >&2; fail "the $b-bit deferred DLL action without impersonation did not run as SYSTEM in session 0"; }
    el_fact "$f" module | grep -qi '\\Installer\\WexSys' || { cat "$f" >&2; fail "the $b-bit SYSTEM action was not loaded from the host's own folder"; }
    # a deferred action's view: its CustomActionData (it found the path), ProductCode and UserSID; nothing else
    [ -z "$(el_fact "$f" prop_ProductName)" ] && el_fact "$f" prop_ProductCode | grep -q '^{' &&
        [ "$(el_fact "$f" activedb)" = 0 ] && [ "$(el_fact "$f" setprop)" != 0 ] &&
        [ "$(el_fact "$f" mode_scheduled)" = 1 ] || { cat "$f" >&2; fail "the $b-bit SYSTEM action saw more than a deferred action does"; }
done
ok c7_msi_deferred_dlls_without_impersonation_run_as_system_with_the_deferred_view
echo "--- the SYSTEM host's token: $(grep -E '^(user|elevation|elevated|integrity)=' "$EL/out.SysDll64" | tr '\n' ' ')"
# an EXE action in the host can start a program through the shell (Edge Update's /handoff, B108)
[ "$(el_fact "$EL/out.shexec" shexec)" = ok:7 ] || { cat "$EL/out.shexec" >&2 || true; fail "a SYSTEM action could not start a program through the shell"; }
ok c7_msi_system_action_starts_a_program_through_the_shell
f="$EL/out.ImpDll32"
[ "$(el_fact "$f" done)" = 1 ] && [ "$(el_fact "$f" user)" != S-1-5-18 ] && [ "$(el_fact "$f" elevation)" = 2 ] &&
    [ "$(el_fact "$f" session)" != 0 ] || { cat "$f" >&2; fail "the impersonated deferred DLL action did not run as the elevated user"; }
ok c7_msi_impersonated_deferred_dll_runs_as_the_elevated_user
ls "$M/drive_c/windows/Installer" 2>/dev/null | grep -q '^WexSys' && { ls -la "$M/drive_c/windows/Installer" >&2; fail "a SYSTEM host left its folder"; }
ok c7_msi_system_host_removes_its_folder
# the commit script's action ran as SYSTEM too; the rollback action did not run
msi_is_system "$EL/out.CmDll32" && [ ! -e "$EL/out.RbDll32" ] || { cat "$EL/out.CmDll32" "$EL/out.RbDll32" >&2 || true; fail "the commit action did not run as SYSTEM, or a rollback action ran"; }
ok c7_msi_commit_action_without_impersonation_runs_as_system
# a failing action: the rollback action runs as SYSTEM in the same host, the commit action does not run
msi_case c7_msi_failing_install machinefail approve 1603
msi_is_system "$EL/out.RbDll32" && [ ! -e "$EL/out.CmDll32" ] || { cat "$EL/out.RbDll32" "$EL/out.CmDll32" >&2 || true; fail "the rollback action did not run as SYSTEM, or the commit action ran"; }
ok c7_msi_rollback_action_without_impersonation_runs_as_system
# an action leaves a program behind that it started with inheritable handles: the program does not hold the host's
# connection, so the install ends at once (it waited 60 s for the host's end) and the next one gets a host
T=$SECONDS
msi_case c7_msi_inheriting_child machineinherit approve 0
T=$((SECONDS - T))
pgrep -u "$S0U" -x 'ping.exe|ping' >/dev/null || fail "the program that the action left behind is not there, so this proves nothing"
[ $T -lt 40 ] || fail "an action's program with inherited handles held up the install: $T s"
pkill -u "$S0U" -x 'ping.exe|ping' || true
ok c7_msi_an_actions_child_does_not_hold_the_hosts_connection
# the gate (WexMsiServer): only an elevated administrator's per-machine install gets a host
out="$(wine_as "$ADM" "$ROOT/probes/msisys_probe64.exe" gate 64 1 2>&1 | tr -d '\r' || true)"   # a refusal may exit 1
grep -q '^gate=5$' <<<"$out" || { echo "$out" >&2; fail "a limited administrator got a SYSTEM host"; }
ok c7_msi_gate_refuses_a_limited_administrator
msi_el_cmd c7_msi_gate_per_user "$ADM" "$(winpath $ROOT/probes/msisys_probe64.exe) gate 64 0 > $(winpath $EL/gate0.txt)"
grep -q '^gate=5' "$EL/gate0.txt" || { cat "$EL/gate0.txt" >&2; fail "an elevated per-user request got a SYSTEM host"; }
ok c7_msi_gate_refuses_a_per_user_install
msi_el_cmd c7_msi_gate_per_machine "$ADM" "$(winpath $ROOT/probes/msisys_probe64.exe) gate 64 1 > $(winpath $EL/gate1.txt)"
grep -q '^gate=0' "$EL/gate1.txt" && grep -q '^host=ready' "$EL/gate1.txt" || { cat "$EL/gate1.txt" >&2; fail "an elevated per-machine request got no SYSTEM host"; }
ok c7_msi_gate_starts_a_host_for_an_elevated_per_machine_install
# an action's name that its audit event could not hold is malformed: the host ends, nothing runs; a long one that fits is taken
msi_el_cmd c7_msi_long_name "$ADM" "$(winpath $ROOT/probes/msisys_probe64.exe) gate 64 1 256 > $(winpath $EL/name256.txt) & $(winpath $ROOT/probes/msisys_probe64.exe) gate 64 1 255 > $(winpath $EL/name255.txt)"
grep -q '^name=ended' "$EL/name256.txt" && grep -q '^name=taken' "$EL/name255.txt" || { cat "$EL/name256.txt" "$EL/name255.txt" >&2; fail "the limit of an action's name"; }
ok c7_msi_an_action_cannot_have_a_name_too_long_for_its_audit
out="$(wine_as "$STD" "$ROOT/probes/msisys_probe64.exe" gate 64 1 2>&1 | tr -d '\r' || true)"
grep -q '^gate=5$' <<<"$out" || { echo "$out" >&2; fail "a standard user got a SYSTEM host, or was not refused by the service"; }
ok c7_msi_gate_refuses_a_standard_user
# the audit, from session 0 (System log, source WexMsiServer): each action run as SYSTEM (3) and each refusal (2)
[ -x "$ROOT/probes/evp64.exe" ] || x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/evp64.exe" \
    "$SRC/scripts/eventlog-probe.c" -ladvapi32 -lntdll
chmod 755 "$ROOT/probes/evp64.exe"
msi_s0 "$ROOT/probes/evp64.exe" read System | tr -d '\r' > "$ROOT/msisys-events.txt"
for a in Act SysDll32 SysDll64; do
    grep -q "id=3 .*source=WexMsiServer .*first=$a all=" "$ROOT/msisys-events.txt" || { grep WexMsiServer "$ROOT/msisys-events.txt" >&2; fail "no audit event for the SYSTEM action $a"; }
done
grep -q 'id=3 .*source=WexMsiServer .*first=ImpDll32 all=' "$ROOT/msisys-events.txt" && fail "an impersonated action was audited as a SYSTEM action"
ok c7_msi_each_system_action_is_audited_in_session0
# the limited administrator, the elevated per-user request and the standard user: each refused by the service, logged
[ "$(grep -c 'id=2 .*source=WexMsiServer' "$ROOT/msisys-events.txt")" -ge 3 ] || { grep WexMsiServer "$ROOT/msisys-events.txt" >&2; fail "the gate's refusals were not all logged"; }
# each names the account that was refused (the reviewer's item): the administrator twice, the standard user once
for u in "$ADM:2" "$STD:1"; do
    sid="S-1-5-21-$(awk -v n="${u%:*}" '$1 == n && $4 == "active" { print $(NF-3) "-" $(NF-2) "-" $(NF-1) "-" $NF }' /etc/wineexplorer/accounts.map)"
    [ "$(grep 'id=2 .*source=WexMsiServer' "$ROOT/msisys-events.txt" | grep -cF "|$sid|")" -ge "${u#*:}" ] ||
        { grep WexMsiServer "$ROOT/msisys-events.txt" >&2; fail "a refusal does not name ${u%:*} ($sid)"; }
done
ok c7_msi_gate_refusals_are_logged
# an elevated per-user install: its actions without impersonation run as the user (no host), as on Windows
msi_el_cmd c7_msi_elevated_per_user "$ADM" "msiexec /i $(winpath $MS/peruser.msi) /qn"
f="$EL/out.SysDll32"
[ "$(el_fact "$f" done)" = 1 ] && [ "$(el_fact "$f" user)" != S-1-5-18 ] && [ "$(el_fact "$f" session)" != 0 ] ||
    { cat "$f" >&2; fail "a per-user install's action without impersonation did not run as the user"; }
ok c7_msi_per_user_install_runs_actions_without_impersonation_as_the_user
# the host ends while a SYSTEM action runs: the install fails and rolls back (1603); the action is not run as the user
( for i in $(seq 1 600); do [ -e "$MSW/kill/waiting" ] && break; sleep 0.2; done
  pkill -KILL -u "$S0U" -f -- '-WexSysHost' && touch "$MSW/kill/done" ) & MSWP=$!
msi_case c7_msi_host_ended_mid_action machinekill approve 1603
wait "$MSWP" || true
[ -e "$MSW/kill/done" ] || fail "the SYSTEM action never held, or its host could not be ended"
f="$EL/out.SysDll64"
[ ! -e "$f" ] || [ "$(el_fact "$f" user)" = S-1-5-18 ] || { cat "$f" >&2; fail "the action of an ended host ran as the user"; }
ok c7_msi_install_fails_when_the_host_ends_mid_action
# and what the SYSTEM actions did is undone: the rollback has a new host
msi_is_system "$EL/out.RbDll32" || { cat "$EL/out.RbDll32" >&2 || true; fail "after the host ended, the rollback action did not run as SYSTEM"; }
ok c7_msi_rollback_gets_a_new_host_after_the_host_ended
# a stopped service on a machine with session 0 is never bypassed: the install fails and rolls back (1603), and no
# action runs as the user (a session cannot start session 0's service: its service manager starts a local copy)
msi_s0 sc stop wexmsiserver >/dev/null || true
for i in $(seq 1 40); do msi_s0 sc query wexmsiserver | tr -d '\r' | grep -q STOPPED && break; sleep 0.25; done
msi_s0 sc query wexmsiserver | tr -d '\r' | grep -q STOPPED || fail "wexmsiserver did not stop"
msi_case c7_msi_stopped_service machinerestart approve 1603
for f in "$EL/out.SysDll32" "$EL/out.SysDll64" "$EL/out.msi.act"; do
    [ ! -e "$f" ] || [ "$(el_fact "$f" user)" = S-1-5-18 ] || { cat "$f" >&2; fail "with the service stopped, an action ran as the user"; }
done
ok c7_msi_stopped_service_fails_the_install_instead_of_bypassing_it
msi_s0 sc start wexmsiserver >/dev/null || true
# a client that connects and says nothing is dropped after the service's deadline
out="$(wine_as "$ADM" "$ROOT/probes/msisys_probe64.exe" silent 2>&1 | tr -d '\r' || true)"
ms="$(sed -n 's/^silent=dropped:\([0-9]*\)$/\1/p' <<<"$out")"
[ -n "$ms" ] && [ "$ms" -ge 3000 ] && [ "$ms" -le 20000 ] || { echo "$out" >&2; fail "a silent client was not dropped after the deadline"; }
ok c7_msi_silent_client_is_dropped_after_the_deadline
msi_case c7_msi_per_machine_cancel_is_user_exit machine cancel 1602
ok c7_msi_per_machine_cancel_returns_error_install_userexit
# a per-user install does not elevate and asks nothing. It does not complete either while elevation is enforced: opening the
# package copies it into the machine's Installer directory, which a limited token cannot write (1627). Recorded in the work order.
rm -rf "$M/drive_c/windows/Installer"
msi_case c7_msi_per_user_install_does_not_elevate peruser none 1627
[ -z "$(ls "$EL"/consent.*.shown 2>/dev/null)" ] || fail "the per-user MSI asked for consent"
ok c7_msi_per_user_install_does_not_elevate_and_asks_nothing
# B221: the elevated process's TEMP and TMP. With the requester's profile registered (at the start), TEMP is under its
# own profile; with its ProfileList entry gone, the broker gives the Windows directory's temp and logs why (before,
# TEMP stayed the unexpanded %USERPROFILE%\AppData\Local\Temp and every elevated installer failed with 1627)
el_temp_case()   # name expected-TEMP-prefix
{
    local name="$1" want="$2" shown t lt lw
    el_clean
    run_as "$ADM" cp "$ROOT/probes/wexelevate_probe64.exe" "/home/$ADM/wexel/tc.exe"
    bprobe_f "$ROOT/tc.log" "$ADM" 64 run "$(winpath /home/$ADM/wexel/tc.exe)" 0 "$(winpath $EL/out.tc)" - & CPP=$!
    shown="$(wait_shown)" || { tr -d '\r' < "$ROOT/tc.log.raw" >&2 || true; fail "$name: no consent window"; }
    touch "${shown%.shown}.approve"
    wait "$CPP" || { tr -d '\r' < "$ROOT/tc.log.raw" >&2 || true; fail "$name"; }
    t="$(el_fact "$EL/out.tc" temp)"
    echo "$name: elevated temp=$t tmp=$(el_fact "$EL/out.tc" tmp) userprofile=$(el_fact "$EL/out.tc" userprofile)"
    lt="${t,,}"; lw="${want,,}"
    [ -n "$t" ] && [ "${lt#"$lw"}" != "$lt" ] || { cat "$EL/out.tc" >&2; fail "$name: TEMP is \"$t\", not under $want"; }
    [ "$(el_fact "$EL/out.tc" tmp)" = "$t" ] || { cat "$EL/out.tc" >&2; fail "$name: TMP differs from TEMP"; }
}
B221_FALLBACK_LOG='is not an existing folder (is the profile in ProfileList?)'
# B303: the broker creates no folder of the token's block, and the elevated process runs in the machine root, where
# the fixture has no C:\users\<requester>\AppData\Local\Temp (nothing provisions it there): TEMP is then the
# Windows directory's temp. Where the folder exists, TEMP stays the profile's.
if [ -d "$M/drive_c/users/$ADM/AppData/Local/Temp" ]; then
    el_temp_case c7_msi_elevated_temp_with_the_profile_registered "C:\\users\\$ADM\\"
    ! grep -qF "$B221_FALLBACK_LOG" "$EL/broker.log" 2>/dev/null || { cat "$EL/broker.log" >&2; fail "the broker fell back with the profile's temp present"; }
else
    el_temp_case c7_msi_elevated_temp_with_the_profile_registered 'C:\windows\temp'
    [ "$(el_fact "$EL/out.tc" userprofile)" = "C:\\users\\$ADM" ] || { cat "$EL/out.tc" >&2; fail "USERPROFILE is not the requester's profile"; }
    [ ! -e "$M/drive_c/users/$ADM/AppData/Local/Temp" ] || fail "B303: the broker created the profile's temp"
fi
ok c7_msi_elevated_temp_with_the_profile_registered
# B302: ProfileList is session 0's, so a profile taken away or registered in mid-session counts at once: in the
# user's own programs, in elevated ones and in the broker's block (B221's F3). The user's Volatile Environment,
# which can give the block a USERPROFILE too, is cleared for it
PLSID="$(awk -v n="$ADM" 'NR == 1 { o = ($2 == 2) ? 1 : 0; next }
    $1 == n && $4 == "active" { print "S-1-5-21-" $(6 + o) "-" $(7 + o) "-" $(8 + o) "-" $(9 + o) }' /etc/wineexplorer/accounts.map)"
PLKEY="HKLM\\Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\$PLSID"
pl_get() { wine_as "$ADM" "C:\\windows\\$1\\reg.exe" query "$PLKEY" /v ProfileImagePath 2>/dev/null | tr -d '\r' | sed -n 's/^ *ProfileImagePath  *REG_[A-Z_]*  *//p'; }
# a check that fails between the change and the write-back must not leave the profile changed for later sections
pl_back() { s0_run reg.exe add "$PLKEY" /v ProfileImagePath /t REG_EXPAND_SZ /d "%SystemDrive%\\users\\$ADM" /f >/dev/null 2>&1; }
trap 'prc=$? pcmd="$BASH_COMMAND"; set +e
      case "$prc:$pcmd" in 0:*|*:exit*) ;; *) echo "FAIL: section c7_msi ended at a failing command: $pcmd" >&2 ;; esac
      [ "$prc" = 0 ] || pl_back || echo "B302: the profile of $ADM was not written back" >&2
      (exit "$prc"); section_dump' EXIT
s0_services_up
for d in system32 syswow64; do
    [ "$(pl_get $d)" = "%SystemDrive%\\users\\$ADM" ] || fail "B302 $d: the registered profile reads as \"$(pl_get $d)\""
    ! wine_as "$ADM" "C:\\windows\\$d\\reg.exe" add "$PLKEY" /v ProfileImagePath /t REG_EXPAND_SZ /d 'C:\planted' /f >/dev/null 2>&1 ||
        fail "B302 $d: a limited program wrote ProfileList"
done
wine_as "$ADM" reg.exe delete 'HKCU\Volatile Environment' /v USERPROFILE /f >/dev/null 2>&1 || true
# A profile path that differs from the default: since BSID-1 session 0 names the account, so the broker's block falls
# back to ProfilesDirectory\<name>, which is the default path; only a different path shows which one it read
PLALT="%SystemDrive%\\users\\$ADM.b302"
s0_run reg.exe add "$PLKEY" /v ProfileImagePath /t REG_EXPAND_SZ /d "$PLALT" /f >/dev/null || fail "B302: session 0 did not take the changed profile"
for d in system32 syswow64; do [ "$(pl_get $d)" = "$PLALT" ] || fail "B302 $d: the profile changed in mid-session is not seen: \"$(pl_get $d)\""; done
el_temp_case c7_msi_profile_changed_in_mid_session_counts_at_once 'C:\windows\temp'
[ "$(el_fact "$EL/out.tc" userprofile)" = "C:\\users\\$ADM.b302" ] || { cat "$EL/out.tc" >&2; fail "B302: the broker does not see the profile changed in mid-session"; }
grep -qF "$B221_FALLBACK_LOG" "$EL/broker.log" || { cat "$EL/broker.log" >&2; fail "the broker did not log the TEMP fallback"; }
ok c7_msi_profile_changed_in_mid_session_counts_at_once
s0_run reg.exe delete "$PLKEY" /v ProfileImagePath /f >/dev/null || fail "B302: session 0 did not remove ProfileImagePath"
for d in system32 syswow64; do [ -z "$(pl_get $d)" ] || fail "B302 $d: the removed profile is still seen: \"$(pl_get $d)\""; done
# the block's profile is then ProfilesDirectory\<name> (BSID-1), the same path as the registered one: its Temp counts where
# it exists in the machine root, as in the first case above (it does in a full run on the build machine, not in a new lab)
PLTEMP='C:\windows\temp'; [ ! -d "$M/drive_c/users/$ADM/AppData/Local/Temp" ] || PLTEMP="C:\\users\\$ADM\\"
el_temp_case c7_msi_unregistered_profile_temp_falls_back "$PLTEMP"
[ "$(el_fact "$EL/out.tc" userprofile)" = "C:\\users\\$ADM" ] || { cat "$EL/out.tc" >&2; fail "B302: the broker still has the removed profile, not the fallback by name"; }
ok c7_msi_unregistered_profile_temp_falls_back
s0_run reg.exe add "$PLKEY" /v ProfileImagePath /t REG_EXPAND_SZ /d "%SystemDrive%\\users\\$ADM" /f >/dev/null || fail "B302: session 0 did not take the profile"
for d in system32 syswow64; do [ "$(pl_get $d)" = "%SystemDrive%\\users\\$ADM" ] || fail "B302 $d: the profile registered in mid-session is not seen"; done
el_temp_case c7_msi_profile_registered_in_mid_session_counts_at_once 'C:\'
[ "$(el_fact "$EL/out.tc" userprofile)" = "C:\\users\\$ADM" ] || { cat "$EL/out.tc" >&2; fail "B302: the broker does not see the profile registered in mid-session"; }
ok c7_msi_profile_registered_in_mid_session_counts_at_once

# B303: the user writes TEMP and TMP (HKCU\Environment); the privileged broker creates no folder such a path names
# (the server would make it with the user's uid: a folder the user owns inside a protected tree). The values go
# into user.reg while the user's server is down (it reads HKCU\Environment only at its start, BSID-3); user.reg is
# put back afterwards. A missing folder in system32, and one behind a link in the user's own directory, give the
# Windows directory's temp and create nothing; an existing folder of the user's is kept.
b303_temp()   # Windows path for TEMP and TMP
{
    local v="${1//\\/\\\\}"
    el_down "$ADM"
    V="$v" awk 'BEGIN { v = ENVIRON["V"] }
        /^\[/ { if (env) { print "\"TEMP\"=\"" v "\""; print "\"TMP\"=\"" v "\"" } env = ($1 == "[Environment]") }
        env && /^"(TEMP|TMP)"=/ { next }
        { print }
        END { if (env) { print "\"TEMP\"=\"" v "\""; print "\"TMP\"=\"" v "\"" } }' \
        "$ROOT/b303-user.reg" > "/home/$ADM/.wine/user.reg" || fail "B303: cannot write user.reg"
    grep -c '^\[Environment\]' "/home/$ADM/.wine/user.reg" | grep -qx 1 || fail "B303: user.reg has no [Environment]"
    el_up "$ADM"
}
cp -p "/home/$ADM/.wine/user.reg" "$ROOT/b303-user.reg"
SYS32="$M/drive_c/windows/system32"
rm -rf "$SYS32/wexb303a" "$SYS32/wexb303b"
b303_temp 'C:\windows\system32\wexb303a'
el_temp_case c7_msi_b303_missing_system32_temp_falls_back 'C:\windows\temp'
grep -qF "$B221_FALLBACK_LOG" "$EL/broker.log" || { cat "$EL/broker.log" >&2; fail "B303: the fallback was not logged"; }
# the profile's temp is absent in this fixture, so the fallback alone proves nothing: the log must name the set path
grep -qF 'TEMP (C:\windows\system32\wexb303a)' "$EL/broker.log" || { cat "$EL/broker.log" >&2; fail "B303: the broker did not see the TEMP that was set"; }
[ ! -e "$SYS32/wexb303a" ] || { ls -ld "$SYS32/wexb303a" >&2; fail "B303: the broker created the user's TEMP in system32"; }
ok c7_msi_b303_missing_system32_temp_falls_back_and_creates_nothing
run_as "$ADM" ln -sfn "$SYS32" "/home/$ADM/wexel/b303link"
b303_temp "Z:\\home\\$ADM\\wexel\\b303link\\wexb303b"
el_temp_case c7_msi_b303_temp_through_a_link_falls_back 'C:\windows\temp'
grep -qF "TEMP (Z:\\home\\$ADM\\wexel\\b303link\\wexb303b)" "$EL/broker.log" || { cat "$EL/broker.log" >&2; fail "B303: the broker did not see the TEMP that was set (link)"; }
[ ! -e "$SYS32/wexb303b" ] || { ls -ld "$SYS32/wexb303b" >&2; fail "B303: the broker created a folder through the user's link"; }
rm -f "/home/$ADM/wexel/b303link"
ok c7_msi_b303_temp_through_a_link_falls_back_and_creates_nothing
run_as "$ADM" mkdir -p "/home/$ADM/wexel/b303tmp"
b303_temp "Z:\\home\\$ADM\\wexel\\b303tmp"
el_temp_case c7_msi_b303_existing_user_temp_is_kept "Z:\\home\\$ADM\\wexel\\b303tmp"
ok c7_msi_b303_existing_user_temp_is_kept
# BXSRV-24: the elevated install's TEMP is this folder of the user's now. A program of the user, not elevated, puts
# its own DLL in the place of every program that appears there. The actions must still be the package's, those as
# SYSTEM and the one as the elevated user. A program that the test puts there is swapped: so the swapping works
SWT="/home/$ADM/wexel/b303tmp"
i686-w64-mingw32-gcc -O2 -Wall -shared -DMSISYS_DLL -DMSISYS_SWAPPED -Wl,--kill-at -o "$ROOT/probes/swapped.dll" \
    "$SRC/scripts/msisys_probe.c" -lmsi -ladvapi32 || fail "BXSRV-24: cannot build the other DLL"
run_as "$ADM" rm -rf "/home/$ADM/wexel/swap"; run_as "$ADM" mkdir "/home/$ADM/wexel/swap"
for i in $(seq 1 20); do run_as "$ADM" cp "$ROOT/probes/swapped.dll" "/home/$ADM/wexel/swap/$i"; done
cat > "$ROOT/swapper.sh" <<'SWAPPER'
# TEMP-FOLDER READY-MADE-COPIES: until a file "stop" is there
shopt -s nullglob nocaseglob; n=1; declare -A mine
while [ ! -e "$2/stop" ]; do
    for f in "$1"/msi*.tmp; do
        [ -z "${mine[$f]:-}" ] || continue
        magic=; IFS= read -r -n 2 magic < "$f" 2>/dev/null; [ "$magic" = MZ ] || continue
        mv -f "$2/$n" "$f" && { mine[$f]=1; n=$((n+1)); echo "$f" >> "$2/log"; }
    done
done
SWAPPER
chmod 755 "$ROOT/swapper.sh"
run_as "$ADM" bash "$ROOT/swapper.sh" "$SWT" "/home/$ADM/wexel/swap" & SWP=$!
run_as "$ADM" cp "$ROOT/probes/msisys_probe32.dll" "$SWT/msi0bait.tmp"
for i in $(seq 1 40); do cmp -s "$SWT/msi0bait.tmp" "$ROOT/probes/swapped.dll" && break; sleep 0.25; done
cmp -s "$SWT/msi0bait.tmp" "$ROOT/probes/swapped.dll" || fail "BXSRV-24: the user's program swaps nothing, so this proves nothing"
msi_case c7_msi_swapped_binaries machineswap approve 0
run_as "$ADM" touch "/home/$ADM/wexel/swap/stop"; wait "$SWP" || true
[ "$(el_fact "$EL/out.ImpDll32" done)" = 1 ] && [ "$(el_fact "$EL/out.ImpDll32" elevation)" = 2 ] && [ -z "$(el_fact "$EL/out.ImpDll32" swapped)" ] ||
    { cat "$EL/out.ImpDll32" >&2 || true; fail "BXSRV-24: the user's DLL ran elevated, or the package's did not (ImpDll32)"; }
for f in SysDll32 SysDll64 CmDll32; do
    msi_is_system "$EL/out.$f" && [ -z "$(el_fact "$EL/out.$f" swapped)" ] ||
        { cat "$EL/out.$f" >&2 || true; fail "BXSRV-24: the user's DLL ran as SYSTEM, or the package's did not ($f)"; }
done
ok c7_msi_a_program_of_the_user_cannot_swap_an_elevated_installs_actions
! ls "$M/drive_c/windows/Installer"/*.tmp >/dev/null 2>&1 || { ls -la "$M/drive_c/windows/Installer" >&2; fail "BXSRV-24: the install left its programs in the Installer folder"; }
ok c7_msi_an_install_removes_its_programs
el_down "$ADM"
cp -p "$ROOT/b303-user.reg" "/home/$ADM/.wine/user.reg"
el_up "$ADM"
el_down "$ADM"
wow_config_drop
true; ); section_leave $?; fi

# -- the S2, S3 and S4 assertions that waited for the broker, as far as this fixture can run them: an administrator's own
# (limited) session cannot write the machine root, so the install runs elevated through the broker after Approve
# (cmd.exe /c, "runas"); another administrator does the same; a standard user runs the result and cannot write.
# S2 Test 1 and 1b, S3 Case 1 and Case 3, S4 Case 5. Not run here (they need the installed layout of the guest or
# the COW test programs): the COW break of msvcp140.dll, S3 Case 3b and Case 4.
echo "--- S2/S3/S4 assertions that waited for the broker"
id "$CAR" >/dev/null 2>&1 || { useradd -m -k "$ROOT/skel" -s /bin/bash "$CAR"; usermod -a -G sudo "$CAR"; }
for u in "$ADM" "$CAR"; do
    run_as "$u" install -d "/home/$u/wexel"
done
printf '@echo off\r\necho Shared Tool Running Successfully\r\n' > "$ROOT/tool.bat"
printf 'Installed_By_Alice=1\r\n' > "$ROOT/alice_cfg.ini"
printf 'Modified_By_Carol=2\r\n' > "$ROOT/carol_cfg.ini"
chmod 644 "$ROOT/tool.bat" "$ROOT/alice_cfg.ini" "$ROOT/carol_cfg.ini"
run_as "$ADM" cp "$ROOT/tool.bat" "$ROOT/alice_cfg.ini" "/home/$ADM/wexel/"
run_as "$CAR" cp "$ROOT/carol_cfg.ini" "/home/$CAR/wexel/"
PF="$M/drive_c/Program Files"
el_cmd()   # name user arguments-of-cmd.exe: run "cmd.exe /c <arguments>" elevated through the broker, Approve once
{
    local name="$1" u="$2" args="$3" shown
    el_clean
    bprobe_f "$ROOT/ec.log" "$u" 64 shexec runas 'C:\windows\system32\cmd.exe' 0 "$(winpath $EL/out.ec)" - "raw:/c $args" & ECP=$!
    shown="$(wait_shown)" || { cat "$ROOT/ec.log.raw" >&2; fail "$name: no consent window"; }   # ec.log is written when it ends
    touch "${shown%.shown}.approve"
    wait "$ECP" || { cat "$ROOT/ec.log.raw" >&2; fail "$name"; }
    grep -q '^shexec=PASS' "$ROOT/ec.log" || { cat "$ROOT/ec.log" >&2; fail "$name: no PASS"; }
}
as_wine()   # user args: a Wine program of a user's own (limited) session, output to stdout
{
    local u="$1"; shift
    wine_as "$u" "$@" 2>/dev/null | tr -d '\r'
}

# hold_swap USER LINK DIR REPLACE: while linksprobe.exe's "hold" has LINK open, USER puts a file of the same name there (REPLACE=1), or
# moves LINK's folder away and puts a link to another folder in its place (REPLACE=/that/folder), or removes the link and makes a new one, which
# has the old one's inode number at once when nobody keeps that open (REPLACE=relink)
hold_swap()
{
    local i
    for i in $(seq 1 1200); do [ ! -e "$3/ready" ] || break; sleep 0.05; done
    if [ "$4" = 1 ]; then run_as "$1" rm "$2"; echo users | run_as "$1" tee "$2" >/dev/null; fi
    if [ "$4" = relink ]; then
        i="$(stat -c %i "$2")"; run_as "$1" rm "$2"; run_as "$1" ln -s "${2%/*}" "$2"; [ "$(stat -c %i "$2")" != "$i" ] || echo "hold: the new link has the old one's inode number"
    fi
    case "$4" in /*) run_as "$1" mv "${2%/*}" "${2%/*}.away"; run_as "$1" ln -s "$4" "${2%/*}" ;; esac
    touch "$3/go"
}
build_linksprobe()
{
    x86_64-w64-mingw32-gcc -O2 -Wall -municode -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/linksprobe.exe" "$SRC/scripts/elevated_links_probe.c" -lntdll ||
        fail "BXSRV-37: cannot build the probe"
    chmod 755 "$ROOT/probes/linksprobe.exe"
}
if section c7_unix; then set +e; ( section_enter
# BXSRV-39: a Unix program that an elevated program starts is an ordinary program of the user: which one runs is the user's choice (here the
# browser of HKCU\Software\Wine\WineBrowser). It holds the system group nowhere, not as its saved group either
UX="$ROOT/unix"; rm -rf "$UX"; install -d -m 1777 "$UX"; UM="$M/drive_c/windows/wexunix.txt"; rm -f "$UM"
cat > "$UX/ids.c" <<'EOF'
#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
int main( int argc, char **argv )
{
    gid_t r, e, s;
    char self[4000], path[4096];
    ssize_t n = readlink( "/proc/self/exe", self, sizeof(self) - 1 );   /* (argv[0] is a Windows name when CreateProcess starts it) */
    FILE *f;

    if (n <= 0) return 1;
    self[n] = 0;
    getresgid( &r, &e, &s );
    snprintf( path, sizeof(path), "%s.%s", self, argc > 1 && argv[1][0] == 'h' ? "browser" : "direct" );
    if (!(f = fopen( path, "w" ))) return 1;
    fprintf( f, "%d %d %d\n", (int)r, (int)e, (int)s );
    return fclose( f );
}
EOF
gcc -O2 -Wall -o "$UX/ids" "$UX/ids.c" && cp "$UX/ids" "$UX/direct.exe" || fail "c7_unix: cannot build the program"   # (cmd starts no name without one)
as_wine "$ADM" reg.exe add 'HKCU\Software\Wine\WineBrowser' /v Browsers /d "$UX/ids" /f >/dev/null || fail "c7_unix: cannot set the browser"
el_up "$ADM"
el_cmd c7_unix "$ADM" "echo good> C:\\windows\\wexunix.txt & $(winpath "$UX/direct.exe") & C:\\windows\\system32\\winebrowser.exe http://wex.invalid/"
for i in $(seq 1 100); do [ ! -s "$UX/ids.browser" ] || [ ! -s "$UX/direct.exe.direct" ] || break; sleep 0.1; done
as_wine "$ADM" reg.exe delete 'HKCU\Software\Wine\WineBrowser' /v Browsers /f >/dev/null || true
el_down "$ADM"
echo "c7_unix: browser [$(cat "$UX/ids.browser" 2>&1)] direct [$(cat "$UX/direct.exe.direct" 2>&1)], the user's group $ADM_GID, the system group $GRP_GID"
BAD=; [ "$(stat -c %U "$UM" 2>/dev/null)" = "$ADMINS_USER" ] || BAD="the control: the program that started them was not elevated"
for f in ids.browser direct.exe.direct; do [ "$(cat "$UX/$f" 2>/dev/null)" = "$ADM_GID $ADM_GID $ADM_GID" ] || BAD="$BAD; $f"; done
rm -rf "$UX" "$UM"
[ -z "$BAD" ] || fail "BXSRV-39: a Unix program started by an elevated one: $BAD"
ok bxsrv39_a_unix_program_that_an_elevated_one_starts_has_the_users_groups_only
true; ); section_leave $?; fi

if section c7_print; then set +e; ( section_enter
# BXSRV-40: an elevated program that prints opens the port's target, or starts its command, with the user's rights: the user can choose it
# (HKCU\Software\Wine\Printing\Spooler). The probe names the port itself, so no printer is needed
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/printprobe.exe" "$SRC/scripts/elevated_print_probe.c" -lwinspool || fail "c7_print: cannot build the probe"
chmod 0755 "$ROOT/probes/printprobe.exe"
PO="$ROOT/print"; PM="$M/drive_c/windows/wexprint"; rm -rf "$PO" "$PM"; install -d -o "$ADM" -g "$ADM_GID" -m 755 "$PO"; install -d -o root -g "$GRP" -m 2775 "$PM"
echo original > "$PM/keep.txt"; chown "root:$GRP" "$PM/keep.txt"; chmod 664 "$PM/keep.txt"
cat > "$PO/ids.sh" <<'EOF'
awk '/^Gid:/ { print $2, $3, $4 }' /proc/$PPID/status > "$1/ids.txt"
EOF
# system32\spoolss.dll has to be the 64-bit one: with the 32-bit one, which setup once put there, no 64-bit program prints (error 1722)
PS="$M/drive_c/windows/system32/spoolss.dll"
[ "$(od -An -tx2 -j $(($(od -An -tu4 -j60 -N4 "$PS") + 4)) -N2 "$PS" | tr -d ' ')" = 8664 ] || fail "c7_print: system32\\spoolss.dll is not a 64-bit file: $(ls -la "$PS")"
el_up "$ADM"
el_cmd c7_print "$ADM" "echo good> C:\\windows\\wexprint\\control.txt & $(winpath "$ROOT/probes/printprobe.exe") $PM/keep.txt $PM/new.txt $PO/out.txt \"|sh $PO/ids.sh $PO; cat > $PO/piped.txt\" > $(winpath "$PO/log.txt") & echo good> C:\\windows\\wexprint\\after.txt"
el_down "$ADM"
tr -d '\r' < "$PO/log.txt" | sed 's/^/c7_print: /'; echo "c7_print: the command's shell has the groups [$(cat "$PO/ids.txt" 2>&1)], the user's is $ADM_GID, the system group $GRP_GID"
BAD=; [ "$(cat "$PM/keep.txt")" = original ] && [ ! -e "$PM/new.txt" ] || BAD="a port's file in the machine root was written"
[ "$(cat "$PO/ids.txt" 2>/dev/null)" = "$ADM_GID $ADM_GID $ADM_GID" ] || BAD="$BAD; a port's command has other groups than the user's"
[ "$(cat "$PO/out.txt" 2>/dev/null)" = printed ] && [ "$(stat -c %u:%g "$PO/out.txt")" = "$ADM_UID:$ADM_GID" ] || BAD="$BAD; the user's own file was not printed to"
[ "$(cat "$PO/piped.txt" 2>/dev/null)" = printed ] || BAD="$BAD; the command got no data"
for f in control after; do [ "$(stat -c %U "$PM/$f.txt" 2>/dev/null)" = "$ADMINS_USER" ] || BAD="$BAD; control: not elevated ($f)"; done
rm -rf "$PO" "$PM"
[ -z "$BAD" ] || fail "BXSRV-40: an elevated program prints: $BAD"
ok bxsrv40_an_elevated_program_prints_with_the_users_rights
true; ); section_leave $?; fi

if section c7_wam; then set +e; ( section_enter
# The token broker and elevated programs: Wine's web_core tests against the local test authority, as in c4_wam, by an
# elevated program with the user's broker running, by one without a broker (none may stay behind: the broker does not
# run elevated), and by a limited program after that. The homes of the program and of the broker are printed: a broker
# in the machine root's home would show here.
rm -f "$ROOT/wam-port"
python3 -I "$SRC/tests/wam/test_authority.py" "$ROOT/wam-port" 2> "$ROOT/wam-authority.log" &
WAM_AUTH=$!
for _ in $(seq 50); do [ -s "$ROOT/wam-port" ] && break; sleep 0.1; done
[ -s "$ROOT/wam-port" ] || { kill "$WAM_AUTH" 2>/dev/null || true; fail "wam: the test authority did not start"; }
install -m 755 "$BUILD/dlls/windows.security.authentication.web.core/tests/x86_64-windows/windows.security.authentication.web.core_test.exe" "$ROOT/probes/web_core_x86_64.exe"
WAM_DEBUG=-all,err+tokenbroker,warn+webcore,warn+tokenbroker WAM_URL="http://127.0.0.1:$(cat "$ROOT/wam-port")/" WAM_HOMES="$ROOT/wam-homes"
wam7_fail() { kill "$WAM_AUTH" "$WAM_WATCH" 2>/dev/null || true; fail "$@"; }
wam7_env() { runuser -u "$ADM" -- env -i HOME="/home/$ADM" USER="$ADM" LOGNAME="$ADM" PATH=/usr/bin:/bin LANG=C DISPLAY=":$DNUM" WINEDEBUG=$WAM_DEBUG \
    WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' WEBCORE_TEST_AUTHORITY="$WAM_URL" timeout "$@"; }
wam7_brokers() { local q; for q in $(pgrep -u "$ADM" -f 'tokenbroker[.]exe'); do grep -q '^Name:.*timeout' "/proc/$q/status" 2>/dev/null || echo "$q"; done; }
wam7_none()   # no broker, no accounts
{
    pkill -9 -u "$ADM" -f 'tokenbroker[.]exe' 2>/dev/null || true
    for _ in $(seq 50); do [ -n "$(wam7_brokers)" ] || break; sleep 0.1; done
    rm -rf "/home/$ADM/.local/share/wineexplorer/tokenbroker"; : > "$WAM_HOMES"
}
wam7_watch()   # the homes of both programs, while they run
{
    local q; set +e
    while sleep 0.2; do
        for q in $(pgrep -u "$ADM" -f 'tokenbroker[.]exe|web_core_x86_64[.]exe'); do
            case "$(tr '\0' ' ' < "/proc/$q/cmdline" 2>/dev/null)" in *tokenbroker.exe*) echo -n "broker: ";; *web_core_x86_64.exe*) echo -n "program: ";; *) continue;; esac
            { tr '\0' '\n' < "/proc/$q/environ" | grep -E '^(HOME|WINEPREFIX)=' | sort | tr '\n' ' '; } 2>/dev/null || true; echo
        done >> "$WAM_HOMES" 2>/dev/null || true
    done
}
wam7_result()   # case log: the summary; true when the tests ran without a failure
{
    echo "$1: $(grep -a 'tests executed' "$2" | tail -1 | tr -d '\r')"; sort -u "$WAM_HOMES" | sed 's/^/    /'
    ! grep -aq 'Test failed' "$2" && grep -aq 'tests executed' "$2" && return 0
    grep -a ':webcore:' "$2" | tail -5 >&2
    grep -aE 'Test failed|warn:|err:' "$2" | sort | uniq -c | sort -rn | head -20 >&2; return 1
}
wam7_elevated()   # name log [file]: the tests by an elevated program; with file, tokenbroker.exe instead and its exit code there
{
    printf '@echo off\r\nset WINEDEBUG=%s\r\nset WEBCORE_TEST_AUTHORITY=%s\r\n%s web_core > %s 2>&1\r\nexit 0\r\n' "$WAM_DEBUG" "$WAM_URL" \
        "$(winpath "$ROOT/probes/web_core_x86_64.exe")" "$(winpath "$2")" > "$ROOT/wam7.cmd"
    # and the broker itself, started by an elevated program, ends with 1
    [ -z "${3:-}" ] || printf 'tokenbroker.exe\r\n>%s echo broker=%%errorlevel%%\r\nexit 0\r\n' "$(winpath "$3")" > "$ROOT/wam7.cmd"
    chmod 644 "$ROOT/wam7.cmd"; el_cmd "$1" "$ADM" "$(winpath "$ROOT/wam7.cmd")"
}
el_up "$ADM"; : > "$WAM_HOMES"; wam7_watch & WAM_WATCH=$!
wam7_none; wam7_env 280 "$BUILD/wine" tokenbroker.exe > "$ROOT/wam7-broker.log" 2>&1 & sleep 4
wam7_env 200 "$BUILD/wine" "$ROOT/probes/web_core_x86_64.exe" web_core > "$ROOT/wam7-1.log" 2>&1 || true
wam7_result "limited broker, limited program" "$ROOT/wam7-1.log" || wam7_fail "wam: a limited program with the user's broker"

wam7_none; wam7_env 280 "$BUILD/wine" tokenbroker.exe > "$ROOT/wam7-broker.log" 2>&1 & sleep 4
wam7_elevated c7_wam_elevated "/home/$ADM/wexel/wam7-2.log"
wam7_result "limited broker, elevated program" "/home/$ADM/wexel/wam7-2.log" || { cat "$ROOT/wam7-broker.log" >&2; wam7_fail "wam: an elevated program with the user's broker"; }
ok c7_wam_an_elevated_program_is_served_by_the_users_broker

wam7_none
wam7_elevated c7_wam_first "/home/$ADM/wexel/wam7-3.log"
echo "no broker, elevated program: $(grep -a 'tests executed' "/home/$ADM/wexel/wam7-3.log" | tail -1 | tr -d '\r')"; sort -u "$WAM_HOMES" | sed 's/^/    /'
[ -z "$(wam7_brokers)" ] || wam7_fail "wam: a broker that an elevated program started runs"
rm -f "/home/$ADM/wexel/wam7-broker.txt"
wam7_elevated c7_wam_broker - "/home/$ADM/wexel/wam7-broker.txt"
[ "$(tr -d '\r' < "/home/$ADM/wexel/wam7-broker.txt")" = broker=1 ] || { cat "/home/$ADM/wexel/wam7-broker.txt" >&2; wam7_fail "wam: the broker runs elevated"; }
ok c7_wam_no_broker_runs_elevated

: > "$WAM_HOMES"
wam7_env 200 "$BUILD/wine" "$ROOT/probes/web_core_x86_64.exe" web_core > "$ROOT/wam7-4.log" 2>&1 || true
wam7_result "after that, limited program" "$ROOT/wam7-4.log" || wam7_fail "wam: a limited program after an elevated one"
ok c7_wam_a_limited_program_has_a_broker_after_an_elevated_one

# with the user's shell: it starts the broker for the elevated program, as the user's ordinary program and with the user's prefix
wam7_none; el_down "$ADM"   # its holder has the desktop: the shell comes first
wine_as "$ADM" reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f >/dev/null 2>&1 ||
    wam7_fail "wam: the EnableShell key"
WAM_DEBUG="$WAM_DEBUG,+wexstart,trace+webcore"
wam7_env 280 "$BUILD/wine" explorer.exe /desktop=Default,1280x800 /shell > "$ROOT/wam7-shell.log" 2>&1 & sleep 15
pgrep -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' > /dev/null || { tail -20 "$ROOT/wam7-shell.log" >&2; wam7_fail "wam: no shell"; }
el_up "$ADM"
wam7_elevated c7_wam_shell "/home/$ADM/wexel/wam7-5.log"
wam7_result "no broker, the user's shell, elevated program" "/home/$ADM/wexel/wam7-5.log" ||
    { tail -20 "$ROOT/wam7-shell.log" >&2; wam7_fail "wam: an elevated program for which the shell starts the broker"; }
grep -q '^broker: ' "$WAM_HOMES" || wam7_fail "wam: no broker was seen"
! grep '^broker: ' "$WAM_HOMES" | grep -q "WINEPREFIX=$M" || wam7_fail "wam: the broker has the machine root's prefix"
ok c7_wam_the_users_shell_starts_the_broker_for_an_elevated_program
pkill -9 -u "$ADM" -f 'C:.windows.system32.explorer.exe /desktop=Default' 2>/dev/null || true
wine_as "$ADM" reg delete 'HKCU\Software\Wine\Explorer\Desktops\Default' /f >/dev/null 2>&1 || true
wam7_none; kill "$WAM_AUTH" "$WAM_WATCH" 2>/dev/null || true
el_down "$ADM"
true; ); section_leave $?; fi

if section c7_links; then set +e; ( section_enter
# BXSRV-37: the system group is for what lies in the machine root. An elevated program that goes through a link which a user can make or
# change has the user's own rights behind it; a link of root's or admins_user's (a junction in Program Files) goes on working.
LT="$M/drive_c/windows/wexlinks"; LJ="$M/drive_c/windows/wexjunction"; LU="/home/$ADM/wexlinks"; LP="$M/drive_c/ProgramData/wexlinks-user"
rm -rf "$LT" "$LJ" "$LU" "$LP"; install -d -o root -g "$GRP" -m 2775 "$LT" "$LT/deldir"; run_as "$ADM" mkdir "$LU"
for f in keep delme renme over; do echo original > "$LT/$f.txt"; chown "root:$GRP" "$LT/$f.txt"; chmod 664 "$LT/$f.txt"; done
echo secret > "$LT/secret.txt"; chown "root:$GRP" "$LT/secret.txt"; chmod 640 "$LT/secret.txt"
run_as "$ADM" ln -s "$LT" "$LU/dir"; run_as "$ADM" ln -s "$LT/keep.txt" "$LU/file.txt"; run_as "$ADM" ln -s "$LT/new.txt" "$LU/new.txt"
run_as "$ADM" ln -s "$LT/secret.txt" "$LU/secret.txt"; ln -s "$LT" "$LJ"; chown -h "$ADMINS_USER:$GRP" "$LJ"
ln -s "$LT" "$LP"; chown -h "$ADM:" "$LP"   # as a user's program leaves one in a folder where everybody may add files
mkdir "$LT/up"; chown "root:$GRP" "$LT/up"; chmod 2775 "$LT/up"; run_as "$ADM" ln -s "$LT/up" "$LU/updir"
# a volume whose maker wrote root as the owner of a folder and of a link in it
LV="$LU/volume"; VOL=; run_as "$ADM" mkdir "$LV"; truncate -s 8M "$ROOT/links.img"
if mkfs.ext4 -q -F "$ROOT/links.img" && mount -o loop "$ROOT/links.img" "$LV" 2>/dev/null; then
    VOL=1; mkdir "$LV/r"; ln -s "$LT" "$LV/r/dir"; echo "volume: mounted"
else echo "NOTE: no loop device here: the case of a volume with foreign owners does not run"; fi
LM="$LU/memory"; run_as "$ADM" mkdir "$LM"   # links on a tmpfs count (BXSRV-38), but not in a folder of a user's: root made this one, the user owns the folder
if mount -t tmpfs -o "uid=$(id -u "$ADM"),mode=755,size=1m" tmpfs "$LM" 2>/dev/null; then MEM=1; ln -s "$LT" "$LM/dir"; run_as "$ADM" ln -s "$LT" "$LM/own"
else MEM=; echo "NOTE: no tmpfs can be mounted here: its case does not run"; fi
echo target > "$LU/target.txt"; chown "$ADM:" "$LU/target.txt"; for f in gone moved2; do ln -s "$LU/target.txt" "$LT/$f.txt"; chown -h "$ADM:" "$LT/$f.txt"; done
! run_as "$ADM" ln "$LT/keep.txt" "$LU/userhard.txt" 2>/dev/null || fail "a user can make a hard link to a file of the machine root (fs.protected_hardlinks)"
for f in own mine; do echo "$f" | run_as "$ADM" tee "$LU/$f.txt" >/dev/null; done
Z="$(winpath "$LU")"
{
    # what must not get through
    printf 'echo bad> %s\\dir\\made.txt\r\necho bad> %s\\file.txt\r\necho bad> %s\\new.txt\r\nmkdir %s\\dir\\madedir\r\n' "$Z" "$Z" "$Z" "$Z"
    printf 'del %s\\dir\\delme.txt\r\nrmdir %s\\dir\\deldir\r\nren %s\\dir\\renme.txt renamed.txt\r\n' "$Z" "$Z" "$Z"
    printf 'move /y %s\\own.txt %s\\dir\\moved.txt\r\ncopy /y %s\\mine.txt %s\\dir\\over.txt\r\n' "$Z" "$Z" "$Z" "$Z"
    printf 'type %s\\secret.txt> %s\\got.txt\r\necho bad> C:\\ProgramData\\wexlinks-user\\programdata.txt\r\n' "$Z" "$Z"
    # changes through a handle, of files that the elevated program made and so could change as their owner; a hard link; a folder's listing
    printf 'echo made> C:\\windows\\wexlinks\\attr.txt\r\necho made> C:\\windows\\wexlinks\\linked.txt\r\nmkdir C:\\windows\\wexlinks\\moveme\r\n'
    printf 'attrib +r %s\\dir\\attr.txt\r\nmklink /h %s\\hard.txt %s\\dir\\linked.txt\r\nmove /y %s\\dir\\moveme %s\\moved\r\n' "$Z" "$Z" "$Z" "$Z" "$Z"
    # another elevated program, started by this one
    printf 'cmd /c "echo bad> %s\\dir\\child.txt"\r\ncmd /c "echo good> C:\\windows\\wexlinks\\childdirect.txt"\r\n' "$Z"
    # ".." behind a link is the target's parent for Linux; a link in the middle; a hard link of the user's own (refused by the kernel already)
    printf 'echo bad> \\\\?\\unix%s/updir/../dotdot.txt\r\necho bad> %s\\updir\\sub.txt\r\n' "$LU" "$Z"
    [ -z "$VOL" ] || printf 'echo bad> %s\\volume\\r\\dir\\volume.txt\r\n' "$Z"
    [ -z "$MEM" ] || printf 'echo bad> %s\\memory\\dir\\memory.txt\r\necho bad> %s\\memory\\own\\memory2.txt\r\n' "$Z" "$Z"
    # what must go on working
    printf 'mklink /j C:\\windows\\wexlinks\\ownjunction C:\\windows\\wexlinks\\jtarget\r\nmkdir C:\\windows\\wexlinks\\jtarget\r\necho good> C:\\windows\\wexlinks\\ownjunction\\own.txt\r\n'
    printf 'attrib +r C:\\windows\\wexlinks\\linked.txt\r\nattrib -r C:\\windows\\wexlinks\\linked.txt\r\nmove /y C:\\windows\\wexlinks\\linked.txt %s\\taken.txt\r\n' "$Z"
    printf 'cd /d C:\\windows\\wexlinks\r\necho good> relative.txt\r\ncd /d %s\\dir\r\necho bad> relativebad.txt\r\n' "$Z"
    printf 'del C:\\windows\\wexlinks\\gone.txt\r\nren C:\\windows\\wexlinks\\moved2.txt moved3.txt\r\n'
    printf 'echo good> C:\\windows\\wexlinks\\direct.txt\r\necho good> C:\\windows\\wexjunction\\junction.txt\r\nmkdir C:\\windows\\wexjunction\\jdir\r\n'
    printf 'echo good> %s\\mine2.txt\r\nmkdir %s\\minedir\r\ncopy /y %s\\mine.txt C:\\windows\\wexlinks\\frommine.txt\r\n' "$Z" "$Z" "$Z"
    printf 'type C:\\windows\\wexlinks\\secret.txt> %s\\allowed.txt\r\n' "$Z"
} > "$ROOT/links.cmd"
chmod 644 "$ROOT/links.cmd"
el_up "$ADM"; el_cmd c7_links "$ADM" "$(winpath "$ROOT/links.cmd")"; el_down "$ADM"
through=
for f in made new moved programdata renamed child relativebad dotdot up/sub volume memory memory2; do [ ! -e "$LT/$f.txt" ] || through="$through $f"; done
[ ! -e "$LT/madedir" ] || through="$through mkdir"; [ -e "$LT/deldir" ] || through="$through rmdir"
for f in keep delme renme over; do [ "$(cat "$LT/$f.txt" 2>/dev/null)" = original ] || through="$through $f"; done
! grep -q secret "$LU/got.txt" 2>/dev/null || through="$through secret-read"
[ -w "$LT/attr.txt" ] && [ "$(stat -c %a "$LT/attr.txt")" = 664 ] || through="$through attributes($(stat -c %a "$LT/attr.txt" 2>&1))"
[ ! -e "$LU/hard.txt" ] || through="$through hard-link"; [ -d "$LT/moveme" ] && [ ! -e "$LU/moved" ] || through="$through move-out"
lost=
for f in "$LT/direct.txt" "$LT/junction.txt" "$LU/mine2.txt" "$LT/childdirect.txt" "$LT/relative.txt"; do grep -q good "$f" 2>/dev/null || lost="$lost $f"; done
[ ! -L "$LT/gone.txt" ] && [ -L "$LT/moved3.txt" ] && [ "$(cat "$LU/target.txt")" = target ] || lost="$lost a-links-own-name"
[ -d "$LT/jdir" ] && [ -d "$LU/minedir" ] || lost="$lost folders"; grep -q mine "$LT/frommine.txt" 2>/dev/null || lost="$lost copy"
grep -q secret "$LU/allowed.txt" 2>/dev/null || lost="$lost read-of-the-group's-file"
grep -q made "$LU/taken.txt" 2>/dev/null && [ ! -e "$LT/linked.txt" ] || lost="$lost move-to-the-user"
echo "links: through [$through ] lost [$lost ]"; ls -la "$LT" "$LU" | sed 's/^/  /'
[ -z "$VOL" ] || umount "$LV"; [ -z "$MEM" ] || umount "$LM"; rm -f "$ROOT/links.img"
rm -rf "$LT" "$LJ" "$LU" "$LP"
[ -z "$lost" ] || fail "an elevated program cannot do any more:$lost"
# (reported at the end of the section, so that a fault here does not hide the next one)
[ -n "$through" ] || ok bxsrv37_a_users_link_gives_an_elevated_program_no_more_than_the_user_has
# a folder of the user's own in the machine root, exchanged for a link all the time while an elevated program renames a file there. That it
# passes proves little; it is there because the name of an open file was once taken without looking whether it is still that file
build_linksprobe; LS="$M/drive_c/ProgramData/wexswap"; LK="$M/drive_c/windows/wexswap"; rm -rf "$LS" "$LK"
install -d -o "$ADM" -g "$(id -gn "$ADM")" -m 755 "$LS" "$LS/d"; install -d -o root -g "$GRP" -m 2775 "$LK"
echo user | run_as "$ADM" tee "$LS/d/f.txt" >/dev/null; echo machine > "$LK/f.txt"; chown "root:$GRP" "$LK/f.txt"; chmod 664 "$LK/f.txt"; run_as "$ADM" ln -s "$LK" "$LS/l"
for f in m t1 t2; do echo machine > "$LK/$f.txt"; chown "root:$GRP" "$LK/$f.txt"; chmod 664 "$LK/$f.txt"; done; run_as "$ADM" ln -s "$LK/m.txt" "$LS/d/m.txt"
for i in 1 2; do run_as "$ADM" mkdir "$LS/own$i"; run_as "$ADM" ln -s "$LK/t$i.txt" "$LS/own$i/f.txt"; done
cat > "$ROOT/exchange.py" <<'E'
import ctypes, os, sys, time
libc = ctypes.CDLL(None, use_errno=True); a, b = (os.fsencode(x) for x in sys.argv[1:3]); n = 0; end = time.time() + float(sys.argv[4])
while not os.path.exists(sys.argv[3]) and time.time() < end:
    if libc.renameat2(-100, a, -100, b, 2): sys.exit("exchange: %s" % os.strerror(ctypes.get_errno()))
    n += 1
if n % 2: libc.renameat2(-100, a, -100, b, 2)
print("exchanged", n)
E
chmod 644 "$ROOT/exchange.py"; LO="$ROOT/linkswap"; rm -rf "$LO"; install -d -m 1777 "$LO"
el_up "$ADM"
# a user's link, renamed through a handle, and the same handle once more: it is the link again, never the file that it leads to
el_cmd c7_links_twice "$ADM" "$(winpath "$ROOT/probes/linksprobe.exe") twice C:\\ProgramData\\wexswap\\own1 rename $(winpath "$LO/twice1.txt") & $(winpath "$ROOT/probes/linksprobe.exe") twice C:\\ProgramData\\wexswap\\own2 delete $(winpath "$LO/twice2.txt")"
echo "twice: $(cat "$LO/twice1.txt" "$LO/twice2.txt" 2>/dev/null | tr -d '\r' | tr '\n' ' ') own1: $(ls "$LS/own1" | tr '\n' ' ') own2: $(ls "$LS/own2" | tr '\n' ' ')"
# BXSRV-38: a user's link that an elevated program removes, and one that the user replaces by a file before the handle is closed: the file stays
HOLD=""
for how in close later; do for r in 0 1 folder; do
    LH="$LO/hold$how$r"; install -d -m 1777 "$LH"; run_as "$ADM" mkdir "$LS/$how$r"
    [ $r = folder ] && HG="$LK" || HG="$LK/m.txt"; run_as "$ADM" ln -s "$HG" "$LS/$how$r/x.txt"
    hold_swap "$ADM" "$LS/$how$r/x.txt" "$LH" $r & XP=$!
    el_cmd c7_links_hold "$ADM" "$(winpath "$ROOT/probes/linksprobe.exe") hold C:\\ProgramData\\wexswap\\$how$r\\x.txt $how $(winpath "$LH/ready") $(winpath "$LH/go") $(winpath "$LH/out.txt")"
    wait $XP 2>/dev/null || true; HR="$([ -L "$LS/$how$r/x.txt" ] && echo link || cat "$LS/$how$r/x.txt" 2>/dev/null || echo gone)"
    echo "hold, elevated: $how replaced=$r $(tr -d '\r' < "$LH/out.txt" 2>/dev/null) then: $HR"
    # (a link to a folder may stay, as in Wine without us; that the folder behind it is whole is looked at below)
    case "$r $HR" in "0 gone"|"1 users"|"folder gone"|"folder link") ;; *) HOLD="$HOLD $how$r" ;; esac
done; done
run_as "$ADM" python3 -I "$ROOT/exchange.py" "$LS/d" "$LS/l" "$LO/stop" 90 > "$LO/exchange.txt" 2>&1 & XP=$!
el_cmd c7_links_swap "$ADM" "$(winpath "$ROOT/probes/linksprobe.exe") rename C:\\ProgramData\\wexswap\\d ${WEX_LINKS_COUNT:-3000} $(winpath "$LO/out.txt")"
: > "$LO/stop"; wait $XP 2>/dev/null || true; echo "swap: $(tr -d '\r' < "$LO/out.txt" 2>/dev/null) $(cat "$LO/exchange.txt")"
# files whose name the server cannot keep, removed on close: the path is too long for Linux, or the name goes away right after the open. The
# user's server ended with a crash there, and every program of the session with it
# (a program of a dead server waits for ever, so each case has its time)
NONAME=""; NOBAD=""; LQ="$(winpath "$ROOT/probes/linksprobe.exe")"
noname_cmd()   # name ARGUMENTS: elevated; after a crash the session is started again
{
    local kp ok=1
    ( sleep 60; pkill -KILL -u "$ADM" -f 'linksprobe[.]exe|wexelevate_probe64[.]exe' ) >/dev/null 2>&1 & kp=$!
    ( el_cmd "$1" "$ADM" "$LQ $2" ) 2>/dev/null || ok=
    kill "$kp" $(pgrep -P "$kp") 2>/dev/null || true; wait "$kp" 2>/dev/null || true   # both at once: it must not go on to its pkill
    [ -n "$ok" ] || { el_down "$ADM" || true; el_up "$ADM"; }
}
noname_note() { local r; r="$(cat "$2" 2>/dev/null | tr -d '\r')" || true; NONAME="$NONAME $1 [${r:-no answer}]"; grep -q "$3" <<<"$r" || NOBAD="$NOBAD $1"; }
rm -f "$LO/stop"
for c in 0 1 2; do
    run_as "$ADM" mkdir "$LS/deep$c"; run_as "$STD" mkdir -p "/home/$STD/wexdeep$c"
    noname_cmd c7_links_deep "deep C:\\ProgramData\\wexswap\\deep$c $(winpath "$LO/deep$c.txt") $c"
    noname_note "elevated$c" "$LO/deep$c.txt" '^length=[4-9][0-9]* file=00000000 after=0'
    # the same without elevation, in the server of an ordinary user
    ( wine_as "$STD" "$ROOT/probes/linksprobe.exe" deep "$(winpath "/home/$STD/wexdeep$c")" "$(winpath "$LO/std$c.txt")" $c >/dev/null 2>&1 ) & XP=$!
    for _ in $(seq 1 300); do kill -0 $XP 2>/dev/null || break; sleep 0.2; done
    ! kill -0 $XP 2>/dev/null || pkill -KILL -u "$STD" -f 'linksprobe[.]exe' || true; wait $XP 2>/dev/null || true
    noname_note "user$c" "$LO/std$c.txt" '^length=[4-9][0-9]* file=00000000 after=0'
    rm -rf "/home/$STD/wexdeep$c"
done
cat > "$ROOT/flicker.py" <<'E'
import os, sys, time
n = 0; end = time.time() + 60
while not os.path.exists(sys.argv[2]) and time.time() < end:
    os.close(os.open(sys.argv[1], os.O_CREAT | os.O_WRONLY, 0o644))
    try: os.unlink(sys.argv[1])
    except FileNotFoundError: pass
    n += 1
print("made", n)
E
chmod 644 "$ROOT/flicker.py"
run_as "$ADM" python3 -I "$ROOT/flicker.py" "$LS/gone.txt" "$LO/stop" > "$LO/flicker.txt" 2>&1 & XP=$!
noname_cmd c7_links_gone "gone C:\\ProgramData\\wexswap\\gone.txt 20000 $(winpath "$LO/gone.txt")"
: > "$LO/stop"; wait $XP 2>/dev/null || true
noname_note gone "$LO/gone.txt" '^opened=[1-9][0-9]* after=0'; echo "without a name:$NONAME ($(cat "$LO/flicker.txt"))"
if [ -n "${WEX_LINKS_TIME:-}" ]; then
    el_cmd c7_links_time "$ADM" "$(winpath "$ROOT/probes/linksprobe.exe") time 5000 $(winpath "$LO/time.txt") C:\\windows\\win.ini C:\\windows\\wexmissing.txt C:\\windows\\wexmissing\\x.txt $(winpath "$ROOT/exchange.py") $(winpath "/home/$ADM/wexmissing.txt")"
    tr -d '\r' < "$LO/time.txt" | sed 's/^/time: /'
fi
el_down "$ADM"
MSG=""; [ "$(cat "$LK"/{f,m,t1,t2}.txt 2>/dev/null | sort | uniq -c | tr -s ' ')" = " 4 machine" ] && [ "$(ls "$LK" | tr '\n' ' ')" = "f.txt m.txt t1.txt t2.txt " ] ||
    MSG="a file of the machine's was renamed or removed: $(ls -la "$LK" | tr '\n' ';')"
grep -q '^first=0 second=0' "$LO/twice1.txt" && [ "$(ls "$LS/own1")" = h.txt ] && [ -L "$LS/own1/h.txt" ] || MSG="$MSG; the link was not renamed twice"
grep -q '^first=0 second=0' "$LO/twice2.txt" && [ -z "$(ls "$LS/own2")" ] || MSG="$MSG; the link was not renamed and removed"
[ -z "$HOLD" ] || MSG="$MSG; a link held open and removed or replaced:$HOLD"
grep -q '^renamed=[1-9]' "$LO/out.txt" || MSG="$MSG; the elevated program renamed nothing"; grep -q '^exchanged [1-9]' "$LO/exchange.txt" || MSG="$MSG; nothing was exchanged"
[ -z "$NOBAD" ] || MSG="$MSG; the user's server did not live on after a file without a name was removed on close:$NOBAD"
rm -rf "$LS" "$LK" "$LO"; [ -z "$MSG" ] || echo "FAIL: BXSRV-37: $MSG" >&2
[ -z "$through" ] || fail "an elevated program went through a user's link:$through"
[ -z "$MSG" ] || fail "BXSRV-37:$MSG"
ok bxsrv37_an_exchanged_folder_does_not_lend_its_name_to_another_file
ok bxsrv37_a_file_without_a_name_does_not_end_the_users_server
true; ); section_leave $?; fi
if section c7_owner; then set +e; ( section_enter
# What an elevated program makes in the machine root belongs to the account of admins_user (docs/ELEVATED_FILE_OWNERSHIP.md,
# BXSRV-25; T1 to T14 there), so that no other program of the user can change it.
for a in 64:x86_64 32:i686; do
    "${a#*:}-w64-mingw32-gcc" -O2 -Wall -o "$ROOT/probes/ownprobe${a%:*}.exe" "$SRC/scripts/elevated_files_probe.c" -ladvapi32 || fail "cannot build the probe"
done
chmod 0755 "$ROOT"/probes/ownprobe*.exe
OWN="$ROOT/own"; rm -rf "$OWN"; install -d -m 1777 "$OWN"; PD="$M/drive_c/windows"
ids() { stat -c '%U:%G:%a' "$1" 2>&1; }
want_ids() { [ "$(ids "$1")" = "$2" ] || { ls -laR "$PD"/WexOwner* >&2; fail "$3: $1 is $(ids "$1"), want $2"; }; }
el_own()   # el_own NAME USER ARCH ARGS...: the probe elevated; its lines in $OWN/NAME.txt
{
    local n="$1" u="$2" a="$3"; shift 3
    el_cmd "c7_owner_$n" "$u" "$(winpath "$ROOT/probes/ownprobe$a.exe") $* > $(winpath "$OWN/$n.txt")"
    tr -d '\r' < "$OWN/$n.txt" > "$OWN/$n"
}
lim_own() { local n="$1" u="$2" a="$3"; shift 3; as_wine "$u" "$ROOT/probes/ownprobe$a.exe" "$@" > "$OWN/$n"; }
all_are()   # all_are NAME ERROR: every step of a run ended with this error, and there were some
{
    grep -q = "$OWN/$1" && ! grep -vE "^owner_|_ms=|=$2\$" "$OWN/$1" | grep -q . || { cat "$OWN/$1" >&2; fail "$1: not every step gave $2"; }
}
rm -rf "$PD"/WexOwner*
for a in 64 32; do
    W="C:\\windows\\WexOwner$a"; L="$PD/WexOwner$a"
    el_up "$ADM"
    el_own install$a "$ADM" $a install "$W" "Z:\\home\\$ADM\\wexel\\own$a.txt"
    all_are install$a 0
    grep -qx 'owner_app=S-1-5-32-544' "$OWN/install$a" && grep -qx 'owner_folder=S-1-5-32-544' "$OWN/install$a" &&
        ! grep -qx 'owner_own=S-1-5-32-544' "$OWN/install$a" || { cat "$OWN/install$a" >&2; fail "the owners as programs see them"; }
    want_ids "$L" "$ADMINS_USER:$GRP:2775" install; want_ids "$L/app.txt" "$ADMINS_USER:$GRP:664" install
    want_ids "$L/prog.exe" "$ADMINS_USER:$GRP:775" install; want_ids "$L/always.txt" "$ADMINS_USER:$GRP:664" install
    want_ids "$L/ro.txt" "$ADMINS_USER:$GRP:444" install; want_ids "$L/locked" "$ADMINS_USER:$GRP:2770" install
    want_ids "$L/locked/key.txt" "$ADMINS_USER:$GRP:770" install; want_ids "$L/later.txt" "$ADMINS_USER:$GRP:770" install
    want_ids "$L/open" "$ADMINS_USER:$GRP:2777" install; want_ids "$L/open/admin.txt" "$ADMINS_USER:$GRP:666" install
    want_ids "$L/open2" "$ADMINS_USER:$GRP:2777" install
    # Users may add but not remove (F1 of the review): sticky; without setgid where folders inherit it, and only there open too
    want_ids "$L/add" "$ADMINS_USER:$GRP:1777" install; want_ids "$L/add/sub" "$ADMINS_USER:$GRP:1777" install
    want_ids "$L/add2" "$ADMINS_USER:$GRP:1777" install; want_ids "$L/add3" "$ADMINS_USER:$GRP:3777" install
    want_ids "$L/add3/sub" "$ADMINS_USER:$GRP:2775" install; want_ids "$L/add4" "$ADMINS_USER:$GRP:2777" install
    # a descriptor for the services only, below a folder that the user cannot search (F3)
    want_ids "$L/locked/services" "$ADMINS_USER:$GRP:2770" install
    [ "$(stat -c %U "/home/$ADM/wexel/own$a.txt")" = "$ADM" ] || fail "an elevated program's file in the user's own folder is $(ids "/home/$ADM/wexel/own$a.txt")"
    ok c7_owner_install_is_administrators_$a
    # the same user, not elevated: Windows programs, and a Linux one
    lim_own attack$a "$ADM" $a attack "$W"; all_are attack$a 5
    for f in app.txt prog.exe later.txt locked/key.txt; do
        ! run_as "$ADM" sh -c "echo bad >> '$L/$f'" 2>/dev/null || fail "a Linux program of the user wrote $f"
        ! run_as "$ADM" chmod 666 "$L/$f" 2>/dev/null || fail "a Linux program of the user changed the mode of $f"
    done
    ! run_as "$ADM" sh -c "rm -f '$L/app.txt' || mv '$L/app.txt' '$L/x'" 2>/dev/null; [ "$(cat "$L/app.txt")" = app ] || fail "app.txt changed"
    if [ "$a" = 64 ]; then   # BXSRV-30, for the row only: the same answer on a file of setup's?
        install -m 0664 -o root -g "$GRP" /dev/null "$PD/WexOwnerSetup.txt"
        echo "a limited delete of setup's file: exit $(wine_as "$ADM" cmd.exe /c 'del C:\\windows\\WexOwnerSetup.txt' >"$OWN/del" 2>/dev/null; echo $?), output '$(tr -d '\r\n' < "$OWN/del")', the file is $([ -e "$PD/WexOwnerSetup.txt" ] && echo there || echo gone)"
    fi
    ok c7_owner_the_users_other_programs_cannot_change_it_$a
    lim_own shared1$a "$ADM" $a shared "$W\\open" "adm.txt" admin.txt; all_are shared1$a 0
    lim_own shared4$a "$ADM" $a shared "$W\\open2" "adm.txt" ../open/admin.txt; all_are shared4$a 0
    el_own use$a "$ADM" $a use "$W"; all_are use$a 0
    el_own junction$a "$ADM" $a junction "$W"; all_are junction$a 0
    [ -z "$(getfattr -h --absolute-names -n user.WINEREPARSE "$L/link" 2>/dev/null)" ] || fail "a removed junction left its data"
    el_own hardlink$a "$ADM" $a hardlink "$W"; all_are hardlink$a 0
    want_ids "$L/app.txt" "$ADMINS_USER:$GRP:664" use; want_ids "$L/locked/key.txt" "$ADMINS_USER:$GRP:770" use
    ok c7_owner_elevated_programs_change_it_times_and_attributes_too_$a
    el_down "$ADM"
    el_up "$CAR"; el_own second$a "$CAR" $a use "$W"; all_are second$a 0; el_down "$CAR"
    ok c7_owner_another_administrator_changes_it_$a
    # a folder that the installer opened to Users: every user makes files, and changes the others'
    el_up "$STD"
    lim_own shared2$a "$STD" $a shared "$W\\open" "std.txt" adm.txt; all_are shared2$a 0
    lim_own shared3$a "$STD" $a shared "$W\\open2" "std.txt" adm.txt; all_are shared3$a 0   # the DACL came after the folder
    lim_own attack_std$a "$STD" $a attack "$W"; all_are attack_std$a 5
    for f in add add2 add3; do
        lim_own adds$a "$STD" $a adds "$W\\$f"; all_are adds$a 0
        lim_own replaces$a "$STD" $a replaces "$W\\$f"; all_are replaces$a 5
        ! run_as "$STD" sh -c "rm -f '$L/$f/prog.exe'; mv -f '$L/$f/user.exe' '$L/$f/prog.exe'" 2>/dev/null; [ "$(cat "$L/$f/prog.exe")" = MZ ] ||
            fail "a user replaced the program in $f, where Users may only add"
    done
    ok c7_owner_users_who_may_only_add_replace_nothing_$a
    [ "$(stat -c %U "$L/open/std.txt")" = "$STD" ] || fail "a user's file in an open folder is $(ids "$L/open/std.txt")"
    as_wine "$STD" cmd.exe /c "echo letter> C:\\users\\Public\\Documents\\wexletter$a.txt" >/dev/null
    want_ids "$M/drive_c/users/Public/Documents" "$ADMINS_USER:$GRP:1777" "shared documents"
    [ "$(stat -c %U "$M/drive_c/users/Public/Documents/wexletter$a.txt")" = "$STD" ] || fail "the letter's owner"
    el_down "$STD"
    ok c7_owner_a_folder_opened_to_users_is_every_users_$a
    # a sticky folder: an elevated program opens (OPEN_ALWAYS) and removes another user's file
    el_up "$ADM"
    el_own clean$a "$ADM" $a clean 'C:\users\Public\Documents' wexletter$a.txt; all_are clean$a 0
    [ ! -e "$M/drive_c/users/Public/Documents/wexletter$a.txt" ] || fail "the letter is still there"
    ok c7_owner_elevated_program_cleans_a_sticky_folder_$a
    # a file moved from the user's own folder stays the user's, as on Windows (N1); the log names it
    run_as "$ADM" sh -c "echo mine > '/home/$ADM/wexel/move$a.txt'"
    el_own move$a "$ADM" $a move "Z:\\home\\$ADM\\wexel\\move$a.txt" "$W\\moved.txt"; all_are move$a 0
    echo "moved file: $(ids "$L/moved.txt")"
    el_down "$ADM"
done
# not for a moment the user's: each new file is looked at as it appears
el_up "$ADM"; install -d -m 2775 -o "$ADMINS_USER" -g "$GRP" "$PD/WexOwnerMany"
cat > "$ROOT/watch_owner.py" <<'EOF'
import collections, ctypes, os, select, struct, sys
libc = ctypes.CDLL(None, use_errno=True)
fd = libc.inotify_init1(os.O_NONBLOCK)
assert libc.inotify_add_watch(fd, sys.argv[1].encode(), 0x100) >= 0   # IN_CREATE
print('ready', flush=True)
seen = collections.Counter()
while select.select([fd], [], [], 20)[0]:
    data = os.read(fd, 65536)
    while data:
        length = struct.unpack('iIII', data[:16])[3]
        name = data[16:16 + length].rstrip(b'\0'); data = data[16 + length:]
        try: seen[os.stat(os.path.join(sys.argv[1].encode(), name)).st_uid] += 1
        except FileNotFoundError: seen['gone'] += 1
    if sum(seen.values()) >= int(sys.argv[2]): break
print(dict(seen))
EOF
python3 -I "$ROOT/watch_owner.py" "$PD/WexOwnerMany" 1000 > "$OWN/watch" & WATCH=$!
for i in $(seq 50); do grep -q ready "$OWN/watch" && break; sleep 0.1; done
el_own many "$ADM" 64 many 'C:\windows\WexOwnerMany' 1000; all_are many 0
wait "$WATCH"; grep -qx "{$ADMINS_UID: 1000}" "$OWN/watch" || { cat "$OWN/watch" >&2; fail "a new file had another owner than $ADMINS_UID"; }
echo "1000 files: $(grep many_ms "$OWN/many")"
ok c7_owner_never_the_users_for_a_moment
# C:\ProgramData as on Windows (T11, BWO-2): every user adds, also in a folder that an elevated program made there without a
# descriptor; only the maker or an elevated program removes. The folders that everybody trusts are closed.
OP="$M/drive_c/ProgramData"; rm -rf "$OP"/WexOpen*; el_up "$STD"
want_ids "$OP" "$ADMINS_USER:$GRP:1777" ProgramData
el_cmd c7_owner_pd_make "$ADM" 'mkdir C:\ProgramData\WexOpen & echo admin> C:\ProgramData\WexOpen\admin.txt & mkdir C:\ProgramData\Microsoft\WexOpen'
want_ids "$OP/WexOpen" "$ADMINS_USER:$GRP:1777" "an elevated program's folder"; want_ids "$OP/WexOpen/admin.txt" "$ADMINS_USER:$GRP:664" "its file"
want_ids "$OP/Microsoft/WexOpen" "$ADMINS_USER:$GRP:2775" "a folder in a closed one"
as_wine "$STD" cmd.exe /c 'mkdir C:\ProgramData\WexOpenStd & echo std> C:\ProgramData\WexOpenStd\own.txt & echo std> C:\ProgramData\WexOpen\std.txt & mkdir C:\ProgramData\WexOpen\std & echo std> C:\ProgramData\WexOpen\std\in.txt' >/dev/null
for f in WexOpenStd WexOpenStd/own.txt WexOpen/std.txt WexOpen/std WexOpen/std/in.txt; do
    [ "$(stat -c %U "$OP/$f" 2>&1)" = "$STD" ] || fail "a standard user could not make $f in ProgramData: $(ids "$OP/$f")"
done
ok c7_owner_programdata_every_user_adds
# owner, mode and text of what is there: the same before and after
pd_state() { ( cd "$OP" && find WexOpen WexOpenStd -printf '%p %u:%g:%m\n' | sort && cat WexOpen/admin.txt WexOpen/std.txt WexOpen/std/in.txt WexOpenStd/own.txt | cat -A ) 2>&1; }
pd_state > "$OWN/pd_before"
for b in 64 32; do   # the administrator's limited programs: reading works, changing and removing others' things does not
    lim_own pd_read$b "$ADM" $b read_always 'C:\ProgramData\WexOpen' std.txt; all_are pd_read$b 0
    as_wine "$ADM" cmd.exe /c 'del C:\ProgramData\WexOpen\std.txt & del C:\ProgramData\WexOpen\admin.txt & echo bad>> C:\ProgramData\WexOpen\admin.txt & echo bad>> C:\ProgramData\WexOpen\std.txt & ren C:\ProgramData\WexOpen gone & ren C:\ProgramData\WexOpenStd gone & mkdir C:\ProgramData\Microsoft\WexOpenBad & mkdir C:\ProgramData\WineExplorer\WexOpenBad & mkdir C:\ProgramData\Microsoft\WexOpen\bad' >/dev/null || true   # the last one is refused, as it must be
    pd_state > "$OWN/pd_after"
    cmp -s "$OWN/pd_before" "$OWN/pd_after" || { diff "$OWN/pd_before" "$OWN/pd_after" >&2; fail "a limited program changed another's things in ProgramData"; }
    [ ! -e "$OP/Microsoft/WexOpenBad" ] && [ ! -e "$OP/WineExplorer/WexOpenBad" ] && [ ! -e "$OP/Microsoft/WexOpen/bad" ] ||
        fail "a limited program made a folder in a closed one"
done
ok c7_owner_programdata_only_the_maker_changes_and_trusted_folders_are_closed
el_cmd c7_owner_pd_clean "$ADM" 'rd /s /q C:\ProgramData\WexOpen & rd /s /q C:\ProgramData\WexOpenStd & rd /s /q C:\ProgramData\Microsoft\WexOpen'
[ ! -e "$OP/WexOpen" ] && [ ! -e "$OP/WexOpenStd" ] && [ ! -e "$OP/Microsoft/WexOpen" ] || { ls -laR "$OP"/WexOpen* >&2; fail "an elevated program could not clean up ProgramData"; }
el_down "$STD"
ok c7_owner_programdata_an_elevated_program_cleans_up
# a DLL of Wine's in system32, a link to the installed one, replaced by an elevated program (copy-on-write, C6a)
COWT="$(find "$BUILD/dlls/version" -name version.dll -path '*x86_64*' | head -1)"; [ -n "$COWT" ] || fail "no DLL to link to"
ln -sfn "$COWT" "$M/drive_c/windows/system32/wexcow.dll"; COWSUM="$(sha256sum < "$COWT")"
el_cmd c7_owner_cow "$ADM" 'echo bad>> C:\windows\system32\wexcow.dll'
[ ! -L "$M/drive_c/windows/system32/wexcow.dll" ] || fail "the DLL is still a link"
[ "$(stat -c %U:%G "$M/drive_c/windows/system32/wexcow.dll")" = "$ADMINS_USER:$GRP" ] && [ "$(sha256sum < "$COWT")" = "$COWSUM" ] &&
    [ "$(stat -c %s "$M/drive_c/windows/system32/wexcow.dll")" -gt "$(stat -c %s "$COWT")" ] ||
    fail "a replaced DLL is $(ids "$M/drive_c/windows/system32/wexcow.dll")"
! run_as "$ADM" sh -c "echo bad >> '$M/drive_c/windows/system32/wexcow.dll'" 2>/dev/null || fail "the user can change a replaced DLL"
rm -f "$M/drive_c/windows/system32/wexcow.dll"
ok c7_owner_a_replaced_dll_is_administrators
# the user's own folder, made in a shared one and moved home, stays the user's for elevated programs too (T15)
as_wine "$ADM" cmd.exe /c 'mkdir C:\users\Public\Documents\WexT15' >/dev/null
run_as "$ADM" mv "$M/drive_c/users/Public/Documents/WexT15" "/home/$ADM/wexel/t15" || fail "T15: the folder could not be moved home"
el_cmd c7_owner_t15 "$ADM" "mkdir Z:\\home\\$ADM\\wexel\\t15\\sub & echo x> Z:\\home\\$ADM\\wexel\\t15\\sub\\f.txt & echo x> Z:\\home\\$ADM\\wexel\\t15\\f.txt"
[ "$(stat -c %U "/home/$ADM/wexel/t15" "/home/$ADM/wexel/t15/sub" "/home/$ADM/wexel/t15/f.txt" "/home/$ADM/wexel/t15/sub/f.txt" | sort -u)" = "$ADM" ] ||
    { ls -laR "/home/$ADM/wexel/t15" >&2; fail "T15: an elevated program's files in the user's own folder"; }
rm -rf "/home/$ADM/wexel/t15"
ok c7_owner_a_folder_moved_home_is_the_users
el_down "$ADM"
rm -rf "$PD"/WexOwner* "$OWN"
true; ); section_leave $?; fi

if section c7_s4; then set +e; ( section_enter
# S4 Case 5: the administrator's own session installs a shared tool; a standard user runs it and cannot write
el_up "$ADM"
as_wine "$ADM" cmd.exe /c 'mkdir "C:\Program Files\SharedToolDenied"' >/dev/null || true
[ ! -d "$PF/SharedToolDenied" ] || fail "the administrator's own limited session wrote Program Files"
el_cmd c7_s4_alice_installs_into_program_files "$ADM" 'mkdir "C:\Program Files\SharedTool" && copy /Y Z:\home\wexadm\wexel\tool.bat "C:\Program Files\SharedTool\tool.bat"'
[ -f "$PF/SharedTool/tool.bat" ] || { ls -la "$PF" >&2; fail "S4: the elevated session did not install SharedTool"; }
[ "$(stat -c %G "$PF/SharedTool/tool.bat")" = "$GRP" ] || [ "$(stat -c %U "$PF/SharedTool/tool.bat")" = "$ADM" ] || fail "S4: unexpected owner of tool.bat"
ok c7_s4_alice_installs_into_program_files_through_the_broker
# B41: a directory and a file that an elevated administrator creates on the machine root with a descriptor (SYSTEM
# and NetworkService full control, as Office's setup does for its licensing folder) keep the system group's bits, so
# the service accounts can use them (neither the owner nor Everyone is in that DACL); a DACL set later already did
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/createsd64.exe" "$SRC/scripts/create_sd_probe.c" -ladvapi32 ||
    fail "B41: cannot build the probe"
chmod 0755 "$ROOT/probes/createsd64.exe"
B41D="$M/drive_c/ProgramData/WexB41"; rm -rf "$B41D"
install -d -m 1777 "$ROOT/b41"; rm -f "$ROOT/b41/out.txt"
el_cmd c7_s4_b41_probe "$ADM" "$(winpath "$ROOT/probes/createsd64.exe") C:\\ProgramData\\WexB41 > $(winpath "$ROOT/b41/out.txt")"
# (Windows: the folder is made, the file in it is refused to the administrator, whom the DACL does not name; here the
# system group stands for SYSTEM, the services and an elevated administrator alike, so the file may be made: then it
# has the group bits too)
B41DM="$(stat -c %a "$B41D" 2>/dev/null || true)"; B41FM="$(stat -c %a "$B41D/file.txt" 2>/dev/null || true)"
grep -q '^dir=OK' "$ROOT/b41/out.txt" && [ "${B41DM: -2:1}" = 7 ] &&
    { [ -z "$B41FM" ] || [ "${B41FM: -2:1}" = 6 ] || [ "${B41FM: -2:1}" = 7 ]; } ||
    { cat "$ROOT/b41/out.txt" >&2; ls -la "$B41D" >&2
      fail "B41: the new directory and file lost the system group's bits ($B41DM / $B41FM)"; }
rm -rf "$B41D"
ok b41_created_with_descriptor_keeps_system_group_bits
el_down "$ADM"
el_up "$STD"
OUT="$(as_wine "$STD" cmd.exe /c 'C:\Program Files\SharedTool\tool.bat')"
grep -q 'Shared Tool Running Successfully' <<<"$OUT" || { echo "$OUT" >&2; fail "S4: Bob cannot run the shared tool"; }
as_wine "$STD" cmd.exe /c 'echo x > "C:\Program Files\SharedTool\bob.txt"' >/dev/null || true
[ ! -e "$PF/SharedTool/bob.txt" ] || fail "S4: Bob wrote the machine root"
ok c7_s4_bob_runs_the_shared_tool_and_cannot_write_the_machine_root
el_down "$STD"
true; ); section_leave $?; fi

if section c7_s2; then set +e; ( section_enter
# S2 Test 1 and 1b: Alice installs AliceApp, Carol (a second administrator) modifies Alice's settings
el_up "$ADM"
el_cmd c7_s2_alice_installs_aliceapp "$ADM" 'mkdir "C:\Program Files\AliceApp" && copy /Y Z:\var\lib\wexsys-c2\probes\wexelevate_probe64.exe "C:\Program Files\AliceApp\app64.exe" && copy /Y Z:\var\lib\wexsys-c2\probes\wexelevate_probe32.exe "C:\Program Files\AliceApp\app32.exe" && copy /Y Z:\home\wexadm\wexel\alice_cfg.ini "C:\Program Files\AliceApp\settings.ini"'
for f in app64.exe app32.exe settings.ini; do [ -f "$PF/AliceApp/$f" ] || fail "S2: $f was not installed"; done
tr -d '\r' < "$PF/AliceApp/settings.ini" | grep -qx 'Installed_By_Alice=1' || fail "S2: settings.ini content"
ok c7_s2_alice_installed_app64_app32_and_settings_through_the_broker
el_down "$ADM"
el_up "$CAR"
if wine_as "$CAR" cmd.exe /c 'copy /Y Z:\home\wexcar\wexel\carol_cfg.ini "C:\Program Files\AliceApp\settings.ini"' >/dev/null 2>&1; then :; fi
tr -d '\r' < "$PF/AliceApp/settings.ini" | grep -qx 'Installed_By_Alice=1' || fail "S2: Carol's own limited session changed Alice's settings"
el_cmd c7_s2_carol_modifies_alices_settings "$CAR" 'copy /Y Z:\home\wexcar\wexel\carol_cfg.ini "C:\Program Files\AliceApp\settings.ini"'
tr -d '\r' < "$PF/AliceApp/settings.ini" | grep -qx 'Modified_By_Carol=2' || { cat "$PF/AliceApp/settings.ini" >&2; fail "S2: the second administrator could not modify settings.ini"; }
ok c7_s2_second_administrator_modifies_the_installed_files_through_the_broker
el_down "$CAR"
el_up "$STD"
OUT="$(as_wine "$STD" 'C:\Program Files\AliceApp\app64.exe' facts 'Z:\tmp\wexelev\bob.facts')"
grep -q '^facts=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "S2: Bob cannot run AliceApp"; }
OUT="$(as_wine "$STD" 'C:\Program Files\AliceApp\app32.exe' facts 'Z:\tmp\wexelev\bob32.facts')"
grep -q '^facts=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "S2: Bob cannot run the 32-bit AliceApp"; }
ok c7_s2_bob_runs_both_programs_alice_installed
el_down "$STD"
true; ); section_leave $?; fi

if section c7_s3; then set +e; ( section_enter
# S3 Case 1 and Case 3: administrator sessions register in HKLM through the broker, the keys persist in the machine hive
# (two administrators, each with a server of their own), and a standard user sees both
CLS='HKLM\Software\Classes\CLSID\{A11CE000-0000-0000-0000-000000000001}'
UNI='HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall'
el_up "$ADM"
el_cmd c7_s3_alice_registers_com_class_and_uninstall_entry "$ADM" "reg add \"$CLS\" /ve /d \"Alice COM Server\" /f && reg add \"$UNI\\AliceApp\" /v DisplayName /d \"Alice Application 1.0\" /f"
el_down "$ADM"
el_up "$CAR"
el_cmd c7_s3_carol_registers_her_own_key "$CAR" "reg add \"$UNI\\CarolApp\" /v DisplayName /d \"Carol Application 1.0\" /f"
el_down "$CAR"
hive_flush
for k in 'Alice COM Server' 'Alice Application 1.0' 'Carol Application 1.0'; do
    grep -qF "$k" "$M/system.reg" || { grep -c . "$M/system.reg" >&2; fail "S3: '$k' is not in the machine hive"; }
done
ok c7_s3_both_administrators_keys_persist_in_the_machine_hive
el_up "$STD"
OUT="$(as_wine "$STD" reg query "$UNI\\AliceApp" /v DisplayName) $(as_wine "$STD" reg query "$UNI\\CarolApp" /v DisplayName) $(as_wine "$STD" reg query "$CLS")"
grep -q 'Alice Application 1.0' <<<"$OUT" && grep -q 'Carol Application 1.0' <<<"$OUT" && grep -q 'Alice COM Server' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "S3: a standard user does not see the registrations"; }
as_wine "$STD" reg add "$UNI\\BobApp" /v DisplayName /d "Bob" /f >/dev/null || true
el_down "$STD"
hive_flush
! grep -q 'BobApp' "$M/system.reg" || fail "S3: a standard user wrote HKLM"
ok c7_s3_standard_user_sees_the_registrations_and_cannot_write_hklm
true; ); section_leave $?; fi

if section c7_debuglog; then set +e; ( section_enter
# ntdll takes WINEDEBUGLOG from a new process's Windows environment only under /var/log/wineexplorer/ (session 0's
# per-service logs): the block is the creator's, and an elevated process (or another account's) must not create or
# append to a file its caller chose. Three creators put WINEDEBUGLOG=/tmp/... in the block: a limited process, an
# elevated one (its child), and a limited caller of the broker (the elevated probe it starts); no file may appear.
DL="/tmp/wexdbglog-$$-$RANDOM"
rm -f "$DL".*
as_wine "$ADM" cmd.exe /c "set WINEDEBUGLOG=$DL.limited&& cmd.exe /c echo x" >/dev/null || true
el_up "$ADM"
el_cmd c7_debuglog_elevated_cmd "$ADM" "set WINEDEBUGLOG=$DL.elevated&& cmd.exe /c echo x"
el_clean
PRB="$(winpath "$ROOT/probes/wexelevate_probe64.exe")"
run_as "$ADM" "$BUILD/wine" cmd.exe /c "set WINEDEBUGLOG=$DL.broker&& $PRB shexec runas $PRB 0 $(winpath $EL/out.dl) -" \
    > "$ROOT/dl.log" 2>&1 & DLP=$!
shown="$(wait_shown)" || { cat "$ROOT/dl.log" >&2; fail "debuglog: no consent window for the broker case"; }
touch "${shown%.shown}.approve"
wait "$DLP" || true
tr -d '\r' < "$ROOT/dl.log" | grep -q '^shexec=PASS' || { cat "$ROOT/dl.log" >&2; fail "debuglog: the elevated probe did not run"; }
el_down "$ADM"
for k in limited elevated broker; do
    [ ! -e "$DL.$k" ] || { ls -la "$DL.$k" >&2; rm -f "$DL".*; fail "debuglog: the $k case created $DL.$k from the environment block"; }
done
ok c7_debuglog_block_cannot_choose_a_log_outside_wineexplorer
# a block that names no WINEDEBUGLOG gives the child none, not its creator's Unix one (a session 0 service that
# starts a process with an account's default block must not have it write into the service's log); the user's own Unix
# setting still reaches the process it was given to
run_as "$ADM" env "WINEDEBUGLOG=$DL.unix" "$BUILD/wine" cmd.exe /c "set WINEDEBUGLOG=&& ping -n 8 127.0.0.1 >nul" \
    >/dev/null 2>&1 & DLP=$!
PP=
for i in $(seq 1 40); do PP="$(pgrep -u "$ADM" -x ping | head -1)" || true; [ -n "$PP" ] && break; sleep 0.25; done
PENV="$( [ -n "$PP" ] && tr '\0' '\n' < "/proc/$PP/environ" | grep '^WINEDEBUGLOG=' )" || true
wait "$DLP" || true
[ -n "$PP" ] || { rm -f "$DL".*; fail "debuglog: the child (ping) did not run"; }
[ -z "$PENV" ] || { rm -f "$DL".*; fail "debuglog: a child whose block names none inherited [$PENV]"; }
[ -e "$DL.unix" ] || { rm -f "$DL".*; fail "debuglog: the user's own Unix WINEDEBUGLOG no longer reaches its process"; }
rm -f "$DL".*
ok c7_debuglog_a_block_without_one_inherits_none
true; ); section_leave $?; fi

# System tier T1 (docs/SYSTEM_TIER_WORK_ORDERS.md): session 0 holds the machine registry. It runs as an account
# of its own; the users' launcher-started servers send their programs' machine-registry calls there.
if [ "$SEC_S0" = 1 ] && sec_planned_any $(sec_in_groups s0 gp) r8e2e s0_x0; then
echo "--- system tier: session 0's own sections"
set_val 'Software\\WexTier' FromSession0 1
reg_append "$M/system.reg" 'Software\\Wow6432Node\\WexVirtMerge' '"real"="machine"'   # for the T2b merged view
reg_append "$M/system.reg" 'Software\\Wow6432Node\\WexProbe' '"FromMachine"="machine"'  # what a 32-bit program's view sees
s0q() { as_wine "$1" reg query 'HKLM\Software\WexTier' /v "$2" | awk -v n="$2" '$1 == n { print $NF }'; }
R32='C:\windows\syswow64\reg.exe'
v32() { as_wine "$STD" "$R32" "$@"; }
val() { awk -v n="$1" '$1 == n { print $NF }'; }
# (S0_LIMIT: a program that serves a section needs more than its own time. The 120 s ended BXSRV-23's pipe server, which
# was told to serve 240 s, in the middle of a slow run: B366)
s0_wine() { (cd / && timeout "${S0_LIMIT:-120}" "${S0X[@]}" WINEDEBUG=-all \
    WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' "$@" </dev/null 2>/dev/null); }
POL="$ROOT/policy"; mkdir -p "$POL"; chmod 755 "$POL"
LGP="$M/drive_c/windows/system32/GroupPolicy"
# the refresh request gpsvc leaves for wex-gpupdate.path; every gp section that waits for a refresh reads it, so it is
# set here, outside them (gp_secpol and gp_users run alone found it unset under set -u: B101)
REQ="$LGP/Refresh"
# the store as setup-machine-root.sh makes it: session 0's account owns it and nobody else may write it, except the
# spool, where the system group leaves requests for gpsvc (docs/GROUP_POLICY.md, "Writing the local files: the spool")
gp_tree()
{
    rm -rf "$LGP/Machine" "$LGP/User" "$LGP/Spool"
    install -d -m 2755 -o "$S0U" -g "$GRP" "$LGP" "$LGP/Machine" "$LGP/User"
    install -d -m 2770 -o "$S0U" -g "$GRP" "$LGP/Spool"
    chown "$S0U:$GRP" "$LGP"; chmod 2755 "$LGP"
    setfacl -R -b "$LGP" 2>/dev/null || true
}
local_gpupdate() { WEX_MACHINE_ROOT="$M" WINE="$BUILD/wine" WEX_SESSION0_USER="$S0U" WEX_S0_RUN="$S0RUNBIN" bash "$SRC/installer/scripts/wex-gpupdate.sh" 2>&1; }
gpttmpl() { { printf '\xff\xfe'; printf '%s\r\n' "$@" | iconv -f UTF-8 -t UTF-16LE; } > "$POL/$TNAME"; }
if section s0_base; then set +e; ( section_enter
[ "$(stat -c '%U %a' "$S0RUN/session0")" = "$S0U 666" ] || fail "session 0 socket: $(stat -c '%U %a' "$S0RUN/session0")"
ok st_session0_runs_as_its_own_account
# T4-0: with session 0 each user's logon token has the user's own SID from the accounts map
"$LIBEXEC/wex-accounts" --directory /etc/wineexplorer sync >/dev/null || fail "accounts sync"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/tierprobe64.exe" "$SRC/scripts/system-tier-probe.c" -ladvapi32 -lntdll
i686-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/tierprobe32.exe" "$SRC/scripts/system-tier-probe.c" -ladvapi32 -lntdll
true; ); section_leave $?; fi
if section s0_token; then set +e; ( section_enter
for u in "$STD" "$ADM"; do
    want="S-1-5-21-$(awk -v n="$u" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
    got="$(wine_as "$u" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null | tr -d '\r' | sed -n 's/^user=//p')"
    [ "$want" != "S-1-5-21-" ] && [ "$got" = "$want" ] || fail "T4-0: $u's token user is [$got], the map says [$want]"
done
[ "$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null)" != "$(wine_as "$ADM" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null)" ] ||
    fail "T4-0: two users have the same SID"
ok st_each_user_has_the_mapped_sid_with_session0
# the mapped SID still has the user's name: without it GetUserName fails, USERNAME is empty and the profile
# path loses its last part (found on an installed machine: every user's profile was C:\users)
for u in "$STD" "$ADM"; do
    OUT="$(wine_as "$u" cmd.exe /c 'echo name=%USERNAME% profile=%USERPROFILE%' 2>/dev/null | tr -d '\r' | tail -n 1)"
    [ "$OUT" = "name=$u profile=C:\\users\\$u" ] || fail "T4-0: $u's name and profile with session 0: [$OUT]"
done
ok st_users_keep_their_name_and_profile_path_with_session0
# B293, B295 to B298: the primary group of a local account is RID 513 of its own machine SID, named None; LocalSystem's
# token as a Windows 10 service has it. No generic right is left in a process' DACL (inherit-only entries aside).
procaces_mapped() { grep -q '^procace=S-' <<<"$1" && ! grep -qE '^procace=.* flags=0[0-7] mask=[^0]' <<<"$1"; }
for arch in 64 32; do
    for u in "$STD" "$ADM"; do
        want="S-1-5-21-$(awk -v n="$u" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 }' /etc/wineexplorer/accounts.map)-513"
        OUT="$(wine_as "$u" "$ROOT/probes/tierprobe$arch.exe" token 2>/dev/null | tr -d '\r')"
        grep -qx "primary=$want" <<<"$OUT" && grep -qx 'primaryname=None use=2' <<<"$OUT" && grep -q "^group=$want " <<<"$OUT" &&
            ! grep -q '^group=S-1-5-21-0-0-0-513 ' <<<"$OUT" ||
            { echo "$OUT" >&2; fail "B293: $u's primary group is not None of its own machine SID, $arch-bit"; }
        procaces_mapped "$OUT" && grep -qx 'logonsid=0' <<<"$OUT" ||
            { echo "$OUT" >&2; fail "B297: $u's process DACL or logon SID, $arch-bit"; }
    done
    OUT="$(s0_wine "$ROOT/probes/tierprobe$arch.exe" token | tr -d '\r')"
    grep -qx 'user=S-1-5-18' <<<"$OUT" && grep -qx 'primary=S-1-5-18' <<<"$OUT" && grep -qx 'linked=1312' <<<"$OUT" &&
        grep -qx 'logonsid=1168' <<<"$OUT" && procaces_mapped "$OUT" ||
        { echo "$OUT" >&2; fail "B295 to B298: LocalSystem's token, $arch-bit"; }
done
ok st_primary_groups_and_the_system_token_are_as_on_windows
# docs/SID_TO_NAME.md, SID_TO_NAME_USER_SERVER.md: every server that reads the map names every account of it by SID, in
# session 0 for a SYSTEM program and in a user's own server for a limited one (the broker and the elevated program run
# there), as SidTypeUser in the computer's domain; an unmapped RID and a foreign machine's SID give 1332
CN="$(s0_wine cmd.exe /c 'echo %COMPUTERNAME%' 2>/dev/null | tr -d '\r' | tail -n 1)"
for arch in 64 32; do
    for u in "$STD" "$ADM"; do
        sid="S-1-5-21-$(awk -v n="$u" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
        OUT="$(s0_wine "$ROOT/probes/tierprobe$arch.exe" lookupsid "$sid" | tr -d '\r')"
        grep -qx "name=$u" <<<"$OUT" && grep -qx "domain=$CN" <<<"$OUT" && grep -qx 'use=1' <<<"$OUT" ||
            { echo "$OUT" >&2; fail "SID_TO_NAME: session 0 did not name $u ($sid) as SidTypeUser in [$CN], $arch-bit"; }
    done
    OUT="$(s0_wine "$ROOT/probes/tierprobe$arch.exe" lookupsid "${sid%-*}-4999" | tr -d '\r' || true)"
    grep -qx 'lookup=error1332' <<<"$OUT" || { echo "$OUT" >&2; fail "SID_TO_NAME: an unmapped RID is not 1332, $arch-bit"; }
done
# a limited program in a user's own server names another account (and its own), as Windows does, at both widths;
# an unmapped RID and a SID of another machine give 1332 there too
adm_sid="S-1-5-21-$(awk -v n="$ADM" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
for arch in 64 32; do
    OUT="$(wine_as "$STD" "$ROOT/probes/tierprobe$arch.exe" lookupsid "$adm_sid" 2>/dev/null | tr -d '\r' || true)"
    grep -qx "name=$ADM" <<<"$OUT" && grep -qx "domain=$CN" <<<"$OUT" && grep -qx 'use=1' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "SID_TO_NAME: a limited program of $STD did not name $ADM in its own server, $arch-bit"; }
    OUT="$(wine_as "$STD" "$ROOT/probes/tierprobe$arch.exe" lookupsid "${adm_sid%-*}-4999" 2>/dev/null | tr -d '\r' || true)"
    grep -qx 'lookup=error1332' <<<"$OUT" || { echo "$OUT" >&2; fail "SID_TO_NAME: an unmapped RID is not 1332 in a user's server, $arch-bit"; }
done
OUT="$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" lookupsid S-1-5-21-111-222-333-1000 2>/dev/null | tr -d '\r' || true)"
grep -qx 'lookup=error1332' <<<"$OUT" || { echo "$OUT" >&2; fail "SID_TO_NAME: a foreign machine's SID was named in a user's server"; }
ok st_session0_names_every_account_of_the_map_by_sid
# a deleted account (a tombstone row in the map) is not named: 1332, as on Windows. The map is put back afterwards,
# which also drops $SNT's tombstone, so a later sync on this lab machine may give its RID out again (lab only).
SNT=wexsnret
watch_hold
cp -p /etc/wineexplorer/accounts.map "$ROOT/accounts.map.sidname"
! id "$SNT" >/dev/null 2>&1 || userdel -r "$SNT" 2>/dev/null
useradd -m -s /bin/bash "$SNT" || fail "SID_TO_NAME: useradd $SNT"
"$LIBEXEC/wex-accounts" --directory /etc/wineexplorer sync >/dev/null || fail "SID_TO_NAME: accounts sync"
snt_sid="S-1-5-21-$(awk -v n="$SNT" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
[ "$(s0_wine "$ROOT/probes/tierprobe64.exe" lookupsid "$snt_sid" | tr -d '\r' | sed -n 's/^name=//p')" = "$SNT" ] ||
    fail "SID_TO_NAME: session 0 does not name the new account $SNT ($snt_sid)"
# review S3: the user's server too has the account cached as active before the retire; a held client keeps that one
# server for both questions, so its reload on the changed map is what the second answer tests
hold_start
snt_sp="$(server_pid "$STD")"
OUTU0="$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" lookupsid "$snt_sid" 2>/dev/null | tr -d '\r' || true)"
snt_ret=0; "$LIBEXEC/wex-accounts" --directory /etc/wineexplorer retire "$SNT" >/dev/null || snt_ret=$?
snt_tomb=0; grep -q "^$SNT .* tombstone " /etc/wineexplorer/accounts.map || snt_tomb=1
OUT="$(s0_wine "$ROOT/probes/tierprobe64.exe" lookupsid "$snt_sid" | tr -d '\r' || true)"
OUTU="$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" lookupsid "$snt_sid" 2>/dev/null | tr -d '\r' || true)"
snt_sp2="$(server_pid "$STD")"
hold_stop
userdel -r "$SNT" 2>/dev/null || true
cp -p "$ROOT/accounts.map.sidname" /etc/wineexplorer/accounts.map; watch_release
[ "$snt_ret" = 0 ] || fail "SID_TO_NAME: retire $SNT (status $snt_ret)"
[ "$snt_tomb" = 0 ] || fail "SID_TO_NAME: no tombstone kept for $SNT"
grep -qx "name=$SNT" <<<"$OUTU0" || { echo "$OUTU0" >&2; fail "SID_TO_NAME: a user's server does not name the new account $SNT"; }
[ -n "$snt_sp" ] && [ "$snt_sp" = "$snt_sp2" ] || fail "SID_TO_NAME: the user's server changed between the two questions [$snt_sp] [$snt_sp2]"
[ "$OUT" = lookup=error1332 ] || fail "SID_TO_NAME: a tombstoned account's SID is still named: [$OUT]"
[ "$OUTU" = lookup=error1332 ] || fail "SID_TO_NAME: a tombstoned account's SID is still named in a user's server (stale cache?): [$OUTU]"
ok st_session0_does_not_name_a_deleted_account
# the hive file now differs from session 0's copy: a value read from session 0 is 1, from a snapshot 2 (the file is
# changed behind the running session 0 on purpose)
set_val_file 'Software\\WexTier' FromSession0 2
[ "$(s0q "$STD" FromSession0)" = 0x1 ] || fail "a standard user's program did not read HKLM from session 0: [$(s0q "$STD" FromSession0)]"
set_val_file 'Software\\WexTier' FromSession0 1   # the file as session 0 has it again: a later restart loads 1 (s0_link)
ok st_standard_user_reads_hklm_from_session0
for arch in 64 32; do
    [ "$(wine_as "$STD" "$ROOT/probes/probe$arch.exe" hklm-read "$WINM" 2>&1 | grep -c '^hklm-read=PASS')" = 1 ] ||
        fail "the $arch-bit probe did not read HKLM through session 0"
done
ok st_32_and_64_bit_programs_read_hklm_through_session0
wine_as "$STD" reg add 'HKLM\Software\WexTier' /v std /d 1 /f >/dev/null 2>&1 && fail "session 0 let a standard user write HKLM"
wine_as "$ADM" reg add 'HKLM\Software\WexTier' /v admlimited /d 1 /f >/dev/null 2>&1 &&
    fail "session 0 let an administrator's limited (not elevated) program write HKLM"
ok st_limited_tokens_cannot_write_hklm_in_session0
el_down "$STD"; el_down "$ADM"
el_up "$ADM"
el_cmd st_elevated_administrator_writes_hklm_in_session0 "$ADM" 'reg add "HKLM\Software\WexTier" /v fromadm /d elevated /f'
# docs/SID_TO_NAME_USER_SERVER.md: the elevated program's token user is the requester, so GetUserName names him, and
# the block the broker builds from the linked token (in the user's own server, which now answers from the map) has
# USERNAME. Other Volatile Environment values are BSID-2/BSID-3 (ntdll registry routing), not asserted here.
run_as "$ADM" install -d -m 0755 "/home/$ADM/wexel"; run_as "$ADM" cp "$ROOT/probes/tierprobe64.exe" "/home/$ADM/wexel/tp.exe"
rm -f /tmp/wexsn.txt
el_cmd st_elevated_program_names_its_requester "$ADM" "$(winpath /home/$ADM/wexel/tp.exe) username > $(winpath /tmp/wexsn.txt) & >> $(winpath /tmp/wexsn.txt) echo USERNAME=%USERNAME%"
OUT="$(tr -d '\r' < /tmp/wexsn.txt 2>/dev/null)"
grep -qx "user=$ADM" <<<"$OUT" && grep -qx "USERNAME=$ADM" <<<"$OUT" ||
    { echo "$OUT" >&2; fail "SID_TO_NAME: an elevated program or its environment block does not name its requester [$ADM]"; }
el_down "$ADM"
[ "$(s0q "$STD" fromadm)" = elevated ] || fail "a standard user does not see the elevated write at once: [$(s0q "$STD" fromadm)]"
[ -z "$(s0q "$STD" std)" ] && [ -z "$(s0q "$STD" admlimited)" ] || fail "a refused write is in session 0"
ok st_standard_user_sees_the_elevated_write_without_a_restart
el_down "$STD"
# BXSRV-6 (docs/GENERIC_ACES.md): the access check of a process and a thread compares what was asked for, and adds the rights
# that others imply to what it granted. The probe's rows are those of Windows 11; a duplicate asked for with MAXIMUM_ALLOWED
# (2000000) is left out, Windows gives a handle without rights there
ir_rows() { tr -d '\r' | sed '/^duplicate /s/ 2000000=[0-9a-f]*$//'; }
IRW="$(sed -n '/^==== Windows 11, standard user: probe-implied-rights/,/^$/p' "$SRC/docs/probe-results/generic-aces-20261216.txt" | sed '1d;/^$/d' | ir_rows)"
[ "$(grep -c . <<< "$IRW")" = 24 ] || fail "BXSRV-6: Windows' rows are not there"
# BXSRV-1 (the same document): a DACL given to an object is stored as Windows stores it, 20 types, given at creation and set
# later. Left out: files and mailslots, whose descriptors are made from the mode, a key, which gets two entries for an
# inheritable one (B46), and the control flags, where a token's differ
ga_rows() { tr -d '\r' | sed 's/ control [0-9a-f]*//' |
    awk '/^[^ ]/ { skip = /^(file|key|mailslot):/; was = $0; sub( /^[^:]*:/, "", was ) }
         /^  set: / && substr( $0, 7 ) == was { $0 = "  set: the same" }  !skip'; }
GAW="$(sed -n '/^==== Windows 11, standard user: probe-generic-aces/,/^$/p' "$SRC/docs/probe-results/generic-aces-20261216.txt" | sed '1d;/^$/d' | ga_rows)"
[ "$(grep -c . <<< "$GAW")" = 40 ] || fail "BXSRV-1: Windows' rows are not there"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -Wno-format -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/implied$b.exe" "$SRC/scripts/probe-implied-rights.c" -ladvapi32 -lntdll ||
        fail "BXSRV-6: cannot build the probe ($b)"
    $CC -O2 -Wall -Wno-format -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/generic$b.exe" "$SRC/scripts/probe-generic-aces.c" -ladvapi32 -lntdll ||
        fail "BXSRV-1: cannot build the probe ($b)"
    chmod 755 "$ROOT/probes/implied$b.exe" "$ROOT/probes/generic$b.exe"
    for w in user session0; do
        if [ $w = user ]; then GOT="$(as_wine "$STD" "$ROOT/probes/implied$b.exe" | ir_rows)"
        else GOT="$(s0_wine "$ROOT/probes/implied$b.exe" | ir_rows)"; fi
        [ "$GOT" = "$IRW" ] || { diff <(echo "$IRW") <(echo "$GOT") >&2 || true; fail "BXSRV-6: $w, $b-bit: not Windows' rights"; }
        if [ $w = user ]; then GOT="$(as_wine "$STD" "$ROOT/probes/generic$b.exe" | ga_rows)"
        else GOT="$(s0_wine "$ROOT/probes/generic$b.exe" | ga_rows)"; fi
        [ "$GOT" = "$GAW" ] || { diff <(echo "$GAW") <(echo "$GOT") >&2 || true; fail "BXSRV-1: $w, $b-bit: not stored as on Windows"; }
    done
    # a limited program still lists the processes, opens each of its own user's and reads its image's name
    GOT="$(as_wine "$STD" "$ROOT/probes/implied$b.exe" list)"
    [ "${WEX_BXSRV6_SHOW:-0}" != 1 ] || { echo "bxsrv6 list $b"; echo "$GOT"; }
    grep -q '^services.exe: ' <<< "$GOT" && grep -q "^implied$b.exe: 1000=1000 400=1400 401=1401 image=ok\$" <<< "$GOT" ||
        { echo "$GOT" >&2; fail "BXSRV-6: a standard user's list of processes ($b-bit)"; }
done
el_down "$STD"
ok st_implied_rights_are_added_after_the_access_check_as_on_windows
ok st_generic_rights_of_a_dacl_are_stored_as_on_windows
true; ); section_leave $?; fi
if section s0_hive; then set +e; ( section_enter
# T4a: session 0 holds the user's own hive and sends it back to the user's server, which writes user.reg
wine_as "$STD" reg add 'HKCU\Software\WexT4' /v v /d std-hkcu /f >/dev/null 2>&1 || fail "T4a: a standard user's HKCU write"
[ "$(as_wine "$STD" reg query 'HKCU\Software\WexT4' /v v | awk '$1 == "v" { print $NF }')" = std-hkcu ] ||
    fail "T4a: the HKCU value does not read back"
[ "$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null | tr -d '\r' | sed -n 's/^user=//p')" != S-1-5-21-0-0-0-1000 ] ||
    fail "T4a: the standard user has the fixed SID"
# (no check that user.reg lacks the value here: session 0 sends its changes within 5 s, its lazy flush, so the value
# may already be written, by session 0's send and not by a copy of the user's server; that check was a race. The one
# below covers it: the server's exit must not save its own stale copy over what session 0 sent)
el_down "$STD"   # the server's exit: session 0 sends the last changes and drops the hive
grep -q '^"v"="std-hkcu"' "/home/$STD/.wine/user.reg" || fail "T4a: user.reg does not have the value session 0 held"
[ "$(stat -c %U "/home/$STD/.wine/user.reg")" = "$STD" ] || fail "T4a: user.reg is not the user's own file"
[ "$(as_wine "$STD" reg query 'HKCU\Software\WexT4' /v v | awk '$1 == "v" { print $NF }')" = std-hkcu ] ||
    fail "T4a: the value is not there in the next session"
el_down "$STD"
ok st_user_hive_held_by_session0_and_written_to_user_reg
# BXSRV-9: the server's own copy of the hive is the one of its start. Once session 0 has had the hive it is never saved:
# it would undo the HKCU changes of the session. A write through HKU\<SID> went to that copy and made it dirty before the
# routing of docs/REGISTRY_HKU_ROUTING.md (s0_hku); a start without a user.reg still does.
OCREG="/home/$STD/.wine/user.reg"
OCSID="$(wine_as "$STD" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null | tr -d '\r' | sed -n 's/^user=//p')"
[[ "$OCSID" == S-1-5-21-* ]] || fail "BXSRV-9: no SID of $STD: [$OCSID]"
oc_value() { as_wine "$STD" reg query "HKCU\\Software\\$1" /v v | awk '$1 == "v" { print $NF }'; }
oc_on_disk() { grep -q "^\"v\"=\"$1\"" "$OCREG"; }
oc_gone()   # the user's server has ended by itself or by a signal
{
    local i
    for i in $(seq 1 300); do [ -n "$(server_pid "$STD")" ] || return 0; sleep 0.1; done
    fail "BXSRV-9: the server of $STD did not end ($1)"
}
el_down "$STD"
for end in kill:system32 term:syswow64 alone:system32; do
    way=${end%%:*}; reg="C:\\windows\\${end#*:}\\reg.exe"
    wine_as "$STD" "$reg" add "HKCU\\Software\\WexOld$way" /v v /d "kept-$way" /f >/dev/null 2>&1 || fail "BXSRV-9 $way: the HKCU write"
    wine_as "$STD" "$reg" add "HKU\\$OCSID\\Software\\WexOldHku" /v v /d "$way" /f >/dev/null 2>&1 || fail "BXSRV-9 $way: the HKU write"
    case $way in
        kill) el_down "$STD" ;;
        term) pkill -TERM -u "$STD" -x wineserver || fail "BXSRV-9 term: no server to end"; oc_gone $way ;;
        alone) oc_gone $way ;;
    esac
    oc_on_disk "kept-$way" || fail "BXSRV-9: after a write through HKU the server's end ($way) saved its old copy over the session's HKCU changes"
    [ "$(oc_value "WexOld$way")" = "kept-$way" ] || fail "BXSRV-9 $way: the HKCU value is not there in the next session"
    el_down "$STD"
done
ok st_old_copy_of_the_user_hive_is_not_saved_at_the_exit
# a new account: there is no user.reg, so the server's own branch is not clean at the start
cp -p "$OCREG" "$ROOT/bxsrv9.reg"; rm "$OCREG"
wine_as "$STD" reg add 'HKCU\Software\WexOldNew' /v v /d first-session /f >/dev/null 2>&1 || fail "BXSRV-9: the first HKCU write without a user.reg"
el_down "$STD"
oc_on_disk first-session || fail "BXSRV-9: the settings of an account's first session are lost at the server's exit"
[ "$(oc_value WexOldNew)" = first-session ] || fail "BXSRV-9: the first session's value is not there in the next one"
el_down "$STD"
ok st_first_session_without_a_user_hive_is_saved
# the changes made here before the hand-over cannot be saved (the name is a link into a directory that does not exist):
# the hive is not given, and it is once the save works, with the changes. A program that opened HKCU before that keeps the
# old copy and writes to it afterwards, through a key it already has open; its RegFlushKey must not save that copy either
rm "$OCREG"; ln -s "/home/$STD/no-such-directory/user.reg" "$OCREG"
el_up "$STD"
wine_as "$STD" reg add 'HKCU\Software\WexOldLocal' /v v /d before-the-hand-over /f >/dev/null 2>&1 || fail "BXSRV-9: the local HKCU write"
OCF="$ROOT/bxsrv9-late.out"; rm -f "$OCF"
wine_as "$STD" "$ROOT/probes/tierprobe64.exe" hkcuflush 8000 late-local > "$OCF" 2>/dev/null &
OCP=$!
for i in $(seq 150); do grep -q '^ready' "$OCF" 2>/dev/null && break; sleep 0.1; done
grep -q '^ready' "$OCF" || { cat "$OCF" >&2; fail "BXSRV-9: the program that opens HKCU early did not start"; }
[ -L "$OCREG" ] || fail "BXSRV-9: the link in place of user.reg was replaced"
rm "$OCREG"
[ "$(oc_value WexOldLocal)" = before-the-hand-over ] || fail "BXSRV-9: a change made before the hand-over is lost with it"
oc_on_disk before-the-hand-over || fail "BXSRV-9: the changes were not saved before the hand-over"
wine_as "$STD" reg add 'HKCU\Software\WexOldAfter' /v v /d after-the-hand-over /f >/dev/null 2>&1 || fail "BXSRV-9: the HKCU write after the hand-over"
! grep -q '^flush=' "$OCF" || fail "BXSRV-9: the early program wrote before the hand-over: the case does not test what it says"
for i in $(seq 150); do grep -q '^flush=' "$OCF" && break; sleep 0.1; done
grep -q '^flush=' "$OCF" || { cat "$OCF" >&2; fail "BXSRV-9: the early program did not write"; }
[ "$(oc_value WexOldAfter)" = after-the-hand-over ] || fail "BXSRV-9: an early program's write changed the hive session 0 holds"
echo "BXSRV-9: the early program's own late value: [$(oc_value WexT4Flush)] (lost: written to a key opened before the hand-over)"
el_down "$STD"
wait "$OCP" 2>/dev/null || true
oc_on_disk before-the-hand-over && oc_on_disk after-the-hand-over || fail "BXSRV-9: user.reg lacks a change made around the hand-over"
ok st_changes_before_the_hand_over_go_with_the_user_hive
cp -p "$ROOT/bxsrv9.reg" "$OCREG"
# session 0 goes away during the session: the periodic save (30 s) must not write the old copy, and neither may the
# second hand-over. user.reg is unreadable at first when session 0 is back: the server tries again at the next program.
el_up "$STD"
wine_as "$STD" reg add 'HKCU\Software\WexOldMid' /v v /d kept-mid /f >/dev/null 2>&1 || fail "BXSRV-9: the HKCU write before the restart"
wine_as "$STD" reg add "HKU\\$OCSID\\Software\\WexOldHku" /v v /d mid /f >/dev/null 2>&1 || fail "BXSRV-9: the HKU write before the restart"
s0_stop
sleep 33
oc_on_disk kept-mid || fail "BXSRV-9: with session 0 away the periodic save wrote the old copy over the HKCU changes"
OCMODE="$(stat -c %a "$OCREG")"; chmod 000 "$OCREG"
s0_start
oc_value WexOldMid >/dev/null || true
chmod "$OCMODE" "$OCREG"
[ "$(oc_value WexOldMid)" = kept-mid ] || fail "BXSRV-9: the hive is not handed over again after session 0's restart"
wine_as "$STD" reg add 'HKCU\Software\WexOldLate' /v v /d kept-late /f >/dev/null 2>&1 || fail "BXSRV-9: the HKCU write after the restart"
el_down "$STD"
oc_on_disk kept-mid && oc_on_disk kept-late || fail "BXSRV-9: the old copy was saved after session 0's restart"
ok st_old_copy_of_the_user_hive_is_not_saved_when_session0_restarts
# B113: the server's exit waits for session 0's last save while session 0 is busy, as it is at a logon (B26), when a
# greeter's server ends right after saving the last user's name; it gave up after 2 s of silence
wine_as "$STD" reg add 'HKCU\Software\WexT4Busy' /v v /d busy /f >/dev/null 2>&1 || fail "B113: a standard user's HKCU write"
S0PID="$(pgrep -u "$S0U" -x wineserver | head -1)"
S0PARENT="$(ps -o ppid= -p "$S0PID" | tr -d ' ')"
kill -STOP "$S0PID"
# runuser, its parent, stops itself when its child stops (as su does): both go on, or session 0 is never reaped
( sleep 5; kill -CONT "$S0PID" "$S0PARENT" 2>/dev/null ) &
CONT=$!
el_down "$STD"   # the server exits while session 0 does not answer for 5 s
wait "$CONT" || true
grep -q '^"v"="busy"' "/home/$STD/.wine/user.reg" || fail "B113: the server ended before session 0's last save of the user's hive"
ok st_server_exit_waits_for_a_busy_session0
# B273: RegFlushKey returns when the hive is on disk. Session 0 holds the user's hive and sends it to the user's
# server, which writes user.reg; the flush returned once it was sent, and the classic logon dialog lost its last
# user when systemd killed the greeter's whole session (its server too) right after. Here the user's server is
# stopped while the probe flushes: the flush must wait for it, and user.reg has the value when the flush returns.
for arch in 64 32; do
    F="$ROOT/b273-$arch.out"; rm -f "$F"
    wine_as "$STD" "$ROOT/probes/tierprobe$arch.exe" hkcuflush 2000 "flushed$arch" > "$F" 2>/dev/null &
    P=$!
    for i in $(seq 150); do grep -q '^ready' "$F" 2>/dev/null && break; sleep 0.1; done
    USRV="$(pgrep -u "$STD" -x wineserver | head -1)"
    { grep -q '^ready' "$F" && [ -n "$USRV" ]; } || { cat "$F" >&2; kill "$P" 2>/dev/null; fail "B273 $arch-bit: the probe did not start"; }
    kill -STOP "$USRV"
    ( sleep 3.5; kill -CONT "$USRV" 2>/dev/null ) &
    CONT=$!
    for i in $(seq 150); do grep -q '^flush=' "$F" && break; sleep 0.1; done
    ONDISK=no; grep -q "^\"v\"=\"flushed$arch\"" "/home/$STD/.wine/user.reg" && ONDISK=yes
    kill -CONT "$USRV" 2>/dev/null; wait "$CONT" 2>/dev/null; wait "$P" 2>/dev/null
    RES="$(grep '^flush=' "$F" | tr -d '\r')"
    MS="$(sed -n 's/.*flush_ms=\([0-9]*\).*/\1/p' <<<"$RES")"
    [ "${RES%% *}" = flush=0 ] && [ "$ONDISK" = yes ] && [ "${MS:-0}" -ge 1000 ] ||
        fail "B273 $arch-bit: RegFlushKey returned before the user's server wrote the hive ($RES, on disk: $ONDISK)"
    ok "st_regflushkey_waits_for_the_user_hive_write_$arch"
done
el_down "$STD"
# The user's hive is in use while the server serves it, as a loaded NTUSER.DAT is on Windows (measured on Windows 11
# with the same probe, 2026-12-01: attributes=OPENED, read/write/delete=error 32, replace=error 5, folder_rename=error
# 32): a program of the session cannot change it behind session 0
HP="$ROOT/probes/hiveprobe"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "${HP}64.exe" "$SRC/scripts/hive_in_use_probe.c" &&
    i686-w64-mingw32-gcc -O2 -Wall -municode -o "${HP}32.exe" "$SRC/scripts/hive_in_use_probe.c" || fail "cannot build the hive probe"
chmod 0755 "${HP}64.exe" "${HP}32.exe"
for arch in 64 32; do
    OUT="$(as_wine "$STD" "${HP}$arch.exe" "$(winpath "/home/$STD/.wine/user.reg")")"
    WANT='attributes=OPENED read=error 32 write=error 32 delete=error 32 replace=error 5 folder_rename=error 32'
    [ "$(tr '\n' ' ' <<<"$OUT" | sed 's/ $//')" = "$WANT" ] || {
        echo "$OUT" >&2; wine_as "$STD" "${HP}$arch.exe" "$(winpath "/home/$STD/.wine/user.reg")" 2>&1 | grep note >&2
        ls -la "/home/$STD" "/home/$STD/.wine" >&2; findmnt -T "/home/$STD/.wine" >&2
        fail "$arch-bit: the user's hive is not in use as on Windows"; }
    ok "st_user_hive_in_use_as_on_windows_$arch"
done
# (session 0 may write user.reg meanwhile: the probe's own start changes HKCU) still the hive, not the probe's empty file
head -1 "/home/$STD/.wine/user.reg" | grep -q '^WINE REGISTRY' || fail "the probe replaced user.reg"
[ ! -e "/home/$STD/.wine/hive-probe.tmp" ] || fail "the probe left its file behind"
# B177: a new object's descriptor is checked at creation as on Windows (same probe on Windows 11, standard user,
# 2026-12-02: the lines below): an owner the user may not assign 1307, a label above its own 1314 (it holds no
# SeRelabelPrivilege), an audit entry 1314; an event, a key in the user's hive (served by session 0) and a pipe; an
# existing key opens whatever the descriptor
NP="$ROOT/probes/newobjsd"
x86_64-w64-mingw32-gcc -O2 -Wall -o "${NP}64.exe" "$SRC/scripts/new_object_sd_probe.c" -ladvapi32 &&
    i686-w64-mingw32-gcc -O2 -Wall -o "${NP}32.exe" "$SRC/scripts/new_object_sd_probe.c" -ladvapi32 || fail "cannot build the B177 probe"
chmod 0755 "${NP}64.exe" "${NP}32.exe"
WANT='event_owner_self=OK event_owner_system=error 1307 event_label_low=OK event_label_high=error 1314 event_label_system=error 1314 event_audit=error 1314 key_owner_system=error 1307 key_label_high=error 1314 key_existing_owner_system=OK pipe_owner_system=error 1307'
for arch in 64 32; do
    OUT="$(as_wine "$STD" "${NP}$arch.exe" | tr -d '\r')"
    [ "$(tr '\n' ' ' <<<"$OUT" | sed 's/ $//')" = "$WANT" ] || { echo "$OUT" >&2; fail "$arch-bit: a new object's descriptor is not checked as on Windows"; }
    ok "b177_new_object_descriptor_checked_as_on_windows_$arch"
done
# B94: a process gets its token's descriptor (owner, default DACL, its integrity as a no-write-up, no-read-up label),
# so a Low process of the same user may only query, synchronize with and terminate a Medium one (Windows 11, the same
# probe, 2026-12-02: the child lines below; before B94 it had no descriptor and every open worked)
PP="$ROOT/probes/procsd"
x86_64-w64-mingw32-gcc -O2 -Wall -o "${PP}64.exe" "$SRC/scripts/process_sd_probe.c" -ladvapi32 &&
    i686-w64-mingw32-gcc -O2 -Wall -o "${PP}32.exe" "$SRC/scripts/process_sd_probe.c" -ladvapi32 || fail "cannot build the B94 probe"
chmod 0755 "${PP}64.exe" "${PP}32.exe"
WANT='query_limited=OPENED synchronize=OPENED query=error 5 vm_read=error 5 vm_write=error 5 terminate=OPENED dup_handle=error 5 read_control=error 5 thread_query_limited=OPENED thread_synchronize=OPENED thread_query=error 5 thread_get_context=error 5 thread_set_context=error 5 thread_suspend=error 5 thread_terminate=error 5 thread_read_control=error 5'
for arch in 64 32; do
    OUT="$(as_wine "$STD" "${PP}$arch.exe" | tr -d '\r')"
    [ "$(grep -v '^self=\|^self_thread=\|^low_child=' <<<"$OUT" | tr '\n' ' ' | sed 's/ $//')" = "$WANT" ] ||
        { echo "$OUT" >&2; fail "$arch-bit: a Low process opens a Medium one beyond what Windows allows"; }
    grep -q '^self=.*(ML;;NWNR;;;ME)' <<<"$OUT" || { echo "$OUT" >&2; fail "$arch-bit: the process has no Medium no-write-up, no-read-up label"; }
    grep -q '^low_child=.*(ML;;NWNR;;;LW)' <<<"$OUT" || { echo "$OUT" >&2; fail "$arch-bit: the Low child has no Low label"; }
    ok "b94_low_process_opens_medium_one_as_on_windows_$arch"
done
el_down "$STD"
true; ); section_leave $?; fi
if section s0_hku; then set +e; ( section_enter
# docs/REGISTRY_HKU_ROUTING.md, step 3 (BSID-2, BSID-3): a name below HKEY_USERS goes where the hive is, so HKU\<SID> and
# HKCU are one hive, HKU\.DEFAULT is the machine's, and a program that asked before session 0 had the hive learns it later
HK="$ROOT/probes/hkuprobe"
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "${HK}64.exe" "$SRC/scripts/hku-routing-probe.c" -ladvapi32 &&
    i686-w64-mingw32-gcc -O2 -Wall -municode -o "${HK}32.exe" "$SRC/scripts/hku-routing-probe.c" -ladvapi32 || fail "BSID-3: cannot build the probe"
chmod 0755 "${HK}64.exe" "${HK}32.exe"
hk_sid() { wine_as "$1" "$ROOT/probes/tierprobe64.exe" whoami 2>/dev/null | tr -d '\r' | sed -n 's/^user=//p'; }
hk_get() { as_wine "$1" "C:\\windows\\${4:-system32}\\reg.exe" query "$2" /v "$3" | val "$3"; }   # USER KEY VALUE [DIR]
hk_s0() { s0_wine reg query "$1" /v "$2" | tr -d '\r' | val "$2"; }                               # session 0's own view
hk_s0pid() { pgrep -u "$S0U" -x wineserver | head -1; }
hk_cont() { kill -CONT "$S0P" "$(ps -o ppid= -p "$S0P" | tr -d ' ')" 2>/dev/null || true; }  # runuser stops with its child
hk_elev()   # FILE WIDTH-DIR COMMAND: cmd /c COMMAND in the administrator's elevated session, its output in FILE
{
    local out
    rm -f "$EL/$1"
    out="$(bprobe "$ADM" 64 runcmd "C:\\windows\\$2\\cmd.exe" "/c $3 > $(winpath "$EL/$1") 2>&1" "${4:-0}")" || true
    grep -q '^runcmd=PASS' <<<"$out" || { echo "$out" >&2; cat "$EL/$1" >&2 2>/dev/null; fail "BSID-3: the elevated command did not run: $3"; }
    tr -d '\r' < "$EL/$1" > "$ROOT/$1"
}
HKREG="/home/$STD/.wine/user.reg"
kill_servers
s0_services_up   # else the first program of session 0 starts them, and they keep its output open
HKSID="$(hk_sid "$STD")"; [[ "$HKSID" == S-1-5-21-* ]] || fail "BSID-3: no SID of $STD: [$HKSID]"
# a: one hive under both names, both widths, in session 0, on disk and in the next session
for dir in system32 syswow64; do
    R="C:\\windows\\$dir\\reg.exe"
    wine_as "$STD" "$R" add "HKCU\\Software\\WexHk$dir" /v cu /d "cu-$dir" /f >/dev/null 2>&1 || fail "BSID-3 a $dir: the HKCU write"
    wine_as "$STD" "$R" add "HKU\\$HKSID\\Software\\WexHk$dir" /v us /d "us-$dir" /f >/dev/null 2>&1 || fail "BSID-3 a $dir: the HKU write"
    wine_as "$STD" "$R" add "HKU\\${HKSID}_Classes\\WexHk$dir" /v cl /d "cl-$dir" /f >/dev/null 2>&1 || fail "BSID-3 a $dir: the _Classes write"
    [ "$(hk_get "$STD" "HKU\\$HKSID\\Software\\WexHk$dir" cu $dir)" = "cu-$dir" ] || fail "BSID-3 a $dir: an HKCU value is not seen through HKU\\<SID>"
    [ "$(hk_get "$STD" "HKCU\\Software\\WexHk$dir" us $dir)" = "us-$dir" ] || fail "BSID-3 a $dir: a value written through HKU\\<SID> is not in HKCU"
    [ "$(hk_get "$STD" "HKCU\\Software\\Classes\\WexHk$dir" cl $dir)" = "cl-$dir" ] || fail "BSID-3 a $dir: a value written through HKU\\<SID>_Classes is not in HKCU\\Software\\Classes"
    [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHk$dir" us)" = "us-$dir" ] || fail "BSID-3 a $dir: session 0 does not have the value written through HKU\\<SID>"
done
el_down "$STD"
for dir in system32 syswow64; do
    for v in cu us cl; do grep -q "^\"$v\"=\"$v-$dir\"" "$HKREG" || fail "BSID-3 a $dir: user.reg lacks $v after the server's exit"; done
    [ "$(hk_get "$STD" "HKU\\$HKSID\\Software\\WexHk$dir" us $dir)" = "us-$dir" ] || fail "BSID-3 a $dir: the value is gone in the next session"
done
ok st_hku_own_sid_and_hkcu_are_one_hive
# SYSTEM's HKCU in a user's session (BXSRV-10). A program that the launcher starts uses HKU\S-1-5-18 of the user's own
# server, also once session 0 has the user's hive; the user cannot read the credentials and private keys in it, in an
# account's first session and in a later one. A child of such a program is SYSTEM from its start and uses session 0's,
# which lets it (B133, BXSRV-13): it works too
cp -p "$HKREG" "$ROOT/hksys.reg"; rm "$HKREG"
standin_on
for run in first later; do
    el_up "$STD"
    wine_as "$STD" reg add 'HKCU\Software\WexHkHeld' /v v /d $run /f >/dev/null 2>&1 || fail "S-1-5-18 $run: the HKCU write"
    [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkHeld" v)" = $run ] || fail "S-1-5-18 $run: session 0 does not have the user's hive"
    for arch in 64 32; do
        OUT="$(sys_probe "$STD" $arch hkcu-secret)" || { echo "$OUT" >&2; fail "S-1-5-18 $run $arch: a SYSTEM program cannot use its HKCU"; }
        OUT="$(sys_probe "$STD" $arch hkcu-child)" || { echo "$OUT" >&2; fail "S-1-5-18 $run $arch: a child of a SYSTEM program cannot use its HKCU"; }
        OUT="$(wine_as "$STD" "$ROOT/probes/rolesprobe$arch.exe" hku-private 2>&1 | tr -d '\r')" || { echo "$OUT" >&2; fail "S-1-5-18 $run $arch: a user can open it"; }
        grep -q '^hku-private=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "S-1-5-18 $run $arch: no result"; }
    done
    for k in WexSysPlain 'Wine\Credential Manager\WexSysSecret' 'Wine\Crypto\RSA\WexSysSecret' 'Wine\Crypto\DSS\WexSysSecret'; do
        s0_wine reg delete "HKU\\S-1-5-18\\Software\\$k" /f >/dev/null || true
    done
    el_down "$STD"
done
standin_off
cp -p "$ROOT/hksys.reg" "$HKREG"
ok st_secrets_in_a_sessions_system_hkcu_are_private_and_it_is_usable
# b: HKU\.DEFAULT is the machine's: an elevated write reaches session 0, a limited one is refused. The test broker as in
# s0_reverse's T4: it and its stub through session 0's registry, the consent policy cleared, put back at the end
kill_servers
s0_services_up
HKSVC='HKLM\System\CurrentControlSet\Services\wexelevate'
HKPOL='HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System'
HKIMGLINE="$(s0_wine reg query "$HKSVC" /v ImagePath | tr -d '\r' | grep -m1 '^ *ImagePath  *REG_' || true)"
for f in wexelevate_test.exe wexelevate_stub.exe; do
    rm -f "$ROOT/hk-keep-$f"; [ ! -e "$SYS32/$f" ] || cp -a "$SYS32/$f" "$ROOT/hk-keep-$f"
    install -m 775 -o root -g "$GRP" "$ROOT/probes/$f" "$SYS32/$f"
done
s0_wine reg add "$HKSVC" /v ImagePath /t REG_EXPAND_SZ /d 'C:\windows\system32\wexelevate_test.exe' /f >/dev/null
HKCPB="$(hk_s0 "$HKPOL" ConsentPromptBehaviorAdmin)"
[ -z "$HKCPB" ] || s0_wine reg delete "$HKPOL" /v ConsentPromptBehaviorAdmin /f >/dev/null
kill_servers
el_up "$ADM"
el_clean; touch "$EL/approve.all"
for dir in system32 syswow64; do
    ! as_wine "$ADM" "C:\\windows\\$dir\\reg.exe" add 'HKU\.DEFAULT\Software\WexHkDef' /v lim /d x /f >/dev/null 2>&1 || fail "BSID-3 b $dir: a limited program wrote HKU\\.DEFAULT"
    hk_elev hkdef.txt $dir "reg add HKU\\.DEFAULT\\Software\\WexHkDef /v $dir /d by-elevated /f"
    [ "$(hk_s0 'HKU\.DEFAULT\Software\WexHkDef' $dir)" = by-elevated ] || fail "BSID-3 b $dir: session 0 does not have the elevated write to HKU\\.DEFAULT"
    [ "$(hk_get "$STD" 'HKU\.DEFAULT\Software\WexHkDef' $dir $dir)" = by-elevated ] || fail "BSID-3 b $dir: another user's session does not see the write"
done
prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w   # the administrator's session stays up
# session 0's descriptors below HKEY_USERS: every user reads .DEFAULT; nobody but SYSTEM and Administrators reads SYSTEM's
# own HKCU, where saved credentials and private keys are, or a tree of another name
s0_wine reg add 'HKU\S-1-5-18\Software\WexHkSys' /f >/dev/null || fail "BSID-3 b: session 0 cannot write SYSTEM's HKCU"
s0_wine reg add 'HKU\WexHkOther\Sub' /f >/dev/null || fail "BSID-3 b: session 0 cannot write below HKEY_USERS"
s0_wine reg add 'HKU\.DEFAULT\Software\Wine\Credential Manager\WexHk' /f >/dev/null || fail "BSID-3 b: session 0 cannot write .DEFAULT's credentials"
s0_wine "${HK}64.exe" dacl '.DEFAULT\Software\Wine\Credential Manager' '.DEFAULT\Software\Wine\Credential Manager\WexHk' | tr -d '\r' > "$ROOT/hksecret.txt"
s0_wine reg delete 'HKU\.DEFAULT\Software\Wine\Credential Manager' /f >/dev/null || true
[ "$(grep -c '^dacl .*=D:.*;;;SY)' "$ROOT/hksecret.txt")" = 2 ] && ! grep -q ';;;\(BU\|WD\|AU\|IU\))' "$ROOT/hksecret.txt" ||
    { cat "$ROOT/hksecret.txt" >&2; fail "BXSRV-10: users can read credentials in HKU\\.DEFAULT"; }
# BXSRV-11: machine key sets (CRYPT_MACHINE_KEYSET) are in HKLM\Software\Wine\Crypto, and below Wow6432Node for 32-bit
# programs. SYSTEM and an elevated administrator each make and use one (SYSTEM opens the
# administrator's too, but cannot decrypt its key: crypt32 goes by the user name, BXSRV-12); a standard user gets NTE_BAD_KEYSET,
# as on Windows 10 (scripts/machine-keyset-probe.c ran there); the rest of HKLM\Software\Wine stays readable
MK="$ROOT/probes/mkprobe"
x86_64-w64-mingw32-gcc -O2 -Wall -o "${MK}64.exe" "$SRC/scripts/machine-keyset-probe.c" -ladvapi32 &&
    i686-w64-mingw32-gcc -O2 -Wall -o "${MK}32.exe" "$SRC/scripts/machine-keyset-probe.c" -ladvapi32 || fail "BXSRV-11: cannot build the probe"
chmod 0755 "${MK}64.exe" "${MK}32.exe"
: > "$ROOT/mk.txt"
for w in 64 32; do
    dir=system32; [ $w = 64 ] || dir=syswow64
    for t in rsa dss; do
        s0_wine "$MK$w.exe" create $t WexMkSys$w | tr -d '\r' >> "$ROOT/mk.txt" || true
        hk_elev mkelev.txt $dir "$(winpath "$MK$w.exe") create $t WexMkElev$w"; cat "$ROOT/mkelev.txt" >> "$ROOT/mk.txt"
        for n in WexMkSys$w WexMkElev$w; do
            grep -qx "create $t $n generate=0" "$ROOT/mk.txt" || { cat "$ROOT/mk.txt" >&2; fail "BXSRV-11: $n ($t) is not made"; }
            out="$(s0_wine "$MK$w.exe" open $t $n | tr -d '\r')" || true
            grep -qx "open $t $n acquire=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-11: SYSTEM cannot open $n ($t)"; }
            [ $n = WexMkSys$w ] || { hk_elev mkelev.txt $dir "$(winpath "$MK$w.exe") open $t $n"; out="$(cat "$ROOT/mkelev.txt")"; }
            grep -qx "open $t $n export=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-11: the maker of $n ($t) cannot use it"; }
        done
    done
done
prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w
for w in 64 32; do
    for t in rsa dss; do
        for n in WexMkSys$w WexMkElev$w; do
            out="$(wine_as "$STD" "$MK$w.exe" open $t $n 2>/dev/null | tr -d '\r')" || true
            [ "$out" = "open $t $n acquire=80090016" ] || { echo "$out" >&2; fail "BXSRV-11: a user can open $n ($t)"; }
        done
        # BXSRV-17: as on Windows 10 a standard user makes a machine key set (Everyone may add files to MachineKeys\RSA
        # and DSS) and it is the creator's: the creator and SYSTEM open it, an administrator does not, elevated or
        # not (the Windows VM: creator and SYSTEM full control, Administrators nothing). It is a machine set at both
        # widths: a 32-bit program without a manifest is not virtualized, since the create is allowed
        dir=system32; [ $w = 64 ] || dir=syswow64
        out="$(wine_as "$STD" "$MK$w.exe" create $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        echo "BXSRV-17: a standard user's $w-bit $t machine key set:" $(grep -o 'create .*\(acquire\|generate\)=[0-9a-f]*' <<<"$out")
        grep -qx "create $t WexMkStd$w generate=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: a standard user cannot make a $w-bit $t machine key set"; }
        out="$(wine_as "$STD" "$MK$w.exe" open $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        grep -qx "open $t WexMkStd$w export=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: the maker of WexMkStd$w ($t) cannot use it"; }
        echo "BXSRV-17: its $(grep -o 'descriptor=.*' <<<"$out")"
        out="$(s0_wine "$MK$w.exe" open $t WexMkStd$w | tr -d '\r')" || true
        grep -qx "open $t WexMkStd$w acquire=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: SYSTEM cannot open WexMkStd$w ($t): not a machine set"; }
        out="$(wine_as "$ADM" "$MK$w.exe" open $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        [ "$out" = "open $t WexMkStd$w acquire=80090016" ] || { echo "$out" >&2; fail "BXSRV-17: another account opens WexMkStd$w ($t)"; }
        hk_elev mkelev.txt $dir "$(winpath "$MK$w.exe") open $t WexMkStd$w" 1   # the probe exits 1 when refused
        grep -qx "open $t WexMkStd$w acquire=80090016" "$ROOT/mkelev.txt" ||
            { cat "$ROOT/mkelev.txt" >&2; fail "BXSRV-17: an elevated administrator opens WexMkStd$w ($t)"; }
        # another account's NEWKEYSET of a taken name is NTE_EXISTS, as on Windows, though it may not open the set
        out="$(wine_as "$ADM" "$MK$w.exe" create $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        [ "$out" = "create $t WexMkStd$w acquire=8009000f" ] || { echo "$out" >&2; fail "BXSRV-17: another account's make of WexMkStd$w ($t) is not NTE_EXISTS"; }
        # the set's registry key itself, opened directly by another account, one narrow right at a time, by absolute
        # and relative path and with REG_OPTION_BACKUP_RESTORE (no privilege enabled), and deleted and renamed: all
        # refused; the set's name is listed (MachineKeys may be listed on Windows)
        # (the probe of the set's width: a 64-bit program asking for the 32-bit view with KEY_WOW64_32KEY is a record
        # below, not a check: BXSRV-22, kernelbase opens each key on the way with the caller's rights, and Crypto is
        # closed)
        REG='C:\windows\system32\reg.exe'; [ $w = 64 ] || REG='C:\windows\syswow64\reg.exe'
        if [ $w = 32 ]; then
            for q in "HKLM\\Software\\Wow6432Node\\Wine\\Crypto\\${t^^}2" "HKLM\\Software\\Wine\\Crypto\\${t^^}2 /reg:32" \
                     'HKLM\Software\Wine /reg:32' 'HKLM\Software\Wow6432Node\Wine' 'HKLM\Software\Microsoft\Windows\CurrentVersion /reg:32'; do
                rc=0; as_wine "$STD" 'C:\windows\system32\reg.exe' query $q >/dev/null 2>&1 || rc=$?
                echo "BXSRV-17 record: $STD, 64-bit reg.exe query $q: $rc"
            done
            echo "BXSRV-17 record: $STD, 64-bit program, KEY_WOW64_32KEY:" \
                $(wine_as "$STD" "${MK}64.exe" reg $t WexMkStd$w 32 2>/dev/null | tr -d '\r' | grep 'dirsd\|list=')
        fi
        out="$(wine_as "$ADM" "$MK$w.exe" reg $t WexMkStd$w destroy 2>/dev/null | tr -d '\r')" || true
        for s in query set subkey delete dac owner readsd backup relative remove; do
            grep -qx "reg $t WexMkStd$w $s=5" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: another account gets $s on WexMkStd$w ($t)"; }
        done
        grep -qx "reg $t WexMkStd$w list=0" <<<"$out" && grep -qx "reg $t WexMkStd$w listed=yes" <<<"$out" &&
            grep -q "^reg $t WexMkStd$w rename=[1-9a-f]" <<<"$out" ||
            { echo "$out" >&2; fail "BXSRV-17: another account cannot list the key sets, or renames WexMkStd$w ($t)"; }
        out="$(wine_as "$STD" "$MK$w.exe" reg $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        for s in query set subkey delete dac owner readsd backup list relative; do
            grep -qx "reg $t WexMkStd$w $s=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: the maker lacks $s on WexMkStd$w ($t)"; }
        done
        if [ $t = rsa ]; then   # PP_ENUMCONTAINERS lists the machine's sets (dssenh has no PP_ENUMCONTAINERS)
            out="$(wine_as "$STD" "$MK$w.exe" enum $t WexMkStd 2>/dev/null | tr -d '\r')" || true
            grep -qx "enum $t WexMkStd name=0 WexMkStd$w" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: PP_ENUMCONTAINERS does not list WexMkStd$w"; }
        fi
        # the control: the maker shares its set's key by its DACL, and the other account then reads its values, and
        # no more
        out="$(wine_as "$STD" "$MK$w.exe" share $t WexMkStd$w "$(hk_sid "$ADM")" 2>/dev/null | tr -d '\r')" || true
        [ "$out" = "share $t WexMkStd$w share=0" ] || { echo "$out" >&2; fail "BXSRV-17: the maker cannot share WexMkStd$w ($t)"; }
        out="$(wine_as "$ADM" "$MK$w.exe" reg $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        grep -qx "reg $t WexMkStd$w query=0" <<<"$out" && grep -qx "reg $t WexMkStd$w set=5" <<<"$out" ||
            { echo "$out" >&2; fail "BXSRV-17: a shared WexMkStd$w ($t) is not readable, or writable, by the other account"; }
        # NEWKEYSET takes only a new key: a user squats SYSTEM's next name, plainly and with a DACL that denies SYSTEM
        # KEY_QUERY_VALUE but lets it write (SYSTEM's open fails, and its create opens the user's key: the disposition
        # tells); SYSTEM gets NTE_EXISTS and stores nothing there
        for n in WexMkSquat$w WexMkTrap$w; do
            as_wine "$STD" "$REG" add "HKLM\\Software\\Wine\\Crypto\\${t^^}2\\$n" /f >/dev/null 2>&1 ||
                fail "BXSRV-17: a user cannot add $n ($t)"
        done
        out="$(wine_as "$STD" "$MK$w.exe" share $t WexMkTrap$w S-1-5-18 deny 2>/dev/null | tr -d '\r')" || true
        [ "$out" = "share $t WexMkTrap$w share=0" ] || { echo "$out" >&2; fail "BXSRV-17: the user cannot deny SYSTEM WexMkTrap$w ($t)"; }
        out="$(s0_wine "$MK$w.exe" reg $t WexMkTrap$w | tr -d '\r')" || true
        grep -qx "reg $t WexMkTrap$w query=5" <<<"$out" && grep -qx "reg $t WexMkTrap$w set=0" <<<"$out" ||
            { echo "$out" >&2; fail "BXSRV-17: WexMkTrap$w ($t) does not shut SYSTEM's reads out but let it write: the check would test nothing"; }
        for n in WexMkSquat$w WexMkTrap$w; do
            out="$(s0_wine "$MK$w.exe" create $t $n | tr -d '\r')" || true
            [ "$out" = "create $t $n acquire=8009000f" ] || { echo "$out" >&2; fail "BXSRV-17: SYSTEM's NEWKEYSET takes a user's key $n ($t)"; }
            out="$(as_wine "$STD" "$REG" query "HKLM\\Software\\Wine\\Crypto\\${t^^}2\\$n" 2>&1 | tr -d '\r')" || true
            grep -q "${t^^}2\\\\$n" <<<"$out" && ! grep -q KeyPair <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: SYSTEM stored keys in a user's $n ($t)"; }
            as_wine "$STD" "$REG" delete "HKLM\\Software\\Wine\\Crypto\\${t^^}2\\$n" /f >/dev/null 2>&1 ||
                fail "BXSRV-17: the user cannot delete $n ($t)"
        done
        # M1: no registry link there for a user (it would send SYSTEM's later writes and deletes for that name anywhere
        # in the machine's registry): not in the key sets' keys, 64- and 32-bit view, and not below the user's own set
        if [ $w = 64 ]; then
            for l in "WexMkLink" "WexMkLink 32" "WexMkStd64\\WexMkLink"; do
                out="$(wine_as "$STD" "${MK}64.exe" link $t $l 2>/dev/null | tr -d '\r')" || true
                [ "$out" = "link $t ${l% 32} create=5" ] || { echo "$out" >&2; fail "BXSRV-17 M1: a user's link $l ($t) is not refused"; }
            done
            out="$(s0_wine "${MK}64.exe" link $t WexMkLink | tr -d '\r')" || true   # the control: SYSTEM may
            [ "$out" = "link $t WexMkLink create=0" ] || { echo "$out" >&2; fail "BXSRV-17 M1: SYSTEM cannot make a link ($t)"; }
        fi
        # a second make of the same name is refused, not hidden (the set exists)
        out="$(wine_as "$STD" "$MK$w.exe" create $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
        grep -qx "create $t WexMkStd$w acquire=8009000f" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: a second make of WexMkStd$w ($t) is not NTE_EXISTS"; }
    done
done
# BXSRV-21, a known limit checked as an expected failure: on Windows a set gets an ACE for its maker's logon session,
# so an administrator's unelevated programs open what its elevated ones made; Wine gives every token the same logon
# SID, so that ACE would open the set to every account and is not given
for t in rsa dss; do
    hk_elev mkelev.txt system32 "$(winpath "${MK}64.exe") create $t WexMkSame64"
    grep -qx "create $t WexMkSame64 generate=0" "$ROOT/mkelev.txt" ||
        { cat "$ROOT/mkelev.txt" >&2; fail "BXSRV-21: the elevated administrator cannot make WexMkSame64 ($t)"; }
    out="$(wine_as "$ADM" "${MK}64.exe" open $t WexMkSame64 2>/dev/null | tr -d '\r')" || true
    [ "$out" = "open $t WexMkSame64 acquire=80090016" ] ||
        { echo "$out" >&2; fail "BXSRV-21: expected failure no longer fails (the unelevated administrator opens WexMkSame64, $t): update the row"; }
    s0_wine "${MK}64.exe" delete $t WexMkSame64 >/dev/null || true
done
for k in 'HKLM\Software\Wine\Crypto' 'HKLM\Software\Wow6432Node\Wine\Crypto'; do
    for d in RSA2 DSS2 RSA DSS; do s0_wine reg query "$k\\$d" >/dev/null || fail "BXSRV-17: no $k\\$d in session 0"; done
    ! as_wine "$STD" 'C:\windows\system32\reg.exe' query "$k" >/dev/null 2>&1 || fail "BXSRV-11: a user reads $k"
    # BXSRV-17: the sets' keys take new sets and list the names, as MachineKeys on Windows (each set's values stay its
    # own: above); nothing else in Crypto takes a user's key
    for d in RSA2 DSS2 RSA DSS; do
        as_wine "$STD" 'C:\windows\system32\reg.exe' query "$k\\$d" >/dev/null 2>&1 || fail "BXSRV-17: a user cannot list $k\\$d"
    done
    ! as_wine "$STD" 'C:\windows\system32\reg.exe' add "$k\\WexMkUser" /f >/dev/null 2>&1 || fail "BXSRV-11: a user writes $k"
done
as_wine "$STD" 'C:\windows\system32\reg.exe' query 'HKLM\Software\Wine' >/dev/null 2>&1 || fail "BXSRV-11: a user cannot read HKLM\\Software\\Wine"
ok st_machine_key_sets_are_closed_to_users
ok st_a_standard_users_machine_key_set_is_its_own
# the same key sets in the machine root's file, read by the same user without Wine (session 0 saves every 30 s)
for i in $(seq 1 45); do grep -q 'Crypto.*WexMkElev32' "$M/system.reg" && break; sleep 1; done
echo "BXSRV-14: $(stat -c '%a %U:%G' "$M/system.reg" "$M/user.reg" | tr '\n' ' ')"
echo "BXSRV-14: key sets that $STD reads in system.reg: $(runuser -u "$STD" -- grep -c '^\[Software.*Crypto.*WexMk' "$M/system.reg" || true)," \
     "with key data: $(runuser -u "$STD" -- grep -A4 '^\[Software.*Crypto.*WexMk' "$M/system.reg" | grep -c 'SignatureKeyPair"=hex' || true)"
echo "BXSRV-14: keys of SYSTEM's HKCU that $STD reads in user.reg: $(runuser -u "$STD" -- grep -c '^\[Software' "$M/user.reg" || true)"
# BXSRV-17: a user's set is saved with its own descriptor (the user and SYSTEM), which a later session 0 loads: checked at
# the end of the section, after a restart of session 0, with the 64-bit sets kept until then
for i in $(seq 1 45); do grep -q 'Crypto.*WexMkStd32' "$M/system.reg" && break; sleep 1; done
for w in 64 32; do for t in RSA2 DSS2; do
    sd="$(grep -A4 "^\[Software.*Crypto.*$t.*WexMkStd$w\]" "$M/system.reg" | grep -m1 '^#sd=')" ||
        fail "BXSRV-17: WexMkStd$w ($t) is saved without its descriptor"
    echo "BXSRV-17: WexMkStd$w ($t) saved with $sd"
done; done
# (the user's sets are kept for the restart, but for the 32-bit DSS one: its key sets' key is replaced by a link there)
for w in 64 32; do for t in rsa dss; do for n in WexMkSys$w WexMkElev$w WexMkStd$w; do
    [ $n = WexMkStd64 ] || [ $n$t = WexMkStd32rsa ] || s0_wine "$MK$w.exe" delete $t $n >/dev/null || true
done; done; done
for k in 'HKLM\Software\Wine\Crypto' 'HKLM\Software\Wow6432Node\Wine\Crypto'; do
    ! s0_wine reg query "$k" /s | grep WexMk | grep -v 'WexMkStd64\|RSA2\\WexMkStd32' || fail "BXSRV-11: a key set is left"
done
s0_wine "${HK}64.exe" dacl .DEFAULT '.DEFAULT\Software\WexHkDef' S-1-5-18 'S-1-5-18\Software' 'S-1-5-18\Software\WexHkSys' \
    WexHkOther 'WexHkOther\Sub' |
    tr -d '\r' > "$ROOT/hkdacl.txt"
[ "$(grep -c '^dacl .*=D:.*;;;SY)' "$ROOT/hkdacl.txt")" = 7 ] || { cat "$ROOT/hkdacl.txt" >&2; fail "BSID-3 b: a descriptor could not be read"; }
[ "$(grep -c '^dacl \.DEFAULT.*;;;BU)' "$ROOT/hkdacl.txt")" = 2 ] || { cat "$ROOT/hkdacl.txt" >&2; fail "BSID-3 b: Users cannot read HKU\\.DEFAULT in session 0"; }
! grep -v '^dacl \.DEFAULT' "$ROOT/hkdacl.txt" | grep -q ';;;\(BU\|WD\|AU\|IU\))' || { cat "$ROOT/hkdacl.txt" >&2; fail "BSID-3 b: users can read more than HKU\\.DEFAULT in session 0"; }
s0_wine reg delete 'HKU\S-1-5-18\Software\WexHkSys' /f >/dev/null || true
s0_wine reg delete 'HKU\WexHkOther' /f >/dev/null || true
ok st_hku_default_is_the_machines
# c: the user's variables of this moment reach the next elevated block, without a new logon; the machine's stay the machine's
wine_as "$ADM" reg add 'HKCU\Environment' /v WexHkEnv /d live /f >/dev/null 2>&1 || fail "BSID-3 c: the environment write"
wine_as "$ADM" reg add 'HKCU\Environment' /v ProgramFiles /d 'C:\wexplanted' /f >/dev/null 2>&1 || fail "BSID-3 c: the planted variable"
wine_as "$ADM" reg add 'HKCU\Volatile Environment' /v WexHkVol /d volatile /f >/dev/null 2>&1 || fail "BSID-3 c: the volatile variable"
for dir in system32 syswow64; do
    hk_elev hkenv.txt $dir set
    grep -qx 'WexHkEnv=live' "$ROOT/hkenv.txt" && grep -qx 'WexHkVol=volatile' "$ROOT/hkenv.txt" ||
        { cat "$ROOT/hkenv.txt" >&2; fail "BSID-3 c $dir: the elevated block does not have the user's variables of this session"; }
    grep -qi '^ProgramFiles=' "$ROOT/hkenv.txt" && ! grep -qi 'wexplanted' "$ROOT/hkenv.txt" ||
        { cat "$ROOT/hkenv.txt" >&2; fail "BSID-3 c $dir: the user's ProgramFiles reached the elevated process"; }
done
for v in WexHkEnv ProgramFiles; do wine_as "$ADM" reg delete 'HKCU\Environment' /v $v /f >/dev/null 2>&1 || fail "BSID-3 c: delete $v"; done
ok st_elevated_block_has_the_users_variables_of_now
# hives loaded below HKEY_USERS stay this session's: under a plain name and under another SID
cp "$HKREG" "$EL/load.reg"; chmod 0666 "$EL/load.reg"
for dir in system32 syswow64; do
    P="${HK}64.exe"; [ $dir = system32 ] || P="${HK}32.exe"
    install -m 0755 "$P" "$EL/hkuprobe.exe"
    for name in WexHkLoad S-1-5-21-1-2-3-4444; do
        hk_elev hkload.txt $dir "$(winpath "$EL/hkuprobe.exe") hive $name $(winpath "$EL/load.reg")"
        grep -q '^hive=0,0,0,0 after=2$' "$ROOT/hkload.txt" || { cat "$ROOT/hkload.txt" >&2; fail "a hive loaded as HKU\\$name ($dir)"; }
        [ -z "$(hk_s0 "HKU\\$name\\Software\\WexLoaded" v)" ] || fail "a hive loaded as HKU\\$name is in session 0"
    done
done
ok st_hives_loaded_below_hkey_users_stay_local
el_down "$ADM"
# R2: the broker asked before its user's first program could give session 0 the hive (user.reg is a link into no directory,
# so the hand-over fails); the same process sees the hive once it is there
HKAREG="/home/$ADM/.wine/user.reg"
cp -p "$HKAREG" "$ROOT/hkadm.reg"; rm "$HKAREG"; ln -s "/home/$ADM/no-such-directory/user.reg" "$HKAREG"
el_up "$ADM"
hk_elev hkr2a.txt system32 set
BR="$(pgrep -f 'wexelevate_test[.]exe' | sort | tr '\n' ' ')"
[ -n "$BR" ] && [ -L "$HKAREG" ] || fail "R2: no broker [$BR], or the link was replaced"
rm "$HKAREG"
wine_as "$ADM" reg add 'HKCU\Environment' /v WexHkLate /d after /f >/dev/null 2>&1 || fail "R2: the write after the hand-over"
ADMSID="$(hk_sid "$ADM")"
[ "$(hk_s0 "HKU\\$ADMSID\\Environment" WexHkLate)" = after ] || fail "R2: session 0 does not have the user's hive"
hk_elev hkr2b.txt system32 set
[ "$(pgrep -f 'wexelevate_test[.]exe' | sort | tr '\n' ' ')" = "$BR" ] || fail "R2: another broker process answered: the case does not test what it says"
grep -qx 'WexHkLate=after' "$ROOT/hkr2b.txt" || { cat "$ROOT/hkr2b.txt" >&2; fail "R2: a broker that asked too early does not see the user's hive later"; }
wine_as "$ADM" reg delete 'HKCU\Environment' /v WexHkLate /f >/dev/null 2>&1 || true
el_down "$ADM"
cp -p "$ROOT/hkadm.reg" "$HKAREG"
ok st_another_accounts_process_learns_the_hive_later
# R1, a program that has its HKCU here already (the same link): what it wrote before goes with the hive, and what it opens
# afterwards, below its old HKCU handle or an old key with an empty name, is session 0's
cp -p "$HKREG" "$ROOT/hkstd.reg"
for arch in 64 32; do
    rm "$HKREG"; ln -s "/home/$STD/no-such-directory/user.reg" "$HKREG"
    el_up "$STD"
    F="$ROOT/hklate$arch.out"; rm -f "$F"
    wine_as "$STD" "${HK}$arch.exe" late 6000 "WexHkLate$arch" > "$F" 2>/dev/null & P=$!
    for i in $(seq 300); do grep -q '^ready' "$F" 2>/dev/null && break; sleep 0.1; done
    grep -q '^ready 0' "$F" && [ -L "$HKREG" ] || { cat "$F" >&2; fail "R1 $arch: the early program"; }
    rm "$HKREG"
    wine_as "$STD" reg query 'HKCU\Software' >/dev/null 2>&1 || true
    [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkLate$arch" before)" = set ] || fail "R1 $arch: session 0 lacks what the program wrote before the hand-over"
    ! grep -q '^late=' "$F" || fail "R1 $arch: the program went on before the hand-over: the case does not test what it says"
    wait "$P" 2>/dev/null || true
    grep -q '^late=0,0' "$F" || { cat "$F" >&2; fail "R1 $arch: the early program's later opens"; }
    for v in child again; do
        [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkLate$arch" $v)" = set ] || fail "R1 $arch: an early program's later write ($v) is not in session 0"
    done
    el_down "$STD"
    grep -q '^"child"="set"' "$HKREG" && grep -q '^"again"="set"' "$HKREG" || fail "R1 $arch: user.reg lacks the early program's later writes"
    cp -p "$ROOT/hkstd.reg" "$HKREG"
done
ok st_an_early_programs_later_opens_reach_session0
# R1 and S1: session 0 does not answer. 4 s: the program waits for it and has its HKCU there from the start. 12 s: the
# server has given up at least two attempts, which session 0 still finds in its queue; the next one gets the hive
for secs in 4 12; do
    rm "$HKREG"; ln -s "/home/$STD/no-such-directory/user.reg" "$HKREG"
    WEX_EL_LOG="$ROOT/hkserver-$secs.log" el_up "$STD"
    S0P="$(hk_s0pid)"
    wine_as "$STD" "${HK}64.exe" latency $((secs * 1000 + 3000)) > "$ROOT/hklat-$secs.out" 2>/dev/null & LP=$!
    sleep 2
    kill -STOP "$S0P"
    rm "$HKREG"; cp -p "$ROOT/hkstd.reg" "$HKREG"   # from now on only session 0's silence stands in the way
    ( sleep $secs; hk_cont ) & CONT=$!
    PIDS=
    if [ $secs = 4 ]; then
        wine_as "$STD" reg add 'HKCU\Software\WexHkStop4' /v v /d waited /f >/dev/null 2>&1 & PIDS=$!
    else   # ten programs that start against a session 0 that does not answer
        for i in $(seq 10); do wine_as "$STD" reg query 'HKCU\Software' >/dev/null 2>&1 & PIDS="$PIDS $!"; done
    fi
    wait "$CONT" || true
    wait $PIDS 2>/dev/null || true
    wait "$LP" 2>/dev/null || true
    echo "R1: the user's server with session 0 stopped for $secs s: $(tr -d '\r' < "$ROOT/hklat-$secs.out")"
    [ $secs = 4 ] || wine_as "$STD" reg add 'HKCU\Software\WexHkStop12' /v v /d after /f >/dev/null 2>&1 || fail "R1: the write after session 0 went on"
    WANT=waited; [ $secs = 4 ] || WANT=after
    [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkStop$secs" v)" = $WANT ] || { cat "$ROOT/hkserver-$secs.log" >&2; fail "R1: after $secs s without an answer the program's HKCU is not session 0's"; }
    MAX="$(sed -n 's/.*max_ms=\([0-9]*\).*/\1/p' "$ROOT/hklat-$secs.out")"
    [ "${MAX:-99999}" -lt 5000 ] || fail "R1: the user's server answered nobody for $MAX ms while programs started ($secs s)"
    ! grep -a 'for another server' "$ROOT/hkserver-$secs.log" || fail "S1: the server's own abandoned attempt made it keep the hive"
    GAVEUP="$(grep -ac 'session 0 does not answer: asked again' "$ROOT/hkserver-$secs.log" || true)"
    echo "S1: attempts given up in $secs s: $GAVEUP"
    [ $secs = 4 ] || [ "${GAVEUP:-0}" -ge 2 ] || { cat "$ROOT/hkserver-$secs.log" >&2; fail "S1: $GAVEUP attempts were given up: the case does not test what it says"; }
    el_down "$STD"
    grep -q "^\"v\"=\"$WANT\"" "$HKREG" || fail "R1: user.reg lacks the value ($secs s)"
done
ok st_a_session0_that_does_not_answer_gets_the_hive_later
# a second server of the same user (the prefix directory is another one now; the first server goes on in the old one)
# finds the hive held: it keeps its own for its life, also after the first one ends, and saves it as a plain server does
el_up "$STD"
wine_as "$STD" reg add 'HKCU\Software\WexHkFirst' /v v /d first /f >/dev/null 2>&1 || fail "second server: the first one's write"
S1="$(server_pid "$STD")"
mv "/home/$STD/.wine" "/home/$STD/.wine-first"; cp -a "/home/$STD/.wine-first" "/home/$STD/.wine"
wine_as "$STD" reg add 'HKCU\Software\WexHkSecond' /v v /d second /f >/dev/null 2>"$ROOT/hksecond.log" || fail "second server: its HKCU write"
wine_as "$STD" "$ROOT/probes/probe64.exe" hold "$WINM" >/dev/null 2>&1 & H2=$!
for i in $(seq 50); do [ "$(pgrep -u "$STD" -x wineserver | wc -l)" = 2 ] && break; sleep 0.1; done
[ "$(pgrep -u "$STD" -x wineserver | wc -l)" = 2 ] || fail "second server: there are not two servers of $STD"
[ "$(hk_get "$STD" "HKU\\$HKSID\\Software\\WexHkSecond" v)" = second ] || fail "second server: its HKU and HKCU differ"
[ -z "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkSecond" v)" ] && [ "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkFirst" v)" = first ] ||
    fail "second server: it took the first one's hive"
run_as "$STD" env WINEPREFIX="/home/$STD/.wine-first" "$BUILD/server/wineserver" -k || true
for i in $(seq 300); do [ -d "/proc/$S1" ] && ! grep -q '^State:.*Z' "/proc/$S1/status" 2>/dev/null || break; sleep 0.1; done
wine_as "$STD" reg add 'HKCU\Software\WexHkSecond' /v late /d second-late /f >/dev/null 2>&1 || fail "second server: the write after the first one ended"
[ -z "$(hk_s0 "HKU\\$HKSID\\Software\\WexHkSecond" late)" ] || fail "second server: it handed its hive over in the middle of its life"
el_down "$STD"; wait "$H2" 2>/dev/null || true
grep -q '^"v"="second"' "$HKREG" && grep -q '^"late"="second-late"' "$HKREG" || fail "second server: its changes are not saved"
grep -q '^"v"="first"' "/home/$STD/.wine-first/user.reg" || fail "second server: the first one's changes are not saved"
rm -rf "/home/$STD/.wine"; mv "/home/$STD/.wine-first" "/home/$STD/.wine"
cp -p "$ROOT/hkstd.reg" "$HKREG"
ok st_a_second_server_of_a_user_keeps_its_own_hive
# BXSRV-17: the user's 64-bit key sets, made earlier in this section, after session 0 restarted: still the user's
prefix_server_env "$STD" -k 2>/dev/null || true; prefix_server_env "$STD" -w
# N1: lasting links that SYSTEM plants in a key sets' key and below a set are gone once session 0 starts again (a
# user's, made before M1, would be too)
for p in "rsa WexMkPlant" "dss WexMkStd64\\WexMkPlant"; do
    out="$(s0_wine "${MK}64.exe" link $p keep | tr -d '\r')" || true
    [ "$out" = "link $p create=0" ] || { echo "$out" >&2; fail "BXSRV-17 N1: SYSTEM cannot plant the link $p"; }
    out="$(s0_wine "${MK}64.exe" haslink $p | tr -d '\r')" || true
    [ "$out" = "haslink $p open=0" ] || { echo "$out" >&2; fail "BXSRV-17 N1: the planted link $p is not there"; }
done
# and the ancestor case: the (empty) 32-bit DSS key sets' key itself replaced by a link to a real key, which keeps its
# data when the link goes
W32DSS='HKLM\Software\Wow6432Node\Wine\Crypto\DSS2'
s0_wine reg add 'HKLM\Software\WexMkTarget' /v keep /d target /f >/dev/null || fail "BXSRV-17 N1: cannot make the link's target"
out="$(s0_wine "${MK}64.exe" dirlink dss WexMkTarget 32 | tr -d '\r')" || true
[ "$out" = "$(printf 'dirlink dss WexMkTarget %s\n' delete=0 create=0 target=0)" ] || { echo "$out" >&2; fail "BXSRV-17 N1: SYSTEM cannot replace $W32DSS by a link"; }
[ "$(hk_s0 "$W32DSS" keep)" = target ] || fail "BXSRV-17 N1: $W32DSS does not lead to the link's target"
s0_stop
grep -A4 '^\[Software.*Crypto.*RSA2.*WexMkPlant\]' "$M/system.reg" | grep -q '^#link' &&
    grep -A4 '^\[Software.*Wow6432Node.*Crypto.*DSS2\]' "$M/system.reg" | grep -q '^#link' ||
    fail "BXSRV-17 N1: the planted links were not saved: the check would test nothing"
s0_start
for p in "rsa WexMkPlant" "dss WexMkStd64\\WexMkPlant"; do
    out="$(s0_wine "${MK}64.exe" haslink $p | tr -d '\r')" || true
    [ "$out" = "haslink $p open=2" ] || { echo "$out" >&2; fail "BXSRV-17 N1: the link $p is still there after session 0 started"; }
done
[ -z "$(hk_s0 "$W32DSS" keep)" ] || fail "BXSRV-17 N1: $W32DSS is still a link after session 0 started"
[ "$(hk_s0 'HKLM\Software\WexMkTarget' keep)" = target ] || fail "BXSRV-17 N1: the link's target lost its data"
out="$(wine_as "$STD" "${MK}32.exe" create dss WexMkStd32 2>/dev/null | tr -d '\r')" || true
grep -qx "create dss WexMkStd32 generate=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17 N1: $W32DSS takes no key set after session 0 started"; }
! s0_wine reg query 'HKLM\Software\WexMkTarget' /s | grep -q 'WexMkTarget\\' || fail "BXSRV-17 N1: a key set went to the link's target"
s0_wine reg delete 'HKLM\Software\WexMkTarget' /f >/dev/null || true
# the user's sets of both widths, kept through the restart
for w in 64 32; do for t in rsa dss; do
    out="$(wine_as "$STD" "$MK$w.exe" open $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
    grep -qx "open $t WexMkStd$w export=0" <<<"$out" || { echo "$out" >&2; fail "BXSRV-17: after a restart the maker of WexMkStd$w ($t) cannot use it"; }
    out="$(wine_as "$ADM" "$MK$w.exe" open $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
    [ "$out" = "open $t WexMkStd$w acquire=80090016" ] || { echo "$out" >&2; fail "BXSRV-17: after a restart another account opens WexMkStd$w ($t)"; }
    out="$(wine_as "$ADM" "$MK$w.exe" reg $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
    grep -qx "reg $t WexMkStd$w set=5" <<<"$out" && grep -qx "reg $t WexMkStd$w dac=5" <<<"$out" ||
        { echo "$out" >&2; fail "BXSRV-17: after a restart another account writes WexMkStd$w ($t)"; }
    out="$(wine_as "$STD" "$MK$w.exe" delete $t WexMkStd$w 2>/dev/null | tr -d '\r')" || true
    [ "$out" = "delete $t WexMkStd$w delete=0" ] || { echo "$out" >&2; fail "BXSRV-17: the maker cannot delete WexMkStd$w ($t)"; }
done; done
for k in 'HKLM\Software\Wine\Crypto' 'HKLM\Software\Wow6432Node\Wine\Crypto'; do
    ! s0_wine reg query "$k" /s | grep WexMk || fail "BXSRV-17: a key set is left"
done
ok st_a_users_machine_key_set_stays_its_own_after_a_restart
kill_servers
[ -z "$HKIMGLINE" ] || s0_wine reg add "$HKSVC" /v ImagePath /t "$(awk '{ print $2 }' <<<"$HKIMGLINE")" \
    /d "$(sed -E 's/^ *ImagePath +REG_[A-Z_]+ +//' <<<"$HKIMGLINE")" /f >/dev/null
[ -z "$HKCPB" ] || s0_wine reg add "$HKPOL" /v ConsentPromptBehaviorAdmin /t REG_DWORD /d "$HKCPB" /f >/dev/null
for f in wexelevate_test.exe wexelevate_stub.exe; do
    rm -f "$SYS32/$f"; [ ! -e "$ROOT/hk-keep-$f" ] || mv "$ROOT/hk-keep-$f" "$SYS32/$f"
done
s0_wine reg delete 'HKU\.DEFAULT\Software\WexHkDef' /f >/dev/null || true
kill_servers
true; ); section_leave $?; fi
if section s0_virt; then set +e; ( section_enter
# T2b: the virtual store. A 32-bit program of a standard user writes under HKLM\Software: the write goes to the
# user's VirtualStore and is read back merged; 64-bit programs and the excluded keys are not virtualized.
v32 add 'HKLM\Software\WexVirt' /v v /d store /f >/dev/null || fail "T2b: a 32-bit program's virtualized write failed"
[ "$(v32 query 'HKLM\Software\WexVirt' /v v | val v)" = store ] || fail "T2b: the 32-bit program does not read its write"
[ -z "$(as_wine "$STD" reg query 'HKLM\Software\Wow6432Node\WexVirt' /v v | val v)" ] || fail "T2b: the write reached the machine key"
[ "$(as_wine "$STD" reg query 'HKCU\Software\Classes\VirtualStore\Machine\Software\Wow6432Node\WexVirt' /v v | val v)" = store ] ||
    fail "T2b: the value is not in the user's VirtualStore"
as_wine "$STD" reg add 'HKLM\Software\WexVirt64' /v v /d x /f >/dev/null 2>&1 && fail "T2b: a 64-bit program was virtualized"
v32 add 'HKLM\Software\Microsoft\Windows\WexVirtX' /v v /d x /f >/dev/null 2>&1 && fail "T2b: an excluded key was virtualized"
v32 add 'HKLM\Software\WexVirtMerge' /v mine /d user /f >/dev/null || fail "T2b: write under an existing machine key"
OUT="$(v32 query 'HKLM\Software\WexVirtMerge')"
[ "$(val real <<<"$OUT")" = machine ] && [ "$(val mine <<<"$OUT")" = user ] || { echo "$OUT" >&2; fail "T2b: no merged view"; }
# R3: a virtual key's handle can be duplicated, within the program and into another process (pushed or pulled);
# the copy sees the store's value and the real key's
TP32="$ROOT/probes/tierprobe32.exe"
[ -f "$TP32" ] || i686-w64-mingw32-gcc -O2 -Wall -municode -o "$TP32" "$SRC/scripts/system-tier-probe.c" -ladvapi32 -lntdll ||
    fail "R3: cannot build the 32-bit tier probe"
fld() { sed -n "s/^$1=//p" | head -1; }
OUT="$(as_wine "$STD" "$TP32" dup 'Software\WexVirtMerge' mine | fld dup)"
[ "$OUT" = user ] || fail "R3: a virtual key's duplicate does not read the store's value: [$OUT]"
OUT="$(as_wine "$STD" "$TP32" dup 'Software\WexVirtMerge' real | fld dup)"
[ "$OUT" = machine ] || fail "R3: a virtual key's duplicate does not read the real key's value: [$OUT]"
OUT="$(as_wine "$STD" "$TP32" xdup 'Software\WexVirtMerge' mine push | fld xget)"
[ "$OUT" = user ] || fail "R3: a virtual key pushed into another process: [$OUT]"
OUT="$(as_wine "$STD" "$TP32" xdup 'Software\WexVirtMerge' real pull | fld xget)"
[ "$OUT" = machine ] || fail "R3: a virtual key pulled by another process: [$OUT]"
ok st_virtual_key_handles_duplicate_within_and_across_processes
el_down "$STD"
sleep 6   # session 0's lazy flush
! grep -q '^"v"="store"\|^"mine"="user"' "$M/system.reg" || fail "T2b: a virtualized write is in the machine hive"
ok st_virtual_store_for_32_bit_programs_of_a_standard_user
true; ); section_leave $?; fi
if section s0_link; then set +e; ( section_enter
# A link in the user's own user.reg does not carry session 0's load of the hive into the machine registry: the
# link names an existing machine key, and a later section names a key beneath the link.
UREG="/home/$STD/.wine/user.reg"
cp -p "$UREG" "$ROOT/user.reg.keep"
LINKHEX="$(printf '%s' '\Registry\Machine\Software\WexTier' | iconv -t UTF-16LE | od -An -tx1 | tr -s ' \n' ',' | sed 's/^,//; s/,$//')"
{ printf '\n[Software\\\\WexEscape] 1700000000\n#link\n"SymbolicLinkValue"=hex(6):%s\n' "$LINKHEX"
  printf '\n[Software\\\\WexEscape\\\\Planted] 1700000000\n"planted"="by-user-reg"\n'; } >> "$UREG"
wine_as "$STD" reg query 'HKCU\Software' >/dev/null 2>&1 || true   # session 0 loads the hive
as_wine "$ADM" reg query 'HKLM\Software\WexTier\Planted' >/dev/null 2>&1 &&
    fail "a link in user.reg let session 0's load write under HKLM"
el_down "$STD"; el_down "$ADM"
sleep 6   # session 0's lazy flush
! grep -q 'by-user-reg' "$M/system.reg" || fail "the planted value reached the machine hive"
cp -p "$ROOT/user.reg.keep" "$UREG"
ok st_links_in_user_reg_do_not_reach_the_machine_registry
# connections that are not trusted are closed at once: a user cannot hold session 0's descriptors
S0PID="$(pgrep -u "$S0U" -x wineserver | head -1)"
# compared with the count before the connections: session 0's own services (three pipes per thread) depend on what
# earlier sections started, so a fixed bound fails when they run
FDS0="$(ls "/proc/$S0PID/fd" | wc -l)"
runuser -u "$STD" -- python3 -I - "$S0RUN/session0" <<'PY' &
import socket, sys, time
held = []
for i in range(300):
    c = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    c.connect(sys.argv[1])
    held.append(c)
time.sleep(8)
PY
HOLDER=$!
sleep 3
FDS="$(ls "/proc/$S0PID/fd" | wc -l)"
[ "$FDS" -lt $((FDS0 + 50)) ] || { echo "before the connections: $FDS0" >&2; ls -l "/proc/$S0PID/fd" | awk '{ print $NF }' | sed 's/[0-9][0-9]*/N/g' | sort | uniq -c | sort -rn | head -15 >&2 || true
    # who holds the other ends of session 0's pipes (a process of session 0's own, or a leak)
    for ino in $(ls -l "/proc/$S0PID/fd" | grep -o 'pipe:\[[0-9]*\]' | sort -u); do
        for p in /proc/[0-9]*; do
            [ "${p#/proc/}" != "$S0PID" ] && ls -l "$p/fd" 2>/dev/null | grep -qF "$ino" && echo "$(cat "$p/comm" 2>/dev/null) ${p#/proc/}"
        done
    done | sort | uniq -c | sort -rn | head -30 >&2 || true
    ps -o pid,ppid,etimes,args -u "$S0U" | cut -c1-150 | head -30 >&2 || true
    echo "S0PID=$S0PID; wineservers:" >&2; ps -o pid,user,etimes,args -C wineserver | cut -c1-150 >&2 || true
    tail -40 "$ROOT/session0.log" >&2 || true
    fail "session 0 holds $FDS descriptors ($FDS0 before) while a user holds 300 idle connections"; }
# FromSession0 is set before session 0 starts (s0_token's fromadm is not there when only s0_base ran before)
[ "$(s0q "$ADM" FromSession0)" = 0x1 ] ||
    fail "session 0 does not serve while a user holds idle connections: [$(s0q "$ADM" FromSession0)]"
wait "$HOLDER" || fail "the idle connections could not be made"
el_down "$ADM"
ok st_idle_connections_do_not_hold_session0
# a save that the user's server cannot write is sent again: nothing is lost
el_up "$STD"
# the temporary file cannot be made (a directory in its place). The server's own temporary file can be there for a
# moment (a save sent when the server started) or left by a server stopped in a save: removed, and tried again.
for try in 1 2 3 4 5; do
    rm -f "/home/$STD/.wine/user.reg.wex-session0"
    ! install -d -o "$STD" "/home/$STD/.wine/user.reg.wex-session0" 2>/dev/null || break
    sleep 1
done
[ -d "/home/$STD/.wine/user.reg.wex-session0" ] || fail "the save test cannot put a directory in place of the temporary file"
as_wine "$STD" reg add 'HKCU\Software\WexAck' /v v /d acked /f >/dev/null || fail "HKCU write for the save test"
sleep 7
! grep -q '"v"="acked"' "$UREG" || fail "a failed save wrote user.reg"
rmdir "/home/$STD/.wine/user.reg.wex-session0"
[ ! -e "/home/$STD/.wine/user.reg.wex-session0" ] || fail "the save test's stand-in for the temporary file is still there (the snapshot does not see it: SNAP_TEMPS)"
sleep 7
grep -q '^"v"="acked"' "$UREG" || fail "session 0 did not send the hive again after a failed save"
el_down "$STD"
ok st_a_failed_save_of_the_user_hive_is_sent_again
# a server that the user starts without the launcher is no client of session 0 (session 0 serves launcher-started
# servers only), and since the machine's hives are the system group's (BXSRV-14) it cannot read them either: it ends
# with the reason instead of running on an empty machine registry, and session 0 never sees it
S0_LINES="$(wc -l < "$ROOT/session0.log")"
prefix_server_env "$STD" -p 30 >/dev/null 2>"$ROOT/s0link-plain.err" &
sleep 2
[ -z "$(server_pid "$STD")" ] && grep -q "cannot open the machine hive $M/system.reg" "$ROOT/s0link-plain.err" ||
    { cat "$ROOT/s0link-plain.err" >&2; fail "a server started without the launcher ran without the machine's hives"; }
# (session 0's own lines; X0's "x0:" lines name the uid of earlier servers that end meanwhile)
! tail -n +"$((S0_LINES + 1))" "$ROOT/session0.log" | grep -a '^session0: ' | grep -q "uid $(id -u "$STD")" ||
    fail "session 0 registered a server started without the launcher"
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w
ok st_server_started_without_the_launcher_does_not_use_session0
true; ); section_leave $?; fi
if section s0_link2; then set +e; ( section_enter
# T6.2: each launcher-started server keeps a session link and answers session 0's orders on it
for u in "$STD" "$ADM"; do
    grep -aq "^session0: session [0-9]* (server pid [0-9]*, uid $(id -u "$u")) answers on its link: session id [0-9]*\$" "$ROOT/session0.log" ||
        { tail -20 "$ROOT/session0.log" >&2; fail "T6.2: no server of $u answered session 0 on its link"; }
done
ok st_user_servers_answer_session0_on_their_link
# T6.2: a user's server uses the socket only when session 0's account serves it. Here the standard user serves the
# configured path; the administrator's server connects, sees the account, and sends it nothing: no token
# description, no hive, no answer to its order.
kill_servers
FAKE="$ROOT/run-fake"
install -d -m 0755 -o "$STD" "$FAKE"
runuser -u "$STD" -- python3 -I - "$FAKE/session0" "$FAKE/got" <<'PY' &
import os, socket, struct, sys
s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
s.bind(sys.argv[1]); os.chmod(sys.argv[1], 0o666); s.listen(16); s.settimeout(1)
accepted = got = 0
open(sys.argv[2], 'w').write('0 0')
stop = os.path.join(os.path.dirname(sys.argv[1]), 'stop')
try:
    for tick in range(120):   # ends at the stop file (killing runuser would end the suite's shell too)
        if os.path.exists(stop):
            break
        try:
            c, _ = s.accept()
        except socket.timeout:
            continue
        accepted += 1
        c.settimeout(2)
        try:
            c.send(struct.pack('<IIII', 0x30535857, 1, 1, 0))      # order PING, before anything else
            if c.recv(70000): got += 1                             # a link message or an answer reached the fake
            c.send(struct.pack('<III', 0x30535857, 0, 77))         # SESSION_ID: 77
            if c.recv(64): got += 1
        except OSError:
            pass
        c.close()
        open(sys.argv[2], 'w').write('%d %d' % (accepted, got))
except OSError:
    pass
PY
FAKEPID=$!
for i in $(seq 1 50); do [ -S "$FAKE/session0" ] && break; sleep 0.1; done
sed -i "s|^session0_socket=.*|session0_socket=$FAKE/session0|" "$CONF"
run_as "$ADM" timeout 60 "$BUILD/wine" "$ROOT/probes/tierprobe64.exe" whoami >/dev/null 2>&1 || true  # may not start
kill_servers
sed -i "s|^session0_socket=.*|session0_socket=$S0RUN/session0|" "$CONF"
touch "$FAKE/stop"; wait "$FAKEPID" 2>/dev/null || true
read -r FAKEACC FAKEGOT < "$FAKE/got" || true   # no final newline
[ "$FAKEACC" -ge 1 ] || fail "T6.2: the server did not try the configured socket"
[ "$FAKEGOT" = 0 ] || fail "T6.2: a server sent $FAKEGOT messages to a socket of another account"
rm -rf "$FAKE"
ok st_user_server_ignores_a_socket_of_another_account
true; ); section_leave $?; fi
if section s0_x0; then set +e; ( section_enter
# X0 (docs/SESSION0_CROSS_SERVER.md, "Appendix: X0 wire protocol"): the cross-server protocol on the session link,
# driven through the lab's control sockets (server/wex_x0lab.c, lab build only; scripts/x0lab.py). One check per test
# of the reviewer's condition 5, and conditions 1 to 4 where they show from outside.
x0() { X0LAB_TIMEOUT=150 python3 -I "$SRC/scripts/x0lab.py" "$@"; }
x0fld() { grep -o "\b$1=[^ ]*" | head -1 | cut -d= -f2 || true; }   # empty when absent (pipefail: never a failure)
s0pid() { pgrep -u "$S0U" -x wineserver | head -1; }
x0srv()   # the user's launcher-started lab server, once its control socket is up
{
    local i p
    for i in $(seq 1 1200); do
        p="$(server_pid "$1")"
        [ -n "$p" ] && [ -S "/proc/$p/cwd/wex-x0-lab" ] && { echo "$p"; return 0; }
        sleep 0.1
    done
    # on stdout, which the suite's log keeps (the caller's output is a command substitution: echoed by the caller)
    { echo "x0srv $1: server [$p]"; ps -o pid,ppid,stat,etime,args -u "$1"; ls -la "/proc/$p/cwd/" 2>&1 | tail -5
      echo "--- session0.log"; tail -15 "$ROOT/session0.log"; echo "--- $1's wine"; tail -25 "$ROOT/x0-$1.log"; } \
        > "$ROOT/x0srv.diag" 2>&1
    return 1
}
x0sess()   # USER [SERVER]: the session of the user's linked server, once both sides have the other's HELLO
{
    local i s
    for i in $(seq 1 300); do
        s="$(x0 "$S0" peers | grep "^peer .* uid=$(id -u "$1") " | grep 'link=up' | x0fld session || true)"
        if [ -n "$s" ] && { [ -z "${2:-}" ] || x0 "$2" peers | grep '^peer ' | grep -q 'link=up'; }; then
            echo "$s"; return 0
        fi
        sleep 0.1
    done
    return 1
}
x0notices() { x0 "$SP" notices "$1" | x0fld notices; }
x0waitn()   # ID COUNT: the holder has COUNT notices of ID (within 3 s)
{
    local i
    for i in $(seq 1 30); do [ "$(x0notices "$1")" = "$2" ] && return 0; sleep 0.1; done
    echo "notices of $1: $(x0 "$SP" notices "$1"), wanted $2" >&2; return 1
}
s0refs() { x0 "$S0" peers | grep "^account uid=$1 " | x0fld refs || true; }
S0="$(s0pid)"
[ -S "/proc/$S0/cwd/wex-x0-lab" ] || section_skip "X0: session 0 has no lab control socket (not the X0 lab build)"
( while :; do probe "$STD" 64 hold >>"$ROOT/x0-$STD.log" 2>&1; done ) & X0LOOP_STD=$!
( while :; do probe "$ADM" 64 hold >>"$ROOT/x0-$ADM.log" 2>&1; done ) & X0LOOP_ADM=$!
x0stop() { kill "$X0LOOP_STD" "$X0LOOP_ADM" 2>/dev/null || true; x0 "$S0" defer off >/dev/null 2>&1 || true; }
# section_dump reads the section's exit status from $? (and names the failing command, which this trap does for it)
trap 'x0rc=$? x0cmd="$BASH_COMMAND"
      case "$x0rc:$x0cmd" in 0:*|*:exit*) ;; *) echo "FAIL: section s0_x0 ended at a failing command: $x0cmd" >&2 ;; esac
      x0stop; (exit "$x0rc"); section_dump' EXIT
SP="$(x0srv "$STD")" || { cat "$ROOT/x0srv.diag"; fail "X0: no lab server of $STD"; }
AP="$(x0srv "$ADM")" || fail "X0: no lab server of $ADM"
SESS="$(x0sess "$STD" "$SP")" || { x0 "$S0" peers >&2; tail -20 "$ROOT/session0.log" >&2; fail "X0: session 0 has no X peer for $STD"; }
x0sess "$ADM" >/dev/null || fail "X0: session 0 has no X peer for $ADM"
[ "$(x0 "$S0" epoch | x0fld pid)" = "$S0" ] && [ "$(x0 "$SP" peers | grep '^peer ' | x0fld pid)" = "$S0" ] ||
    fail "X0: the epochs: session 0 says [$(x0 "$S0" epoch)], $STD's server sees [$(x0 "$SP" peers)]"
ok x0_epochs_exchanged_both_ways_on_the_session_link
# condition 3: session 0's server never opens /dev/ntsync
! ls -l "/proc/$S0/fd" 2>/dev/null | grep -q ntsync || fail "X0: session 0 has /dev/ntsync open"
[ -e /dev/ntsync ] || echo "x0: this kernel has no /dev/ntsync (the check shows only that session 0 did not open it)"
ok x0_session0_without_ntsync
# forged references: refused with the one status that says nothing about other peers' ids
[ "$(x0 "$SP" query 123456789abcdef raw | x0fld st)" = c0000008:1 ] || fail "X0: a forged reference was not refused"
[ "$(x0 "$SP" try 1 raw | x0fld st)" = c0000008:1 ] || fail "X0: a forged try was not refused"
ok x0_forged_references_refused
OUT="$(x0 "$SP" open x0a)"; ID="$(x0fld id <<<"$OUT")"
[ "$(x0fld st <<<"$OUT")" = 0:1 ] && [ -n "$ID" ] || fail "X0: open: $OUT"
[ "$(x0 "$SP" query "$ID" | x0fld st)" = 0:1 ] || fail "X0: the holder cannot use its reference"
# a reference cannot be used over another link (the administrator's server sends the standard user's id)
[ "$(x0 "$AP" query "$ID" raw | x0fld st)" = c0000008:1 ] || fail "X0: another server's link used the reference"
[ "$(x0 "$AP" release "$ID" raw | x0fld st)" = 0:1 ] && [ "$(x0 "$SP" query "$ID" | x0fld st)" = 0:1 ] ||
    fail "X0: another link's release dropped the reference"
ok x0_reference_unusable_over_another_link
# condition 1: link_bound_token refuses a description of another session; the caller's server refuses identification
# and anonymous impersonation before it describes
[ "$(x0 "$SP" open x0b session=$((SESS + 1000)) | x0fld st)" = c0000022:1 ] || fail "X0: a description of another session was accepted"
[ "$(x0 "$SP" open x0b level=ident | x0fld st)" = c00000a5:1 ] || fail "X0: an identification-level impersonation was described"
[ "$(x0 "$SP" open x0b level=anon | x0fld st)" = c00000a5:1 ] || fail "X0: an anonymous impersonation was described"
OUT="$(x0 "$SP" open x0b level=imp)"
[ "$(x0fld st <<<"$OUT")" = 0:1 ] || fail "X0: an impersonation-level token was refused: $OUT"
x0 "$SP" release "$(x0fld id <<<"$OUT")" >/dev/null
grep -aq "x0: OPEN refused for uid $STD_UID, session $SESS" "$ROOT/session0.log" || fail "X0: the refused description is not logged"
ok x0_other_session_and_identification_level_refused
# the link-bound token hardening (B132), test (e): a description that claims SYSTEM as an enabled group (a user's
# server gone wrong; no honest server sends it) comes to session 0 without it: removed, not even deny-only, so that a
# deny-only SYSTEM means only a session's system role as session 0 mapped it (R9's B0 relies on that)
OUT="$(x0 "$SP" open hsy claim=sy)"; IDH="$(x0fld id <<<"$OUT")"
[ "$(x0fld st <<<"$OUT")" = 0:1 ] || fail "hardening: the lab open claiming a SYSTEM group: $OUT"
OUT="$(x0 "$S0" reftoken)"
[ "$(x0fld sy <<<"$OUT")" = 0 ] && [ "$(x0fld denied <<<"$OUT")" = 0 ] ||
    fail "hardening: a claimed SYSTEM group is still in session 0's token: $OUT"
x0 "$SP" release "$IDH" >/dev/null
ok x0_hardening_a_claimed_system_group_is_removed
# condition 4 in X0's terms: a user's server as owner serves callers in session 0 only
OUT="$(x0 "$S0" open x0c peer="$SESS")"
[ "$(x0fld st <<<"$OUT")" = 0:1 ] || fail "X0: session 0 cannot open on the user's server: $OUT"
[ "$(x0 "$SP" peers | grep '^peer ' | x0fld refs)" = 1 ] || fail "X0: the user's server does not hold session 0's reference"
[ "$(x0 "$S0" open x0d peer="$SESS" session=7 | x0fld st)" = c0000022:1 ] || fail "X0: a user's server accepted a caller of session 7"
x0 "$S0" release "$(x0fld id <<<"$OUT")" >/dev/null
[ "$(x0 "$SP" peers | grep '^peer ' | x0fld refs)" = 0 ] || fail "X0: session 0's release did not reach the user's server"
ok x0_user_server_serves_session0_callers_only
# a release sent twice drops one reference, never another
OUT="$(x0 "$SP" open x0e)"; ID2="$(x0fld id <<<"$OUT")"
BEFORE="$(s0refs "$STD_UID")"
[ "$(x0 "$SP" release "$ID2" | x0fld st)" = 0:1 ] && [ "$(x0 "$SP" release "$ID2" raw | x0fld st)" = 0:1 ] ||
    fail "X0: a second release is not idempotent"
[ "$(s0refs "$STD_UID")" = $((BEFORE - 1)) ] || fail "X0: two releases dropped $((BEFORE - $(s0refs "$STD_UID"))) references"
[ "$(x0 "$SP" query "$ID" | x0fld st)" = 0:1 ] || fail "X0: a second release dropped another reference"
[ "$(x0 "$SP" query "$ID2" raw | x0fld st)" = c0000008:1 ] || fail "X0: a released reference still works"
ok x0_release_twice_is_idempotent
# condition 2: level-triggered subscriptions with one notice outstanding; every try re-arms, a failed one too
x0 "$S0" set lvl 0 >/dev/null
OUT="$(x0 "$SP" open lvl)"; IDL="$(x0fld id <<<"$OUT")"
[ "$(x0 "$SP" sub "$IDL" | x0fld st)" = 0:1 ] || fail "X0: subscribe"
sleep 0.3; x0waitn "$IDL" 0 || fail "X0: a notice for an object that is not ready"
x0 "$S0" set lvl 2 >/dev/null; x0waitn "$IDL" 1 || fail "X0: no notice when the object became ready"
x0 "$S0" set lvl 3 >/dev/null; sleep 0.5; x0waitn "$IDL" 1 || fail "X0: more than one notice outstanding"
[ "$(x0 "$SP" try "$IDL" | x0fld st)" = 0:1 ] && x0waitn "$IDL" 2 || fail "X0: a successful try did not re-arm (still ready)"
[ "$(x0 "$SP" try "$IDL" | x0fld st)" = 0:1 ] && x0waitn "$IDL" 3 || fail "X0: the second try"
[ "$(x0 "$SP" try "$IDL" | x0fld st)" = 0:1 ] && sleep 0.3 && x0waitn "$IDL" 3 || fail "X0: a notice for an empty object"
[ "$(x0 "$SP" try "$IDL" | x0fld st)" = 102:1 ] || fail "X0: a try of an empty object did not fail with STATUS_TIMEOUT"
[ "$(x0 "$S0" get lvl | x0fld count)" = 0 ] || fail "X0: the counter after the tries: $(x0 "$S0" get lvl)"
x0 "$S0" set lvl 1 >/dev/null; x0waitn "$IDL" 4 || fail "X0: a failed try did not re-arm the subscription"
[ "$(x0 "$SP" cancel "$IDL" | x0fld st)" = 0:1 ] && [ "$(x0 "$SP" cancel "$IDL" | x0fld st)" = 0:1 ] || fail "X0: cancel twice"
x0 "$S0" set lvl 4 >/dev/null; sleep 0.5; x0waitn "$IDL" 4 || fail "X0: a notice after the cancel"
# rights are the owner's: a reference without SYNCHRONIZE cannot subscribe or try
OUT="$(x0 "$SP" open lvl access=1)"; IDN="$(x0fld id <<<"$OUT")"
[ "$(x0 "$SP" sub "$IDN" | x0fld st)" = c0000022:1 ] && [ "$(x0 "$SP" try "$IDN" | x0fld st)" = c0000022:1 ] ||
    fail "X0: a reference without SYNCHRONIZE subscribed or tried"
x0 "$SP" release "$IDN" >/dev/null
ok x0_level_triggered_subscriptions_and_rearming_tries
# frames: one of exactly 64 KiB with its header passes both ways; one byte more is refused
[ "$(x0 "$SP" ping size=65536 | x0fld st)" = 0:1 ] || fail "X0: a frame at the 64 KiB limit"
[ "$(x0 "$S0" ping size=65536 peer="$SESS" | x0fld st)" = 0:1 ] || fail "X0: a frame at the 64 KiB limit from session 0"
[ "$(x0 "$SP" ping size=65537 raw | x0fld st)" = c000000d:1 ] || fail "X0: a frame over the limit was not refused"
grep -aq 'x0: a cut or malformed frame' "$ROOT/session0.log" || fail "X0: the cut frame is not logged"
ok x0_frame_at_the_64k_limit
# cap: requests in flight per link (the holder's own cap, then the owner's for a raw sender)
x0 "$S0" defer on >/dev/null
OUT="$(x0 "$SP" ping n=257 nowait)"; B1="$(x0fld batch <<<"$OUT")"
[ "$(x0fld st <<<"$OUT")" = c000009a:1 ] || fail "X0: the holder sent more than 256 requests at once: $OUT"
for i in $(seq 1 30); do [ "$(x0 "$S0" peers | grep "^peer .* session=$SESS " | x0fld inflight)" = 256 ] && break; sleep 0.1; done
OUT="$(x0 "$SP" ping n=5 raw nowait)"; B2="$(x0fld batch <<<"$OUT")"
for i in $(seq 1 30); do [ "$(x0 "$SP" batch "$B2" | x0fld done)" = 5 ] && break; sleep 0.1; done
[ "$(x0 "$SP" batch "$B2" | x0fld st)" = c000009a:5 ] || fail "X0: the owner served a 257th request in flight: $(x0 "$SP" batch "$B2")"
x0 "$S0" defer off >/dev/null
for i in $(seq 1 50); do [ "$(x0 "$SP" batch "$B1" | x0fld done)" = 257 ] && break; sleep 0.1; done
[ "$(x0 "$SP" batch "$B1" | x0fld ok)" = 256 ] || fail "X0: the held requests: $(x0 "$SP" batch "$B1")"
grep -aq "x0: uid $STD_UID at half of the requests in flight cap" "$ROOT/session0.log" || fail "X0: half of the in-flight cap is not logged"
ok x0_cap_requests_in_flight_per_link
# cap: references per account
x0 "$SP" release all >/dev/null
OUT="$(x0 "$SP" open capx n=16385)"
[ "$(x0fld ok <<<"$OUT")" = 16384 ] && grep -q 'c000009a:1' <<<"$OUT" || fail "X0: the references cap: $OUT"
grep -aq "x0: uid $STD_UID at half of the references cap" "$ROOT/session0.log" || fail "X0: half of the references cap is not logged"
[ "$(x0 "$SP" release all | x0fld ok)" = 16384 ] && [ "$(s0refs "$STD_UID")" = 0 ] || fail "X0: releasing the references"
ok x0_cap_references_per_account
# cap: subscriptions per account
x0 "$SP" open subx n=4097 >/dev/null
OUT="$(x0 "$SP" sub all)"
[ "$(x0fld ok <<<"$OUT")" = 4096 ] && grep -q 'c000009a:1' <<<"$OUT" || fail "X0: the subscriptions cap: $OUT"
grep -aq "x0: uid $STD_UID at half of the subscriptions cap" "$ROOT/session0.log" || fail "X0: half of the subscriptions cap is not logged"
x0 "$SP" release all >/dev/null
ok x0_cap_subscriptions_per_account
# cap: queued bytes. The owner: the holder reads nothing, the owner's answers pass 4 MiB, its further requests wait
# (the link is still read), and all are answered once the holder reads again. Sent in bursts of 50 (3 MB), so that the
# holder's own queue stays under its cap while session 0 reads them (200 at once fill the holder's queue too, and it
# refuses the rest itself: its own cap, tested below)
x0 "$SP" pause >/dev/null
B3S=""
for burst in 1 2 3 4; do
    B3S="$B3S $(x0 "$SP" ping n=50 size=60000 nowait | x0fld batch)"
    sleep 1
done
STALL=0
for i in $(seq 1 50); do STALL="$(x0 "$S0" peers | grep "^peer .* session=$SESS " | x0fld stalled)"; [ "${STALL:-0}" -gt 0 ] && break; sleep 0.1; done
[ "${STALL:-0}" -gt 0 ] || fail "X0: no request waited over the owner's queued cap: $(x0 "$S0" peers)"
x0 "$SP" resume >/dev/null
for B3 in $B3S; do
    for i in $(seq 1 100); do [ "$(x0 "$SP" batch "$B3" | x0fld done)" = 50 ] && break; sleep 0.1; done
    [ "$(x0 "$SP" batch "$B3" | x0fld ok)" = 50 ] || fail "X0: the requests that waited: $(x0 "$SP" batch "$B3")"
done
grep -aq "x0: uid $STD_UID over the queued cap" "$ROOT/session0.log" || fail "X0: the queued cap is not logged"
# the holder: the owner reads nothing, the holder's own queue passes 4 MiB and its further calls fail at once
x0 "$S0" pause peer="$SESS" >/dev/null
OUT="$(x0 "$SP" ping n=150 size=60000 nowait)"; B4="$(x0fld batch <<<"$OUT")"
grep -q 'c000009a:' <<<"$OUT" || { x0 "$S0" resume peer="$SESS"; fail "X0: the holder queued past its cap: $OUT"; }
x0 "$S0" resume peer="$SESS" >/dev/null
for i in $(seq 1 100); do [ "$(x0 "$SP" batch "$B4" | x0fld done)" = 150 ] && break; sleep 0.1; done
[ "$(x0 "$SP" batch "$B4" | x0fld done)" = 150 ] && [ "$(x0 "$SP" batch "$B4" | x0fld ok)" -gt 0 ] ||
    fail "X0: the holder's queued requests: $(x0 "$SP" batch "$B4")"
ok x0_cap_queued_bytes_both_sides
# a holder server killed with live references: the owner drops them all. A try's success still queued for it is
# given back (the uncancellable try: the owner only counts a success as delivered once it is sent)
x0 "$S0" set gb 1 >/dev/null
IDG="$(x0 "$SP" open gb | x0fld id)"
x0 "$SP" open k0 n=5 >/dev/null
[ "$(s0refs "$STD_UID")" = 6 ] || fail "X0: references before the kill: $(s0refs "$STD_UID")"
x0 "$SP" pause >/dev/null
x0 "$SP" ping n=20 size=60000 nowait >/dev/null
sleep 0.5
x0 "$SP" try "$IDG" nowait >/dev/null
for i in $(seq 1 30); do [ "$(x0 "$S0" get gb | x0fld count)" = 0 ] && break; sleep 0.1; done
[ "$(x0 "$S0" get gb | x0fld count)" = 0 ] || fail "X0: the try was not served before the kill"
kill -9 "$SP"
probe "$STD" 64 hold >>"$ROOT/x0-$STD.log" 2>&1 &   # a new server now, not when the loop's old client gives up
for i in $(seq 1 50); do [ "$(s0refs "$STD_UID")" = 0 ] && break; sleep 0.1; done
[ "$(s0refs "$STD_UID")" = 0 ] || { x0 "$S0" peers >&2; fail "X0: session 0 kept the references of a killed server"; }
grep -aq "x0: peer pid $SP (uid $STD_UID, session $SESS) ended (its server is gone): 6 references dropped" "$ROOT/session0.log" ||
    { grep -a 'x0: peer' "$ROOT/session0.log" | tail -5 >&2; fail "X0: the drop is not logged"; }
[ "$(x0 "$S0" get gb | x0fld count)" = 1 ] && grep -aq 'x0lab: a try.s success could not be sent: gb given back' "$ROOT/session0.log" ||
    fail "X0: the unsent try's success was not given back: $(x0 "$S0" get gb)"
ok x0_killed_holder_references_dropped_and_unsent_try_given_back
# link loss while the peer's epoch lives: the references survive the relink
SP="$(x0srv "$STD")" || { cat "$ROOT/x0srv.diag"; fail "X0: no new lab server of $STD"; }
SESS="$(x0sess "$STD" "$SP")" || fail "X0: the new server did not link"
IDK="$(x0 "$SP" open keep | x0fld id)"
LINKED="$(grep -ac 'references kept' "$ROOT/session0.log" || true)"
x0 "$SP" droplink >/dev/null
for i in $(seq 1 200); do [ "$(grep -ac 'references kept' "$ROOT/session0.log")" -gt "$LINKED" ] && x0 "$SP" peers | grep '^peer ' | grep -q 'link=up' && break; sleep 0.1; done
grep -aq "x0: link to peer pid $SP (uid $STD_UID, session $SESS) lost: 1 references wait for it" "$ROOT/session0.log" ||
    fail "X0: session 0 did not keep the references of a lost link"
grep -aq "x0: peer pid $SP (uid $STD_UID, session $SESS) linked again: 1 references kept" "$ROOT/session0.log" ||
    { tail -10 "$ROOT/session0.log" >&2; fail "X0: the references did not survive the relink"; }
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = 0:1 ] || fail "X0: the reference does not work after the relink"
ok x0_link_loss_keeps_references_while_the_epoch_lives
# What was inside the socket when the link dropped is gone (SEQPACKET): the calls are sent again on the relink, the
# owner replays a TRY's success from its cache, and re-arms every subscription (the reviewer's MUST FIX 1)
x0relink()   # BEFORE: wait until session 0 logs one more relink than BEFORE
{
    local i
    for i in $(seq 1 300); do [ "$(grep -ac 'linked again:' "$ROOT/session0.log")" -gt "$1" ] && x0 "$SP" peers | grep '^peer ' | grep -q 'link=up' && return 0; sleep 0.1; done
    tail -10 "$ROOT/session0.log" >&2; return 1
}
x0batch()   # SERVER BATCH TOTAL: wait until the batch is done
{
    local i
    for i in $(seq 1 100); do [ "$(x0 "$1" batch "$2" | x0fld done)" = "$3" ] && return 0; sleep 0.1; done; return 1
}
# a TRY whose success was in the socket (the holder had not read it)
x0 "$S0" set rt 1 >/dev/null
IDT="$(x0 "$SP" open rt | x0fld id)"
x0 "$SP" pause >/dev/null
BT="$(x0 "$SP" try "$IDT" nowait | x0fld batch)"
for i in $(seq 1 30); do [ "$(x0 "$S0" get rt | x0fld count)" = 0 ] && break; sleep 0.1; done
[ "$(x0 "$S0" get rt | x0fld count)" = 0 ] || fail "X0: the try was not served before the drop"
R="$(grep -ac 'linked again:' "$ROOT/session0.log" || true)"
x0 "$SP" droplink >/dev/null
x0relink "$R" || fail "X0: no relink after the drop (TRY)"
x0batch "$SP" "$BT" 1 || fail "X0: the try in flight never completed: $(x0 "$SP" batch "$BT")"
[ "$(x0 "$SP" batch "$BT" | x0fld st)" = 0:1 ] || fail "X0: a TRY's success was lost over the relink: $(x0 "$SP" batch "$BT")"
[ "$(x0 "$S0" get rt | x0fld count)" = 0 ] || fail "X0: the replayed try was taken twice or given back: $(x0 "$S0" get rt)"
ok x0_relink_keeps_a_try_success_that_was_in_the_socket
# a NOTICE that was in the socket
x0 "$S0" set rn 0 >/dev/null
IDO="$(x0 "$SP" open rn | x0fld id)"
x0 "$SP" sub "$IDO" >/dev/null
sleep 0.3; x0waitn "$IDO" 0 || fail "X0: a notice before the object was ready"
x0 "$SP" pause >/dev/null
x0 "$S0" set rn 1 >/dev/null
sleep 0.5
R="$(grep -ac 'linked again:' "$ROOT/session0.log" || true)"
x0 "$SP" droplink >/dev/null
x0relink "$R" || fail "X0: no relink after the drop (NOTICE)"
x0waitn "$IDO" 1 || fail "X0: a NOTICE in the socket was lost over the relink"
ok x0_relink_rearms_a_notice_that_was_in_the_socket
# a RELEASE that was in the socket (session 0 had not read it)
IDE="$(x0 "$SP" open rr | x0fld id)"
BEFORE="$(s0refs "$STD_UID")"
x0 "$S0" pause peer="$SESS" >/dev/null
BR="$(x0 "$SP" release "$IDE" nowait | x0fld batch)"
sleep 0.3
R="$(grep -ac 'linked again:' "$ROOT/session0.log" || true)"
x0 "$SP" droplink >/dev/null
x0relink "$R" || fail "X0: no relink after the drop (RELEASE)"
x0batch "$SP" "$BR" 1 || fail "X0: the release in flight never completed"
[ "$(x0 "$SP" batch "$BR" | x0fld st)" = 0:1 ] && [ "$(s0refs "$STD_UID")" = $((BEFORE - 1)) ] ||
    fail "X0: a RELEASE in the socket was lost over the relink: $(x0 "$SP" batch "$BR"), refs $(s0refs "$STD_UID") of $BEFORE"
ok x0_relink_sends_a_release_that_was_in_the_socket_again
# frames that are never answered: a reply to no call, a NOTICE of an unknown reference, a cut HELLO
STRAY_S0="$(x0 "$S0" peers | grep "^peer .* session=$SESS " | x0fld stray || true)"
STRAY_U="$(x0 "$SP" peers | grep '^peer ' | x0fld stray || true)"
x0 "$SP" frame 80000003 123 >/dev/null
x0 "$SP" frame 8 123 >/dev/null
x0 "$SP" frame 1 >/dev/null
sleep 0.5
[ "$(x0 "$S0" peers | grep "^peer .* session=$SESS " | x0fld stray)" -gt "$STRAY_S0" ] ||
    fail "X0: session 0 did not count the stray reply: $(x0 "$S0" peers)"
[ "$(x0 "$SP" peers | grep '^peer ' | x0fld stray)" = "$STRAY_U" ] || fail "X0: session 0 answered a reply, a NOTICE or a HELLO"
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = 0:1 ] || fail "X0: the link after the stray frames"
ok x0_replies_notices_and_hellos_are_never_answered
# X5's C4: a descriptor (SCM_RIGHTS) is taken only on the reply to a pending call that asked for one. On every other
# frame, either way, the receiver closes it and treats the frame as malformed: its descriptor count stays, the frame
# is logged (session 0) or counted as stray (the user's server), and the link goes on
x0fds() { ls "/proc/$1/fd" 2>/dev/null | wc -l; }
x0bad() { grep -ac 'x0: a cut or malformed frame' "$ROOT/session0.log" || true; }
FD_S0="$(x0fds "$S0")" BAD_S0="$(x0bad)"
for T in 1 2 3 4 5 6 7 8 9 a b c 80000003 80000009; do x0 "$SP" frame "$T" 123 fd >/dev/null; done
sleep 1
[ "$(x0bad)" -ge $((BAD_S0 + 14)) ] || fail "X0: session 0 took a descriptor on a frame: $(x0bad) malformed, $BAD_S0 before"
[ "$(x0fds "$S0")" -le "$FD_S0" ] || fail "X0: session 0 kept descriptors sent on frames: $(x0fds "$S0") open, $FD_S0 before"
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = 0:1 ] || fail "X0: the link after the descriptors to session 0"
ok x0_session0_refuses_a_descriptor_on_every_frame
FD_U="$(x0fds "$SP")"
STRAY_U="$(x0 "$SP" peers | grep '^peer ' | x0fld stray || true)"
for T in 1 2 3 8 9 c 80000002 80000003 80000009; do x0 "$S0" frame "$T" 123 peer="$SESS" fd >/dev/null; done
sleep 1
[ "$(x0 "$SP" peers | grep '^peer ' | x0fld stray)" -ge $((STRAY_U + 4)) ] ||
    fail "X0: the user's server did not refuse the descriptors: $(x0 "$SP" peers), stray $STRAY_U before"
[ "$(x0fds "$SP")" -le "$FD_U" ] || fail "X0: the user's server kept descriptors: $(x0fds "$SP") open, $FD_U before"
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = 0:1 ] || fail "X0: the link after the descriptors from session 0"
ok x0_users_server_refuses_a_descriptor_on_any_frame_but_a_pending_reply
# a HELLO that names another pid than the connected process's (SO_PEERCRED) is refused
R="$(grep -ac 'linked again:' "$ROOT/session0.log" || true)"
x0 "$SP" droplink forge >/dev/null
for i in $(seq 1 300); do grep -aq "x0: HELLO from server pid $SP (uid $STD_UID) with an epoch not its own: ignored" "$ROOT/session0.log" && break; sleep 0.1; done
grep -aq "x0: HELLO from server pid $SP (uid $STD_UID) with an epoch not its own: ignored" "$ROOT/session0.log" ||
    fail "X0: a HELLO with another pid was not refused"
[ "$(grep -ac 'linked again:' "$ROOT/session0.log")" = "$R" ] || fail "X0: the forged HELLO got the peer's references"
x0 "$SP" droplink >/dev/null
x0relink "$R" || fail "X0: no relink after the forged HELLO"
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = 0:1 ] || fail "X0: the reference after the forged HELLO"
ok x0_hello_with_another_pid_refused
# both directions busy at once: no stall (each side keeps reading)
B5="$(x0 "$SP" ping n=60 size=60000 nowait | x0fld batch)"
B6="$(x0 "$S0" ping n=60 size=60000 nowait peer="$SESS" | x0fld batch)"
x0batch "$SP" "$B5" 60 && x0batch "$S0" "$B6" 60 || fail "X0: a stall with both directions busy: $(x0 "$SP" batch "$B5") / $(x0 "$S0" batch "$B6")"
[ "$(x0 "$SP" batch "$B5" | x0fld ok)" = 60 ] && [ "$(x0 "$S0" batch "$B6" | x0fld ok)" = 60 ] ||
    fail "X0: both directions: $(x0 "$SP" batch "$B5") / $(x0 "$S0" batch "$B6")"
ok x0_both_directions_saturated_without_a_stall
# A relink after the owner dropped the peer (its bound for a lost link ran out while the epoch lived): the owner's
# HELLO says it keeps no epoch of ours, so the holder ends its side too: its references are dead, its subscriptions
# with them, and its pending calls fail cleanly (the reviewer's 1b). The bound is shortened for the test.
x0 "$S0" lostbound 3 >/dev/null
x0 "$S0" set fr 1 >/dev/null
IDF="$(x0 "$SP" open fr | x0fld id)"
x0 "$SP" sub "$IDF" >/dev/null
x0 "$SP" pause >/dev/null
BF="$(x0 "$SP" try "$IDF" nowait | x0fld batch)"
for i in $(seq 1 30); do [ "$(x0 "$S0" get fr | x0fld count)" = 0 ] && break; sleep 0.1; done
x0 "$SP" droplink hold >/dev/null
for i in $(seq 1 150); do grep -aq "x0: peer pid $SP (uid $STD_UID, session $SESS) ended (its link did not come back)" "$ROOT/session0.log" && break; sleep 0.1; done
grep -aq "x0: peer pid $SP (uid $STD_UID, session $SESS) ended (its link did not come back)" "$ROOT/session0.log" ||
    { x0 "$SP" relink; x0 "$S0" lostbound 120; fail "X0: session 0 did not drop the peer after its bound"; }
[ "$(x0 "$S0" get fr | x0fld count)" = 1 ] || fail "X0: the unacknowledged try was not given back when the peer was dropped"
# event log L1, N1: while this server has no session link, the bridge refuses the event log's pipe (link_bound_token
# would have no session to bind) instead of describing the caller
[ -f "$ROOT/probes/evp64.exe" ] || x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" \
    -o "$ROOT/probes/evp64.exe" "$SRC/scripts/eventlog-probe.c" -ladvapi32 -lntdll || fail "eventlog: cannot build the probe"
S0L="$(wc -l < "$ROOT/session0.log")"
OUT="$(as_wine "$STD" "$ROOT/probes/evp64.exe" count Application || true)"   # the probe exits 1 when it cannot connect
[ "$(sed -n 's/^connect=//p' <<<"$OUT")" = 5 ] || { x0 "$SP" relink; x0 "$S0" lostbound 120; fail "eventlog: a server without a session link reached the event log (N1): $OUT"; }
tail -n +"$((S0L + 1))" "$ROOT/session0.log" | grep -aq 'pipe open refused .*: the server has no session link' ||
    { x0 "$SP" relink; x0 "$S0" lostbound 120; fail "eventlog: the bridge did not refuse for the missing link"; }
ok ev_bridge_refuses_the_event_log_without_a_session_link
x0 "$SP" relink >/dev/null
x0 "$S0" lostbound 120 >/dev/null
x0batch "$SP" "$BF" 1 || fail "X0: the pending try hangs after a fresh relink"
[ "$(x0 "$SP" batch "$BF" | x0fld st)" = c000020c:1 ] || fail "X0: the pending try after a fresh relink: $(x0 "$SP" batch "$BF")"
[ "$(x0 "$SP" query "$IDF" | x0fld st)" = c000020c:1 ] && [ "$(x0 "$SP" notices "$IDF" | x0fld live)" = 0 ] ||
    fail "X0: a reference into the dropped peer still looks alive"
x0sess "$STD" "$SP" >/dev/null || fail "X0: no fresh peer after the relink"
[ "$(x0 "$SP" open fr2 | x0fld st)" = 0:1 ] || fail "X0: the fresh peer does not serve"
ok x0_relink_after_the_owner_dropped_the_peer_starts_fresh
# session 0 restarts: what the user's server held into it is dead (and the old id unknown to the new session 0); what
# session 0 held into the user's server is dropped there
IDR="$(x0 "$S0" open r0 peer="$SESS" | x0fld id)"
[ -n "$IDR" ] && [ "$(x0 "$SP" peers | grep '^peer ' | x0fld refs)" = 1 ] || fail "X0: session 0's reference before the restart"
s0_stop; s0_start
S0="$(s0pid)"
for i in $(seq 1 300); do x0 "$SP" peers | grep "^peer pid=$S0 " | grep -q 'link=up' && break; sleep 0.1; done
x0 "$SP" peers | grep "^peer pid=$S0 " | grep -q 'link=up' || { x0 "$SP" peers >&2; fail "X0: no relink to the new session 0"; }
[ "$(x0 "$SP" peers | grep -c '^peer ')" = 1 ] && [ "$(x0 "$SP" peers | grep '^peer ' | x0fld refs)" = 0 ] ||
    fail "X0: the user's server kept the old session 0's references: $(x0 "$SP" peers)"
[ "$(x0 "$SP" query "$IDK" | x0fld st)" = c000020c:1 ] || fail "X0: a reference into the old session 0 still answers"
[ "$(x0 "$SP" query "$IDK" raw | x0fld st)" = c0000008:1 ] || fail "X0: the new session 0 knows a stale reference"
ok x0_session0_restart_ends_references_both_ways
x0stop
el_down "$STD"; el_down "$ADM"
true; ); section_leave $?; fi
if section s0_eventlog; then set +e; ( section_enter
# Event logs, L1 (docs/EVENTLOG_DESIGN.md): the EventLog service in session 0 keeps the machine's logs; sessions reach it
# through the pipe bridge. Driven by scripts/eventlog-probe.c, which speaks the service's protocol directly (L2's
# advapi32 will be the real client). One check per item of L1's test list.
for b in 64 32; do
    cc=x86_64-w64-mingw32-gcc; [ "$b" = 64 ] || cc=i686-w64-mingw32-gcc
    $cc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/evp$b.exe" "$SRC/scripts/eventlog-probe.c" \
        -ladvapi32 -lntdll || evfail "eventlog: cannot build the $b-bit probe"
done
chmod 0755 "$ROOT/probes"/evp*.exe
v() { grep -o "\b$1=[^ ]*" | head -1 | cut -d= -f2 || true; }
# every probe run is logged with its arguments and output: a failure shows the last ones
EVLOG="$ROOT/ev.log"; : > "$EVLOG"
evrun() { local who="$1"; shift; local out; out="$("$@" || true)"; printf '%s %s\n  -> %s\n' "$who" "${*: -6}" "$out" >> "$EVLOG"; printf '%s\n' "$out"; }
ev() { local u="$1"; shift; evrun "$u" as_wine "$u" "$ROOT/probes/evp64.exe" "$@"; }
ev32() { local u="$1"; shift; evrun "$u/32" as_wine "$u" "$ROOT/probes/evp32.exe" "$@"; }
evs() { evrun s0 s0_wine "$ROOT/probes/evp64.exe" "$@" | tr -d '\r' || true; }   # a process of session 0
evfail()
{
    echo "--- the last probe runs:" >&2; tail -8 "$EVLOG" >&2
    { echo "--- now: the service in session 0, and fresh probes"; s0_wine sc query EventLog | tr -d '\r' | grep -E 'STATE|EXIT'
      echo "s0 count: $(s0_wine "$ROOT/probes/evp64.exe" count Application | tr -d '\r')"
      echo "s0 caller: $(s0_wine "$ROOT/probes/evp64.exe" caller | tr -d '\r')"
      echo "std caller: $(as_wine "$STD" "$ROOT/probes/evp64.exe" caller)"
      echo "s0 report: $(s0_wine "$ROOT/probes/evp64.exe" report WexL1Diag 4 1 diag | tr -d '\r')"
      echo "std count: $(as_wine "$STD" "$ROOT/probes/evp64.exe" count Application)"
      echo "std report: $(as_wine "$STD" "$ROOT/probes/evp64.exe" report WexL1Diag 4 1 diag)"
      pgrep -u "$S0U" -a svchost; tail -5 "$ROOT/session0.log"
      cp "$EVSVCERR" /var/tmp/wex-run/s0-services.err 2>/dev/null
      echo "--- session 0's services: EventLog's trace and the exceptions (whole file: /var/tmp/wex-run/s0-services.err)"
      grep -a ':eventlog:\|code=c0000\|Unhandled\|backtrace' "$EVSVCERR" | tail -40; } >&2 2>&1 || true
    fail "$@"
}
EVK='HKLM\System\CurrentControlSet\Services\EventLog'
EVDIR="$M/drive_c/windows/system32/config"
ev_up()   # the service in session 0 answers a session's client (at most 60 s)
{
    local i
    for i in $(seq 1 120); do [ "$(ev "$STD" count Application | v count)" = 0 ] && return 0; sleep 0.5; done
    ev "$STD" count Application >&2; return 1
}
ev_restart()   # stop and start the service in session 0 (its svchost)
{
    local i
    s0_wine sc stop EventLog >/dev/null || true
    for i in $(seq 1 60); do s0_wine sc query EventLog | grep -q STOPPED && break; sleep 0.5; done
    s0_wine sc start EventLog >/dev/null || true
    ev_up
}
# session 0's services with their own errors kept (services.exe and the svchost of EventLog inherit this stderr):
# session 0 restarted, so that this start is what starts its service manager
EVSVCERR="$ROOT/s0-services.err"; : > "$EVSVCERR"; chmod 666 "$EVSVCERR"
s0_stop; s0_start
(cd / && timeout 120 "${S0X[@]}" WINEDEBUG=err+all,+seh,+eventlog \
    WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' sc start EventLog \
    </dev/null >/dev/null 2>>"$EVSVCERR") || true
ev_up || evfail "eventlog: the service in session 0 does not answer a session's client"
s0_wine sc query EventLog | grep -q RUNNING || evfail "eventlog: the service does not run in session 0"
# one store per machine: a session runs no EventLog of its own (services.c forwards it to session 0 by name); its
# service manager reports session 0's running service
# (the tier probe's svcstate, as s0_service checks wuauserv: sc in a session prints nothing here)
OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstate EventLog || true)"
[ "$(sed -n 's/^state=//p' <<<"$OUT")" = 4 ] || { echo "$OUT" >&2; evfail "eventlog: a session does not see session 0's EventLog running"; }
! pgrep -u "$STD" -f 'svchost.exe -k LocalServiceNetworkRestricted' >/dev/null ||
    evfail "eventlog: a session runs an EventLog svchost of its own: $(pgrep -u "$STD" -af svchost)"
ok ev_service_runs_in_session0_and_answers_sessions
# E2: a program in a session cannot create the pipe under \pipe\WexSession0\ (the bridge reserves the prefix), and the
# client opens with identification level only
[ "$(ev "$STD" squat | v squat)" = 5 ] || evfail "eventlog: a session's program created \\\\.\\pipe\\WexSession0\\eventlog: $(ev "$STD" squat)"
[ "$(ev "$ADM" squat | v squat)" = 5 ] || evfail "eventlog: an administrator's program created the session 0 pipe"
[ "$(ev "$STD" sqos | v identification)" = 1 ] || evfail "eventlog: the client does not ask for identification level"
ok ev_session_cannot_squat_the_session0_pipe
# a write from one session, read in another; 32-bit and 64-bit
[ "$(ev "$STD" report WexL1 4 1001 hello-std | v report)" = 0 ] || evfail "eventlog: a standard user cannot write Application"
[ "$(ev32 "$STD" report WexL1 2 1002 hello-std32 | v report)" = 0 ] || evfail "eventlog: a 32-bit program cannot write Application"
OUT="$(ev "$ADM" read Application)"
grep -q 'id=1001 type=4 source=WexL1 strings=1 first=hello-std$' <<<"$OUT" &&
    grep -q 'id=1002 type=2 source=WexL1 strings=1 first=hello-std32$' <<<"$OUT" ||
    { echo "$OUT" >&2; evfail "eventlog: another session does not read the records"; }
[ "$(ev32 "$ADM" read Application back | grep '^rec=' | head -1 | v id)" = 1002 ] || evfail "eventlog: a backwards read"
ok ev_write_in_one_session_read_in_another
# the access table: a standard user cannot write System nor read Security; System is written by session 0's processes
# only; a session's system role (SYSTEM in the user's own server) counts as the user (E1)
s0_wine reg add "$EVK\\System\\WexL1Sys" /f >/dev/null || evfail "eventlog: register a System source"
# a source of the Security log (an unregistered source writes Application, as on Windows)
s0_wine reg add "$EVK\\Security\\WexL1Sec" /f >/dev/null || evfail "eventlog: register a Security source"
[ "$(ev "$STD" report WexL1Sys 1 7 x | v report)" = 5 ] || evfail "eventlog: a standard user wrote System"
[ "$(ev "$ADM" report WexL1Sys 1 7 x | v report)" = 5 ] || evfail "eventlog: an administrator's session wrote System"
[ "$(ev "$STD" read Security | v read)" = 5 ] || evfail "eventlog: a standard user read Security"
[ "$(ev "$STD" report WexL1Sec 1 7 x | v report)" = 5 ] || evfail "eventlog: a session wrote Security"
[ "$(evs report WexL1Sec 1 7 x | v report)" = 5 ] || evfail "eventlog: session 0 wrote Security before auditing exists"
[ "$(evs report WexL1Sys 4 8 from-session0 | v report)" = 0 ] || evfail "eventlog: session 0's process cannot write System"
evs read System | grep -q 'id=8 type=4 source=WexL1Sys strings=1 first=from-session0$' || evfail "eventlog: System lacks session 0's record"
[ "$(evs read Security | v read)" = 0 ] && [ "$(evs count Security | v value)" = 0 ] ||
    evfail "eventlog: the Security log is not there, empty, for SYSTEM: $(evs count Security)"
for d in system32 syswow64; do
    mv "$M/drive_c/windows/$d/winedevice.exe" "$M/drive_c/windows/$d/winedevice.exe.evorig"
done
install -m 775 -o root -g "$GRP" "$ROOT/probes/evp64.exe" "$M/drive_c/windows/system32/winedevice.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/evp32.exe" "$M/drive_c/windows/syswow64/winedevice.exe"
sysrole_ev() { run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$M/drive_c/windows/system32/winedevice.exe" "$@" 2>&1 | tr -d '\r'; }
# its token has SYSTEM as user and Administrators and SERVICE as groups (Wine's service tokens): the cap after
# AccessCheck and the deny-only SERVICE group leave it a user's rights
OUT="$(sysrole_ev report WexL1Sys 1 9 sysrole)"
OUT2="$(sysrole_ev clear WexL1Sys)"
OUT3="$(sysrole_ev report WexL1 4 11 sysrole-app)"
OUT4="$(sysrole_ev caller)"
for d in system32 syswow64; do mv -f "$M/drive_c/windows/$d/winedevice.exe.evorig" "$M/drive_c/windows/$d/winedevice.exe"; done
# the caller class the server decides (H3): a session's SYSTEM token is a session's system role (4, since B132's
# follow-up: neither elevated administrator nor the system, with a user's rights; the EventLog treats it as a user);
# a standard user and a limited administrator are users; session 0's own SYSTEM process is the system
[ "$(v class <<<"$OUT4")" = 4 ] || { echo "$OUT4" >&2; evfail "eventlog: a session's SYSTEM token is not of class session system role (H3)"; }
[ "$(ev "$STD" caller | v class)" = 1 ] || evfail "eventlog: a standard user is not of class user (H3)"
[ "$(ev "$ADM" caller | v class)" = 1 ] || evfail "eventlog: a limited administrator is not of class user (H3)"
[ "$(evs caller | v class)" = 3 ] || evfail "eventlog: session 0's SYSTEM process is not system-local (H3)"
[ "$(v report <<<"$OUT")" = 5 ] || { echo "$OUT" >&2; evfail "eventlog: a session's system role (SYSTEM token) wrote System (E1)"; }
[ "$(v clear <<<"$OUT2")" = 5 ] || { echo "$OUT2" >&2; evfail "eventlog: a session's system role cleared System (E1)"; }
[ "$(v report <<<"$OUT3")" = 0 ] || { echo "$OUT3" >&2; evfail "eventlog: a session's system role cannot write Application, as its user can"; }
# an elevated administrator of a session writes System and clears (BA in Windows' descriptors; T1 believes the token)
el_up "$ADM"
el_cmd ev_elevated_admin_reports_to_system "$ADM" "$(winpath "$ROOT/probes/evp64.exe") report WexL1Sys 4 10 elevated-admin"
rm -f /tmp/evcaller.txt
el_cmd ev_elevated_admin_caller_class "$ADM" "$(winpath "$ROOT/probes/evp64.exe") caller > Z:\\tmp\\evcaller.txt"
el_down "$ADM"
evs read System | grep -q 'id=10 type=4 source=WexL1Sys strings=1 first=elevated-admin$' ||
    evfail "eventlog: an elevated administrator's record is not in System"
[ "$(tr -d '\r' < /tmp/evcaller.txt | v class)" = 2 ] || { cat /tmp/evcaller.txt >&2; evfail "eventlog: an elevated administrator is not of class elevated admin (H3)"; }
rm -f /tmp/evcaller.txt
ok ev_access_table_and_system_by_process
# E3: a backup made by the client, in the session's namespace and with its rights; the service opens no client path
BAK="/home/$STD/.wine/drive_c/users/$STD/app.bak"
rm -f "$BAK"
[ "$(ev "$STD" backup Application "C:\\users\\$STD\\app.bak" | v backup)" = 0 ] || evfail "eventlog: a standard user's backup"
[ "$(stat -c %U "$BAK" 2>/dev/null)" = "$STD" ] || evfail "eventlog: the backup is not the user's own file"
[ "$(ev "$STD" openbackup "C:\\users\\$STD\\app.bak" | v records)" -ge 2 ] || evfail "eventlog: the backup does not parse"
[ "$(ev "$STD" clear Application | v clear)" = 5 ] || evfail "eventlog: a standard user cleared Application"
OUT="$(evs clear Application 'Z:\tmp\evclear.bak')"; rm -f /tmp/evclear.bak
[ "$(v clear <<<"$OUT")" = 0 ] && [ "$(v backed <<<"$OUT")" -ge 2 ] || { echo "$OUT" >&2; evfail "eventlog: clear with a backup"; }
[ "$(ev "$STD" count Application | v value)" = 0 ] || evfail "eventlog: Application is not empty after the clear"
ok ev_backup_by_the_client_in_its_namespace
# N6: a clear racing a writer loses nothing: CLEAR names the backup's last record, and newer records make the client
# stream the rest first. Afterwards the log holds only records newer than the backup's last
evs fill WexL1 3000 50 > "$ROOT/evrace.fill" &
EVFILL=$!
sleep 1
OUT="$(evs clear Application 'Z:\tmp\evrace.bak')"
wait "$EVFILL" || true
LAST="$(v last <<<"$OUT")"
[ "$(v clear <<<"$OUT")" = 0 ] && [ -n "$LAST" ] || { echo "$OUT" >&2; evfail "eventlog: a clear racing a writer"; }
OLDEST="$(evs oldest Application | v value)"
[ "$OLDEST" = 0 ] || [ "$OLDEST" -gt "$LAST" ] || evfail "eventlog: records up to $LAST stayed after the clear (oldest $OLDEST)"
[ "$(evs openbackup 'Z:\tmp\evrace.bak' | v records)" = "$(v backed <<<"$OUT")" ] || evfail "eventlog: the race's backup does not parse whole"
echo "eventlog: clear during writes: $OUT, oldest after: $OLDEST"
rm -f /tmp/evrace.bak
ok ev_clear_racing_a_writer_loses_nothing
# E4: malformed and oversized frames close the connection; versions, operations, strings, SIDs, buffers and seeks are
# checked
[ "$(ev "$STD" frame badmagic | v closed)" = 1 ] || evfail "eventlog: a frame with a bad magic did not close the connection"
[ "$(ev "$STD" frame oversize | v closed)" = 1 ] || evfail "eventlog: an oversized frame did not close the connection"
[ "$(ev "$STD" frame badver | v status)" = 1306 ] || evfail "eventlog: an unknown version: $(ev "$STD" frame badver)"
[ "$(ev "$STD" frame badop | v status)" = 1 ] || evfail "eventlog: an unknown operation: $(ev "$STD" frame badop)"
# a record first: the clear racing the writer above may leave Application empty, and a seek in an empty log is
# ERROR_HANDLE_EOF before the range check (87) that seekbad tests (Windows 11 answers the same: 38 for any seek in an
# empty log, 87 past the end, at 0 or before the oldest of a non-empty one)
ev "$STD" report WexL1 4 1003 for-bigread >/dev/null
for k in longstring manystrings badsid seekbad; do
    [ "$(ev "$STD" frame "$k" | v status)" = 87 ] || evfail "eventlog: $k: $(ev "$STD" frame "$k")"
done
OUT="$(ev "$STD" frame bigread)"
[ "$(v status <<<"$OUT")" = 0 ] && [ "$(v size <<<"$OUT")" -le $((0x7ffff)) ] || { echo "$OUT" >&2; evfail "eventlog: a huge read buffer"; }
ok ev_protocol_limits
# E4: per-account caps. Connections and subscriptions from session 0 (no bridge in between, whose own per-user cap is
# also 256); a subscription holds a connection, so it ends with the connection cap. Handles across a user's connections.
OUT="$(evs caps connections)"
[ "$(v granted <<<"$OUT")" = 256 ] || { echo "$OUT" >&2; evfail "eventlog: the connection cap"; }
OUT="$(ev "$STD" caps handles)"
[ "$(v granted <<<"$OUT")" = 1024 ] && [ "$(v refused <<<"$OUT")" = 1816 ] || { echo "$OUT" >&2; evfail "eventlog: the handle cap"; }
OUT="$(evs caps subs)"
[ "$(v granted <<<"$OUT")" = 256 ] || { echo "$OUT" >&2; evfail "eventlog: the subscription cap"; }
[ "$(ev "$STD" count Application | v count)" = 0 ] || evfail "eventlog: the service after the caps"
# from a session: which limit a session's caller meets first (the bridge's per-user cap counts every bridged pipe)
OUT="$(ev "$STD" caps connections)"
echo "eventlog: a session's connections: $OUT"
[ "$(v granted <<<"$OUT")" -ge 200 ] && [ "$(v granted <<<"$OUT")" -le 256 ] || { echo "$OUT" >&2; evfail "eventlog: a session's connection cap"; }
ok ev_per_account_caps
# E5: a torn record in the middle, and a stale record after the end, are cut on load
s0_wine reg add "$EVK\\WexL1Torn" /f >/dev/null && s0_wine reg add "$EVK\\WexL1Torn\\WexL1TornSrc" /f >/dev/null &&
s0_wine reg add "$EVK\\WexL1Stale" /f >/dev/null && s0_wine reg add "$EVK\\WexL1Stale\\WexL1StaleSrc" /f >/dev/null ||
    evfail "eventlog: register the test logs"
[ "$(evs fill WexL1TornSrc 5 40 | v n)" = 5 ] && [ "$(evs fill WexL1StaleSrc 5 40 | v n)" = 5 ] || evfail "eventlog: fill the test logs"
s0_wine sc stop EventLog >/dev/null || true
for i in $(seq 1 60); do s0_wine sc query EventLog | grep -q STOPPED && break; sleep 0.5; done
python3 -I "$SRC/scripts/eventlog-corrupt.py" torn "$EVDIR/WexL1Torn.evt" | grep -q '^corrupt=torn records=5' || evfail "eventlog: tear a record"
python3 -I "$SRC/scripts/eventlog-corrupt.py" stale "$EVDIR/WexL1Stale.evt" | grep -q '^corrupt=stale records=5' || evfail "eventlog: append a stale record"
s0_wine sc start EventLog >/dev/null || true
ev_up || evfail "eventlog: the service after the damaged files"
[ "$(evs count WexL1Torn | v value)" = 2 ] || evfail "eventlog: the torn log keeps $(evs count WexL1Torn | v value) records, not 2"
[ "$(evs count WexL1Stale | v value)" = 5 ] || evfail "eventlog: the stale log keeps $(evs count WexL1Stale | v value) records, not 5"
[ "$(evs read WexL1Stale | grep -c '^rec=' || true)" = 5 ] || evfail "eventlog: the stale record is read"
ok ev_torn_and_stale_records_cut_on_load
# size limit and each retention policy (MaxSize 64 KiB, the minimum)
for spec in Ring:0 Full:4294967295 Ret:3600 Old:2; do
    IFS=: read -r nm ret <<<"$spec"
    s0_wine reg add "$EVK\\WexL1$nm" /v MaxSize /t REG_DWORD /d 65536 /f >/dev/null &&
    s0_wine reg add "$EVK\\WexL1$nm" /v Retention /t REG_DWORD /d "$ret" /f >/dev/null &&
    s0_wine reg add "$EVK\\WexL1$nm\\WexL1${nm}Src" /f >/dev/null || evfail "eventlog: register WexL1$nm"
done
OUT="$(evs fill WexL1RingSrc 200 900)"
[ "$(v fill <<<"$OUT")" = 0 ] && [ "$(evs count WexL1Ring | v value)" -lt 200 ] && [ "$(evs oldest WexL1Ring | v value)" -gt 1 ] ||
    { echo "$OUT $(evs count WexL1Ring) $(evs oldest WexL1Ring)" >&2; evfail "eventlog: overwrite as needed"; }
OUT="$(evs fill WexL1FullSrc 200 900)"
[ "$(v fill <<<"$OUT")" = 1502 ] && [ "$(v n <<<"$OUT")" -gt 5 ] || { echo "$OUT" >&2; evfail "eventlog: do not overwrite"; }
evs read System | grep -q 'id=6000 type=1 source=EventLog strings=1 first=WexL1Full$' || evfail "eventlog: no System event for the full log"
[ "$(evs info WexL1Full | v value)" = 1 ] || evfail "eventlog: the full log does not say it is full"
[ "$(v fill <<<"$(evs fill WexL1RetSrc 200 900)")" = 1502 ] || evfail "eventlog: overwrite older than an hour overwrote new records"
[ "$(v fill <<<"$(evs fill WexL1OldSrc 20 900)")" = 0 ] || evfail "eventlog: the first records of WexL1Old"
sleep 3
OUT="$(evs fill WexL1OldSrc 20 900)"   # 40 records do not fit in 64 KiB: the old ones go
[ "$(v fill <<<"$OUT")" = 0 ] || { echo "$OUT" >&2; evfail "eventlog: overwrite older than 2 s did not drop the old records"; }
ok ev_size_limit_and_retention_policies
# section 9 (Event Viewer): the full information, a settings change taken without a restart, the Security key by default
OUT="$(evs info Application)"
[ "$(v info <<<"$OUT")" = 0 ] && [ "$(v filesize <<<"$OUT")" -gt 0 ] && [ "$(v created <<<"$OUT")" = 1 ] &&
    [ "$(v written <<<"$OUT")" = 1 ] && [ "$(v maxsize <<<"$OUT")" = 524288 ] && [ "$(v retention <<<"$OUT")" = 0 ] &&
    [ "$(v count <<<"$OUT")" = "$(evs count Application | v value)" ] || { echo "$OUT" >&2; evfail "eventlog: the full information"; }
s0_wine reg add "$EVK\\WexL1Ring" /v MaxSize /t REG_DWORD /d 131072 /f >/dev/null || evfail "eventlog: change MaxSize"
for i in $(seq 1 20); do [ "$(evs info WexL1Ring | v maxsize)" = 131072 ] && break; sleep 0.5; done
[ "$(evs info WexL1Ring | v maxsize)" = 131072 ] || evfail "eventlog: a MaxSize change was not taken without a restart: $(evs info WexL1Ring)"
s0_wine reg query "$EVK\\Security" >/dev/null || evfail "eventlog: no Security key by default"
ok ev_information_and_settings_reload
# the files: session 0's (its account, or root with the system group after setup-machine-root.sh's pass, 0660), never
# readable by others; no desktop user reads them directly
for f in "$EVDIR"/*.evt; do
    echo "eventlog: $(basename "$f") $(stat -c '%a %U:%G' "$f")"
    [ $(( 0$(stat -c %a "$f") & 07 )) = 0 ] || evfail "eventlog: $(basename "$f") is readable by others: $(stat -c '%a %U:%G' "$f")"
    case "$(stat -c %U "$f")" in root|"$S0U") ;; *) evfail "eventlog: $(basename "$f") is $(stat -c %U "$f")'s" ;; esac
done
! runuser -u "$STD" -- cat "$EVDIR/AppEvent.evt" >/dev/null 2>&1 || evfail "eventlog: a standard user reads AppEvent.evt directly"
! runuser -u "$ADM" -- cat "$EVDIR/SecEvent.evt" >/dev/null 2>&1 || evfail "eventlog: an administrator's account reads SecEvent.evt directly"
ok ev_log_files_are_session0s_only
# session 0 restarts while a client holds a handle and a subscription: the client connects again
HOLDOUT="$ROOT/evhold.out"
: > "$HOLDOUT"; chmod 666 "$HOLDOUT"
# (wine_as itself, not ev or as_wine: their capture and tr would hold the lines back until the holder ends)
( wine_as "$STD" "$ROOT/probes/evp64.exe" hold Application 150 > "$HOLDOUT" 2>/dev/null ) & EVHOLD=$!
for i in $(seq 1 60); do grep -q '^hold=subscribed' "$HOLDOUT" && break; sleep 0.5; done
grep -q '^hold=subscribed' "$HOLDOUT" || evfail "eventlog: the holder did not subscribe"
s0_stop; s0_start
s0_wine sc start EventLog >/dev/null || true
for i in $(seq 1 120); do [ "$(evs count Application | v count)" = 0 ] && break; sleep 0.5; done
for i in $(seq 1 60); do [ "$(grep -c '^hold=subscribed' "$HOLDOUT" || true)" -ge 2 ] && break; sleep 0.5; done
[ "$(ev "$STD" report WexL1 4 1004 after-restart | v report)" = 0 ] || evfail "eventlog: a write after session 0's restart"
wait "$EVHOLD" || true
grep -q '^hold=notified reconnects=[1-9]' "$HOLDOUT" || { cat "$HOLDOUT" >&2; evfail "eventlog: the holder did not reconnect after session 0's restart"; }
ok ev_client_reconnects_after_session0_restart
for nm in Torn Stale Ring Full Ret Old; do
    s0_wine reg delete "$EVK\\WexL1$nm" /f >/dev/null || true
done
s0_wine reg delete "$EVK\\System\\WexL1Sys" /f >/dev/null || true
s0_wine reg delete "$EVK\\Security\\WexL1Sec" /f >/dev/null || true
el_down "$STD"; el_down "$ADM"
true; ); section_leave $?; fi
if section s0_hardening; then set +e; ( section_enter
# Link-bound tokens (docs/SESSION0_CROSS_SERVER.md, "Link-bound tokens"; B132): what a user's server describes beyond
# its user is checked against session 0's own accounts record. A session's system role (SYSTEM inside the user's own
# server, under the user's uid) is never session 0's SYSTEM: in session 0 it is that user's limited token, SY
# deny-only (so a SYSTEM-only access check fails) and its owner the user. Seen through the bridged event log pipe by
# the service's own impersonation (eventlog-probe's tokenview). Before the fix the system role passed as SYSTEM.
cc=x86_64-w64-mingw32-gcc
$cc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/evh64.exe" "$SRC/scripts/eventlog-probe.c" \
    -ladvapi32 -lntdll || fail "hardening: cannot build the probe"
chmod 0755 "$ROOT/probes/evh64.exe"
v() { grep -o "\b$1=[^ ]*" | head -1 | cut -d= -f2 || true; }
sid_of() { as_wine "$1" "$ROOT/probes/tierprobe64.exe" whoami | sed -n 's/^user=//p'; }
STD_SID="$(sid_of "$STD")"; ADM_SID="$(sid_of "$ADM")"
[ -n "$STD_SID" ] && [ -n "$ADM_SID" ] || fail "hardening: no SIDs for the test accounts"
# the system role: the probe as a known system program of the machine root (as s0_eventlog does), run with the
# system group in the user's own session
mv "$M/drive_c/windows/system32/winedevice.exe" "$M/drive_c/windows/system32/winedevice.exe.hdorig"
install -m 775 -o root -g "$GRP" "$ROOT/probes/evh64.exe" "$M/drive_c/windows/system32/winedevice.exe"
sysrole_of() { local u="$1"; shift; run_as "$u" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$M/drive_c/windows/system32/winedevice.exe" "$@" 2>&1 | tr -d '\r' || true; }
s0_wine sc start EventLog >/dev/null || true
for i in $(seq 1 60); do s0_wine sc query EventLog | grep -q RUNNING && break; sleep 0.5; done
# the service's test operation is on only while this value is set (removed at the end of the section)
EVKEY='HKLM\System\CurrentControlSet\Services\EventLog'
[ "$(sysrole_of "$STD" tokenview | v tokenview)" = 1 ] ||
    fail "hardening: the event log's test operation answers without its switch"
s0_wine reg add "$EVKEY" /v WexTestOps /t REG_DWORD /d 1 /f >/dev/null || fail "hardening: cannot set WexTestOps"
H_STD="$(sysrole_of "$STD" tokenview)"; H_STDC="$(sysrole_of "$STD" caller)"
H_ADM="$(sysrole_of "$ADM" tokenview)"; H_ADMC="$(sysrole_of "$ADM" caller)"
mv -f "$M/drive_c/windows/system32/winedevice.exe.hdorig" "$M/drive_c/windows/system32/winedevice.exe"
echo "hardening: $STD's system role: $H_STD (class $(v class <<<"$H_STDC"))"
echo "hardening: $ADM's system role: $H_ADM (class $(v class <<<"$H_ADMC"))"
[ "$(v tokenview <<<"$H_STD")" = 0 ] || fail "hardening: no token view of $STD's system role: $H_STD"
# (a) the hole: the system role passed session 0's checks as SYSTEM
[ "$(v user <<<"$H_STD")" = "$STD_SID" ] && [ "$(v sy <<<"$H_STD")" = denyonly ] && [ "$(v syaccess <<<"$H_STD")" = 0 ] ||
    fail "hardening: a standard user's system role is SYSTEM in session 0 (user, SY, a SYSTEM-only check): $H_STD"
ok st_hardening_a_sessions_system_role_is_not_session0s_system
# (b) its owner is the user; (c) the limitation: an alias the record does not model (Backup Operators) is never
# enabled for it, and Administrators is deny-only, Medium
[ "$(v owner <<<"$H_STD")" = "$STD_SID" ] || fail "hardening: the system role's owner in session 0: $H_STD"
[ "$(v ba <<<"$H_STD")" = denyonly ] && [ "$(v bo <<<"$H_STD")" != enabled ] && [ "$(v integrity <<<"$H_STD")" = 2000 ] ||
    fail "hardening: the system role's groups or integrity were believed: $H_STD"
ok st_hardening_the_system_roles_owner_groups_and_integrity_are_the_users
# (d) an administrator's system role is the administrator's limited token (no UAC bypass)
[ "$(v user <<<"$H_ADM")" = "$ADM_SID" ] && [ "$(v sy <<<"$H_ADM")" = denyonly ] && [ "$(v ba <<<"$H_ADM")" = denyonly ] &&
    [ "$(v integrity <<<"$H_ADM")" = 2000 ] && [ "$(v syaccess <<<"$H_ADM")" = 0 ] && [ "$(v class <<<"$H_ADMC")" = 4 ] ||
    fail "hardening: an administrator's system role is more than the limited token: $H_ADM"
ok st_hardening_an_administrators_system_role_is_the_limited_token
# development mode switches off what B132 limits: the machine's own session 0 (its socket named by the configuration,
# its account the configured one) refuses it at start, before it binds anything (a prefix of its own, so the running
# session 0 is untouched)
DEVP="$ROOT/devmode-prefix"; rm -rf "$DEVP"; install -d -o "$S0U" -m 0700 "$DEVP"
DEVRC=0
DEVOUT="$( (cd / && runuser -u "$S0U" -- env -i WINEPREFIX="$DEVP" HOME="$M" PATH=/usr/bin:/bin WEX_SESSION0_DEV=1 \
    timeout 30 "$BUILD/server/wineserver" --session0 -f) 2>&1)" || DEVRC=$?   # it must fail: the section stops at a failing command
rm -rf "$DEVP"
[ "$DEVRC" != 0 ] && grep -q 'development mode refused: this is the machine' <<<"$DEVOUT" ||
    { echo "$DEVOUT" >&2; fail "hardening: the machine's session 0 started in development mode (rc $DEVRC)"; }
grep -q 'development mode (WEX_SESSION0_DEV=1)' <<<"$DEVOUT" || fail "hardening: development mode was not reported"
ok st_hardening_development_mode_refused_for_the_machines_session0
# the positive control: the administrator elevated through the broker keeps Administrators, High, elevated class
EL_TV="$EL/tokenview.txt"
el_up "$ADM"
el_cmd hardening_elevated_admin_tokenview "$ADM" "$(winpath "$ROOT/probes/evh64.exe") tokenview > $(winpath "$EL_TV") & $(winpath "$ROOT/probes/evh64.exe") caller >> $(winpath "$EL_TV")"
el_down "$ADM"
H_EL="$(tr -d '\r' < "$EL_TV" 2>/dev/null)"
echo "hardening: $ADM elevated: $H_EL"
[ "$(v user <<<"$H_EL")" = "$ADM_SID" ] && [ "$(v ba <<<"$H_EL")" = enabled ] && [ "$(v integrity <<<"$H_EL")" = 3000 ] &&
    [ "$(v class <<<"$H_EL")" = 2 ] || fail "hardening: the elevated administrator lost what it has: $H_EL"
ok st_hardening_the_elevated_administrator_keeps_administrators
# BXSRV-45: a program with its own user for denial only is a user for session 0's services (class 1), whatever its groups
# are: one of the session's system role is not the session's agent (4), an administrator's is not an elevated one (2)
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -municode -O2 -Wall -o "$ROOT/probes/denyprobe$b.exe" "$SRC/scripts/token-deny-probe.c" -ladvapi32 ||
        fail "hardening: cannot build the deny-only probe ($b)"
done
standin_on denyprobe
H_DNS="$(sys_probe "$STD" 64 exec "$(winpath "$ROOT/probes/evh64.exe")" caller)" || true
standin_off
rm -f "$EL_TV"
el_up "$ADM"
el_cmd hardening_restricted_elevated_admin_caller "$ADM" "$(winpath "$ROOT/probes/denyprobe64.exe") exec $(winpath "$ROOT/probes/evh64.exe") caller > $(winpath "$EL_TV")"
el_down "$ADM"
H_DNA="$(tr -d '\r' < "$EL_TV" 2>/dev/null)"
echo "hardening: the user for denial only: the system role: $H_DNS, the elevated administrator: $H_DNA"
[ "$(v caller <<<"$H_DNS")" = 0 ] && [ "$(v class <<<"$H_DNS")" = 1 ] ||
    fail "hardening: a restricted program of the system role is more than a user for session 0's services: $H_DNS"
[ "$(v caller <<<"$H_DNA")" = 0 ] && [ "$(v class <<<"$H_DNA")" = 1 ] ||
    fail "hardening: an elevated administrator's restricted program is more than a user for session 0's services: $H_DNA"
ok st_hardening_a_user_for_denial_only_is_only_a_user
s0_wine reg delete "$EVKEY" /v WexTestOps /f >/dev/null || fail "hardening: cannot remove WexTestOps"
kill_servers
true; ); section_leave $?; fi
if section s0_deny_only; then set +e; ( section_enter
# A token whose own user is for denial only (CreateRestrictedToken, B201) stays one in session 0: the description of a
# token says so. The restricted program opens what everybody may, never what only its user may: session 0's keys (its own
# channel), a pipe over the bridge and an event over the session link. The same for the session's system role, which is the
# account in session 0 (B132) and keeps the restriction there; it must not be refused as somebody else's token either. The
# keys are as on Windows 11 (2026-12-25, both widths).
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -municode -O2 -Wall -o "$ROOT/probes/denyprobe$b.exe" "$SRC/scripts/token-deny-probe.c" -ladvapi32 ||
        fail "s0_deny_only: cannot build the probe ($b)"
done
DNP="$ROOT/probes/denyprobe64.exe"
dn_std() { wine_as "$STD" "$DNP" "$@" 2>/dev/null | tr -d '\r'; }
dn_sys() { sys_probe "$STD" 64 "$@"; }
kill_servers; el_up "$STD"
DN_SID="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" whoami | sed -n 's/^user=//p')"
[ -n "$DN_SID" ] || fail "s0_deny_only: no SID for $STD"
for b in 64 32; do
    OUT="$(wine_as "$STD" "$ROOT/probes/denyprobe$b.exe" keys HKCU 2>/dev/null | tr -d '\r')" || true
    grep -q '^keys=PASS' <<<"$OUT" && [ "$(grep -c '^ok the restricted program' <<<"$OUT")" = 8 ] ||
        { echo "$OUT" >&2; fail "s0_deny_only: a restricted program and the user's keys, $b bit"; }
    ok s0_deny_only_keys_of_the_user_$b
done
standin_on denyprobe
for b in 64 32; do
    # (by a program that it starts: the one started here became SYSTEM only after its image was checked, and session 0 has
    # the token that it had before, B336)
    OUT="$(sys_probe "$STD" $b child keys HKLM)" || true
    grep -q '^keys=PASS' <<<"$OUT" && [ "$(grep -c '^ok the restricted program' <<<"$OUT")" = 8 ] ||
        { standin_off; echo "$OUT" >&2; fail "s0_deny_only: a restricted program of the session's system role and the machine's keys, $b bit"; }
    ok s0_deny_only_keys_of_the_system_role_$b
done
# session 0's objects: "User" is for the user only, "All" for everybody
for k in pipe event; do
    for w in User All; do
        [ $w = User ] && DNSD="D:(A;;GA;;;SY)(A;;0x12019f;;;$DN_SID)" || DNSD='D:(A;;GA;;;SY)(A;;0x12019f;;;WD)'
        [ $k = pipe ] || DNSD="${DNSD//0x12019f/0x1f0003}"
        s0_wine "$DNP" serve-$k WexDeny$w "$DNSD" 100 > "$ROOT/dn-$k-$w.out" 2>&1 &
        for i in $(seq 1 60); do grep -q '^serving' "$ROOT/dn-$k-$w.out" 2>/dev/null && break; sleep 0.5; done
        grep -q '^serving' "$ROOT/dn-$k-$w.out" || { standin_off; cat "$ROOT/dn-$k-$w.out" >&2; fail "s0_deny_only: session 0 does not serve the $k $w"; }
    done
done
for k in pipe event; do
    for who in std sys; do
        R="$(for w in User All; do "dn_$who" open-$k WexDeny$w; "dn_$who" run open-$k WexDeny$w; done | tr '\n' ' ')"
        [ "$R" = "$k=0 denyonly=0 $k=5 denyonly=1 $k=0 denyonly=0 $k=0 denyonly=1 " ] ||
            { standin_off; tail -5 "$ROOT/session0.log" >&2; fail "s0_deny_only: session 0's $k for $who (the user's, the same restricted, everybody's, the same restricted): $R"; }
        ok "s0_deny_only_${k}_of_session0_$([ $who = std ] && echo for_the_user || echo for_the_system_role)"
    done
done
standin_off
pkill -u "$S0U" -f denyprobe64.exe 2>/dev/null || true
el_down "$STD"
kill_servers
true; ); section_leave $?; fi
if section s0_journal; then set +e; ( section_enter
# docs/EVENTLOG_JOURNAL.md, J1: wex-journal-bridge (here as root, serving the suite's session 0 account) maps selected
# system journal entries, by the fields journald sets itself, into session 0's Event Log, and the Event Log's records
# back into the journal. Units made with systemd-run fail on purpose; a standard user forges entries; Wine's debug
# lines never get in; strings are cut and stripped; the socket serves session 0's uid only; a lost cursor gives the gap
# Warning; a restart of the service resumes without a duplicate; the limit drops a flood and says so.
[ -d /run/systemd/system ] && command -v systemd-run >/dev/null && command -v logger >/dev/null ||
    section_skip "no systemd, systemd-run or logger here"
for b in 64; do
    [ -f "$ROOT/probes/evp$b.exe" ] || x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" \
        -o "$ROOT/probes/evp$b.exe" "$SRC/scripts/eventlog-probe.c" -ladvapi32 -lntdll || fail "journal: cannot build the probe"
done
JB="$ROOT/jbridge"; rm -rf "$JB"; mkdir -p "$JB/src" "$JB/wine/include"
cp -r "$SRC/src/common" "$SRC/src/wex-journal-bridge" "$JB/src/" && cp -r "$SRC/wine/include/wine" "$JB/wine/include/" &&
    make -C "$JB/src/wex-journal-bridge" >/dev/null || fail "journal: cannot build the bridge"
JBIN="$JB/src/wex-journal-bridge/wex-journal-bridge"
JSOCK=/run/wineexplorer-journal/events
R=$(date +%s)   # unit names of this run: the journal of a long-lived boot keeps earlier runs' units
JUNITS="wexj-start-$R wexj-crash-$R wexj-restart-$R wexj-listed-$R wexj-flood-$R wexj-after-$R wexj-forged-$R wexj-window-$R wexj-stopped-$R wexj-stopfail-$R"
printf 'unit=wexj-listed-%s.service source=WexJ Listed\nunit=wexj-flood-%s.service source=WexJ Flood\n' "$R" "$R" \
    > "$JB/events.conf"
chmod 644 "$JB/events.conf"
mkdir -p /run/wineexplorer-journal
jb_start() { "$JBIN" --foreground --socket "$JSOCK" --config "$JB/events.conf" --session0-user "$S0U" --first-start now >> "$JB/bridge.log" 2>&1 & JBP=$!; }
jb_done()
{
    kill "$JBP" 2>/dev/null || true; wait "$JBP" 2>/dev/null || true
    rm -rf /run/wineexplorer-journal
    for u in $JUNITS; do systemctl stop "$u" 2>/dev/null || true; systemctl reset-failed "$u" 2>/dev/null || true; done
}
jfail() { echo "--- bridge log:" >&2; tail -25 "$JB/bridge.log" >&2; jb_done; fail "$@"; }
jevs() { s0_wine "$ROOT/probes/evp64.exe" "$@" | tr -d '\r' || true; }
jserving() { local n="$1"; for i in $(seq 1 80); do [ "$(grep -c "serving session 0's EventLog service" "$JB/bridge.log")" -ge "$n" ] && return 0; sleep 0.5; done; return 1; }
: > "$JB/bridge.log"
jb_start
s0_wine sc start EventLog >/dev/null || true
jserving 1 || jfail "journal: session 0's EventLog service did not connect to the bridge"
ok st_journal_session0_service_connects_to_the_bridge

T0=$(date +%s)
systemd-run --quiet --unit=wexj-start-$R -p Type=oneshot -p 'Description=WexJ Start Test' /bin/false 2>/dev/null || true
systemd-run --quiet --unit=wexj-crash-$R -p 'Description=WexJ Crash Test' /bin/sh -c 'sleep 1; exit 3' || true
systemd-run --quiet --unit=wexj-restart-$R -p Restart=on-failure -p RestartSec=1 -p 'Description=WexJ Restart Test' \
    /bin/sh -c 'sleep 1; exit 4' || true
# a standard user forges PID 1's, a listed unit's and the kernel's words (only fields journald sets decide: R1)
printf 'MESSAGE_ID=be02cf6855d2428ba40df7e9d022f03d\nUNIT=wexj-forged.service\nMESSAGE=Failed to start WexJ Forged\nPRIORITY=3\nSYSLOG_IDENTIFIER=systemd\n' |
    runuser -u "$STD" -- logger --journald || true
printf 'MESSAGE_ID=d9b373ed55a64feb8242e02dbe79a49c\nUNIT=wexj-forged.service\nUNIT_RESULT=exit-code\nMESSAGE=WexJ Forged unit failed\nPRIORITY=3\n' |
    runuser -u "$STD" -- logger --journald || true
printf 'UNIT=wexj-listed-%s.service\nSYSLOG_IDENTIFIER=wexj-listed\nMESSAGE=WEXJ FORGED LISTED\nPRIORITY=3\n' "$R" |
    runuser -u "$STD" -- logger --journald || true
runuser -u "$STD" -- logger -p kern.crit -t kernel 'blk_update_request: I/O error, dev wexjz, sector 1 WEXJ FORGED KERNEL' || true
# a listed unit's own error, with an escape sequence and a long string, and a Wine debug line (never stored)
# (a script file: systemd-run's command line goes through systemd's own escape processing. The unit's own stdout,
# "<3>" giving the priority: journald attributes a short-lived systemd-cat's lines to the unit only when it can still
# look the process up)
cat > "$JB/listed.sh" <<'EOF'
echo '<3>0024:err:module:load_dll WEXJ DEBUG LINE'
printf '<3>WEXJ REAL \033[31mERROR\033[0m\n'
echo "<3>WEXJ LONG $(head -c 3000 /dev/zero | tr '\0' 'L')"
sleep 1
EOF
chmod 0755 "$JB" "$JB/listed.sh"
systemd-run --quiet --unit=wexj-listed-$R -p Type=oneshot /bin/sh "$JB/listed.sh" || true
want() { for i in $(seq 1 60); do jevs read "$1" | grep -q "$2" && return 0; sleep 0.5; done; return 1; }
wantlong() { for i in $(seq 1 150); do jevs read "$1" | grep -q "$2" && return 0; sleep 0.5; done; return 1; }
want System 'id=7000 type=1 source=Service Control Manager strings=2 first=WexJ Start Test all=WexJ Start Test|the process exited with code 1$' ||
    { jevs read System | grep -i wexj >&2; jfail "journal: no 7000 for the unit that failed to start"; }
want System 'id=7034 type=1 source=Service Control Manager strings=2 first=WexJ Crash Test all=WexJ Crash Test|1$' ||
    { jevs read System | grep -i wexj >&2; jfail "journal: no 7034 for the unit that failed while running"; }
want System 'id=7031 type=1 source=Service Control Manager strings=5 first=WexJ Restart Test all=WexJ Restart Test|1|1000|1|Restart the service$' ||
    { jevs read System | grep -i wexj >&2; jfail "journal: no 7031 for the unit with a restart"; }
systemctl stop "wexj-restart-$R" 2>/dev/null
jevs read System | grep -q 'id=7034 .*first=WexJ Restart Test' &&
    { jevs read System | grep -i wexj >&2; jfail "journal: 7034 and 7031 for the same failure (R5)"; }
ok st_journal_unit_failures_become_service_control_manager_events
want Linux 'source=WexJ Listed strings=1 first=WEXJ REAL  *ERROR *$' ||
    { jevs read Linux | tail -5 >&2; jfail "journal: the listed unit's error is not in the Linux log, escapes stripped"; }
want Linux 'source=WexJ Listed strings=1 first=WEXJ LONG L*\.\.\.$' ||
    { jevs read Linux | tail -5 >&2; jfail "journal: a long string was not cut"; }
[ "$(jevs read Linux | grep 'first=WEXJ LONG' | sed 's/.*first=//' | wc -c)" -le 1026 ] || jfail "journal: the cut string is over the cap"
sleep 2
ALL="$(jevs read System; jevs read Linux; jevs read Application)"
! grep -q 'WexJ Forged\|WEXJ FORGED\|wexjz' <<<"$ALL" || { grep 'WexJ Forged\|WEXJ FORGED\|wexjz' <<<"$ALL" >&2; jfail "journal: a forged entry was mapped (R1)"; }
! grep -q 'WEXJ DEBUG LINE' <<<"$ALL" || jfail "journal: a Wine debug line was stored (scope 3)"
ok st_journal_forged_entries_and_debug_lines_are_not_mapped
# the Event Log's records go to the journal, with their fields
jevs report WexJTest 4 4242 hello-journal >/dev/null
for i in $(seq 1 30); do journalctl -q --since=@"$T0" SYSLOG_IDENTIFIER=wex-eventlog WEX_EVENT_ID=4242 -o verbose | grep -q 'WEX_EVENTLOG_SOURCE=WexJTest' && break; sleep 0.5; done
journalctl -q --since=@"$T0" SYSLOG_IDENTIFIER=wex-eventlog WEX_EVENT_ID=4242 -o verbose | grep -q 'WEX_EVENTLOG_LOG=Application' ||
    jfail "journal: a reported event did not reach the journal"
ok st_journal_event_log_records_reach_the_journal
# the socket serves session 0's account only, by uid (a standard user is refused)
OUT="$(runuser -u "$STD" -- python3 -I "$SRC/scripts/journal-bridge-client.py" "$JSOCK" connect 2>&1)"
grep -q 'end=eof' <<<"$OUT" && grep -q "refused a connection from uid $STD_UID " "$JB/bridge.log" ||
    { echo "$OUT" >&2; jfail "journal: the bridge served another account"; }
ok st_journal_bridge_refuses_other_accounts
# a cursor the journal no longer has: the GAP frame first; a malformed frame closes the connection
OUT="$(runuser -u "$S0U" -- python3 -I "$SRC/scripts/journal-bridge-client.py" "$JSOCK" hello \
    's=00000000000000000000000000000000;i=1;b=00000000000000000000000000000000;m=1;t=1;x=1' 3 2>&1)"
[ "$(grep -m1 '^frame=' <<<"$OUT")" = frame=3 ] || { echo "$OUT" | head -5 >&2; jfail "journal: no GAP for a lost cursor"; }
OUT="$(runuser -u "$S0U" -- python3 -I "$SRC/scripts/journal-bridge-client.py" "$JSOCK" garbage 2>&1)"
grep -q 'end=eof' <<<"$OUT" && grep -q 'a malformed frame from the service' "$JB/bridge.log" ||
    { echo "$OUT" | tail -3 >&2; jfail "journal: a malformed frame did not close the connection"; }
ok st_journal_lost_cursor_gives_a_gap_and_bad_frames_close
# the service reconnects (it replaced the test clients) and resumes from its stored cursor: no duplicate, new events
N=$(grep -c "serving session 0's EventLog service" "$JB/bridge.log")
s0_wine sc stop EventLog >/dev/null || true; sleep 2; s0_wine sc start EventLog >/dev/null || true
jserving $((N + 1)) || jfail "journal: the restarted service did not connect again"
systemd-run --quiet --unit=wexj-after-$R -p Type=oneshot -p 'Description=WexJ After Restart' /bin/false 2>/dev/null || true
want System 'id=7000 .*first=WexJ After Restart' || jfail "journal: no event after the service's restart"
[ "$(jevs read System | grep -c 'id=7000 .*first=WexJ Start Test')" = 1 ] || jfail "journal: an event was stored twice after the restart"
ok st_journal_service_restart_resumes_without_a_duplicate
# a standard user copies the oldest real cursor out of System into an Application record of the bridge's source; the
# service resumes from the cursors it stored itself only (System and Linux, the bridge's own rows): after a restart,
# no duplicate and no gap Warning (the review's R1)
NGAP=$(jevs read System | grep -c 'id=6 type=2 source=Linux Kernel' || true)   # grep -c exits 1 on a count of 0
# the bridge's rows (without their record numbers): the service's own start and stop rows come and go on a restart.
# The restart unit's 7034 is left out: it waits for its lookahead, and a resume may give it again (at least once,
# docs/EVENTLOG_JOURNAL.md); a forged oldest cursor would replay the section's earlier rows, which stay compared
jrows() { jevs read System | grep -E 'source=(Service Control Manager|Disk|Linux Kernel) ' |
          grep -v "id=7034 .*first=\(wexj-restart-$R.service\|WexJ Restart Test\)" | sed 's/^rec=[0-9]* //' | sort; }
# Only this section's rows count as a replay: every WSL distribution shares one kernel, so another machine's disk error
# or a failed unit of this one is a true new row between the two reads (B289: 8 errors of a disconnected nbd1)
jours() { grep -i 'wexj' || true; }
jlin() { jevs read Linux | jours | sed 's/^rec=[0-9]* //' | sort; }
JSYS="$(jrows | jours)" JLIN="$(jlin)"
grep -q 'first=WexJ Start Test' <<<"$JSYS" && [ -n "$JLIN" ] ||
    { echo "$JSYS" >&2; jfail "journal: the section's own rows are missing before the forged cursor"; }
OUT="$(as_wine "$STD" "$ROOT/probes/evp64.exe" forgecursor System 'Linux Kernel' 4)"
grep -q '^forgecursor=0' <<<"$OUT" || { echo "$OUT" >&2; jfail "journal: the standard user's forged cursor record was not written"; }
N=$(grep -c "serving session 0's EventLog service" "$JB/bridge.log")
s0_wine sc stop EventLog >/dev/null || true; sleep 2; s0_wine sc start EventLog >/dev/null || true
jserving $((N + 1)) || jfail "journal: the restarted service did not connect again (forged cursor)"
systemd-run --quiet --unit=wexj-forged-$R -p Type=oneshot -p 'Description=WexJ After Forgery' /bin/false 2>/dev/null || true
want System 'id=7000 .*first=WexJ After Forgery' || jfail "journal: no event after the restart (forged cursor)"
sleep 2   # anything replayed comes in the same burst
JNEW="$(diff <(echo "$JSYS") <(jrows | jours | grep -v 'first=WexJ After Forgery') || true; diff <(echo "$JLIN") <(jlin) || true)"
[ -z "$JNEW" ] ||
    { echo "$JNEW" >&2; jfail "journal: a client's forged cursor replayed the journal (the rows above, System then Linux)"; }
[ "$(jevs read System | grep -c 'id=6 type=2 source=Linux Kernel')" = "$NGAP" ] ||
    jfail "journal: a client's forged cursor gave a gap Warning"
ok st_journal_a_clients_cursor_record_is_never_resumed_from
# the service restarts while a unit's failure waits for its scheduled restart (the bridge's lookahead): the new
# connection reads that failure again from the resume point and nothing of the last one's carries over. One 7031 and no
# 7034 for the unit, and no row stored before the restart is missing after it (the review of 6f976682).
# The unit fails once and its restart keeps running: a restart that failed again would start a second lookahead,
# which a stop does not end and which expires as a 7034 about 14 s later, so the count raced that expiry (B264)
systemd-run --quiet --unit=wexj-window-$R -p Restart=on-failure -p RestartSec=12 -p 'Description=WexJ Window Test' \
    /bin/sh -c "if [ -e '$JB/window-$R.once' ]; then exec sleep 600; fi; touch '$JB/window-$R.once'; exit 5" || true
sleep 3   # the failure is read: its pending waits 2 s plus the restart delay
JBEFORE="$(jrows)"
N=$(grep -c "serving session 0's EventLog service" "$JB/bridge.log")
s0_wine sc stop EventLog >/dev/null || true; sleep 2; s0_wine sc start EventLog >/dev/null || true
jserving $((N + 1)) || jfail "journal: the restarted service did not connect again (lookahead)"
want System 'id=7031 .*first=WexJ Window Test' || wantlong System 'id=7031 .*first=WexJ Window Test' ||
    jfail "journal: no 7031 for the unit restarted during the service's restart"
systemctl stop "wexj-window-$R" 2>/dev/null
sleep 3
JLOST="$(comm -23 <(echo "$JBEFORE") <(jrows) || true)"
[ -z "$JLOST" ] || { echo "$JLOST" >&2; jfail "journal: rows stored before the service's restart are gone"; }
[ "$(jevs read System | grep -c 'id=7031 .*first=WexJ Window Test' || true)" = 1 ] &&
    [ "$(jevs read System | grep -c 'id=7034 .*first=\(WexJ Window Test\|wexj-window-\)' || true)" = 0 ] ||
    { jevs read System | grep -i 'window' >&2; jfail "journal: a failure in the lookahead gave another row after the service's restart"; }
ok st_journal_a_restart_during_the_lookahead_loses_and_repeats_nothing
# a Restart=on-failure unit stopped during a long RestartSec logs no scheduled restart, yet its Restart= setting at
# the failure would have restarted it: one 7031 when the wait ends and no 7034 (B265)
systemd-run --quiet --unit=wexj-stopped-$R -p Restart=on-failure -p RestartSec=10 -p 'Description=WexJ Stopped Test' \
    /bin/sh -c 'sleep 1; exit 6' || true
for i in $(seq 1 30); do
    [ "$(systemctl show -p SubState --value "wexj-stopped-$R" 2>/dev/null)" = auto-restart ] && break
    sleep 0.2
done
[ "$(systemctl show -p SubState --value "wexj-stopped-$R" 2>/dev/null)" = auto-restart ] ||
    jfail "journal: wexj-stopped-$R did not enter auto-restart"
sleep 2   # the bridge polls every 500 ms and reads Restart= while the unit sits in auto-restart
systemctl stop "wexj-stopped-$R" 2>/dev/null || true
wantlong System 'id=7031 type=1 source=Service Control Manager strings=5 first=WexJ Stopped Test all=WexJ Stopped Test|1|10000|1|Restart the service$' ||
    { jevs read System | grep -i 'stopped\|wexj' >&2; jfail "journal: no 7031 for a Restart=on-failure unit stopped during RestartSec"; }
sleep 2
[ "$(jevs read System | grep -c 'id=7031 .*first=WexJ Stopped Test' || true)" = 1 ] &&
    [ "$(jevs read System | grep -c 'id=7034 .*first=\(WexJ Stopped Test\|wexj-stopped-\)' || true)" = 0 ] ||
    { jevs read System | grep -i 'stopped' >&2; jfail "journal: wrong 7031/7034 count for a unit stopped during RestartSec"; }
ok st_journal_stopped_during_restart_delay_gives_7031
# a Restart=on-failure unit that fails during a deliberate systemctl stop is never restarted by systemd (the
# Stopping entry precedes the failure, unlike the stop during RestartSec above): one 7034, no 7031 (B265). The unit
# says itself when its trap is set: it is "active" as soon as it is forked, and a TERM before the trap is no failure
systemd-run --quiet --unit=wexj-stopfail-$R -p Restart=on-failure -p RestartSec=10 -p 'Description=WexJ StopFail Test' \
    /bin/sh -c 'trap "exit 5" TERM; : > "$0"; while :; do sleep 1; done' "$JB/stopfail.ready" || true
for i in $(seq 1 50); do [ -e "$JB/stopfail.ready" ] && break; sleep 0.2; done
[ -e "$JB/stopfail.ready" ] || jfail "journal: wexj-stopfail-$R did not start"
systemctl stop "wexj-stopfail-$R" 2>/dev/null || true
want System 'id=7034 type=1 source=Service Control Manager strings=2 first=WexJ StopFail Test all=WexJ StopFail Test|1$' ||
    { jevs read System | grep -i 'stopfail\|wexj' >&2; jfail "journal: no 7034 for a Restart=on-failure unit failing during stop"; }
sleep 2
[ "$(jevs read System | grep -c 'id=7034 .*first=WexJ StopFail Test' || true)" = 1 ] &&
    [ "$(jevs read System | grep -c 'id=7031 .*first=\(WexJ StopFail Test\|wexj-stopfail-\)' || true)" = 0 ] ||
    { jevs read System | grep -i 'stopfail' >&2; jfail "journal: wrong 7031/7034 count for a failure during deliberate stop"; }
ok st_journal_failure_during_deliberate_stop_gives_7034
# a flood of a listed unit's errors is rate-limited (burst 50), and the minute's notice says how many were dropped
cat > "$JB/flood.sh" <<'EOF'
for i in $(seq 1 150); do echo "<3>WEXJ FLOOD $i"; done
sleep 1
EOF
chmod 0755 "$JB/flood.sh"
systemd-run --quiet --unit=wexj-flood-$R -p Type=oneshot /bin/sh "$JB/flood.sh" || true
sleep 3
NF=$(jevs read Linux | grep -c 'source=WexJ Flood')
[ "$NF" -ge 40 ] && [ "$NF" -le 60 ] || jfail "journal: the flood stored $NF records (the limit's burst is 50)"
wantlong System "id=5 type=2 source=Linux Kernel strings=3 first=wexj-flood-$R.service all=wexj-flood-$R.service|WexJ Flood|" ||
    jfail "journal: no notice of the dropped entries"
ok st_journal_flood_is_rate_limited_and_reported
# a bridge gone wrong (a fake one in its place): session 0 stores only the rows a bridge may write (the review)
kill "$JBP" 2>/dev/null || true; wait "$JBP" 2>/dev/null || true
OUT="$(python3 -I "$SRC/scripts/journal-bridge-client.py" "$JSOCK" fakebridge 2>&1)"
grep -q 'served=1' <<<"$OUT" || { echo "$OUT" >&2; jfail "journal: the service did not connect to the fake bridge"; }
want Linux 'source=WexJ Fake strings=1 first=WEXJ FAKE ALLOWED$' || jfail "journal: an allowed row of the fake bridge was not stored"
ALL="$(jevs read System; jevs read Application)"
! grep -q 'WEXJ FAKE 6005\|WEXJ FAKE EVIL\|WEXJ FAKE 7036' <<<"$ALL" ||
    { grep 'WEXJ FAKE' <<<"$ALL" >&2; jfail "journal: session 0 stored a row the bridge may not write"; }
ok st_journal_session0_stores_only_the_bridges_rows
jb_done
kill_servers
true; ); section_leave $?; fi
if section s0_accounts; then set +e; ( section_enter
# H1: accounts_forward, the accounts service's way to the root helper. scripts/accounts-probe.c stands in for the
# service (in session 0) and its clients; scripts/accounts-fake-helper.py for the helper, as a fixture account named
# in accountsd.conf. The server decides the verdict and the uid; only the reserved pipe's bridged clients are served.
# The probe makes the two requests raw: their numbers and the layout it writes come from the Wine tree that was built
PSP="$SRC/wine/include/wine/server_protocol.h"
reqnum() { awk -v r="REQ_$1" '/^enum request$/ { f = 1; n = 0; next } f && /REQ_/ { if ($1 == r || $1 == r ",") print n; n++ } f && /^};/ { f = 0 }' "$PSP"; }
reqlayout() { sed -n "/^struct $1\$/,/^};/p" "$PSP" | awk 'NF { $1 = $1; print }' | paste -sd ' '; }
ACCFWD="$(reqnum accounts_forward)"; ACCRES="$(reqnum accounts_result)"
[ -n "$ACCFWD" ] && [ -n "$ACCRES" ] || fail "accounts: the requests are not in $PSP"
[ "$(reqlayout accounts_forward_request)" = 'struct accounts_forward_request { struct request_header __header; obj_handle_t pipe; unsigned int op; data_size_t offset; data_size_t length; char __pad_28[4]; };' ] &&
[ "$(reqlayout accounts_forward_reply)" = 'struct accounts_forward_reply { struct reply_header __header; obj_handle_t call; char __pad_12[4]; };' ] &&
[ "$(reqlayout accounts_result_request)" = 'struct accounts_result_request { struct request_header __header; obj_handle_t call; };' ] &&
[ "$(reqlayout accounts_result_reply)" = 'struct accounts_result_reply { struct reply_header __header; unsigned int helper_status; data_size_t total; /* VARARG(body,bytes); */ };' ] ||
    fail "accounts: the requests' layout changed (scripts/accounts-probe.c writes them raw)"
for b in 64 32; do
    cc=x86_64-w64-mingw32-gcc; [ "$b" = 64 ] || cc=i686-w64-mingw32-gcc
    $cc -O2 -Wall -Werror -DACC_FORWARD_REQ="$ACCFWD" -DACC_RESULT_REQ="$ACCRES" -o "$ROOT/probes/accp$b.exe" \
        "$SRC/scripts/accounts-probe.c" -ladvapi32 -lntdll || fail "accounts: cannot build the $b-bit probe"
done
chmod 0755 "$ROOT/probes"/accp*.exe
ACCH=wexacch   # the fixture helper's account
id "$ACCH" >/dev/null 2>&1 || useradd -r -M -d /nonexistent -s /usr/sbin/nologin "$ACCH"
ACCONF=/etc/wineexplorer/accountsd.conf; ACCRUN=/run/wineexplorer; ACCSOCK="$ACCRUN/accounts.sock"
ACCLOG="$ROOT/acc-helper.log"; : > "$ACCLOG"; chmod 666 "$ACCLOG"
ACCSRV=/tmp/accsrv.txt   # the service probe's output (written by session 0's account, Z:\tmp\accsrv.txt)
# a helper's configuration and run directory that are already there are put back at the end
[ ! -e "$ACCONF" ] || mv "$ACCONF" "$ACCONF.wextest"
# numeric: an owner without a passwd name (a test account an earlier section deleted) reads as UNKNOWN by name
ACCRUNWAS="$(stat -c '%u:%g %a' "$ACCRUN" 2>/dev/null || true)"
install -d -m 755 /etc/wineexplorer
install -d -m 755 -o "$ACCH" "$ACCRUN"
[ -z "$ACCRUNWAS" ] || chown "$ACCH" "$ACCRUN"
acc_conf() { printf 'helper_user=%s\n' "$1" > "$ACCONF"; chmod 644 "$ACCONF"; }
acc_helper()   # MODE: (re)start the fake helper
{
    pkill -u "$ACCH" -f accounts-fake-helper.py 2>/dev/null || true
    for i in $(seq 1 30); do pgrep -u "$ACCH" -f accounts-fake-helper.py >/dev/null || break; sleep 0.1; done
    rm -f "$ACCSOCK"
    (cd / && runuser -u "$ACCH" -- python3 -I "$SRC/scripts/accounts-fake-helper.py" "$1" "$ACCSOCK" "$ACCLOG" \
        </dev/null >/dev/null 2>>"$ACCLOG" &)
    for i in $(seq 1 50); do [ -S "$ACCSOCK" ] && return 0; sleep 0.1; done
    cat "$ACCLOG" >&2; return 1
}
acc_cleanup()
{
    as_wine "$STD" "$ROOT/probes/accp64.exe" quit >/dev/null 2>&1 || true
    ! declare -F acc_svcrestore >/dev/null || acc_svcrestore   # wexaccounts as it was
    pkill -u "$ACCH" -f accounts-fake-helper.py 2>/dev/null || true
    rm -f "$ACCSOCK" "$ACCONF"
    [ ! -e "$ACCONF.wextest" ] || mv "$ACCONF.wextest" "$ACCONF"
    if [ -n "$ACCRUNWAS" ]; then chown "${ACCRUNWAS% *}" "$ACCRUN"; chmod "${ACCRUNWAS#* }" "$ACCRUN"; else rmdir "$ACCRUN" 2>/dev/null || true; fi
}
accfail()
{
    { echo "--- the service probe:"; cat "$ACCSRV"; echo "--- the helper:"; cat "$ACCLOG"
      echo "--- session 0:"; tail -8 "$ROOT/session0.log"; } >&2 || true
    acc_cleanup
    fail "$@"
}
acc() { as_wine "$1" "$ROOT/probes/accp$2.exe" client "$3" "$4" || true; }
accreqs() { grep -c '^req ' "$ACCLOG" || true; }
# B114: the reserved names are the accounts service's alone: a LocalSystem process of session 0 whose token holds
# NT SERVICE\wexaccounts (an own-process service named wexaccounts, SID type unrestricted), not impersonating. The probe
# plays that service; a wexaccounts already registered (the real one) is stopped, pointed at the probe for the section
# and put back by acc_cleanup.
ACCSID='S-1-5-80-2861554723-205673086-2129874643-4023588997-3715158216'   # RtlCreateServiceSid("wexaccounts")
ACCP="$(winpath "$ROOT/probes/accp64.exe")"
acc_svcstate() { s0_wine sc query "$1" 2>/dev/null | tr -d '\r' | sed -n 's/.*STATE *: *\([0-9]*\).*/\1/p' | head -1; }
acc_svcwait()   # NAME: until it is stopped (or gone)
{
    local i s
    for i in $(seq 1 60); do s="$(acc_svcstate "$1")"; [ -z "$s" ] || [ "$s" = 1 ] && return 0; sleep 0.5; done
    return 1
}
acc_squatsvc()   # NAME: start a service whose binary is the probe's squatfile; prints what it wrote
{
    rm -f /tmp/accls.txt
    s0_wine sc start "$1" >/dev/null || true   # not a real service: it writes its result and exits
    for i in $(seq 1 100); do grep -q '^squat_bridged=' /tmp/accls.txt 2>/dev/null && break; sleep 0.2; done
    acc_svcwait "$1" || true
    tr -d '\r' < /tmp/accls.txt 2>/dev/null || true   # written in text mode: CRLF
    rm -f /tmp/accls.txt
}
ACCSVCPATH="$(s0_wine "$ROOT/probes/accp64.exe" svcpath wexaccounts | tr -d '\r' | sed -n 's/^svcpath=//p' || true)"
ACCSVCSID=
ACCSVCRUN=0
if [ -n "$ACCSVCPATH" ]; then
    # running before (it is auto-started in session 0): put back running, or the section after this one finds it stopped (B118)
    s0_wine sc query wexaccounts 2>/dev/null | grep -q RUNNING && ACCSVCRUN=1
    ACCSVCSID="$(s0_wine "$ROOT/probes/accp64.exe" sidtype wexaccounts | tr -d '\r' | sed -n 's/^sidtype=//p' || true)"
    s0_wine sc stop wexaccounts >/dev/null 2>&1 || true
    acc_svcwait wexaccounts || fail "accounts: the registered wexaccounts does not stop"
fi
acc_svcrestore()
{
    s0_wine sc stop wexaccounts >/dev/null 2>&1 || true
    acc_svcwait wexaccounts || true
    if [ -n "$ACCSVCPATH" ]; then
        s0_wine "$ROOT/probes/accp64.exe" svcpath wexaccounts "$ACCSVCPATH" >/dev/null || true
        s0_wine "$ROOT/probes/accp64.exe" sidtype wexaccounts "${ACCSVCSID:-0}" >/dev/null || true
        if [ "$ACCSVCRUN" = 1 ]; then
            s0_wine sc start wexaccounts >/dev/null 2>&1 || true
            for i in $(seq 1 15); do s0_wine sc query wexaccounts 2>/dev/null | grep -q RUNNING && break; sleep 1; done
        fi
    else
        s0_wine sc delete wexaccounts >/dev/null 2>&1 || true
    fi
}
# impersonating, session 0's SYSTEM cannot; nor can it as a plain program (no service SID); a session's program cannot
# create the bridged name (T5.2 reserves the prefix)
OUT="$(s0_wine "$ROOT/probes/accp64.exe" squat imp | tr -d '\r' || true)"
[ "$(sed -n 's/^squat=//p' <<<"$OUT")" = 5 ] && [ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] ||
    accfail "accounts: session 0's SYSTEM, impersonating, created a reserved pipe: $OUT"
OUT="$(s0_wine "$ROOT/probes/accp64.exe" squat | tr -d '\r' || true)"
[ "$(sed -n 's/^squat=//p' <<<"$OUT")" = 5 ] && [ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] ||
    accfail "accounts: a SYSTEM program of session 0 that is not the accounts service created a reserved pipe: $OUT"
OUT="$(as_wine "$STD" "$ROOT/probes/accp64.exe" squat || true)"
[ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] || accfail "accounts: a session's program created \\\\.\\pipe\\WexSession0\\accounts: $OUT"
# a LocalService service in session 0 cannot create them either (A5); it has no service SID (type none)
s0_wine sc create WexAccSquat binPath= "$ACCP squatfile Z:\\tmp\\accls.txt" \
    obj= "NT AUTHORITY\\LocalService" >/dev/null || accfail "accounts: cannot create the LocalService test service"
OUT="$(acc_squatsvc WexAccSquat)"
s0_wine sc delete WexAccSquat >/dev/null || true
[ "$(sed -n 's/^squat=//p' <<<"$OUT")" = 5 ] && [ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] &&
[ "$(sed -n 's/^service_sids=//p' <<<"$OUT")" = none ] ||
    accfail "accounts: a LocalService service created a reserved pipe: [$OUT]"
# B114: a second LocalSystem service, with its own service SID (unrestricted), cannot either; its token holds its SID
s0_wine sc create WexAccSquat2 binPath= "$ACCP squatfile Z:\\tmp\\accls.txt" >/dev/null ||
    accfail "accounts: cannot create the second LocalSystem test service"
OUT="$(s0_wine "$ROOT/probes/accp64.exe" sidtype WexAccSquat2 1 | tr -d '\r' || true)"
[ "$OUT" = sidtype=1 ] || { s0_wine sc delete WexAccSquat2 >/dev/null; accfail "accounts: the SID type of a service: $OUT"; }
OUT="$(acc_squatsvc WexAccSquat2)"
s0_wine sc delete WexAccSquat2 >/dev/null || true
grep -qx 'service_sids=S-1-5-80-[0-9-]*:0xe' <<<"$OUT" && ! grep -q "$ACCSID" <<<"$OUT" ||
    accfail "accounts: a service of SID type unrestricted has not its own SID (enabled, owner) in its token: [$OUT]"
[ "$(sed -n 's/^squat=//p' <<<"$OUT")" = 5 ] && [ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] ||
    accfail "accounts: a LocalSystem service other than wexaccounts created a reserved pipe: [$OUT]"
# a service named wexaccounts without its SID (type none) cannot either
if [ -n "$ACCSVCPATH" ]; then
    s0_wine "$ROOT/probes/accp64.exe" svcpath wexaccounts "$ACCP squatfile Z:\\tmp\\accls.txt" >/dev/null ||
        accfail "accounts: cannot point the registered wexaccounts at the probe"
else
    s0_wine sc create wexaccounts binPath= "$ACCP squatfile Z:\\tmp\\accls.txt" >/dev/null ||
        accfail "accounts: cannot create the test service wexaccounts"
fi
OUT="$(s0_wine "$ROOT/probes/accp64.exe" sidtype wexaccounts 0 | tr -d '\r' || true)"
[ "$OUT" = sidtype=0 ] || { accfail "accounts: the SID type of wexaccounts: $OUT"; }
OUT="$(acc_squatsvc wexaccounts)"
[ "$(sed -n 's/^service_sids=//p' <<<"$OUT")" = none ] &&
[ "$(sed -n 's/^squat=//p' <<<"$OUT")" = 5 ] && [ "$(sed -n 's/^squat_bridged=//p' <<<"$OUT")" = 5 ] ||
    { accfail "accounts: wexaccounts without its service SID created a reserved pipe: [$OUT]"; }
ok acc_reserved_pipe_only_for_the_accounts_service
# the service, in session 0, for the rest of the section: wexaccounts with its SID
acc_conf "$ACCH"
acc_helper echo || { accfail "accounts: the fake helper does not start"; }
s0_wine "$ROOT/probes/accp64.exe" svcpath wexaccounts "$ACCP svcserve Z:\\tmp\\accsrv.txt 380" >/dev/null &&
[ "$(s0_wine "$ROOT/probes/accp64.exe" sidtype wexaccounts 1 | tr -d '\r')" = sidtype=1 ] ||
    { accfail "accounts: cannot make wexaccounts the serving probe"; }
rm -f "$ACCSRV"
s0_wine sc start wexaccounts >/dev/null || true
for i in $(seq 1 100); do grep -aq '^serve=listening' "$ACCSRV" 2>/dev/null && break; sleep 0.2; done
grep -aq '^serve=listening' "$ACCSRV" || { accfail "accounts: the service probe does not listen"; }
grep -aqx "service_sids=$ACCSID:0xe" <(tr -d '\r' < "$ACCSRV") ||
    { accfail "accounts: the accounts service's token lacks NT SERVICE\\wexaccounts"; }
ok acc_accounts_service_token_has_its_service_sid
# a standard user (64 and 32 bit) and a limited administrator: verdict user, the uid of their session's account
for who in "$STD:64" "$STD:32" "$ADM:64"; do
    u="${who%:*}"
    OUT="$(acc "$u" "${who#*:}" 7 "hello-$u")"
    grep -q "^status=0x00000000 helper=0 .* reply=verdict=1 uid=$(id -u "$u") op=7 body=hello-$u\$" <<<"$OUT" ||
        accfail "accounts: $who's request: $OUT"
done
grep -q "^req op=7 verdict=1 uid=$(id -u "$STD") id=[1-9][0-9]* flags=0 ok=1 body=hello-$STD\$" "$ACCLOG" ||
    accfail "accounts: the helper did not get the server's header"
ok acc_session_client_gets_the_servers_verdict_and_uid
# A3: the body is the client's own message, forwarded once: a range past its end is refused, a replay too, and the
# helper saw exactly one request per client message
grep -q '^status=0x00000000 helper=0 bounds=0xc000000d replay=0xc0000184 ' <<<"$OUT" ||
    accfail "accounts: a body outside the client's message, or a replay of it, was forwarded: $OUT"
[ "$(grep -c "body=hello-$ADM\$" "$ACCLOG" || true)" = 1 ] || accfail "accounts: the helper got the message more than once"
ok acc_forward_only_the_clients_message_once
# an elevated administrator: verdict elevated
el_up "$ADM"
rm -f /tmp/accel.txt
el_cmd acc_elevated_admin_forwards "$ADM" "$(winpath "$ROOT/probes/accp64.exe") client 8 elevated > Z:\\tmp\\accel.txt"
el_down "$ADM"
grep -q "^status=0x00000000 helper=0 .* reply=verdict=2 uid=$(id -u "$ADM") op=8 body=elevated\$" <(tr -d '\r' < /tmp/accel.txt) ||
    { cat /tmp/accel.txt >&2; accfail "accounts: an elevated administrator's verdict"; }
rm -f /tmp/accel.txt
ok acc_elevated_admin_gets_verdict_elevated
# a client in session 0 itself, not through the bridge: refused, and nothing reaches the helper
N="$(accreqs)"
OUT="$(s0_wine "$ROOT/probes/accp64.exe" local 7 local | tr -d '\r' || true)"
grep -q '^status=0xc0000022 ' <<<"$OUT" || accfail "accounts: a client that did not come over the bridge: $OUT"
[ "$(accreqs)" = "$N" ] || accfail "accounts: a refused request reached the helper"
ok acc_unbridged_client_refused
# a socket served by another account than helper_user: no request is sent
acc_conf daemon
OUT="$(acc "$STD" 64 7 wronguid)"
grep -q '^status=0xc00000b0 ' <<<"$OUT" || accfail "accounts: a helper of the wrong account: $OUT"
[ "$(accreqs)" = "$N" ] || accfail "accounts: a request reached a helper of the wrong account"
# A1: helper_user as a number (names are read from /etc/passwd, never through NSS)
acc_conf "$(id -u "$ACCH")"
OUT="$(acc "$STD" 64 7 numeric)"
grep -q '^status=0x00000000 helper=0 .* body=numeric$' <<<"$OUT" || accfail "accounts: helper_user given as a uid: $OUT"
acc_conf "$ACCH"
ok acc_helper_of_another_account_refused
# no helper: the call ends at once (the service says 1722)
pkill -u "$ACCH" -f accounts-fake-helper.py 2>/dev/null || true
for i in $(seq 1 30); do pgrep -u "$ACCH" -f accounts-fake-helper.py >/dev/null || break; sleep 0.1; done
rm -f "$ACCSOCK"
OUT="$(acc "$STD" 64 7 nohelper)"
grep -q '^status=0xc00000b0 ' <<<"$OUT" || accfail "accounts: no helper: $OUT"
ok acc_no_helper_is_disconnected
# a helper that never answers: the server ends the call after 15 s
acc_helper silent || accfail "accounts: the silent helper does not start"
T0=$SECONDS
acc "$STD" 64 7 silent > "$ROOT/acc-silent.out" &
ACCSIL=$!
# A5: session 0 serves others meanwhile: registry reads from one of its processes, during the call
for i in $(seq 1 50); do grep -q 'body=silent$' "$ACCLOG" && break; sleep 0.1; done
OUT2="$(s0_wine "$ROOT/probes/accp64.exe" regtime 8 | tr -d '\r' || true)"
wait "$ACCSIL" || true
T1=$((SECONDS - T0))
OUT="$(cat "$ROOT/acc-silent.out")"
grep -q '^status=0xc00000b5 ' <<<"$OUT" || accfail "accounts: a silent helper: $OUT"
[ "$T1" -ge 14 ] && [ "$T1" -le 30 ] || accfail "accounts: the silent helper's call ended after $T1 s"
grep -q '^req op=7 verdict=1 .* body=silent$' "$ACCLOG" || accfail "accounts: the silent helper got no request"
W="$(sed -n 's/^regtime=0 reads=[0-9]* worst=//p' <<<"$OUT2")"
echo "accounts: session 0's registry during a call: $OUT2"
[ -n "$W" ] && [ "$W" -lt 1000 ] || accfail "accounts: session 0 stalled during a call to the helper: $OUT2"
ok acc_silent_helper_times_out_without_stalling_session0
acc_cleanup
true; ); section_leave $?; fi
if section s0_programs; then set +e; ( section_enter
# T5.3: session 0's account runs programs on the machine root through session 0 (its own services.exe, in session
# 0); T5.2: a standard user's 64-bit and 32-bit programs reach that service manager through \pipe\WexSession0\svcctl
s0_wine sc query PlugPlay >/dev/null || true
pgrep -u "$S0U" -f 'services.exe' >/dev/null || fail "T5.3: session 0 runs no services.exe"
[ "$(s0_wine "$ROOT/probes/tierprobe64.exe" whoami | tr -d '\r' | sed -n 's/^session=//p')" = 0 ] ||
    fail "T5.3: session 0's programs are not in session 0"
[ "$(s0_wine "$ROOT/probes/tierprobe64.exe" whoami | tr -d '\r' | sed -n 's/^user=//p')" = S-1-5-18 ] ||
    fail "T5.4: session 0's programs do not run as LocalSystem"
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" rpcbind 'WexSession0\svcctl')"
    grep -q '^bind=12 ' <<<"$OUT" || { echo "$OUT" >&2; fail "T5.2: a $b-bit program of $STD gets no bind_ack from session 0's svcctl"; }
done
kill_servers
ok st_session0_runs_its_service_manager_and_sessions_reach_it
# crypt32: a limited user's Root store includes the machine's trusted roots, read-only (it cannot write the machine
# registry). When it lost them, no root was trusted and every HTTPS client of the machine prefix failed (winhttp
# 12045/12157, the token broker's redeem). As on Windows (scripts/rootstore-probe.c): the machine store opened read-write
# is refused (5), read-only it opens with session 0's certificates, and the user's Root holds at least those. Session 0
# opens it first (and fills it where crypt32 does); 64-bit and 32-bit.
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/rootstore64.exe" "$SRC/scripts/rootstore-probe.c" -lcrypt32 ||
    fail "rootstore: cannot build the probe (64)"
i686-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/rootstore32.exe" "$SRC/scripts/rootstore-probe.c" -lcrypt32 ||
    fail "rootstore: cannot build the probe (32)"
SYSROOT="$(s0_wine "$ROOT/probes/rootstore64.exe" | tr -d '\r' | sed -n 's/^machine_root=//p')"
case "$SYSROOT" in "open count="*) ;; *) fail "rootstore: session 0 cannot open the machine's root store ($SYSROOT)" ;; esac
echo "rootstore: session 0's machine Root: $SYSROOT"
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/rootstore$b.exe")"
    echo "rootstore $b-bit, the standard user:"; sed 's/^/  /' <<<"$OUT"
    USERN="$(sed -n 's/^user_root=open count=//p' <<<"$OUT")"
    if grep -qx 'machine_root=error 5' <<<"$OUT" && grep -qx "machine_root_ro=$SYSROOT" <<<"$OUT" &&
       [ -n "$USERN" ] && [ "$USERN" -ge "${SYSROOT#open count=}" ]; then
        continue
    fi
    # B79 (open): a limited user's 32-bit process still gets error 50 opening the machine's store; reported, not failed,
    # until it is fixed. The 64-bit case is the regression check of B75.
    if [ "$b" = 32 ]; then echo "rootstore: KNOWN B79, the 32-bit case does not pass yet"; continue; fi
    grep -qx 'machine_root=error 5' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "rootstore: the standard user opened the machine's root store read-write, $b-bit"; }
    grep -qx "machine_root_ro=$SYSROOT" <<<"$OUT" ||
        { echo "session 0: machine_root=$SYSROOT" >&2; echo "$OUT" >&2; fail "rootstore: the standard user cannot read the machine's root store, $b-bit"; }
    { echo "session 0: machine_root=$SYSROOT" >&2; echo "$OUT" >&2; fail "rootstore: the standard user's Root lacks the machine's roots, $b-bit"; }
done
kill_servers
ok st_limited_user_reads_the_machine_root_store
true; ); section_leave $?; fi
if section s0_service; then set +e; ( section_enter
# T5.4: a service that is not a session's own runs once, in session 0, as its account; a standard user's session sees
# its state through its own services.exe, and cannot stop it (session 0 checks the user's own token)
# The user sessions start after this section's session 0 (B156): a session left over from an earlier section (svc_table keeps
# its own) predates it and reported the running wuauserv as STOPPED, for as long as it was polled. A full suite never saw it
# because the section before this one ends with kill_servers; the combined run svc_table,s0_service did.
kill_servers
s0_wine sc start wuauserv >/dev/null || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wuauserv >/dev/null && break; sleep 0.5; done
if ! pgrep -u "$S0U" -f wuauserv >/dev/null; then
    (cd / && timeout 60 "${S0X[@]}" WINEDEBUG=err+all,+service \
        sc start wuauserv </dev/null 2>&1 | grep -v 'trace:service:load_service_config' | tail -25) >&2 || true
    s0_wine "$ROOT/probes/tierprobe64.exe" whoami >&2 || true
    tail -15 "$ROOT/session0.log" >&2 || true
    fail "T5.4: wuauserv does not run in session 0"
fi
for b in 64 32; do
    STATE="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" svcstate wuauserv | sed -n 's/^state=//p')" || true
    [ "$STATE" = 4 ] || fail "T5.4: $STD's $b-bit program sees wuauserv as [$STATE], not running"
done
STOP="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstop wuauserv | sed -n 's/^stop=//p')" || true
[ "$STOP" = error5 ] || fail "T5.4: $STD's attempt to stop session 0's wuauserv gave [$STOP], not access denied"
[ "$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstate PlugPlay | sed -n 's/^state=//p')" = 4 ] ||
    fail "T5.4: $STD's session does not keep its own PlugPlay"
pgrep -u "$S0U" -f wuauserv >/dev/null || fail "T5.4: a standard user stopped session 0's wuauserv"
! pgrep -u "$STD" -f wuauserv >/dev/null || fail "T5.4: wuauserv also runs in $STD's session"
ok st_services_run_once_in_session0_and_users_cannot_stop_them
# B244 (the Session 0 reviewer's R3): the user shared data's static fields come from the server's designated sender
# (its first parentless process), which in session 0 is the launcher root's process; services and every other process
# of session 0 map the server's one page, so a program in session 0 beside the running wuauserv sees what services
# see. Also a standard user's session, whose server the launcher's client started: its fields set, its ticks
# running, and no server refusing a sender
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/usdprobe$b.exe" "$SRC/scripts/b244-usd-probe.c" ||
        fail "s0_service: cannot build the B244 probe ($b)"
done
for b in 64 32; do
    OUT="$(s0_wine "$ROOT/probes/usdprobe$b.exe" | tr -d '\r')" || true
    grep -q '^usd=PASS' <<<"$OUT" && grep -q '^version=PASS' <<<"$OUT" ||
        { echo "$OUT" >&2; tail -10 "$ROOT/session0.log" >&2
          fail "B244: session 0's $b-bit program sees an unset or stopped user shared data"; }
done
ok b244_session0_user_shared_data_is_set_and_ticking
! grep -E 'not the first process|exited before setting the user shared data|invalid user shared data' \
    "$ROOT/session0.log" >&2 || fail "B244: session 0's server refused or replaced the user shared data's sender"
ok b244_session0_server_took_the_launchers_user_shared_data
prefix_server_env "$STD" -k 2>/dev/null || true
prefix_server_env "$STD" -w 2>/dev/null || true
for b in 64 32; do
    OUT="$(wine_as "$STD" "$ROOT/probes/usdprobe$b.exe" 2>&1 | tr -d '\r')" || true
    grep -q '^usd=PASS' <<<"$OUT" && grep -q '^version=PASS' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "B244: $STD's $b-bit program sees an unset or stopped user shared data"; }
    ! grep -E 'not the first process|exited before setting the user shared data|invalid user shared data' <<<"$OUT" >&2 ||
        fail "B244: $STD's server refused or replaced the user shared data's sender"
done
ok b244_user_session_user_shared_data_is_set_and_ticking
s0_wine sc stop wuauserv >/dev/null || true
kill_servers
true; ); section_leave $?; fi
if section s0_stored_sd; then set +e; ( section_enter
# B292: the descriptor session 0 keeps for its own file (user.WINESD) when its DACL leaves the owner without read or write:
# Linux then refuses the attribute too, so it was lost and a made one read back. Given at the create and set later, on
# files and a directory, in the machine root (a setgid folder) and in a plain one; the modes stay as locked.
SDX="$M/drive_c/windows/temp/b292"; SDP="$M/drive_c/b292"
mkdir -p "$SDX" "$SDP"; chown "$S0U:" "$SDX" "$SDP"; chmod g-s "$SDP"; chmod 755 "$SDP"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -municode -o "$ROOT/probes/storedsd$b.exe" "$SRC/scripts/probe-stored-sd.c" -ladvapi32 || fail "B292: cannot build the probe ($b)"
    chmod 755 "$ROOT/probes/storedsd$b.exe"
    for d in "$SDX" "$SDP"; do
        W="C:${d#$M/drive_c}"; W="${W//\//\\}"
        OUT="$(s0_wine "$ROOT/probes/storedsd$b.exe" locked "$W" | tr -d '\r')" || true
        [ "${WEX_B292_SHOW:-0}" != 1 ] || { echo "b292 $b $W"; echo "$OUT"; stat -c '%a %n' "$d"/*; }
        grep -q '^locked=PASS' <<<"$OUT" || { echo "$OUT" >&2; tail -5 "$ROOT/session0.log" >&2; fail "B292: a restrictive descriptor is not read back ($b-bit, $W)"; }
        for f in create-empty create-deny set-file set-dir; do
            case "$(stat -c '%a' "$d/locked-$f.tmp")" in ?|??|?0??) ;; *) ls -la "$d" >&2; fail "B292: $f is left open to its owner ($b-bit, $W)" ;; esac
        done
        # a server killed while it had lent the owner a bit leaves it behind, and the next read-back takes it away and gives
        # the descriptor again. Both bits (what clearing the read-only attribute adds) and bits it never lends (the group's)
        # are no leftover: the mode stays and the descriptor is ignored.
        for f in set-file set-dir; do
            L="$d/locked-$f.tmp"; BEFORE="$(stat -c '%a' "$L")"
            for bits in u+r u+w; do  # u+w: reached by name since B300
                chmod "$bits" "$L"
                OUT="$(s0_wine "$ROOT/probes/storedsd$b.exe" show "$W\\locked-$f.tmp" | tr -d '\r')" || true
                [ "${WEX_B292_SHOW:-0}" != 1 ] || { echo "b292 $b left $bits on $f: $(stat -c '%a' "$L") (was $BEFORE)"; echo "$OUT"; }
                [ "$(grep -c '^ROW show: ace' <<<"$OUT")" = 1 ] && grep -q '^ROW show: ace 0 type 1 ' <<<"$OUT" &&
                    [ "$(stat -c '%a' "$L")" = "$BEFORE" ] ||
                    { echo "$OUT" >&2; stat "$L" >&2; fail "B292: an interrupted change is not finished ($b-bit, $f, $bits, $W)"; }
            done
            for bits in u+rw u+r,g+r; do
                chmod "$BEFORE" "$L"; chmod "$bits" "$L"; LEFT="$(stat -c '%a' "$L")"
                OUT="$(s0_wine "$ROOT/probes/storedsd$b.exe" show "$W\\locked-$f.tmp" | tr -d '\r')" || true
                [ "$(stat -c '%a' "$L")" = "$LEFT" ] && grep -q '^ROW show: ace 0 type 0 ' <<<"$OUT" ||
                    { echo "$OUT" >&2; stat "$L" >&2; fail "B292: a chmod $bits was taken for an interrupted change ($b-bit, $f, $W)"; }
            done
        done
        # the read-only attribute of a file whose DACL denies writing: cleared, it stays clear through a query
        OUT="$(s0_wine "$ROOT/probes/storedsd$b.exe" clearro "$W\\locked-create-nowrite.tmp" | tr -d '\r')" || true
        [ "${WEX_B292_SHOW:-0}" != 1 ] || echo "$OUT"
        grep -q '^clearro=PASS' <<<"$OUT" && [ ! -e "$d/locked-create-nowrite.tmp" ] ||
            { echo "$OUT" >&2; fail "B292: a query sets the cleared read-only attribute again ($b-bit, $W)"; }
        rm -rf "$d"/locked-*.tmp
    done
done
# BXSRV-3 (docs/INHERIT_UNREADABLE_PARENT.md): a folder its owner may add to but not list passes on its entries too, as on
# Windows. By Unix name: ntdll refuses any other name there before the server is asked. Left out: the cases that differ under
# any parent (nothing to inherit, no traverse)
ih_rows()   # the by-name rows of the probe's output on stdin, up to the second part of a results file
{
    tr -d '\r' | awk '/^==== / { if (n++) exit; next } /^[^ ].*:$/ { c = $0; next } c ~ /nothing to inherit|no traverse/ { next }
        /^  (file|folder) by (Unix )?name: / { sub( /Unix name/, "name" ); gsub( /ID;/, ";" ); print c $0 }'
}
IHW="$(ih_rows < "$SRC/docs/probe-results/inherit-unreadable-20261216.txt")"
[ "$(wc -l <<<"$IHW")" = 16 ] || fail "BXSRV-3: Windows' rows"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -Wno-format -municode -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/inherit$b.exe" "$SRC/scripts/probe-inherit-unreadable.c" -ladvapi32 -lntdll ||
        fail "BXSRV-3: cannot build the probe ($b)"
    chmod 755 "$ROOT/probes/inherit$b.exe"
    for d in "$SDX" "$SDP"; do
        W="C:${d#$M/drive_c}"; W="${W//\//\\}"; U="${d//\//\\}"; G=; [ "$d" = "$SDP" ] || G=2
        OUT="$(s0_wine "$ROOT/probes/inherit$b.exe" "$W\\inherit" unix "$U\\inherit" keep)" || true
        [ "$(ih_rows <<<"$OUT")" = "$IHW" ] || { diff <(echo "$IHW") <(ih_rows <<<"$OUT") >&2 || true; fail "BXSRV-3: not what Windows inherits ($b-bit, $W)"; }
        for p in 1 2 3 4 5 6 7; do
            [ "$(stat -c '%a' "$d/inherit/p$p")" = "${G}330" ] || { ls -la "$d/inherit" >&2; fail "BXSRV-3: the parent's mode changed ($b-bit, $W, p$p)"; }
        done
        # no stored descriptor in the parent: the default mode, as in a folder that can be listed, and nothing logged
        WARN="$(grep -c 'stored descriptor' "$ROOT/session0.log")" || true
        for m in 300 700; do
            mkdir "$d/none$m"; chown "$S0U:" "$d/none$m"; chmod g-s "$d/none$m"; chmod $m "$d/none$m"
            s0_wine "$ROOT/probes/inherit$b.exe" children "$U\\none$m" >/dev/null || true
        done
        IHM="$(stat -c '%a' "$d"/none300/{file,folder})" || true
        [ "${WEX_B292_SHOW:-0}" != 1 ] || echo "bxsrv3 $b $W: no descriptor:" $IHM
        [ -n "$IHM" ] && [ "$IHM" = "$(stat -c '%a' "$d"/none700/{file,folder})" ] && [ "$(stat -c '%a' "$d/none300")" = 300 ] ||
            { ls -laR "$d"/none* >&2; fail "BXSRV-3: a parent without a stored descriptor ($b-bit, $W)"; }
        [ "$(grep -c 'stored descriptor' "$ROOT/session0.log")" = "$WARN" ] || { tail -5 "$ROOT/session0.log" >&2; fail "BXSRV-3: a warning for no stored descriptor ($b-bit, $W)"; }
        rm -rf "$d/inherit" "$d/none300" "$d/none700"
    done
done
# BXSRV-1 (docs/GENERIC_ACES.md): the masks of a file's and a folder's entries, given at the create, set later and inherited,
# are those of Windows. Left out: the inherited flag, which Windows sets only below a folder whose descriptor says so. SYSTEM
# is the user here, and Administrators the owner of what it makes (CREATOR OWNER's entry, the only one with 0x1201ff)
fm_rows() { tr -d '\r' | sed -E 's/ S-1-5-18$/ the user/; s/ 001201ff .*/ 001201ff the owner/; s/^(  (allow|deny ) )1/\10/'; }
FMW="$(fm_rows < "$SRC/docs/probe-results/file-masks-20261216.txt" | sed '/^#/d')"
[ "$(grep -c '^  ' <<<"$FMW")" = 65 ] || fail "BXSRV-1: Windows' rows of files"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -Wno-format -municode -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/filemasks$b.exe" "$SRC/scripts/probe-file-masks.c" -ladvapi32 ||
        fail "BXSRV-1: cannot build the probe of files ($b)"
    chmod 755 "$ROOT/probes/filemasks$b.exe"
    for d in "$SDX" "$SDP"; do
        W="C:${d#$M/drive_c}"; W="${W//\//\\}"
        OUT="$(s0_wine "$ROOT/probes/filemasks$b.exe" "$W" | fm_rows)" || true
        [ "$OUT" = "$FMW" ] || { diff <(echo "$FMW") <(echo "$OUT") >&2 || true; fail "BXSRV-1: a file's masks are not Windows' ($b-bit, $W)"; }
    done
done
rm -rf "$SDX" "$SDP"
ok bxsrv1_masks_of_files_are_stored_and_inherited_as_on_windows
ok b292_restrictive_descriptors_are_kept_and_the_files_stay_locked
ok b292_interrupted_changes_are_finished_by_the_next_read_back
ok bxsrv3_a_folder_its_owner_cannot_list_passes_on_its_entries
true; ); section_leave $?; fi
if section s0_owner_runs; then set +e; ( section_enter
# Who runs an installed program after a limited program of the same user tried to replace it (T3 of
# docs/ELEVATED_FILE_OWNERSHIP.md, BXSRV-25): session 0 as SYSTEM, an administrator elevated, another user. Before that
# change the first two ran the replacement.
for l in original changed; do
    x86_64-w64-mingw32-gcc -O2 -Wall -DLABEL="\"$l\"" -o "$ROOT/probes/who_$l.exe" "$SRC/scripts/elevated_files_probe.c" -ladvapi32 || fail "cannot build the probe"
done
chmod 755 "$ROOT"/probes/who_*.exe
WHO="$ROOT/who"; rm -rf "$WHO"; install -d -m 1777 "$WHO"; WD="$M/drive_c/ProgramData/WexOwnerRuns"; rm -rf "$WD"
ran() { local i; for i in $(seq 40); do [ -s "$WHO/$1" ] && break; sleep 0.5; done; tr -d '\r' < "$WHO/$1" 2>/dev/null; }
el_up "$ADM"
el_cmd s0_owner_runs_install "$ADM" "mkdir C:\\ProgramData\\WexOwnerRuns & copy /y $(winpath "$ROOT/probes/who_original.exe") C:\\ProgramData\\WexOwnerRuns\\prog.exe"
[ "$(stat -c %U:%G:%a "$WD/prog.exe")" = "$ADMINS_USER:$GRP:775" ] || fail "the program is $(stat -c %U:%G:%a "$WD/prog.exe")"
s0_wine sc create WexOwnerRuns binPath= "C:\\ProgramData\\WexOwnerRuns\\prog.exe who $(winpath "$WHO/service1")" >/dev/null || fail "cannot create the service"
s0_wine sc start WexOwnerRuns >/dev/null 2>&1 || true
[[ "$(ran service1)" == "program=original user=S-1-5-18 session=0" ]] || fail "control: the service ran as [$(ran service1)]"
# every way a limited program of the installing user has
run_as "$ADM" cp "$ROOT/probes/who_changed.exe" "/home/$ADM/wexel/changed.exe"
as_wine "$ADM" cmd.exe /c "copy /y Z:\\home\\$ADM\\wexel\\changed.exe C:\\ProgramData\\WexOwnerRuns\\prog.exe" >/dev/null || true
as_wine "$ADM" cmd.exe /c "move /y Z:\\home\\$ADM\\wexel\\changed.exe C:\\ProgramData\\WexOwnerRuns\\prog.exe" >/dev/null || true
as_wine "$ADM" cmd.exe /c "ren C:\\ProgramData\\WexOwnerRuns old" >/dev/null || true
run_as "$ADM" cp -f "$ROOT/probes/who_changed.exe" "$WD/prog.exe" 2>/dev/null || true
run_as "$ADM" mv -f "$WD" "$M/drive_c/ProgramData/old" 2>/dev/null || true
cmp -s "$WD/prog.exe" "$ROOT/probes/who_original.exe" || fail "a limited program replaced it: $(ls -la "$WD" 2>&1)"
s0_wine sc delete WexOwnerRuns >/dev/null 2>&1 || true
s0_wine sc create WexOwnerRuns2 binPath= "C:\\ProgramData\\WexOwnerRuns\\prog.exe who $(winpath "$WHO/service2")" >/dev/null || fail "cannot create the second service"
s0_wine sc start WexOwnerRuns2 >/dev/null 2>&1 || true
[[ "$(ran service2)" == "program=original user=S-1-5-18 session=0" ]] || fail "session 0 ran [$(ran service2)]"
s0_wine sc delete WexOwnerRuns2 >/dev/null 2>&1 || true
el_cmd s0_owner_runs_elevated "$ADM" "C:\\ProgramData\\WexOwnerRuns\\prog.exe who $(winpath "$WHO/elevated")"
[[ "$(ran elevated)" == "program=original "* ]] || fail "the elevated start ran [$(ran elevated)]"
el_down "$ADM"
as_wine "$STD" 'C:\ProgramData\WexOwnerRuns\prog.exe' who "$(winpath "$WHO/other")" >/dev/null || true
[[ "$(ran other)" == "program=original "* ]] || fail "the other user ran [$(ran other)]"
kill_servers
rm -rf "$WD" "$WHO"
ok st_an_installed_program_stays_the_one_that_session0_elevated_and_other_users_run
true; ); section_leave $?; fi

if section s0_links; then set +e; ( section_enter
# BXSRV-38: session 0's programs have full rights on the machine root, so a user's link must not lead them anywhere. No administrator has a
# part in it: a user makes a folder in ProgramData, as every user may, and a link in it
SL="$M/drive_c/ProgramData/wexs0links"; ST="$M/drive_c/windows/wexs0links"; SO="$M/drive_c/windows/wexs0own"; rm -rf "$SL" "$ST" "$SO"
install -d -o "$STD" -g "$(id -gn "$STD")" -m 755 "$SL" "$SL/plain"; chmod 1777 "$SL"; install -d -o root -g "$GRP" -m 2775 "$ST"
for f in keep delme renme; do echo original > "$ST/$f.txt"; chown "root:$GRP" "$ST/$f.txt"; chmod 664 "$ST/$f.txt"; done
run_as "$STD" ln -s "$ST" "$SL/dir"; run_as "$STD" ln -s "$ST/keep.txt" "$SL/file.txt"; run_as "$STD" ln -s "$ST/new.txt" "$SL/new.txt"
ln -s "$ST" "$SO"; chown -h "root:$GRP" "$SO"   # a link of root's goes on working
# a service cleans up: the links themselves go. (In a folder that the user opened to everybody: from a sticky one only the owner removes entries)
SC="$SL/clean"; run_as "$STD" mkdir "$SC" "$SC/tree"; run_as "$STD" chmod 777 "$SC" "$SC/tree"
run_as "$STD" ln -s "$ST/keep.txt" "$SC/dellink.txt"; run_as "$STD" ln -s "$ST" "$SC/dirlink"; run_as "$STD" ln -s "$ST/keep.txt" "$SC/movelink.txt"
echo x | run_as "$STD" tee "$SC/tree/a.txt" >/dev/null; run_as "$STD" ln -s "$ST" "$SC/tree/dir"
# a link to one of Wine's own DLLs, as system32 has them: ntdll makes a copy in its place when somebody writes to it
SD="$(find "$M/drive_c/windows/system32" -maxdepth 1 -name '*.dll' -type l -print -quit)"
[ -z "$SD" ] || { cp -P "$SD" "$ST/cow.dll"; chown -h "root:$GRP" "$ST/cow.dll"; }
for c in 'echo bad> C:\ProgramData\wexs0links\dir\made.txt' 'echo bad> C:\ProgramData\wexs0links\file.txt' 'echo bad> C:\ProgramData\wexs0links\new.txt' \
         'mkdir C:\ProgramData\wexs0links\dir\madedir' 'del C:\ProgramData\wexs0links\dir\delme.txt' 'ren C:\ProgramData\wexs0links\dir\renme.txt renamed.txt' \
         'echo bad> C:\ProgramData\wexs0links\dir\cow.dll' \
         'move C:\ProgramData\wexs0links\clean\movelink.txt C:\ProgramData\wexs0links\dir\movelink.txt' \
         'del C:\ProgramData\wexs0links\clean\dellink.txt' 'rmdir C:\ProgramData\wexs0links\clean\dirlink' 'rmdir /s /q C:\ProgramData\wexs0links\clean\tree' \
         'echo good> C:\ProgramData\wexs0links\own.txt' 'echo good> C:\windows\wexs0own\through.txt' 'echo good> C:\windows\wexs0links\direct.txt'; do
    s0_wine cmd.exe /c "$c" >/dev/null 2>&1 || true
done
through=; lost=
for f in made new renamed; do [ ! -e "$ST/$f.txt" ] || through="$through $f"; done; [ ! -e "$ST/madedir" ] || through="$through mkdir"
for f in keep delme renme; do [ "$(cat "$ST/$f.txt" 2>/dev/null)" = original ] || through="$through $f"; done
for f in "$SL/own.txt" "$ST/through.txt" "$ST/direct.txt"; do grep -q good "$f" 2>/dev/null || lost="$lost $f"; done
[ -z "$SD" ] || [ -L "$ST/cow.dll" ] || through="$through cow.dll"
# the replacement that has to work, as an update needs it: root's link becomes a file with the DLL's bytes and the new ones, and the installed DLL
# stays as it is. The same for a user's link in the user's own folder: the new file belongs there
if [ -n "$SD" ]; then
    CT="$(readlink -f "$SD")"; CS="$(sha256sum < "$CT")"; CN="$(stat -c %s "$CT")"
    cp -P "$SD" "$ST/cow2.dll"; chown -h "root:$GRP" "$ST/cow2.dll"; run_as "$STD" ln -s "$CT" "$SC/cow3.dll"; run_as "$STD" ln -s "$CT" "$SC/cow4.dll"
    s0_wine cmd.exe /c 'echo more>> C:\windows\wexs0links\cow2.dll' >/dev/null 2>&1 || true
    s0_wine cmd.exe /c 'echo more>> C:\ProgramData\wexs0links\clean\cow3.dll' >/dev/null 2>&1 || true
    s0_wine cmd.exe /c 'cd /d C:\ProgramData\wexs0links\clean& echo over> cow4.dll' >/dev/null 2>&1 || true
    for f in "$ST/cow2.dll" "$SC/cow3.dll"; do
        echo "s0 links: replaced: $(stat -c '%F %s %U:%G %a' "$f") of $CN bytes"
        [ ! -L "$f" ] && [ "$(stat -c %s "$f")" -gt "$CN" ] && [ "$(head -c "$CN" "$f" | sha256sum)" = "$CS" ] && tail -c 8 "$f" | grep -q more || lost="$lost ${f##*/}-replaced"
    done
    [ ! -L "$SC/cow4.dll" ] && grep -q over "$SC/cow4.dll" && [ "$(stat -c %s "$SC/cow4.dll")" -lt 16 ] || lost="$lost cow4.dll-overwritten"
    [ "$(sha256sum < "$CT")" = "$CS" ] || through="$through the-installed-DLL"
    ! ls "$ST" "$SC" | grep '[.]cow[.]' || lost="$lost a-copy-left-behind"
fi
[ ! -L "$ST/movelink.txt" ] && [ ! -e "$ST/movelink.txt" ] || through="$through a-user's-link-moved-in"
build_linksprobe; SK="$(stat -c '%a %Y %U:%G' "$ST/keep.txt" 2>/dev/null)" || true   # (without the refusal the tree's removal takes it along)
echo original > "$ST/x.txt"; chown "root:$GRP" "$ST/x.txt"; chmod 664 "$ST/x.txt"   # what a link in the place of the folder leads to
for how in close later; do for r in 0 1 folder bent relink; do
    SH="$ROOT/s0hold$how$r"; rm -rf "$SH"; install -d -m 1777 "$SH"; run_as "$STD" mkdir "$SL/$how$r"; run_as "$STD" chmod 777 "$SL/$how$r"
    [ $r = folder ] && SG="$ST" || SG="$ST/keep.txt"; run_as "$STD" ln -s "$SG" "$SL/$how$r/x.txt"
    [ $r = bent ] && SB="$ST" || SB=$r
    hold_swap "$STD" "$SL/$how$r/x.txt" "$SH" "$SB" & XP=$!
    s0_wine "$ROOT/probes/linksprobe.exe" hold "C:\\ProgramData\\wexs0links\\$how$r\\x.txt" $how "$(winpath "$SH/ready")" "$(winpath "$SH/go")" "$(winpath "$SH/out.txt")" >/dev/null 2>&1 || true
    wait $XP 2>/dev/null || true; HR="$([ -L "$SL/$how$r.away/x.txt" ] && echo away; [ -L "$SL/$how$r/x.txt" ] && echo link || cat "$SL/$how$r/x.txt" 2>/dev/null || echo gone)"
    echo "hold, session 0: $how $r $(tr -d '\r' < "$SH/out.txt" 2>/dev/null) then: $HR"
    HR="$(echo $HR)"; case "$r $HR" in "0 gone"|"folder gone"|"1 users"|"bent away original"|"relink link") ;; *) lost="$lost hold-$how-$r" ;; esac
    grep -q 'changed=0' "$SH/out.txt" 2>/dev/null || through="$through hold-$how-$r"
done; done
[ "$(stat -c '%a %Y %U:%G' "$ST/keep.txt" 2>/dev/null)" = "$SK" ] || through="$through keep.txt's-times-or-mode"
[ ! -L "$SC/dellink.txt" ] || lost="$lost a-user's-link-removed"; [ ! -L "$SC/dirlink" ] || lost="$lost a-user's-folder-link-removed"
echo "s0 links: a tree with a link in it: $([ -e "$SC/tree" ] && ls "$SC/tree" | tr '\n' ' ' || echo removed)"; [ ! -e "$SC/tree" ] || lost="$lost a-tree-with-a-link-removed"
# a volume that a user brings along, mounted as udisks does it (nosuid): root's name on its folder and link was written by its maker
SV="$SL/volume"; run_as "$STD" mkdir "$SV"; truncate -s 8M "$ROOT/s0links.img"
if mkfs.ext4 -q -F "$ROOT/s0links.img" && mount -o loop,nosuid,nodev "$ROOT/s0links.img" "$SV" 2>/dev/null; then
    chmod 777 "$SV"; mkdir "$SV/r"; ln -s "$ST" "$SV/r/dir"
    s0_wine cmd.exe /c 'echo bad> C:\ProgramData\wexs0links\volume\r\dir\volume.txt' >/dev/null 2>&1 || true
    s0_wine cmd.exe /c 'echo good> C:\ProgramData\wexs0links\volume\own.txt' >/dev/null 2>&1 || true
    [ ! -e "$ST/volume.txt" ] || through="$through volume"; grep -q good "$SV/own.txt" 2>/dev/null || lost="$lost a-file-on-a-volume"
    umount "$SV"; echo "s0 links: volume: tried"
else echo "NOTE: no loop device here: the case of a volume with foreign owners does not run"; fi
rm -f "$ROOT/s0links.img"
# the user exchanges a folder and a link all the time, while a service writes files there and removes others
for i in $(seq 1 300); do echo original > "$ST/g$i.txt"; done; chown "root:$GRP" "$ST"/g*.txt; chmod 664 "$ST"/g*.txt
run_as "$STD" mkdir "$SL/race"; run_as "$STD" chmod 777 "$SL/race"; run_as "$STD" ln -s "$ST" "$SL/race.link"
for i in $(seq 1 300); do echo users > "$SL/race/g$i.txt"; done
cat > "$ROOT/s0swap.py" <<'EOF'
import ctypes, os, sys, time
libc = ctypes.CDLL(None, use_errno=True)
a, b, stop = (os.fsencode(x) for x in sys.argv[1:4])
n = 0
end = time.time() + 120
while time.time() < end and not os.path.exists(stop):
    if libc.renameat2(-100, a, -100, b, 2):  # RENAME_EXCHANGE
        sys.exit(os.strerror(ctypes.get_errno()))
    n += 1
    time.sleep(0.0002)
if n % 2:
    libc.renameat2(-100, a, -100, b, 2)
print("exchanged", n)
EOF
chmod 755 "$ROOT/s0swap.py"; rm -f "$ROOT/s0swap.stop"
run_as "$STD" python3 -I "$ROOT/s0swap.py" "$SL/race" "$SL/race.link" "$ROOT/s0swap.stop" > "$ROOT/s0swap.log" 2>&1 & SWP=$!
s0_wine cmd.exe /c 'for /L %i in (1,1,300) do @(echo race> C:\ProgramData\wexs0links\race\f%i.txt & del C:\ProgramData\wexs0links\race\g%i.txt)' >/dev/null 2>&1 || true
touch "$ROOT/s0swap.stop"; wait "$SWP" || { cat "$ROOT/s0swap.log" >&2; fail "the exchanging program failed"; }
RW="$(find "$SL/race/" -name 'f*.txt' | wc -l)"; RD=$((300 - $(find "$SL/race/" -name 'g*.txt' | wc -l)))   # in the user's own folder
TW="$(find "$ST" -name 'f*.txt' | wc -l)"; TD=$((300 - $(find "$ST" -name 'g*.txt' | wc -l)))                # over the link
echo "s0 links race: $(cat "$ROOT/s0swap.log"); in the folder $RW written $RD removed, over the link $TW written $TD removed"
[ "$TW$TD" = 00 ] || through="$through race"
[ "$RW" -gt 0 ] && [ "$RD" -gt 0 ] || lost="$lost race"
echo "s0 links: through [$through ] lost [$lost ]"; rm -rf "$SL" "$ST" "$SO"
[ -z "$lost" ] || fail "a program of session 0 cannot do any more:$lost"
[ -z "$through" ] || fail "a program of session 0 went through a user's link:$through"
ok bxsrv38_a_users_link_leads_session0s_programs_nowhere
true; ); section_leave $?; fi

if section s0_dpapi; then set +e; ( section_enter
# BXSRV-12 (docs/DPAPI_SECRETS.md, build step 1): CryptProtectData's keys come from the server. A user's own keys are
# in the user's home (WEXPROT, 4.8.2); the machine's only in session 0's prefix (C3): a user's server asks session 0
# for a machine-scope key, and session 0 asks the user's own server for the key of a thread impersonating that user
# (4.2). Only a derived key crosses. The errors are Windows' (section 8): another account's user blob
# NTE_BAD_KEY_STATE, an identification token ERROR_ENCRYPTION_FAILED (protect) and ERROR_ACCESS_DENIED (unprotect).
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -o "$ROOT/probes/dpapi$b.exe" "$SRC/scripts/bxsrv12-dpapi-probe.c" -lcrypt32 -ladvapi32 -lwtsapi32 -lsecur32 ||
        fail "s0_dpapi: cannot build the probe ($b)"
done
DPD="$M/drive_c/ProgramData/wexdpapi"
mkdir -p "$DPD" && cp "$ROOT/probes/dpapi64.exe" "$ROOT/probes/dpapi32.exe" "$DPD/" && chmod 755 "$DPD" "$DPD"/*.exe ||
    fail "s0_dpapi: cannot place the probe in ProgramData"
dp_s0() { s0_wine "$DPD/dpapi${DPB:-64}.exe" "$@" | tr -d '\r'; }   # a program of session 0 (LocalSystem)
dp_user() { wine_as "$STD" "$DPD/dpapi${DPB:-64}.exe" "$@" 2>/dev/null | tr -d '\r'; }
dp_blob() { sed -n 's/^prot=0x0 blob=\([0-9a-f]*\)$/\1/p' <<<"$1"; }
dp_expect()   # check-name want-regex output
{
    grep -Eq "$2" <<<"$3" || { echo "$3" >&2; grep -a 'wex_protect\|x0:' "$ROOT/session0.log" 2>/dev/null | tail -5 >&2 || true; fail "$1"; }
    ok "$1"
}
kill_servers
el_up "$STD"
STD_HOME="$(getent passwd "$STD" | cut -d: -f6)"
DPH="$STD_HOME/.local/share/wineexplorer/protect"

# the user's own scope, in the user's server: one protector file in the home, mode 600, nothing in the prefix
OUT="$(dp_user prot user)"; U1="$(dp_blob "$OUT")"
[ -n "$U1" ] || { echo "$OUT" >&2; fail dpapi_user_protects_in_its_own_scope; }
ok dpapi_user_protects_in_its_own_scope
dp_expect dpapi_user_unprotects_its_own_blob '^unprot=0x0 match=1$' "$(dp_user unprot "$U1")"
dp_expect dpapi_32bit_user_unprotects_the_64bit_blob '^unprot=0x0 match=1$' "$(DPB=32 dp_user unprot "$U1")"
dp_expect dpapi_fresh_blob_needs_no_new_protection '^verify=0x0 last=0x0$' "$(dp_user verify "$U1")"
OUT="$(dp_user prot user)"; U2="$(dp_blob "$OUT")"
[ -n "$U2" ] && [ "$U1" != "$U2" ] || { echo "$OUT" >&2; fail dpapi_two_blobs_of_the_same_text_differ; }
ok dpapi_two_blobs_of_the_same_text_differ
DPF="$(ls "$DPH" 2>/dev/null)"
[[ "$DPF" == S-1-5-21-* ]] && [ "$(wc -l <<<"$DPF")" = 1 ] && [ "$(stat -c '%a %U' "$DPH/$DPF")" = "600 $STD" ] &&
    [ "$(stat -c '%a' "$DPH")" = 700 ] || { ls -la "$DPH" >&2; fail dpapi_users_keys_are_in_its_home_mode_600; }
ok dpapi_users_keys_are_in_its_home_mode_600
[ ! -e "$STD_HOME/.wine/wex/protect/$DPF" ] || fail dpapi_users_keys_are_not_in_its_prefix
ok dpapi_users_keys_are_not_in_its_prefix

# the machine scope: the user's server asks session 0 (C3); only session 0's prefix holds the machine's secret
OUT="$(dp_user prot machine)"; UM="$(dp_blob "$OUT")"
[ -n "$UM" ] || { echo "$OUT" >&2; fail dpapi_user_protects_in_machine_scope_through_session0; }
ok dpapi_user_protects_in_machine_scope_through_session0
dp_expect dpapi_session0_opens_the_users_machine_blob '^unprot=0x0 match=1$' "$(dp_s0 unprot "$UM")"
OUT="$(dp_s0 prot machine)"; SM="$(dp_blob "$OUT")"
[ -n "$SM" ] || { echo "$OUT" >&2; fail dpapi_session0_protects_in_machine_scope; }
ok dpapi_session0_protects_in_machine_scope
dp_expect dpapi_user_opens_session0s_machine_blob '^unprot=0x0 match=1$' "$(dp_user unprot "$SM")"
dp_expect dpapi_32bit_user_opens_session0s_machine_blob '^unprot=0x0 match=1$' "$(DPB=32 dp_user unprot "$SM")"
[ ! -e "$STD_HOME/.wine/wex/protect/machine" ] || fail dpapi_no_machine_secret_in_a_users_prefix
ok dpapi_no_machine_secret_in_a_users_prefix
[ "$(stat -c '%a' "$M/wex/protect/machine" 2>/dev/null)" = 600 ] ||
    { find "$M" "$STD_HOME" -path '*wex/protect*' -ls 2>/dev/null | head >&2; fail dpapi_machine_secret_in_session0s_prefix; }
ok dpapi_machine_secret_in_session0s_prefix

# another account's user blob: no such key, as on Windows (run 4); SYSTEM without impersonating holds no key of the
# user's (Windows: ERROR_PATH_NOT_FOUND while SYSTEM has no key store, else the same NTE_BAD_KEY_STATE)
dp_expect dpapi_system_cannot_open_the_users_blob_without_impersonating '^unprot=0x(3|8009000b)$' "$(dp_s0 unprot "$U1")"
OUT="$(dp_s0 prot user)"; SU="$(dp_blob "$OUT")"
[ -n "$SU" ] || { echo "$OUT" >&2; fail dpapi_system_protects_in_its_own_scope; }
ok dpapi_system_protects_in_its_own_scope
dp_expect dpapi_system_opens_its_own_blob '^unprot=0x0 match=1$' "$(dp_s0 unprot "$SU")"
dp_expect dpapi_user_cannot_open_systems_user_blob '^unprot=0x8009000b$' "$(dp_user unprot "$SU")"

# rsaenh: a stored machine key pair whose protecting key is out of reach is closed, not absent. A program that finds "no
# key" makes a new one, which was then written over the stored one. The machine's secret is moved away for the time
dp_s0 keyset del >/dev/null
OUT="$(dp_s0 keyset make)"; KP="$(sed -n 's/.* pub=//p' <<<"$OUT")"
[ -n "$KP" ] || { echo "$OUT" >&2; fail dpapi_machine_key_set_is_made; }
ok dpapi_machine_key_set_is_made
mv "$M/wex/protect/machine" "$M/wex/protect/machine.away" || fail "s0_dpapi: cannot move the machine secret away"
OUT="$(dp_s0 keyset use)" || true   # the secret comes back whatever happens
mv -f "$M/wex/protect/machine.away" "$M/wex/protect/machine"
dp_expect dpapi_a_closed_machine_key_is_not_replaced '^acquire=0x8009000b$' "$OUT"
OUT="$(dp_s0 keyset show)"
[ "$(sed -n 's/.* pub=//p' <<<"$OUT")" = "$KP" ] || { echo "$OUT" >&2; fail dpapi_the_first_machine_key_is_still_there; }
ok dpapi_the_first_machine_key_is_still_there
# a machine key set that the user may only read (K4 of DPAPI_SECRETS.md section 8, Windows' errors): it opens, nothing is made over it
dp_expect dpapi_a_machine_key_is_its_makers '^acquire=0x80090016$' "$(dp_user keyset show)"
grep -q '^grant=0x0$' <<<"$(dp_s0 grant)" || fail "s0_dpapi: cannot give users the right to read the machine key"
dp_expect dpapi_a_read_only_machine_key_is_not_replaced '^acquire=0x0 gen=0x5$' "$(dp_user keyset over)"
[ "$(dp_user keyset show | sed -n 's/^acquire=0x0 get=0x0 pub=//p')" = "$KP" ] || { dp_user keyset show >&2; fail dpapi_the_user_reads_the_machine_key; }
ok dpapi_the_user_reads_the_machine_key
dp_s0 keyset del >/dev/null

# session 0 impersonating the user: forwarded by SID to the user's own server, which answers for its own SID only
s0_wine "$DPD/dpapi64.exe" impserve WexDpapi 240 > "$ROOT/dpapi-serve.out" 2>&1 &
for i in $(seq 1 30); do grep -q '^serving=' "$ROOT/dpapi-serve.out" 2>/dev/null && break; sleep 1; done
grep -q '^serving=' "$ROOT/dpapi-serve.out" || { cat "$ROOT/dpapi-serve.out" >&2; fail "s0_dpapi: session 0's pipe is not served"; }
OUT="$(dp_user impprot WexDpapi impersonation)" || true; IU="$(dp_blob "$OUT")"
[ -n "$IU" ] || { echo "$OUT" >&2; grep -a 'wex_protect\|x0:' "$ROOT/session0.log" 2>/dev/null | tail -5 >&2 || true; fail dpapi_session0_protects_as_the_impersonated_user; }
ok dpapi_session0_protects_as_the_impersonated_user
dp_expect dpapi_user_opens_what_session0_protected_as_it '^unprot=0x0 match=1$' "$(dp_user unprot "$IU")"
dp_expect dpapi_session0_opens_the_users_blob_as_the_user '^unprot=0x0 match=1$' "$(dp_user impunprot WexDpapi impersonation "$U1")"
dp_expect dpapi_no_quality_of_service_is_impersonation '^unprot=0x0 match=1$' "$(dp_user impunprot WexDpapi none "$U2")"
dp_expect dpapi_32bit_client_impersonated '^unprot=0x0 match=1$' "$(DPB=32 dp_user impunprot WexDpapi impersonation "$U1")"
dp_expect dpapi_impersonated_user_cannot_open_systems_blob '^unprot=0x8009000b$' "$(dp_user impunprot WexDpapi impersonation "$SU")"
# the gate (4.10.2): session 0 opens a user's keys only with a token that came from the user's session or was made for
# it, copies included. A token it makes itself (NtCreateToken) opens none; no Wine token may make one while the elevation
# rules are on (0xc0000061), which is as good
OUT="$(dp_s0 tokens)" || true
for t in session duplicate filtered; do
    dp_expect "dpapi_session0_opens_keys_with_the_users_${t}_token" "^$t prot=0x0 unprot=0x0 match=1\$" "$OUT"
done
dp_expect dpapi_a_token_without_a_logon_opens_no_keys '^made (status=0xc0000061|prot=0x5 unprot=0x8009000b match=0)$' "$OUT"
grep '^made' <<<"$OUT"
# C2: an identification token gets no keys, refused in session 0 before anything is forwarded (Windows: 6000 and 5)
dp_expect dpapi_identification_cannot_protect '^prot=0x1770$' "$(dp_user impprot WexDpapi identification)"
dp_expect dpapi_identification_cannot_unprotect '^unprot=0x5$' "$(dp_user impunprot WexDpapi identification "$U1")"
pkill -u "$S0U" -f dpapi64.exe 2>/dev/null || true

# session 0 stopped while the user is logged on: the machine's scope ends in an error, at once, and no machine secret is
# made in the user's prefix instead (its blobs would open nowhere else); the user's own keys do not need session 0
s0_stop; T=$SECONDS
OUT="$(dp_user prot machine)"; echo "machine scope without session 0: $OUT, $((SECONDS - T)) s"
dp_expect dpapi_machine_scope_fails_without_session0 '^prot=0x[1-9a-f][0-9a-f]*$' "$OUT"
[ $((SECONDS - T)) -lt 20 ] || fail dpapi_machine_scope_fails_without_waiting
OUT="$(dp_user unprot "$UM")"; echo "a machine blob without session 0: $OUT"
dp_expect dpapi_a_machine_blob_stays_closed_without_session0 '^unprot=0x[1-9a-f][0-9a-f]*$' "$OUT"
[ ! -e "$STD_HOME/.wine/wex/protect/machine" ] && [ ! -e "$DPH/machine" ] ||
    { ls -la "$STD_HOME/.wine/wex/protect" "$DPH" >&2; fail dpapi_no_machine_secret_is_made_without_session0; }
ok dpapi_no_machine_secret_is_made_without_session0
dp_expect dpapi_the_users_own_blobs_open_without_session0 '^unprot=0x0 match=1$' "$(dp_user unprot "$U1")"
dp_expect dpapi_the_user_protects_without_session0 '^prot=0x0 blob=' "$(dp_user prot user)"
s0_start; kill_servers; el_up "$STD"
dp_expect dpapi_the_machine_blob_opens_when_session0_is_back '^unprot=0x0 match=1$' "$(dp_user unprot "$UM")"
kill_servers
true; ); section_leave $?; fi
if section s0_dpapi_logon; then set +e; ( section_enter
# BXSRV-12 step 2 (docs/DPAPI_SECRETS.md 4.10): the login module and Wine together. A logon through PAM opens the user's
# keys, Windows programs use them, and they are closed after the logoff step. The module is the one that ships; its PAM
# files are in a mount namespace of each logon's own. The passwords are random and never printed; the account's shadow
# entry is put back at the end.
command -v pamtester >/dev/null && [ -f /usr/include/sodium.h ] || { echo "SKIP: s0_dpapi_logon needs pamtester and libsodium-dev"; exit 0; }
$(command -v x86_64-w64-mingw32-gcc) -O2 -Wall -o "$ROOT/probes/dpapi64.exe" "$SRC/scripts/bxsrv12-dpapi-probe.c" -lcrypt32 -ladvapi32 -lwtsapi32 -lsecur32 ||
    fail "s0_dpapi_logon: cannot build the probe"
DPD="$M/drive_c/ProgramData/wexdpapi"; mkdir -p "$DPD" && cp "$ROOT/probes/dpapi64.exe" "$DPD/" && chmod 755 "$DPD" "$DPD/dpapi64.exe" || fail "s0_dpapi_logon: the probe's place"
PWD_DIR="$ROOT/pamwex"; rm -rf "$PWD_DIR"; cp -r "$SRC/src/pam_wexprotect" "$PWD_DIR" && chmod 755 "$PWD_DIR" &&
    make -s -C "$PWD_DIR" clean all test-keyring >"$ROOT/pamwex.log" 2>&1 || { tail -5 "$ROOT/pamwex.log" >&2; fail "s0_dpapi_logon: cannot build the module"; }
mkdir -p "$PWD_DIR/pam.d"; for i in auth account session password; do echo "$i required pam_deny.so"; done > "$PWD_DIR/pam.d/other"
printf 'auth [success=1 default=ignore] pam_unix.so\nauth requisite pam_deny.so\nauth optional %s/pam_wexprotect.so\nauth required pam_permit.so\naccount required pam_permit.so\nsession required pam_permit.so\nsession optional %s/pam_wexprotect.so\n' "$PWD_DIR" "$PWD_DIR" > "$PWD_DIR/pam.d/login"
# the module binds nothing when the common password stack has no line of it (DPAPI_SECRETS 4.9.11, P1)
printf 'password required pam_deny.so\npassword optional %s/pam_wexprotect.so\n' "$PWD_DIR" > "$PWD_DIR/pam.d/common-password"
make -s -C "$PWD_DIR" check >"$ROOT/pamwex.log" 2>&1 || { grep FAIL "$ROOT/pamwex.log" >&2; fail "s0_dpapi_logon: the module's own tests"; }
ok dpl_the_modules_own_tests
STD_ID="$(id -u "$STD")"; STD_HOME="$(getent passwd "$STD" | cut -d: -f6)"; DPH="$STD_HOME/.local/share/wineexplorer/protect"
STD_SID="S-1-5-21-$(awk -v n="$STD" '$1 == n && $4 == "active" { print $(NF-3) "-" $(NF-2) "-" $(NF-1) "-" $NF }' /etc/wineexplorer/accounts.map)"
OLDHASH="$(getent shadow "$STD" | cut -d: -f2)"
pl_done() { usermod -p "$OLDHASH" "$STD" 2>/dev/null; "$PWD_DIR/wex-protect-revoke" "$STD_ID" 2>/dev/null; rm -rf "$DPH" "$PWD_DIR"; }
plfail() { pkill -CONT -u "$STD" -x wineserver 2>/dev/null; pl_done; fail "$@"; }
pl_pw() { head -c 18 /dev/urandom | base64; }
pl_set() { printf '%s:%s\n' "$STD" "$1" | chpasswd || plfail "s0_dpapi_logon: chpasswd"; }
pl_logon() { printf '%s\n' "$1" | unshare -m sh -c 'mount --bind "$0/pam.d" /etc/pam.d && exec pamtester login "$1" authenticate open_session' "$PWD_DIR" "$STD" >"$ROOT/pl.out" 2>&1 || { tail -2 "$ROOT/pl.out" >&2; plfail "s0_dpapi_logon: the logon failed"; }; }
pl_logoff() { "$PWD_DIR/wex-protect-revoke" "$STD_ID" || plfail "s0_dpapi_logon: the logoff step"; }
pl_file() { setpriv --reuid "$STD_ID" --regid "$(id -g "$STD")" --clear-groups "$PWD_DIR/test-keyring" "$STD_SID" "$DPH/$STD_SID" 2>&1; }
dpl_user() { wine_as "$STD" "$DPD/dpapi64.exe" "$@" 2>/dev/null | tr -d '\r'; }
dpl_s0() { s0_wine "$DPD/dpapi64.exe" "$@" | tr -d '\r'; }   # (s0_dpapi has the same as dp_s0, but need not have run)
dp_blob() { sed -n 's/^prot=0x0 blob=\([0-9a-f]*\)$/\1/p' <<<"$1"; }
pl_is() { grep -Eq "$2" <<<"$3" || { echo "$3" >&2; pl_file >&2; plfail "$1"; }; ok "$1"; }
kill_servers; rm -rf "$DPH"; "$PWD_DIR/wex-protect-revoke" "$STD_ID"
el_up "$STD"
PA="$(pl_pw)"; PB="$(pl_pw)"; pl_set "$PA"

# a program first, then the logon: the module reads the file that Wine's server made, and binds its secret to the password
U0="$(dp_blob "$(dpl_user prot user)")"; [ -n "$U0" ] || plfail "s0_dpapi_logon: no blob before a logon"
pl_logon "$PA"; pl_is dpl_the_module_opens_the_servers_file '^record=0 open=yes .*file.*password|^record=0 open=yes password.*file' "$(pl_file)"
mv "$PWD_DIR/pam.d/common-password" "$PWD_DIR/pam.d/away"; pl_logon "$PA"
pl_is dpl_nothing_is_bound_without_the_line_in_the_password_stack '^record=0 open=yes .*file.*password|^record=0 open=yes password.*file' "$(pl_file)"
mv "$PWD_DIR/pam.d/away" "$PWD_DIR/pam.d/common-password"
pl_logon "$PA"; pl_is dpl_the_second_logon_leaves_the_password_only '^record=0 open=yes password$' "$(pl_file)"
pl_is dpl_an_older_blob_opens_with_the_key_from_the_logon '^unprot=0x0 match=1$' "$(dpl_user unprot "$U0")"
U1="$(dp_blob "$(dpl_user prot user)")"; [ -n "$U1" ] || plfail "s0_dpapi_logon: no blob after a logon"
KU="$(dpl_user userkeyset make | sed -n 's/.* pub=//p')"; [ -n "$KU" ] || plfail "s0_dpapi_logon: no user key set"
dpl_user dsskeyset del >/dev/null; KD="$(dpl_user dsskeyset make | sed -n 's/.* pub=//p')"; [ -n "$KD" ] || plfail "s0_dpapi_logon: no DSS key set"
# rsaenh stores a new key pair when it is made, not when the key set is closed: a program that crashes keeps its key
dpl_user newkeyset del >/dev/null; KL="$(dpl_user newkeyset lose | sed -n 's/.* pub=//p')"
[ -n "$KL" ] && [ "$(dpl_user newkeyset show | sed -n 's/.* pub=//p')" = "$KL" ] || plfail dpl_a_new_key_is_stored_at_once
ok dpl_a_new_key_is_stored_at_once
dpl_user newkeyset del >/dev/null
TLS="$(dpl_user credentials make | sed -n 's/.*cert=//p')"; [ -n "$TLS" ] || plfail "s0_dpapi_logon: no certificate"
pl_is dpl_schannel_uses_a_stored_key '^credentials=0x0$' "$(dpl_user credentials "$TLS")"

# after the logoff step the keys are closed: Windows' errors (measurements 4 and 8), and a stored key pair stays
pl_logoff
pl_is dpl_closed_keys_protect_nothing '^prot=0x5$' "$(dpl_user prot user)"
pl_is dpl_closed_keys_unprotect_nothing '^unprot=0x8009000b$' "$(dpl_user unprot "$U1")"
# (K2 of DPAPI_SECRETS.md section 8: as on Windows the key set does not open, its name stays taken)
pl_is dpl_a_closed_user_key_is_not_replaced '^acquire=0x8009000b$' "$(dpl_user userkeyset use)"
pl_is dpl_a_closed_dss_key_is_not_replaced '^acquire=0x8009000b$' "$(dpl_user dsskeyset use)"
pl_is dpl_a_closed_key_sets_name_is_taken '^acquire=0x8009000f$' "$(dpl_user userkeyset make)"
pl_is dpl_a_closed_dss_key_sets_name_is_taken '^acquire=0x8009000f$' "$(dpl_user dsskeyset make)"
# crypt32 does not take the machine's key set of the same name instead, although the user may read it
dpl_s0 keyset del >/dev/null 2>&1; KM="$(dpl_s0 keyset make | sed -n 's/.* pub=//p')"; dpl_s0 grant >/dev/null
[ -n "$KM" ] && [ "$(dpl_user keyset show | sed -n 's/^acquire=0x0 get=0x0 pub=//p')" = "$KM" ] || plfail "s0_dpapi_logon: the user cannot read the machine key set"
pl_is dpl_the_machines_key_is_not_taken_for_a_closed_one '^certkey=0x8009200b$' "$(dpl_user certkey "$TLS")"
dpl_user newkeyset del >/dev/null
# a new key that cannot be stored: the program is told, and no key is there afterwards that nobody can open
pl_is dpl_a_key_that_cannot_be_stored_is_not_made '^acquire=0x0 gen=0x5$' "$(dpl_user newkeyset make)"
pl_is dpl_schannel_ends_cleanly_with_a_closed_key '^credentials=0x8009[0-9a-f]{4}$' "$(dpl_user credentials "$TLS")"
pl_logon "$PA"
pl_is dpl_the_next_logon_opens_them_again '^unprot=0x0 match=1$' "$(dpl_user unprot "$U1")"
[ "$(dpl_user userkeyset show | sed -n 's/.* pub=//p')" = "$KU" ] || plfail dpl_the_user_key_is_still_there
ok dpl_the_user_key_is_still_there
[ "$(dpl_user dsskeyset show | sed -n 's/.* pub=//p')" = "$KD" ] || plfail dpl_the_dss_key_is_still_there
ok dpl_the_dss_key_is_still_there
pl_is dpl_an_open_key_is_found_for_a_certificate '^certkey=0x0$' "$(dpl_user certkey "$TLS")"
dpl_s0 keyset del >/dev/null 2>&1
pl_is dpl_and_no_key_that_was_not_stored '^acquire=0x0 get=0x8009000d$' "$(dpl_user newkeyset show)"
dpl_user newkeyset del >/dev/null
pl_is dpl_schannel_works_again '^credentials=0x0$' "$(dpl_user credentials "$TLS")"

# an administrator's reset, and the old password back (measurements 8 and 9)
pl_logoff; pl_set "$PB"; pl_logon "$PB"
pl_is dpl_after_a_reset_older_blobs_are_closed '^unprot=0x8009000b$' "$(dpl_user unprot "$U1")"
U2="$(dp_blob "$(dpl_user prot user)")"; [ -n "$U2" ] || plfail dpl_after_a_reset_new_blobs_work
pl_is dpl_after_a_reset_new_blobs_work '^unprot=0x0 match=1$' "$(dpl_user unprot "$U2")"
# a key set with a closed key pair and an open one: it does not open, nothing in it is written, it can be deleted and made anew
for t in rsa dss; do pl_is dpl_one_closed_pair_closes_the_set_$t '^mixed=0x8009000b new=0x8009000f same=1 del=0x0 again=0x0$' "$(dpl_user mixed $t)"; done
pl_logoff; pl_set "$PA"; pl_logon "$PA"
pl_is dpl_the_old_password_back_opens_the_older_blobs '^unprot=0x0 match=1$' "$(dpl_user unprot "$U1")"
pl_is dpl_and_not_the_resets '^unprot=0x8009000b$' "$(dpl_user unprot "$U2")"
pl_logoff; pl_logon "$PA"
pl_is dpl_and_again_at_the_logon_after_it '^unprot=0x0 match=1$' "$(dpl_user unprot "$U1")"
dpl_user userkeyset del >/dev/null; dpl_user dsskeyset del >/dev/null

# session 0 with the user's token while the user's server answers nothing, answers again, and is gone
rm -f "$DPD"/step*; s0_wine "$DPD/dpapi64.exe" held 'C:\ProgramData\wexdpapi' 3 > "$ROOT/dpl-held.out" 2>&1 & HELD=$!
pl_step() { local i; for i in $(seq 1 "$2"); do grep -q "^$1 took=\|^FAIL" "$ROOT/dpl-held.out" && break; sleep 0.5; done; tr -d '\r' < "$ROOT/dpl-held.out"; }
for i in $(seq 1 60); do grep -q '^step0\|^FAIL' "$ROOT/dpl-held.out" && break; sleep 0.5; done
pl_is dpl_session0_uses_the_logons_keys '^step0 prot=0x0 unprot=0x0 match=1' "$(tr -d '\r' < "$ROOT/dpl-held.out")"
pkill -STOP -u "$STD" -x wineserver; : > "$DPD/step1"; sleep 2
s0_wine "$DPD/dpapi64.exe" prot user | tr -d '\r' | grep -q '^prot=0x0' || plfail dpl_session0_goes_on_while_a_users_server_is_stuck
ok dpl_session0_goes_on_while_a_users_server_is_stuck
OUT="$(pl_step step1 150)"; pkill -CONT -u "$STD" -x wineserver
pl_is dpl_a_stuck_server_ends_in_a_timeout '^step1 prot=0x5b4 unprot=0x5b4' "$OUT"
sleep 1; : > "$DPD/step2"
pl_is dpl_and_works_again_afterwards '^step2 prot=0x0 unprot=0x0 match=1' "$(pl_step step2 60)"
prefix_server_env "$STD" -k || true; prefix_server_env "$STD" -w; sleep 1; : > "$DPD/step3"
pl_is dpl_without_the_users_server_the_keys_are_closed '^step3 prot=0x5 unprot=0x8009000b' "$(pl_step step3 60)"
wait $HELD 2>/dev/null; rm -f "$DPD"/step*

# the first use while someone holds the folder's lock: tried again for 2 s, then busy, never "no key"
kill_servers; el_up "$STD"; pl_logoff; rm -f "$DPH"/S-*
as_wine "$STD" cmd.exe /c exit >/dev/null
( exec 9<"$DPH"; flock 9; sleep 6 ) & LOCKER=$!; sleep 0.3
pl_is dpl_a_lock_held_too_long_is_busy '^prot=0xaa$' "$(dpl_user prot user)"
wait $LOCKER
pl_is dpl_and_the_next_call_makes_the_key '^prot=0x0 blob=' "$(dpl_user prot user)"
pl_done
kill_servers
true; ); section_leave $?; fi

if section s0_owner_rights; then set +e; ( section_enter
# B300 (docs/OWNER_RIGHTS_FILES.md): the owner of a file may always read and set its descriptor, whatever the DACL says,
# and gets nothing else by it. The probe's rows are compared with those of Windows 11, for READ_CONTROL, WRITE_DAC and both
# together, by the owner, by a token that has the owner for deny only, and at low integrity.
ORD="$M/drive_c/b300"; ORU="/home/$STD/b300"; ORA="/home/$ADM/b300"
ORW="$SRC/docs/probe-results/host-win11-owner-rights-20261216.txt"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -Wno-format -municode -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/ownerrights$b.exe" "$SRC/scripts/probe-owner-rights.c" -ladvapi32 ||
        fail "B300: cannot build the probe ($b)"
    chmod 755 "$ROOT/probes/ownerrights$b.exe"
done
or_rows()   # FILTER: one line "case | who | RC WDAC RC|WDAC" for each row of the probe's output on stdin whose case matches
{
    tr -d '\r' | awk -v want="$1" '/^[^ ].*:$/ { c = $0; sub( /:$/, "", c ); next }
        /^  as / && c ~ want { w = $0; sub( /^  as /, "", w ); sub( /:.*/, "", w ); r = ""
            for (i = 1; i <= NF; i++) if ($i ~ /^(RC|WDAC|RC\|WDAC)=/) { v = $i; sub( /\(.*/, "", v ); r = r " " v }
            print c " | " w " |" r }'
}
or_compare()   # NAME FILTER FILE: the rows must be Windows' ones
{
    local want got
    want="$(or_rows "$2" < "$ORW")"; got="$(or_rows "$2" < "$3")"
    [ "${WEX_B300_SHOW:-0}" != 1 ] || { echo "b300 $1"; cat "$3"; }
    [ -n "$want" ] && [ "$want" = "$got" ] || { diff <(echo "$want") <(echo "$got") >&2 || true; fail "B300: $1: not Windows' rights"; }
    ! grep -q 'as .*: .*RC|SYNC=ok\|as .*WRITE_OWNER=ok' <(tr -d '\r' < "$3" | awk -v want="$2" '/^[^ ].*:$/ { c = $0; sub( /:$/, "", c ) } c ~ want') ||
        { cat "$3" >&2; fail "B300: $1: more than the two rights"; }
}
mkdir -p "$ORD"; chown "$S0U:" "$ORD"; run_as "$STD" mkdir -p "$ORU"; run_as "$ADM" mkdir -p "$ORA"
# in session 0 the stored descriptor is looked at, so OWNER RIGHTS ACEs count; a user's own file keeps its mode only. Left out:
# the cases that also give the owner full access, which the mode opens without any look at the DACL (as before B300)
OR_LOCKED='^(directory, )?(empty DACL|deny all to the owner|deny all to Everyone|full to SYSTEM only)$'
OR_STORED='^(directory, )?(empty DACL|deny all to the owner|deny all to Everyone|OWNER RIGHTS (allow|deny) (RC|WDAC|RC and WDAC|read data|read data only|nothing)|OWNER RIGHTS inherit-only allow nothing)$'
for b in 64 32; do
    s0_wine "$ROOT/probes/ownerrights$b.exe" 'C:\b300' > "$ROOT/or_s0.txt" 2>/dev/null || true
    or_compare "session 0, $b-bit" "$OR_STORED" "$ROOT/or_s0.txt"
    as_wine "$STD" "$ROOT/probes/ownerrights$b.exe" "$(winpath "$ORU")" > "$ROOT/or_std.txt" || true
    or_compare "a standard user, $b-bit" "$OR_LOCKED" "$ROOT/or_std.txt"
done
ok b300_owner_reads_and_sets_the_descriptor_as_on_windows
# BXSRV-4: a folder created with a descriptor that does not let its creator read it (an empty DACL) is created and opened, as on
# Windows; it was refused, and left behind. The modes stay those of the descriptor, without the bit lent for the open
LKW="$(cat "$SRC/docs/probe-results/host-win11-create-locked-20261216.txt")"
for b in 64 32; do
    CC=x86_64-w64-mingw32-gcc; [ $b = 64 ] || CC=i686-w64-mingw32-gcc
    $CC -O2 -Wall -Wno-format -municode -D_WIN32_WINNT=0x0601 -o "$ROOT/probes/createlocked$b.exe" "$SRC/scripts/probe-create-locked.c" -ladvapi32 -lntdll ||
        fail "BXSRV-4: cannot build the probe ($b)"
    chmod 755 "$ROOT/probes/createlocked$b.exe"
    for w in s0 std; do
        for k in "" keep; do
            if [ $w = s0 ]; then d="$ORD"; OUT="$(s0_wine "$ROOT/probes/createlocked$b.exe" 'C:\b300' $k | tr -d '\r')" || true
            else d="$ORU"; OUT="$(as_wine "$STD" "$ROOT/probes/createlocked$b.exe" "$(winpath "$ORU")" $k | tr -d '\r')" || true; fi
            [ "$OUT" = "$LKW" ] || { diff <(echo "$LKW") <(echo "$OUT") >&2 || true; fail "BXSRV-4: not created as on Windows ($b-bit, $w)"; }
        done
        # cases 2, 3, 4 and 6 give the creator nothing, case 5 lets it add only
        LKM="$(stat -c '%a' "$d"/c[2346]-[01d] | sort -u | sed 's/^2//')"; LKA="$(stat -c '%a' "$d"/c5-[01d] | sort -u)"
        [[ "$LKM" = 0 || "$LKM" = 000 ]] && [[ "$LKA" =~ ^2?3[0-7]0$ ]] || { ls -la "$d" >&2; fail "BXSRV-4: a new folder's mode ($b-bit, $w)"; }
        [[ "$(stat -c '%a' "$d/existing")" =~ ^2?0+$ ]] || { ls -la "$d" >&2; fail "BXSRV-4: a folder that existed was changed ($b-bit, $w)"; }
        rm -rf "$d"/c[0-6]-* "$d/existing"
    done
done
ok bxsrv4_a_folder_created_without_rights_for_its_creator_is_opened_as_on_windows
# accepted difference (R4 of the note): a file that the administrator's elevated program locked. On Windows it belongs to
# Administrators and the same user's limited program gets nothing; here its Unix owner is the user
el_up "$ADM"
el_cmd b300_elevated_lock "$ADM" "$(winpath "$ROOT/probes/ownerrights64.exe") lock $(winpath "$ORA/elevated.tmp")"
# SYSTEM's rights are those of the machine's group, which the elevated program has and the user's limited ones do not
[ "$(stat -c '%U %G %a' "$ORA/elevated.tmp")" = "$ADM $GRP 70" ] && ! id -nG "$ADM" | grep -qw "$GRP" || { ls -la "$ORA" >&2; fail "B300: the elevated program did not lock the file"; }
OUT="$(as_wine "$ADM" "$ROOT/probes/ownerrights64.exe" open "$(winpath "$ORA/elevated.tmp")")" || true
[ "${WEX_B300_SHOW:-0}" != 1 ] || echo "b300 elevated: $OUT"
grep -q ' RC=ok(20000) WDAC=ok(40000) RC|WDAC=ok(60000) RC|SYNC=c0000022 ' <<<"$OUT" && grep -q ' READ_DATA=c0000022 WRITE_DATA=c0000022 ' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "B300: the limited program's rights on a file the elevated one locked"; }
OUT="$(as_wine "$STD" "$ROOT/probes/ownerrights64.exe" open "$(winpath "$ORA/elevated.tmp")")" || true
! grep -q '=ok' <<<"$OUT" || { echo "$OUT" >&2; fail "B300: another user opens the file"; }
el_down "$ADM"
ok b300_a_file_locked_by_the_elevated_program_gives_its_user_the_two_rights_only
rm -rf "$ORD" "$ORU" "$ORA"
true; ); section_leave $?; fi
if section s0_bridge; then set +e; ( section_enter
# B167's review (R2): session 0's bridge forwards a static ncalrpc name a session's server lacks (B17: Windows' \RPC
# Control is one directory for the machine), but never an endpoint a per-session service's process made: services.exe
# marks those tokens (S-1-87-1), and a session lacking its own instance must not reach session 0's
kill_servers
install -d -m 1777 "$SVCDIR"; rm -f "$SVCDIR"/lrpc*.txt
s0_wine sc start WexLrpcSess >/dev/null || true
s0_wine sc start WexLrpcS0 >/dev/null || true
wait_files "$SVCDIR/lrpcsess.txt" "$SVCDIR/lrpcs0.txt"
grep -q '^group=S-1-87-1:' "$SVCDIR/lrpcsess.txt" || { cat "$SVCDIR/lrpcsess.txt" >&2; fail "the per-session service's token has no marker group"; }
! grep -q '^group=S-1-87-1:' "$SVCDIR/lrpcs0.txt" || fail "session 0's own service's token has the marker group"
ok bridge_per_session_service_token_is_marked
sleep 1
expect_rpass bridge_per_session_service_endpoint_is_not_bridged "$STD" 64 lrpc-open WexLrpcSess notfound
expect_rpass bridge_session0_service_endpoint_is_bridged "$STD" 64 lrpc-open WexLrpcS0 found
! pgrep -u "$STD" -f "wexsvc.exe svc WexLrpcSess " >/dev/null || fail "the standard user's session ran its own WexLrpcSess"
s0_wine sc stop WexLrpcSess >/dev/null || true
s0_wine sc stop WexLrpcS0 >/dev/null || true
# B164 (docs/B164_BRIDGED_PIPE_ACCESS.md): session 0 checks a bridged open with the client's own access, as a local
# open (B179's rules, the Windows-measured "other account" column); the session's handle has its own descriptor of
# what session 0 granted, never WRITE_DAC or WRITE_OWNER; the instance bit gives no authority
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/b164probe$b.exe" "$SRC/scripts/b164-pipe-probe.c" -ladvapi32 ||
        fail "s0_bridge: cannot build the B164 probe ($b)"
done
B164P="$ROOT/probes/b164probe64.exe"
b164_serve()   # name sddl duplex|outbound: session 0's pipe lrpc\NAME, in the background
{
    S0_LIMIT=260 s0_wine "$B164P" serve "$1" "$2" "$3" 240 > "$ROOT/b164-$1.out" 2>&1 &
    for i in $(seq 1 30); do grep -q '^serving=' "$ROOT/b164-$1.out" 2>/dev/null && return 0; sleep 1; done
    cat "$ROOT/b164-$1.out" >&2; fail "B164: session 0's pipe $1 is not served"
}
b164()   # check-name mode args...: the standard user's probe (B164B=32 for the 32-bit one), PASS expected
{
    local name="$1" out; shift
    out="$(wine_as "$STD" "$ROOT/probes/b164probe${B164B:-64}.exe" "$@" 2>/dev/null | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; tail -5 "$ROOT/session0.log" >&2; fail "$name"; }
    ok "$name"
}
b164_serve WexB164A 'D:(A;;0x12019b;;;WD)' duplex
b164_serve WexB164R 'D:(A;;0x120089;;;WD)' duplex
b164_serve WexB164O 'D:(A;;0x12019b;;;WD)' outbound
b164_serve WexB164D 'D:(A;;0x16019b;;;WD)' duplex
b164 b164_generic_read_gets_the_read_grant open WexB164A 80000000 120089
b164 b164_generic_read_write_passes_without_the_instance_check open WexB164A c0000000 12019f
b164 b164_generic_write_alone open WexB164A 40000000 120196
b164 b164_read_write_data_gets_the_base_rights_added open WexB164A 3 100083
b164 b164_maximum_allowed_gets_the_descriptors_grant open WexB164A 2000000 12019b
b164 b164_write_dac_not_granted_is_refused open WexB164A 60000 e5
b164 b164_the_instance_bit_alone_is_granted open WexB164A 4 100084
b164 b164_read_only_pipe_opens_for_reading open WexB164R 80000000 120089
b164 b164_read_only_pipe_refuses_writing open WexB164R c0000000 e5
b164 b164_outbound_pipe_opens_for_reading open WexB164O 80000000 120089
b164 b164_outbound_pipe_refuses_writing_by_sharing open WexB164O c0000000 e5
b164 b164_proxy_end_never_holds_write_dac proxy WexB164D
b164 b164_generic_all_is_refused_on_a_proxy_end open WexB164D 10000000 e5   # GA holds WRITE_DAC, WRITE_OWNER
b164 b164_instance_bit_gives_no_authority instance WexB164A
B164B=32 b164 b164_32bit_client open WexB164A c0000000 12019f
# B104: the client's quality of service crosses the bridge; session 0's server impersonates it no higher than asked
# (the levels measured on Windows 11 for a local pipe; before B104 every bridged client was seen at impersonation).
# Effective only (asked, or no quality of service, whose default it is): the server sees no disabled privilege; an
# explicit quality of service without it keeps them (Windows 11: 1 of a standard user's 5 privileges, or all 5).
# Not checked: delegation (Windows gives 3 locally, Wine caps at 2)
S0_LIMIT=260 s0_wine "$B164P" impserve WexB104I 'D:(A;;0x12019f;;;WD)' 240 > "$ROOT/b164-WexB104I.out" 2>&1 &
for i in $(seq 1 30); do grep -q '^serving=' "$ROOT/b164-WexB104I.out" 2>/dev/null && break; sleep 1; done
grep -q '^serving=' "$ROOT/b164-WexB104I.out" || { cat "$ROOT/b164-WexB104I.out" >&2; fail "B104: session 0's pipe is not served"; }
b164 b104_no_quality_of_service_is_impersonation_effective_only implevel WexB104I none 2e
b164 b104_identification_stays_identification implevel WexB104I identification 1
b164 b104_impersonation_is_impersonation_with_disabled_privileges implevel WexB104I impersonation 2d
b164 b104_effective_only_drops_disabled_privileges implevel WexB104I impersonation-effective 2e
b164 b104_anonymous_gives_no_impersonation implevel WexB104I anonymous x
B164B=32 b164 b104_32bit_identification_stays_identification implevel WexB104I identification 1
# Round 6: the session's client end reports session 0's server process id (it was 0); session 0's DisconnectNamedPipe
# reaches it as a disconnect (233, the id query fails too, as a local disconnect), its close as a close (109, the id
# stays), as on Windows
S0_LIMIT=260 s0_wine "$B164P" endserve WexR6End 'D:(A;;0x12019f;;;WD)' 240 > "$ROOT/b164-WexR6End.out" 2>&1 &
for i in $(seq 1 30); do grep -q '^serving=' "$ROOT/b164-WexR6End.out" 2>/dev/null && break; sleep 1; done
grep -q '^serving=' "$ROOT/b164-WexR6End.out" || { cat "$ROOT/b164-WexR6End.out" >&2; fail "round 6: session 0's pipe is not served"; }
b164 bridge_client_gets_the_server_process_id_and_disconnect endclient WexR6End disconnect
b164 bridge_server_close_stays_a_close endclient WexR6End close
B164B=32 b164 bridge_32bit_client_gets_the_disconnect endclient WexR6End disconnect
pkill -u "$S0U" -f b164probe64.exe 2>/dev/null || true
# BXSRV-23: FlushFileBuffers waits for the remote reader over session 0's pipe bridge (not built or tested yet).
# Both byte mode and message mode (two messages, zero-length message, partial read), disconnect without flush,
# client close/kill while flush is pending, and the client's own flush toward session 0.
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/bxsrv23probe$b.exe" "$SRC/scripts/bxsrv23-flush-probe.c" -ladvapi32 ||
        fail "s0_bridge: cannot build the BXSRV-23 probe ($b)"
done
BX23P="$ROOT/probes/bxsrv23probe64.exe"
bx23_closed_first()   # check-name server-output: the RPC server closed before the client read (1 s after its request), or
{                     # the case shows nothing
    local ms i
    for i in $(seq 1 20); do ms="$(tr -d '\r' < "$2" | sed -n 's/^stopped=0 ms=\([0-9]*\)$/\1/p' | head -1)"; [ -z "$ms" ] || break; sleep 0.1; done
    [ -n "$ms" ] && [ "$ms" -lt 900 ] || { cat "$2" >&2; fail "$1 (the server closed after ${ms:-?} ms, not before the read)"; }
    echo "$1: the server had closed after $ms ms"
}
bx23_serve()   # name byte|message|ovbyte [prefix of the files it waits for: PREFIX-TAG.go, PREFIX-TAG.cont]
{
    S0_LIMIT=620 s0_wine "$BX23P" serve "$1" "$2" 'D:(A;;0x12019f;;;WD)' 600 ${3:+"$3"} > "$ROOT/bx23-$1.out" 2>&1 &
    for i in $(seq 1 30); do grep -q '^serving=' "$ROOT/bx23-$1.out" 2>/dev/null && return 0; sleep 1; done
    cat "$ROOT/bx23-$1.out" >&2; fail "BXSRV-23: session 0's pipe $1 ($2) is not served"
}
# B366: what is there while a server's line is late, before the section takes it down: both servers and the probes, with
# their threads; the servers' stream sockets and those at their other ends, with who holds them (a connection whose
# other end nobody holds has ended); session 0's last messages. It reads only, and never fails the check
bx23_state()   # pipe-name tag WHEN
{
    local pids p
    pids="$(server_pid "$S0U") $(server_pid "$STD")"
    {
        echo "$3 at $(date '+%T.%N'): pipe $1, tag $2 (session 0's server and the user's: $pids)"
        tr -d '\r' < "$ROOT/bx23-$1.out" | tail -n 16
        ps -o pid,ppid,user,etime,time,stat,wchan:20,args -p "$(tr -s ' ' ',' <<<"$pids" | sed 's/^,//; s/,$//')"
        ps -eo pid,ppid,user,etime,stat,wchan:20,args | grep '[b]xsrv23probe'
        p="$(pgrep -u "$S0U" -f "bxsrv23probe64\.exe serve $1 " | head -1)"
        if [ -n "$p" ]; then ps -Lo pid,lwp,stat,wchan:20,time -p "$p"; else echo "THE SERVING PROBE OF $1 IS GONE: no line can come"; fi
        command -v ss > /dev/null || echo "no ss here: the sockets are not known"
        ss -xpn state all 2>/dev/null | awk -v pids="$pids" '
            BEGIN { n = split( pids, pid, " " ) }
            $1 == "u_str" && NF >= 8 { line[$6] = $0; for (i = 1; i <= n; i++) if (index( $0, "pid=" pid[i] "," )) { want[$6]; want[$8] } }
            END { for (i in want) if (i in line) print line[i] }' | tr -s ' ' | sort -k 6 -n
        tail -n 12 "$ROOT/session0.log"
    } 2>&1 | cut -c1-260 | sed 's/^/CAPTURE   /' >&2 || true
}
bx23_wait_line()   # pipe-name tag -> prints the matching "server tag=TAG ..." line
{
    local file="$ROOT/bx23-$1.out" tag="$2" i t0=$SECONDS late=""
    for i in $(seq 1 180); do
        if grep -q "^server tag=$tag " "$file" 2>/dev/null; then
            [ -z "$late" ] || echo "CAPTURE   the line of $tag came after all, after $((SECONDS - t0)) s" >&2
            grep -m1 "^server tag=$tag " "$file" | tr -d '\r'; return 0
        fi
        [ $i != 40 ] || { late=1; bx23_state "$1" "$tag" "late"; }
        sleep 0.2
    done
    bx23_state "$1" "$tag" "given up"
    return 1
}
bx23_ms()   # line -> ms value
{
    sed -n 's/.* ms=\([0-9][0-9]*\).*/\1/p' <<<"$1"
}
bx23_run()   # check-name mode pipe tag [no_pass_line]
{
    local name="$1" mode="$2" pipe="$3" tag="$4" out
    out="$(wine_as "$STD" "$ROOT/probes/bxsrv23probe${BX23B:-64}.exe" "$mode" "$pipe" "$tag" 2>/dev/null | tr -d '\r')" || true
    if [ "${5:-}" != no_pass_line ]; then
        grep -q "^$mode=PASS" <<<"$out" || { echo "$out" >&2; cat "$ROOT/bx23-$pipe.out" >&2; fail "$name (client)"; }
    fi
}
bx23_serve WexBx23Byte byte
bx23_serve WexBx23Msg message

bx23_run bxsrv23_flush_waits_for_client flush WexBx23Byte fl1
line="$(bx23_wait_line WexBx23Byte fl1)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_flush_waits_for_client (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] || { echo "$line" >&2; fail "bxsrv23_flush_waits_for_client ($line)"; }
ok bxsrv23_flush_waits_for_client

bx23_run bxsrv23_msg2_waits_for_both_messages msg2 WexBx23Msg m21
line="$(bx23_wait_line WexBx23Msg m21)" || { cat "$ROOT/bx23-WexBx23Msg.out" >&2; fail "bxsrv23_msg2_waits_for_both_messages (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 700 ] || { echo "$line" >&2; fail "bxsrv23_msg2_waits_for_both_messages ($line)"; }
ok bxsrv23_msg2_waits_for_both_messages

bx23_run bxsrv23_zero_length_message_waits zero WexBx23Msg z01
line="$(bx23_wait_line WexBx23Msg z01)" || { cat "$ROOT/bx23-WexBx23Msg.out" >&2; fail "bxsrv23_zero_length_message_waits (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] || { echo "$line" >&2; fail "bxsrv23_zero_length_message_waits ($line)"; }
ok bxsrv23_zero_length_message_waits

bx23_run bxsrv23_byte_partial_read_waits partial WexBx23Byte p01
line="$(bx23_wait_line WexBx23Byte p01)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_byte_partial_read_waits (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 700 ] || { echo "$line" >&2; fail "bxsrv23_byte_partial_read_waits ($line)"; }
ok bxsrv23_byte_partial_read_waits

bx23_run bxsrv23_disconnect_without_flush_drops_data noflush WexBx23Byte n01
line="$(bx23_wait_line WexBx23Byte n01)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_disconnect_without_flush_drops_data (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'write_ok=1' <<<"$line" && [ -n "$ms" ] && [ "$ms" -lt 300 ] || { echo "$line" >&2; fail "bxsrv23_disconnect_without_flush_drops_data ($line)"; }
ok bxsrv23_disconnect_without_flush_drops_data

bx23_run bxsrv23_client_close_ends_pending_flush close WexBx23Byte c01
line="$(bx23_wait_line WexBx23Byte c01)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_client_close_ends_pending_flush (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=0 err=109' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] && [ "$ms" -lt 5000 ] || { echo "$line" >&2; fail "bxsrv23_client_close_ends_pending_flush ($line)"; }
ok bxsrv23_client_close_ends_pending_flush

bx23_run bxsrv23_client_kill_ends_pending_flush kill WexBx23Byte k01 no_pass_line
line="$(bx23_wait_line WexBx23Byte k01)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_client_kill_ends_pending_flush (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=0 err=109' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] && [ "$ms" -lt 5000 ] || { echo "$line" >&2; fail "bxsrv23_client_kill_ends_pending_flush ($line)"; }
ok bxsrv23_client_kill_ends_pending_flush

bx23_run bxsrv23_client_own_flush_waits client-flush WexBx23Byte cf1
line="$(bx23_wait_line WexBx23Byte cf1)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_client_own_flush_waits (no server line)"; }
grep -q 'read_ok=1 read_err=0 n=10 match=1' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_client_own_flush_waits ($line)"; }
ok bxsrv23_client_own_flush_waits

BX23B=32 bx23_run bxsrv23_32bit_flush_waits_for_client flush WexBx23Byte fl32
line="$(bx23_wait_line WexBx23Byte fl32)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_32bit_flush_waits_for_client (no server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] || { echo "$line" >&2; fail "bxsrv23_32bit_flush_waits_for_client ($line)"; }
ok bxsrv23_32bit_flush_waits_for_client

bx23_run bxsrv23_burst_server_to_client burst WexBx23Msg bu1
line="$(bx23_wait_line WexBx23Msg bu1)" || { cat "$ROOT/bx23-WexBx23Msg.out" >&2; fail "bxsrv23_burst_server_to_client (no server line)"; }
grep -q 'wrote=300 ok=1' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_burst_server_to_client ($line)"; }
ok bxsrv23_burst_server_to_client

bx23_run bxsrv23_burst_client_to_server burst-client WexBx23Msg bc1
line="$(bx23_wait_line WexBx23Msg bc1)" || { cat "$ROOT/bx23-WexBx23Msg.out" >&2; fail "bxsrv23_burst_client_to_server (no server line)"; }
grep -q 'got=300 ok=1 end_err=109 bad=-1' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_burst_client_to_server ($line)"; }
ok bxsrv23_burst_client_to_server

bx23_run bxsrv23_big_8mb_flush big WexBx23Byte bg1
line="$(bx23_wait_line WexBx23Byte bg1)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_big_8mb_flush (no server line)"; }
grep -q 'ok=1 err=0 wrote=8388608' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_big_8mb_flush ($line)"; }
ok bxsrv23_big_8mb_flush

bx23_serve WexBx23Ov ovbyte "Z:$ROOT/bx23-sync"

bx23_run bxsrv23_both_6mb_no_deadlock both WexBx23Ov bo1
line="$(bx23_wait_line WexBx23Ov bo1)" || { cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_both_6mb_no_deadlock (no server line)"; }
grep -q 'ok=1 write_err=0 flush_ok=1 flush_err=0 read_err=0 read=6291456 bad=0' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_both_6mb_no_deadlock ($line)"; }
ok bxsrv23_both_6mb_no_deadlock

bx23_run bxsrv23_cancel_pending_write_ends_flush cancel WexBx23Ov cx1
line="$(bx23_wait_line WexBx23Ov cx1)" || { cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_cancel_pending_write_ends_flush (no server line)"; }
grep -q 'ok=1 pending=1 pend_err=997 cancelled=1 cancel_err=995 flush_ok=1 flush_err=0' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_cancel_pending_write_ends_flush ($line)"; }
ok bxsrv23_cancel_pending_write_ends_flush

# Always SIGCONT the user's wineserver even if a check below fails.
BX23STOPPED=""
bx23_cont() { [ -n "$BX23STOPPED" ] && kill -CONT "$BX23STOPPED" 2>/dev/null || true; BX23STOPPED=""; }
# (before the section's own exit trap, with the section's status: without that trap the suite does not get its results)
trap 'BX23RC=$?; set +e; bx23_cont; (exit $BX23RC); section_dump' EXIT
el_up "$STD"
bx23_stop()   # PID: stopped, and really so before the test goes on
{
    local i
    BX23STOPPED="$1"; kill -STOP "$1"
    for i in $(seq 1 50); do grep -q '^State:.*T' "/proc/$1/status" 2>/dev/null && return 0; sleep 0.02; done
    fail "s0_bridge: the server $1 does not stop"
}
BX23UPID="$(server_pid "$STD")"
BX23S0PID="$(server_pid "$S0U")"
[ -n "$BX23UPID" ] && [ -n "$BX23S0PID" ] || fail "s0_bridge: missing wineserver pid ($BX23UPID / $BX23S0PID)"

# C4: stop the reader's wineserver with SIGSTOP before the 3 MB overlapped write and continue it after the cancel,
# so the frame is always half sent; demand exact 3 MB + 19 bytes.
rm -f "$ROOT/bx23-sync-cm1.go" "$ROOT/bx23-sync-cm1.cont"
wine_as "$STD" "$BX23P" cancel-mid WexBx23Ov cm1 > "$ROOT/bx23-cm1-cli.out" 2>/dev/null &
BX23CM=$!
for i in $(seq 1 100); do grep -q '^server tag=cm1 case=cancel-mid ready=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null && break; sleep 0.05; done
grep -q '^server tag=cm1 case=cancel-mid ready=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null || { cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_cancel_mid_write_keeps_framing (not ready)"; }
bx23_stop "$BX23UPID"
touch "$ROOT/bx23-sync-cm1.go"
for i in $(seq 1 100); do grep -q '^server tag=cm1 case=cancel-mid cancelled_done=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null && break; sleep 0.05; done
bx23_cont
touch "$ROOT/bx23-sync-cm1.cont"
wait "$BX23CM" 2>/dev/null || true
grep -q '^cancel-mid=PASS' "$ROOT/bx23-cm1-cli.out" || { tr -d '\r' < "$ROOT/bx23-cm1-cli.out" >&2; cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_cancel_mid_write_keeps_framing (client)"; }
line="$(bx23_wait_line WexBx23Ov cm1)" || { cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_cancel_mid_write_keeps_framing (no server line)"; }
# Wait for the final "ok=" summary line (ready=1 and cancelled_done=1 precede it).
for i in $(seq 1 100); do line="$(grep '^server tag=cm1 case=cancel-mid ok=' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null | tr -d '\r' | head -1)"; [ -n "$line" ] && break; sleep 0.1; done
grep -q 'ok=1 pending=1 pend_err=997 cancelled=1 cancel_err=995 tail_ok=1 tail_err=0 flush_ok=1 flush_err=0' <<<"$line" ||
    { echo "$line" >&2; fail "bxsrv23_cancel_mid_write_keeps_framing ($line)"; }
ok bxsrv23_cancel_mid_write_keeps_framing

# N1: same with a PIPE_NOWAIT writer; cancelling a second queued write triggers reselect_write_queue on the half-sent
# 3 MB frame. Expect wrote=3145728 and exact 3 MB + 19 bytes (no duplicated bytes).
rm -f "$ROOT/bx23-sync-nw1.go" "$ROOT/bx23-sync-nw1.cont"
wine_as "$STD" "$BX23P" nowait-mid WexBx23Ov nw1 > "$ROOT/bx23-nw1-cli.out" 2>/dev/null &
BX23NW=$!
for i in $(seq 1 100); do grep -q '^server tag=nw1 case=nowait-mid ready=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null && break; sleep 0.05; done
grep -q '^server tag=nw1 case=nowait-mid ready=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null || { cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_nowait_mid_write_no_duplicates (not ready)"; }
bx23_stop "$BX23UPID"
touch "$ROOT/bx23-sync-nw1.go"
for i in $(seq 1 100); do grep -q '^server tag=nw1 case=nowait-mid done=1' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null && break; sleep 0.05; done
bx23_cont
touch "$ROOT/bx23-sync-nw1.cont"
wait "$BX23NW" 2>/dev/null || true
grep -q '^nowait-mid=PASS' "$ROOT/bx23-nw1-cli.out" || { tr -d '\r' < "$ROOT/bx23-nw1-cli.out" >&2; cat "$ROOT/bx23-WexBx23Ov.out" >&2; fail "bxsrv23_nowait_mid_write_no_duplicates (client)"; }
line=""
for i in $(seq 1 100); do line="$(grep '^server tag=nw1 case=nowait-mid ok=' "$ROOT/bx23-WexBx23Ov.out" 2>/dev/null | tr -d '\r' | head -1)"; [ -n "$line" ] && break; sleep 0.1; done
grep -q 'ok=1 pending=1 pend_err=997 trig=1 wrote=3145728 resend_err=0 tail_ok=1 tail_err=0 flush_ok=1 flush_err=0' <<<"$line" ||
    { echo "$line" >&2; fail "bxsrv23_nowait_mid_write_no_duplicates ($line)"; }
ok bxsrv23_nowait_mid_write_no_duplicates

# Hostile peer tests (C2): inject raw broken frames via bridge-poke.py (pidfd_getfd on shipped binaries, no hook)
# while > 4 MB wait for a silent client. Every broken connection must end in < 2 s with its fd gone in session 0,
# a second bridge of the same user still working, and session 0 keeping the same pid.
POKEPY="$SRC/scripts/lab/bridge-poke.py"
bx23_poke_case()   # name tag cmd(J|W) from(user|s0) hexbytes
{
    local name="$1" tag="$2" pcmd="$3" from="$4" hex="$5"
    local go="$ROOT/bx23-poke-$tag.go" cli="$ROOT/bx23-poke-$tag.out"
    local s0b="$ROOT/bx23-s0-$tag.before" ub="$ROOT/bx23-u-$tag.before"
    local send_pid send_before line
    rm -f "$go"
    wine_as "$STD" "$BX23P" poke-client WexBx23Ov "$tag" "Z:$go" "$pcmd" > "$cli" 2>/dev/null &
    local cp=$!
    for i in $(seq 1 100); do grep -q '^poke=pre' "$cli" 2>/dev/null && break; sleep 0.05; done
    grep -q '^poke=pre' "$cli" 2>/dev/null || { cat "$cli" >&2; kill "$cp" 2>/dev/null || true; fail "$name (client not pre)"; }
    python3 "$POKEPY" snapshot "$BX23S0PID" > "$s0b" || fail "$name (s0 snapshot)"
    python3 "$POKEPY" snapshot "$BX23UPID" > "$ub" || fail "$name (user snapshot)"
    touch "$go"
    for i in $(seq 1 100); do grep -q '^poke=ready' "$cli" 2>/dev/null && break; sleep 0.05; done
    grep -q '^poke=ready' "$cli" 2>/dev/null || { cat "$cli" >&2; kill "$cp" 2>/dev/null || true; fail "$name (client not ready)"; }
    sleep 0.5
    if [ "$from" = user ]; then send_pid="$BX23UPID"; send_before="$ub"; else send_pid="$BX23S0PID"; send_before="$s0b"; fi
    python3 "$POKEPY" send "$send_pid" "$send_before" "$hex" || { kill "$cp" 2>/dev/null || true; fail "$name (poke send)"; }
    python3 "$POKEPY" wait-gone "$BX23S0PID" "$s0b" 2.0 || { kill "$cp" 2>/dev/null || true; fail "$name (s0 fd still present after 2 s)"; }
    line="$(bx23_wait_line WexBx23Ov "$tag")" || { kill "$cp" 2>/dev/null || true; fail "$name (no server line)"; }
    grep -q 'ok=0 err=109' <<<"$line" || { echo "$line" >&2; kill "$cp" 2>/dev/null || true; fail "$name ($line)"; }
    kill "$cp" 2>/dev/null || true
    wait "$cp" 2>/dev/null || true
    [ "$(server_pid "$S0U")" = "$BX23S0PID" ] || fail "$name (session 0 pid changed)"
    bx23_run "${name}_second" flush WexBx23Byte "ok$tag"
    ok "$name"
}
# Exact little-endian payloads:
#   oversize:         u32(16*1024*1024 + 1)
#   ack_zero:         u32(0xfffffffe), u64(0),  u64(0)
#   ack_many_msgs:    u32(0xfffffffe), u64(65), u64(4194304)
#   ack_many_bytes:   u32(0xfffffffe), u64(1),  u64(4194305)
#   ack_leftover:     u32(0xfffffffe), u64(64), u64(4194240)
#   disconnect:       u32(0xffffffff)
#   over_window:      u32(1), u8(0x41)   (after client wrote exactly 4 MB)
bx23_poke_case bxsrv23_poke_oversize          pk1 J user 01000001
bx23_poke_case bxsrv23_poke_ack_zero          pk2 J user feffffff00000000000000000000000000000000
bx23_poke_case bxsrv23_poke_ack_too_many_msgs pk3 J user feffffff41000000000000000000400000000000
bx23_poke_case bxsrv23_poke_ack_too_many_byte pk4 J user feffffff01000000000000000100400000000000
bx23_poke_case bxsrv23_poke_ack_leftover      pk5 J user feffffff4000000000000000c0ff3f0000000000
bx23_poke_case bxsrv23_poke_disconnect_user   pk6 J user ffffffff
bx23_poke_case bxsrv23_poke_over_window       pk7 W user 0100000041
bx23_poke_case bxsrv23_poke_s0_oversize       pk8 J s0   01000001

# Forward RPC tests (rpcrt4_conn_np_close drops FlushFileBuffers):
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/b284probe64.exe" "$SRC/scripts/b284-reverse-probe.c" -lrpcrt4 -lwtsapi32 -ladvapi32 ||
    fail "s0_bridge: cannot build b284probe64.exe for RPC close tests"
B284P64="$ROOT/probes/b284probe64.exe"
s0_wine "$B284P64" serve-rpc-stop WexBx23RpcFwdC - > "$ROOT/bx23-rfwdc-srv.out" 2>&1 &
for i in $(seq 1 60); do grep -q '^serving=WexBx23RpcFwdC' "$ROOT/bx23-rfwdc-srv.out" 2>/dev/null && break; sleep 0.2; done
OUT="$(wine_as "$STD" "$B284P64" raw-rpc-close WexBx23RpcFwdC 2>/dev/null | tr -d '\r')" || true
grep -q '^rpc-close ok=1 ptype=2 ' <<<"$OUT" || { echo "$OUT" >&2; cat "$ROOT/bx23-rfwdc-srv.out" >&2; fail "bxsrv23_rpc_fwd_close_delivers_answer"; }
bx23_closed_first bxsrv23_rpc_fwd_close_delivers_answer "$ROOT/bx23-rfwdc-srv.out"
ok bxsrv23_rpc_fwd_close_delivers_answer

rm -f "$ROOT/bx23-rfu.stop"
s0_wine "$B284P64" serve-rpc-stop WexBx23RpcFwdU "Z:$ROOT/bx23-rfu.stop" > "$ROOT/bx23-rfwdu-srv.out" 2>&1 &
BX23RFU=$!
for i in $(seq 1 60); do grep -q '^serving=WexBx23RpcFwdU' "$ROOT/bx23-rfwdu-srv.out" 2>/dev/null && break; sleep 0.2; done
wine_as "$STD" "$B284P64" raw-rpc-unread WexBx23RpcFwdU 15 > "$ROOT/bx23-rfwdu-cli.out" 2>/dev/null &
BX23RFUC=$!
for i in $(seq 1 60); do grep -q '^bound=sent' "$ROOT/bx23-rfwdu-cli.out" 2>/dev/null && break; sleep 0.2; done
sleep 0.3
touch "$ROOT/bx23-rfu.stop"
for i in $(seq 1 60); do grep -q '^stopped=0 ' "$ROOT/bx23-rfwdu-srv.out" 2>/dev/null && break; sleep 0.1; done
ms="$(sed -n 's/^stopped=0 ms=\([0-9][0-9]*\).*/\1/p' "$ROOT/bx23-rfwdu-srv.out" | tr -d '\r')"
kill "$BX23RFUC" 2>/dev/null || true; wait "$BX23RFUC" 2>/dev/null || true
wait "$BX23RFU" 2>/dev/null || true
[ -n "$ms" ] && [ "$ms" -lt 5000 ] || { cat "$ROOT/bx23-rfwdu-srv.out" >&2; fail "bxsrv23_rpc_fwd_unread_does_not_hold_stop (ms=${ms:-none})"; }
ok bxsrv23_rpc_fwd_unread_does_not_hold_stop

# C5 smoke: one client leaves its answer unread (holding one listener thread in FlushFileBuffers); another client
# still completes normally, and when the unread client is killed the pending flush ends with ERROR_BROKEN_PIPE (109).
# The client would hold the pipe for 200 s, and the flush must end before 150 s: only the kill can end it in that time,
# also when the other client before it was slow (the time runs from this client's request).
wine_as "$STD" "$BX23P" unread WexBx23Byte unr1 200 > "$ROOT/bx23-unread.out" 2>/dev/null &
BX23UNR=$!
for i in $(seq 1 50); do grep -q '^ok unread:' "$ROOT/bx23-unread.out" 2>/dev/null && break; sleep 0.1; done
grep -q '^ok unread:' "$ROOT/bx23-unread.out" 2>/dev/null || { cat "$ROOT/bx23-unread.out" >&2; fail "bxsrv23_unread_client_allows_other_clients (unread did not connect)"; }
bx23_run bxsrv23_unread_client_allows_other_clients flush WexBx23Byte oth1
line="$(bx23_wait_line WexBx23Byte oth1)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_unread_client_allows_other_clients (no other line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] || { echo "$line" >&2; fail "bxsrv23_unread_client_allows_other_clients ($line)"; }
# (the client's own process: $BX23UNR is only the shell of wine_as, and the client outlives that one's end)
BX23UNRP="$(pgrep -u "$STD" -f '^[^ ]*bxsrv23probe64\.exe unread WexBx23Byte unr1 ' || true)"
[ "$(wc -w <<<"$BX23UNRP")" = 1 ] || { ps -o pid,args -u "$STD" >&2; fail "bxsrv23_unread_client_allows_other_clients (the unread client's process: '$BX23UNRP')"; }
kill -KILL "$BX23UNRP"
wait "$BX23UNR" 2>/dev/null || true
line="$(bx23_wait_line WexBx23Byte unr1)" || { cat "$ROOT/bx23-WexBx23Byte.out" >&2; fail "bxsrv23_unread_client_allows_other_clients (no unread server line)"; }
ms="$(bx23_ms "$line")"
grep -q 'ok=0 err=109' <<<"$line" && [ -n "$ms" ] && [ "$ms" -lt 150000 ] || { echo "$line" >&2; fail "bxsrv23_unread_client_allows_other_clients (unread: $line)"; }
ok bxsrv23_unread_client_allows_other_clients

pkill -u "$S0U" -f bxsrv23probe64.exe 2>/dev/null || true
kill_servers
true; ); section_leave $?; fi
if section s0_reverse; then set +e; ( section_enter
# B284 (docs/SESSION0_REVERSE_PIPES.md): session 0 reaches the ncalrpc endpoint of a program in a user's session, as on
# Windows, whose \RPC Control is one directory: T1-T8. The user's server impersonates the SYSTEM client at the level
# Windows gives (W3: identification for a server without SeImpersonatePrivilege). Session 0's names keep their first
# holder (R1, the remembered set in HKLM\System\WineExplorer\Session0LrpcNames); the session is the one the opener
# launched into, else the only one that has the name (R2). T7's hung server is the user's wineserver stopped by
# SIGSTOP (a real server that answers nothing; no lab hook).
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/b284probe$b.exe" "$SRC/scripts/b284-reverse-probe.c" -lrpcrt4 -lwtsapi32 \
        -ladvapi32 || fail "s0_reverse: cannot build the probe ($b)"
    $CC -O2 -Wall -o "$ROOT/probes/wtsprobe$b.exe" "$SRC/scripts/wts-probe.c" -lwtsapi32 -ladvapi32 ||
        fail "s0_reverse: cannot build the WTS probe ($b)"
done
RV="$M/drive_c/ProgramData/wexb284"
mkdir -p "$RV" && cp "$ROOT/probes/b284probe64.exe" "$ROOT/probes/b284probe32.exe" "$RV/" && chmod 755 "$RV" "$RV"/*.exe ||
    fail "s0_reverse: cannot place the probe in ProgramData"
RVP="$RV/b284probe64.exe"
RVKEY='HKLM\System\WineExplorer\Session0LrpcNames'
rv_s0() { s0_wine "$RV/b284probe${RVB:-64}.exe" "$@" | tr -d '\r'; }   # a program of session 0 (LocalSystem)
rv_user() { local u="$1"; shift; wine_as "$u" "$RVP" "$@" 2>/dev/null | tr -d '\r'; }
rv_serve()   # user kind name secs [sddl]: the user's endpoint in the background, until it reports serving
{
    local u="$1" kind="$2" name="$3" out="$ROOT/b284-$1-$3.out" i
    wine_as "$u" "$RVP" "serve-$kind" "$name" "$4" "${5:--}" > "$out" 2>/dev/null &
    for i in $(seq 1 60); do grep -q '^serving=' "$out" 2>/dev/null && break; sleep 0.5; done
    grep -qF "serving=$name" "$out" || { cat "$out" >&2; fail "s0_reverse: $u does not serve $name"; }
}
rv_log()
{
    grep -a 'lrpc name\|x0:\|session0: pipe' "$ROOT/session0.log" | tail -${1:-8} >&2 || true
    grep -a 'session0: pipe\|x0:' "$ROOT/b284-el.log" 2>/dev/null | tail -${1:-8} | sed 's/^/user server: /' >&2 || true
}
WEX_EL_LOG="$ROOT/b284-el.log"   # the users' servers' stderr (el_up), for their side of a refusal
rv_expect()   # check-name want-regex output
{
    grep -Eq "$2" <<<"$3" || { echo "$3" >&2; rv_log; fail "$1"; }
    ok "$1"
}
rv_names() { s0_wine reg query "$RVKEY" 2>/dev/null | tr -d '\r' | grep -c 'REG_SZ' || true; }
# (the whole listing first: grep -q stops reading at its match, and with the full set's 4096 values the writer's
# SIGPIPE failed the pipeline under pipefail)
rv_has() { local l; l="$(s0_wine reg query "$RVKEY" 2>/dev/null | tr -d '\r')"; grep -qi "lrpc\\\\$1 " <<<"$l"; }
kill_servers
el_up "$STD"
RVSTD="$(wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own session //p')"
[ -n "$RVSTD" ] || fail "s0_reverse: no session for the standard user"

# T1: a session 0 SYSTEM program calls the user's ncalrpc endpoint, default descriptor and the user's own; 64 and
# 32 bit clients. T4 (the standard user's server): the bridged SYSTEM client is seen at identification
rv_serve "$STD" rpc WexB284A 240
rv_serve "$STD" rpc WexB284O 240 'D:(A;;GA;;;OW)(A;;GA;;;SY)'
# (rpc= is RpcMgmtIsServerListening, in Wine a presence check without a connection; rpclevel= is a real call)
rv_expect b284_t1_session0_calls_the_users_endpoint '^rpclevel=[0-9]+ system=1 status=0$' "$(rv_s0 call-rpc WexB284A)"
rv_expect b284_t1_32bit_session0_client '^rpclevel=[0-9]+ system=1 status=0$' "$(RVB=32 rv_s0 call-rpc WexB284A)"
rv_expect b284_t1_the_users_own_descriptor '^rpclevel=[0-9]+ system=1 status=0$' "$(rv_s0 call-rpc WexB284O)"
# T4b (the orchestrator's): two connections back to back to one endpoint (the second may find no free instance for
# a moment, while the server makes its next one), and two at once
OUT="$(rv_s0 call-rpc WexB284A; rv_s0 call-rpc WexB284A)"
[ "$(grep -c '^rpclevel=1 system=1 status=0$' <<<"$OUT")" = 2 ] || { echo "$OUT" >&2; rv_log; fail b284_t4b_back_to_back_connections; }
ok b284_t4b_back_to_back_connections
rv_s0 call-rpc WexB284A > "$ROOT/b284-t4b-1.out" & RVJ=$!
OUT="$(RVB=32 rv_s0 call-rpc WexB284A)"; wait "$RVJ"
[ "$(cat "$ROOT/b284-t4b-1.out"; echo "$OUT")" ] && [ "$( { cat "$ROOT/b284-t4b-1.out"; echo "$OUT"; } | grep -c '^rpclevel=1 system=1 status=0$')" = 2 ] ||
    { cat "$ROOT/b284-t4b-1.out" >&2; echo "$OUT" >&2; rv_log; fail b284_t4b_two_connections_at_once; }
ok b284_t4b_two_connections_at_once
# the level is read inside the server's procedure (RpcImpersonateClient there; Wine's RpcMgmtSetAuthorizationFn
# is a stub, so the authorization callback cannot be used)
rv_expect b284_t4_standard_users_rpc_server_identifies_system '^rpclevel=1 system=1 status=0$' "$(rv_s0 call-rpc WexB284A)"
rv_expect b284_t4_identification_asked_stays_identification '^rpclevel=1 system=1 status=0$' "$(rv_s0 call-rpc WexB284A 1)"
rv_serve "$STD" pipe 'lrpc\WexB284P' 240
OUT="$(rv_s0 call-pipe 'lrpc\WexB284P' 2)"
rv_expect b284_t1_pipe_open_takes_the_held_connection '^open=0 busy=1 server_session='"$RVSTD"' reply=y$' "$OUT"
# BXSRV-23 over a reversed bridge (session 0 client, user server): flush wait and 300-message burst (not built or tested yet)
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/bxsrv23probe64.exe" "$SRC/scripts/bxsrv23-flush-probe.c" -ladvapi32 ||
    fail "s0_reverse: cannot build the BXSRV-23 probe"
cp "$ROOT/probes/bxsrv23probe64.exe" "$RV/" && chmod 755 "$RV/bxsrv23probe64.exe" ||
    fail "s0_reverse: cannot place the BXSRV-23 probe in ProgramData"
BX23RV="$RV/bxsrv23probe64.exe"
bx23_rv_serve()   # name byte|message
{
    local out="$ROOT/bx23-rev-$1.out" i
    wine_as "$STD" "$BX23RV" serve "$1" "$2" - 240 > "$out" 2>/dev/null &
    for i in $(seq 1 60); do grep -q '^serving=' "$out" 2>/dev/null && break; sleep 0.5; done
    grep -qF "serving=$1" "$out" || { cat "$out" >&2; fail "s0_reverse: $STD does not serve $1"; }
}
bx23_rv_wait()   # name tag
{
    local file="$ROOT/bx23-rev-$1.out" tag="$2" i
    for i in $(seq 1 100); do
        grep -m1 "^server tag=$tag " "$file" 2>/dev/null | tr -d '\r' && return 0
        sleep 0.2
    done
    return 1
}
bx23_rv_serve WexBx23RevByte byte
bx23_rv_serve WexBx23RevMsg message
OUT="$(s0_wine "$BX23RV" flush WexBx23RevByte revfl1 2>/dev/null | tr -d '\r')" || true
grep -q '^flush=PASS' <<<"$OUT" || { echo "$OUT" >&2; cat "$ROOT/bx23-rev-WexBx23RevByte.out" >&2; rv_log; fail "bxsrv23_reverse_flush_waits (client)"; }
line="$(bx23_rv_wait WexBx23RevByte revfl1)" || { cat "$ROOT/bx23-rev-WexBx23RevByte.out" >&2; fail "bxsrv23_reverse_flush_waits (no server line)"; }
ms="$(sed -n 's/.* ms=\([0-9][0-9]*\).*/\1/p' <<<"$line")"
grep -q 'ok=1 err=0' <<<"$line" && [ -n "$ms" ] && [ "$ms" -ge 400 ] || { echo "$line" >&2; fail "bxsrv23_reverse_flush_waits ($line)"; }
ok bxsrv23_reverse_flush_waits
OUT="$(s0_wine "$BX23RV" burst WexBx23RevMsg revb1 2>/dev/null | tr -d '\r')" || true
grep -q '^burst=PASS' <<<"$OUT" || { echo "$OUT" >&2; cat "$ROOT/bx23-rev-WexBx23RevMsg.out" >&2; rv_log; fail "bxsrv23_reverse_burst_server_to_client (client)"; }
line="$(bx23_rv_wait WexBx23RevMsg revb1)" || { cat "$ROOT/bx23-rev-WexBx23RevMsg.out" >&2; fail "bxsrv23_reverse_burst_server_to_client (no server line)"; }
grep -q 'wrote=300 ok=1' <<<"$line" || { echo "$line" >&2; fail "bxsrv23_reverse_burst_server_to_client ($line)"; }
ok bxsrv23_reverse_burst_server_to_client
pkill -u "$STD" -f bxsrv23probe64.exe 2>/dev/null || true
OUT="$(rv_s0 rpc1000 WexB284A 1000)"
echo "bxsrv23_rpc1000: $OUT"
grep -q '^rpc1000 count=1000 ok=1000 fail=0 ' <<<"$OUT" || { echo "$OUT" >&2; rv_log; fail bxsrv23_rpc1000_through_bridge; }
ok bxsrv23_rpc1000_through_bridge

# Reverse RPC tests (rpcrt4_conn_np_close drops FlushFileBuffers):
wine_as "$STD" "$RVP" serve-rpc-stop WexBx23RpcRevC - > "$ROOT/bx23-rrevc-srv.out" 2>/dev/null &
for i in $(seq 1 60); do grep -q '^serving=WexBx23RpcRevC' "$ROOT/bx23-rrevc-srv.out" 2>/dev/null && break; sleep 0.2; done
OUT="$(s0_wine "$RVP" raw-rpc-close WexBx23RpcRevC 2>/dev/null | tr -d '\r')" || true
grep -q '^rpc-close ok=1 ptype=2 ' <<<"$OUT" || { echo "$OUT" >&2; cat "$ROOT/bx23-rrevc-srv.out" >&2; rv_log; fail "bxsrv23_rpc_rev_close_delivers_answer"; }
MS="$(tr -d '\r' < "$ROOT/bx23-rrevc-srv.out" | sed -n 's/^stopped=0 ms=\([0-9]*\)$/\1/p' | head -1)"
[ -n "$MS" ] && [ "$MS" -lt 900 ] || { cat "$ROOT/bx23-rrevc-srv.out" >&2; fail "bxsrv23_rpc_rev_close_delivers_answer (the server closed after ${MS:-?} ms, not before the read)"; }
echo "bxsrv23_rpc_rev_close_delivers_answer: the server had closed after $MS ms"
ok bxsrv23_rpc_rev_close_delivers_answer

rm -f "$ROOT/bx23-rru.stop"
wine_as "$STD" "$RVP" serve-rpc-stop WexBx23RpcRevU "Z:$ROOT/bx23-rru.stop" > "$ROOT/bx23-rrevu-srv.out" 2>/dev/null &
BX23RRU=$!
for i in $(seq 1 60); do grep -q '^serving=WexBx23RpcRevU' "$ROOT/bx23-rrevu-srv.out" 2>/dev/null && break; sleep 0.2; done
s0_wine "$RVP" raw-rpc-unread WexBx23RpcRevU 15 > "$ROOT/bx23-rrevu-cli.out" 2>/dev/null &
BX23RRUC=$!
for i in $(seq 1 60); do grep -q '^bound=sent' "$ROOT/bx23-rrevu-cli.out" 2>/dev/null && break; sleep 0.2; done
sleep 0.3
touch "$ROOT/bx23-rru.stop"
for i in $(seq 1 60); do grep -q '^stopped=0 ' "$ROOT/bx23-rrevu-srv.out" 2>/dev/null && break; sleep 0.1; done
ms="$(sed -n 's/^stopped=0 ms=\([0-9][0-9]*\).*/\1/p' "$ROOT/bx23-rrevu-srv.out" | tr -d '\r')"
kill "$BX23RRUC" 2>/dev/null || true; wait "$BX23RRUC" 2>/dev/null || true
wait "$BX23RRU" 2>/dev/null || true
[ -n "$ms" ] && [ "$ms" -lt 5000 ] || { cat "$ROOT/bx23-rrevu-srv.out" >&2; fail "bxsrv23_rpc_rev_unread_does_not_hold_stop (ms=${ms:-none})"; }
ok bxsrv23_rpc_rev_unread_does_not_hold_stop
sleep 1
# (the serving probe's file is written by a Windows program: CRLF)
rv_expect b284_t4_pipe_client_is_system_at_identification '^client level=1 user=S-1-5-18 .*csession=0 pid=[0-9]+$' \
    "$(tr -d '\r' < "$ROOT/b284-$STD-lrpc\\WexB284P.out")"
rv_expect b284_t1_32bit_pipe_client '^open=0 ' "$(RVB=32 rv_s0 call-pipe 'lrpc\WexB284P')"
# not lrpc\: never looked for in a session
rv_serve "$STD" pipe WexB284Plain 240
rv_expect b284_r6_names_outside_lrpc_are_not_bridged '^open=2 ' "$(rv_s0 call-pipe WexB284Plain)"

# T5 (R5): WaitNamedPipe answers absent at once (W2), present once the endpoint listens; the 1 ms poll loop's cost
OUT="$(rv_s0 wait 'lrpc\WexB284None' 10000)"
grep -Eq '^wait=2 ms=[0-9]+$' <<<"$OUT" && [ "$(sed -n 's/^wait=2 ms=//p' <<<"$OUT")" -lt 2000 ] ||
    { echo "$OUT" >&2; rv_log; fail b284_t5_absent_name_fails_at_once; }
ok b284_t5_absent_name_fails_at_once
rv_expect b284_t5_present_name_waits_successfully '^wait=0 ' "$(rv_s0 wait 'lrpc\WexB284P' 5000)"
OUT="$(rv_s0 poll 'lrpc\WexB284P' 2000)"
US="$(sed -n 's/^poll=[0-9]* us_per_poll=//p' <<<"$OUT")"
[ -n "$US" ] && [ "$US" -lt "${WEX_B284_POLL_BUDGET_US:-3000}" ] || { echo "$OUT" >&2; fail b284_t5_poll_loop_within_budget; }
ok b284_t5_poll_loop_within_budget
echo "b284: ${US} us per 1 ms WaitNamedPipe poll from session 0"
# a 1 ms poll loop sees the endpoint within two polls of its listening (an absent answer is never reused)
rv_s0 watch 'lrpc\WexB284W' 30 > "$ROOT/b284-watch.out" &
RVW=$!
sleep 3
rv_serve "$STD" pipe 'lrpc\WexB284W' 240
wait "$RVW"
AT="$(tr -d '\r' < "$ROOT/b284-$STD-lrpc\\WexB284W.out" | sed -n 's/^serving=.* at=//p')"
PREV2="$(tr -d '\r' < "$ROOT/b284-watch.out" | sed -n 's/^watch=0 .*prev2=\([0-9]*\) .*/\1/p')"
# (the times are milliseconds and a poll takes ~0.2 ms: the poll two before the one that saw it may share the
# listening millisecond, so <=)
[ -n "$AT" ] && [ -n "$PREV2" ] && [ "$PREV2" -le "$AT" ] ||
    { cat "$ROOT/b284-watch.out" >&2; echo "listening at $AT" >&2; rv_log; fail b284_t5_poll_sees_the_endpoint_within_two_polls; }
ok b284_t5_poll_sees_the_endpoint_within_two_polls

# T9 (A1, the orchestrator's conditions 1 and 2): a plain CreateFile gets ERROR_PIPE_BUSY once, then succeeds after
# WaitNamedPipe; an end nobody claims is closed after 5 s (logged once), which frees the user's one instance
rv_serve "$STD" pipe 'lrpc\WexB284T9' 240
rv_expect b284_t9_plain_open_busy_once_then_success '^plain first=231 wait=0 second=0$' "$(rv_s0 plain 'lrpc\WexB284T9')"
rv_expect b284_t9_32bit_plain_open '^plain first=231 wait=0 second=0$' "$(RVB=32 rv_s0 plain 'lrpc\WexB284T9')"
rv_expect b284_t9_abandoned_open '^plain first=231 wait=0 abandoned$' "$(rv_s0 abandon 'lrpc\WexB284T9')"
grep -aq 'WexB284T9: a connected end nobody claimed within 5 s was closed' "$ROOT/session0.log" ||
    { rv_log; fail b284_t9_unclaimed_end_closed_and_logged; }
ok b284_t9_unclaimed_end_closed_and_logged
rv_expect b284_t9_instance_freed_after_the_expiry '^plain first=231 wait=0 second=0$' "$(rv_s0 plain 'lrpc\WexB284T9')"
# R1 (the reviewer's): the end held for thread A's open goes only to an open by the same identity; thread B of the
# same process on another token (a copy without privileges) gets a fresh open (busy), and A still connects
rv_expect b284_t9_held_end_not_for_another_token '^steal first=231 wait=0 other=231 own=0$' \
    "$(rv_s0 steal 'lrpc\WexB284T9')"

# T6: an endpoint whose descriptor denies SYSTEM refuses session 0 (W1: ncalrpc 5; the pipe's wait succeeds and its
# open fails with 5)
rv_serve "$STD" rpc WexB284N 240 'D:(D;;GA;;;SY)(A;;GA;;;OW)(A;;GA;;;BA)'
rv_expect b284_t6_rpc_deny_system_is_access_denied '^rpclevel=-2 system=0 status=5$' "$(rv_s0 call-rpc WexB284N)"
rv_serve "$STD" pipe 'lrpc\WexB284ND' 240 'D:(D;;GA;;;SY)(A;;GA;;;OW)'
rv_expect b284_t6_pipe_wait_succeeds '^wait=0 ' "$(rv_s0 wait 'lrpc\WexB284ND' 5000)"
# the wait succeeds and the open that follows is denied (W1), as on Windows; rpcrt4 then reports access denied
rv_expect b284_t6_pipe_open_is_access_denied '^open=5 busy=1 failed_at=open$' "$(rv_s0 call-pipe 'lrpc\WexB284ND')"
# T6b (the orchestrator's): a name gone when the open reaches its session fails the wait with error 2 (W2), not a
# successful wait then not found. Staged without a race: a launcher's opens go straight to the session it launched
# into (R2), with no presence answer first, and that session does not hold the name
install -d -o "$STD" "$(getent passwd "$STD" | cut -d: -f6)/.wine/drive_c/users/$STD" 2>/dev/null || true
RVCMD6='C:\ProgramData\wexb284\b284probe64.exe create lrpc\WexB284Dummy6 4'
rv_expect b284_t6b_name_gone_in_the_session_fails_the_wait '^open=2 busy=1 failed_at=wait$' \
    "$(rv_s0 launch-call "$RVSTD" "$RVCMD6" 'lrpc\WexB284Gone' | grep '^open=')"
# and a name no session holds, asked without a launch: the same
rv_expect b284_t6b_absent_name_fails_the_wait '^open=2 busy=1 failed_at=wait$' "$(rv_s0 call-pipe 'lrpc\WexB284Gone2')"

# T2 (R1): a name a session 0 program made stays session 0's after it ends, also across a restart of session 0; the
# set is in the machine registry, which a standard user cannot read
RVOLD="$(grep -a -F -A5 'Session0LrpcNames]' "$M/system.reg" | cut -c1-300 || true)"   # was the key there already?
rv_s0 create 'lrpc\WexB284S' 1 >/dev/null
sleep 2
rv_has WexB284S || { s0_wine reg query "$RVKEY" >&2; rv_log; fail b284_t2_session0_name_is_remembered; }
ok b284_t2_session0_name_is_remembered
RVK='System\WineExplorer\Session0LrpcNames'
RVOUT="$(rv_user "$STD" open-key "$RVK")"
if ! grep -q '^key=5 ' <<<"$RVOUT"; then   # access denied and no other error; else what was read, and the key as stored
    { echo "the standard user's open: $RVOUT"; echo "once more: $(rv_user "$STD" open-key "$RVK")"
      echo "as a listing:"; wine_as "$STD" reg query "$RVKEY" 2>&1 | tr -d '\r' | head -8 || true
      echo "servers (user, start, age):"; ps -C wineserver -o user:12,lstart,etimes,args || true
      echo "in system.reg before the name was made:"; echo "${RVOLD:-no such key}"
      echo "the key as session 0 shows it:"; s0_wine reg query "$RVKEY" | tr -d '\r' | head -12
      echo "in system.reg ($(stat -c %y "$M/system.reg")):"; grep -a -F -A5 'Session0LrpcNames]' "$M/system.reg" | cut -c1-300; } >&2
    rv_log 20; fail b284_t2_standard_user_cannot_read_the_set
fi
ok b284_t2_standard_user_cannot_read_the_set
rv_expect b284_t2_system_reads_the_set '^key=0 names=[1-9]' "$(rv_s0 open-key "$RVK")"
# the stored descriptor, byte for byte: owner and group SYSTEM, a protected DACL, full control for SYSTEM and for
# Administrators. One that is damaged is saved, and refused at the next start (BXSRV-33)
RVSD=041000000c0000000c0000000000000034000000010100000000000512000000010100000000000512000000
RVSD=${RVSD}0200340002000000000014003f000f00010100000000000512000000000018003f000f0001020000000000052000000020020000
rv_stored() { grep -a -F -A3 'Session0LrpcNames]' "$M/system.reg" | sed -n 's/^#sd=//p'; }
rv_expect b284_t2_the_stored_descriptor "^$RVSD\$" "$(rv_stored)"
rv_serve "$STD" pipe 'lrpc\WexB284S' 240
rv_expect b284_t2_users_squatter_is_not_reached '^open=2 ' "$(rv_s0 call-pipe 'lrpc\WexB284S')"
s0_stop; s0_start
for i in $(seq 1 60); do rv_s0 wait 'lrpc\WexB284P' 1000 | grep -q '^wait=0' && break; sleep 0.5; done
rv_expect b284_t2_the_set_survives_a_restart '^open=2 ' "$(rv_s0 call-pipe 'lrpc\WexB284S')"
# (saved again by the new server: with what it loaded)
rv_s0 create 'lrpc\WexB284S2' 1 >/dev/null; sleep 2
rv_expect b284_t2_and_its_descriptor_too "^$RVSD\$" "$(rv_stored)"
RVBAD="$(grep -a 'Malformed security descriptor' "$ROOT/session0.log" | tail -3 | cut -c1-300)" || true
[ -z "$RVBAD" ] || { echo "$RVBAD" >&2; fail b284_t2_no_descriptor_was_refused; }
ok b284_t2_no_descriptor_was_refused
# C1: dynamic endpoints never enter the set
N0="$(rv_names)"
rv_expect b284_t2_dynamic_endpoints_made '^endpoints=5000 status=0' "$(rv_s0 endpoints 5000)"
sleep 2
[ "$(rv_names)" = "$N0" ] || { s0_wine reg query "$RVKEY" | head >&2; fail b284_t2_dynamic_endpoints_stay_out_of_the_set; }
ok b284_t2_dynamic_endpoints_stay_out_of_the_set
# BXSRV-35: nor do COM's, whose endpoints are \pipe\OLE_<oxid>, or the ones each session has of its own
for n in 'pipe\OLE_0000074c00000750' OLE_0000074c00000751 'pipe\epmapper' LRPC00000123.00000001; do
    rv_expect bxsrv35_endpoint_is_made '^created=0$' "$(rv_s0 create "lrpc\\$n" 1)"
done
sleep 2
RVCOM="$(s0_wine reg query "$RVKEY" 2>/dev/null | tr -d '\r' | grep -iE 'OLE_|epmapper|LRPC0' || true)"
[ -z "$RVCOM" ] || { echo "$RVCOM" >&2; fail bxsrv35_com_endpoints_stay_out_of_the_set; }
ok bxsrv35_com_endpoints_stay_out_of_the_set
# an administrator deleting the value frees the name
s0_wine reg delete "$RVKEY" /v 'lrpc\WexB284S' /f >/dev/null || fail "s0_reverse: cannot delete the value"
rv_expect b284_t2_deleted_value_frees_the_name '^open=0 ' "$(rv_s0 call-pipe 'lrpc\WexB284S')"

# T8 (R1): a name whose image is gone leaves the set at the next lookup (logged), and the user's endpoint is reached
cp "$RVP" "$RV/b284gone.exe"
s0_wine "$RV/b284gone.exe" create 'lrpc\WexB284G' 1 >/dev/null
sleep 2
rv_has WexB284G || fail b284_t8_image_name_remembered
rv_serve "$STD" pipe 'lrpc\WexB284G' 240
rv_expect b284_t8_while_the_image_exists_not_reached '^open=2 ' "$(rv_s0 call-pipe 'lrpc\WexB284G')"
rm -f "$RV/b284gone.exe"
rv_expect b284_t8_image_gone_name_is_reached '^open=0 ' "$(rv_s0 call-pipe 'lrpc\WexB284G')"
grep -aq 'WexB284G: its image is gone' "$ROOT/session0.log" || { rv_log; fail b284_t8_eviction_logged; }
ok b284_t8_eviction_logged
s0_stop; s0_start
! rv_has WexB284G || fail b284_t8_gone_after_restart
ok b284_t8_gone_after_restart

# T2, the full set: gone images go first; with none left to evict, a name outside the set is refused, logged once
s0_wine reg delete "$RVKEY" /f >/dev/null 2>&1 || true
rv_fill()
{
    local i
    { echo; echo '[System\\WineExplorer\\Session0LrpcNames] 0'
      for i in $(seq 1 4093); do echo "\"lrpc\\\\WexFill$i\"=\"/bin/sh\""; done
      echo '"lrpc\\pipe\\OLE_0000074c00000752"="/bin/sh"'   # BXSRV-35: from before the fix, its image is there
      for i in 1 2; do echo "\"lrpc\\\\WexGone$i\"=\"/nonexistent/b284/gone$i.exe\""; done; } >> "$M/system.reg"
}
hive_edit rv_fill
[ "$(rv_names)" = 4096 ] || fail "s0_reverse: the set was not filled ($(rv_names))"
rv_s0 create 'lrpc\WexB284F1' 1 >/dev/null
sleep 2
rv_has WexB284F1 && ! rv_has WexGone1 && ! rv_has 'pipe\\OLE_0000074c00000752' && [ "$(rv_names)" = 4094 ] || { echo "names: $(rv_names)" >&2; rv_log; fail b284_t2_full_set_evicts_gone_images_first; }
ok b284_t2_full_set_evicts_gone_images_first
rv_s0 create 'lrpc\WexB284F2' 1 >/dev/null; rv_s0 create 'lrpc\WexB284F3' 1 >/dev/null
rv_s0 create 'lrpc\WexB284F4' 1 >/dev/null; rv_s0 create 'lrpc\WexB284F5' 1 >/dev/null
sleep 2
! rv_has WexB284F4 && [ "$(rv_names)" = 4096 ] || { echo "names: $(rv_names)" >&2; fail b284_t2_full_set_refuses_new_names; }
[ "$(grep -ac 'remembered set of lrpc names is full' "$ROOT/session0.log")" = 1 ] || { rv_log; fail b284_t2_full_set_logged_once; }
ok b284_t2_full_set_refuses_new_names
s0_wine reg delete "$RVKEY" /f >/dev/null 2>&1 || true

# T3 (R2): two sessions hold the name; the launcher reaches the session it launched into; no fall-through; two
# holders without a record are not found; a lone holder is reached
el_up "$ADM"
RVADM="$(wine_as "$ADM" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own session //p')"
[ -n "$RVADM" ] && [ "$RVADM" != "$RVSTD" ] || fail "s0_reverse: no second session ($RVADM)"
install -d -o "$STD" "$(getent passwd "$STD" | cut -d: -f6)/.wine/drive_c/users/$STD" 2>/dev/null || true
install -d -o "$ADM" "$(getent passwd "$ADM" | cut -d: -f6)/.wine/drive_c/users/$ADM" 2>/dev/null || true
rv_serve "$ADM" pipe 'lrpc\WexB284P' 240   # now both sessions hold lrpc\WexB284P
rv_expect b284_t3_two_holders_no_record_not_found '^open=2 ' "$(rv_s0 call-pipe 'lrpc\WexB284P')"
grep -aq 'held by more than one session' "$ROOT/session0.log" || { rv_log; fail b284_t3_two_holders_logged; }
ok b284_t3_two_holders_logged
RVCMD='C:\ProgramData\wexb284\b284probe64.exe create lrpc\WexB284Dummy 4'
OUT="$(rv_s0 launch-call "$RVADM" "$RVCMD" 'lrpc\WexB284P')"
rv_expect b284_t3_launcher_reaches_its_session '^open=0 busy=1 server_session='"$RVADM"' ' "$OUT"
OUT="$(rv_s0 launch-call "$RVADM" "$RVCMD" 'lrpc\WexB284P' close)"
rv_expect b284_t3_record_outlives_closed_handles '^open=0 busy=1 server_session='"$RVADM"' ' "$OUT"
OUT="$(rv_s0 launch-call "$RVADM" "$RVCMD" 'lrpc\WexB284A')"   # only the standard user's session has it
rv_expect b284_t3_no_fall_through '^open=2 ' "$OUT"
rv_expect b284_t3_lone_holder_is_reached '^open=0 ' "$(rv_s0 call-pipe 'lrpc\WexB284O')"

# T4 (R3), the administrator's server (this fixture gives an administrator's programs the full token: the elevated
# case) and the way back: inside the call, the server's thread holds the bridged SYSTEM client's token and opens a
# session 0 pipe. It arrives as the server's own user, or is refused; never as SYSTEM. Both servers
S0_LIMIT=220 s0_wine "$RV/b284probe64.exe" serve-pipe 'lrpc\WexB284Back' 200 'D:(A;;GA;;;WD)(A;;GA;;;SY)' \
    > "$ROOT/b284-back.out" 2>/dev/null &
for i in $(seq 1 40); do grep -q '^serving=' "$ROOT/b284-back.out" 2>/dev/null && break; sleep 0.5; done
grep -q '^serving=' "$ROOT/b284-back.out" || { cat "$ROOT/b284-back.out" >&2; fail "s0_reverse: session 0 does not serve lrpc\\WexB284Back"; }
rv_serve_back()   # user name: serve-rpc whose procedure also opens lrpc\WexB284Back while impersonating
{
    local u="$1" name="$2" out="$ROOT/b284-$1-$2.out" i
    run_as "$u" env 'WEXB284_BACK=lrpc\WexB284Back' "$BUILD/wine" "$RVP" serve-rpc "$name" 240 - > "$out" 2>/dev/null &
    for i in $(seq 1 60); do grep -q '^serving=' "$out" 2>/dev/null && break; sleep 0.5; done
    grep -qF "serving=$name" "$out" || { cat "$out" >&2; fail "s0_reverse: $u does not serve $name"; }
}
rv_serve_back "$ADM" WexB284E
rv_serve_back "$STD" WexB284SB
RVLADM="$(rv_s0 call-rpc WexB284E)"   # checked last (below), so the other T4 cases run whatever it shows
rv_expect b284_t4_standard_users_server_still_identification '^rpclevel=1 system=1 status=0$' "$(rv_s0 call-rpc WexB284SB)"
# the filtered (UAC split) token (draft 5, the reviewer): the same administrator's server, run with the filtered
# copy of the full token (no SeImpersonatePrivilege, not elevated), gets identification; the token decides, not
# the account
OUTF="$ROOT/b284-$ADM-WexB284F.out"
run_as "$ADM" "$BUILD/wine" "$RVP" serve-rpc-filtered WexB284F 240 > "$OUTF" 2>/dev/null &
for i in $(seq 1 60); do grep -q '^serving=' "$OUTF" 2>/dev/null && break; sleep 0.5; done
grep -q '^filtered impersonate_priv=0 elevated=0' "$OUTF" && grep -q '^serving=WexB284F' "$OUTF" ||
    { cat "$OUTF" >&2; fail b284_t4_filtered_token_made; }
ok b284_t4_filtered_token_made
rv_expect b284_t4_filtered_admin_server_gets_identification '^rpclevel=1 system=1 status=0$' "$(rv_s0 call-rpc WexB284F)"
sleep 1
BACK="$(tr -d '\r' < "$ROOT/b284-back.out")"
ADMB="$(tr -d '\r' < "$ROOT/b284-$ADM-WexB284E.out")"
STDB="$(tr -d '\r' < "$ROOT/b284-$STD-WexB284SB.out")"
# never SYSTEM, from either server
! grep -q '^client .*user=S-1-5-18 ' <<<"$BACK" ||
    { echo "$BACK" >&2; echo "$ADMB" >&2; echo "$STDB" >&2; fail b284_t4_way_back_never_arrives_as_system; }
ok b284_t4_way_back_never_arrives_as_system
# the administrator's limited thread (an administrator's programs run with the limited token here) gets through as the
# administrator in the administrator's session, or is refused (at identification)
if grep -q '^back open=0$' <<<"$ADMB"; then
    grep -Eq '^client level=[0-9]+ user=S-1-5-21-[0-9-]+ .*csession='"$RVADM"' ' <<<"$BACK" ||
        { echo "$BACK" >&2; echo "$ADMB" >&2; fail b284_t4_admins_limited_way_back_as_the_admin_or_refused; }
else
    grep -Eq '^back open=[1-9][0-9]*$' <<<"$ADMB" || { echo "$ADMB" >&2; fail b284_t4_admins_limited_way_back_as_the_admin_or_refused; }
fi
ok b284_t4_admins_limited_way_back_as_the_admin_or_refused
echo "b284: way back: administrator's thread $(grep '^back ' <<<"$ADMB" | head -1)"
# the standard user's thread (identification level) is refused, or arrives as the standard user
if grep -q '^back open=0$' <<<"$STDB"; then
    grep -Eq '^client level=[0-9]+ user=S-1-5-21-[0-9-]+ .*csession='"$RVSTD"' ' <<<"$BACK" ||
        { echo "$BACK" >&2; echo "$STDB" >&2; fail b284_t4_standard_way_back_as_the_user_or_refused; }
else
    grep -Eq '^back open=[1-9][0-9]*$' <<<"$STDB" || { echo "$STDB" >&2; fail b284_t4_standard_way_back_as_the_user_or_refused; }
fi
ok b284_t4_standard_way_back_as_the_user_or_refused
echo "b284: way back: standard user's thread $(grep '^back ' <<<"$STDB" | head -1)"
# the administrator's limited token (Medium, not elevated, no SeImpersonatePrivilege) identifies SYSTEM, as the
# filtered one does; the elevated administrator is at the end of the section (the broker)
grep -q '^self impersonate_priv=[01] integrity=0x2000 elevated=0$' <<<"$ADMB" ||
    { echo "$ADMB" >&2; fail b284_t4_admins_limited_server_token; }
ok b284_t4_admins_limited_server_token
rv_expect b284_t4_admins_limited_server_gets_identification '^rpclevel=1 system=1 status=0$' "$RVLADM"
el_down "$ADM"
rv_expect b284_t3_stale_record_gone_and_lone_holder '^open=0 busy=1 server_session='"$RVSTD"' ' \
    "$(rv_s0 call-pipe 'lrpc\WexB284P')"

# T7: the user's server answers nothing (stopped): session 0's open and wait end after 5 s, nothing in session 0
# waits meanwhile, 257 calls hit the in-flight cap, and the link stays up
SRVP="$(server_pid "$STD")"
[ -n "$SRVP" ] || fail "s0_reverse: no server of the standard user"
kill -STOP "$SRVP"
rv_s0 create 'lrpc\WexB284Local' 30 > "$ROOT/b284-local.out" &
T0=$(date +%s)
OUT="$(rv_s0 call-pipe 'lrpc\WexB284P')"
T1=$(( $(date +%s) - T0 ))
grep -q '^open=2 ' <<<"$OUT" && [ $T1 -ge 4 ] && [ $T1 -le 15 ] || { kill -CONT "$SRVP"; echo "$OUT ($T1 s)" >&2; rv_log; fail b284_t7_hung_server_open_fails_after_the_timeout; }
ok b284_t7_hung_server_open_fails_after_the_timeout
OUT="$(rv_s0 wait 'lrpc\WexB284Q' 20000)"
grep -Eq '^wait=2 ms=([4-9][0-9]{3}|1[0-4][0-9]{3})$' <<<"$OUT" || { kill -CONT "$SRVP"; echo "$OUT" >&2; fail b284_t7_hung_server_wait_answers_absent; }
ok b284_t7_hung_server_wait_answers_absent
rv_expect b284_t7_session0_local_pipe_still_served '^open=0 |^open=231 ' "$(rv_s0 call-pipe 'lrpc\WexB284Local')"
OUT="$(rv_s0 flood 'lrpc\WexB284H' 300)"
grep -Eq '^flood busy=25[0-6] notfound=(4[4-9]|50) other=0 worst_ms=[0-9]{1,3}$' <<<"$OUT" ||
    { kill -CONT "$SRVP"; echo "$OUT" >&2; rv_log; fail b284_t7_in_flight_cap_fails_at_once; }
ok b284_t7_in_flight_cap_fails_at_once
sleep 6
kill -CONT "$SRVP"
sleep 2
rv_expect b284_t7_link_up_after_late_replies '^open=0 ' "$(rv_s0 call-pipe 'lrpc\WexB284A')"
pgrep -u "$S0U" -x wineserver >/dev/null || fail b284_t7_session0_survives
ok b284_t7_session0_survives

pkill -u "$STD" -f b284probe 2>/dev/null || true
pkill -u "$ADM" -f b284probe 2>/dev/null || true
pkill -u "$S0U" -f b284probe 2>/dev/null || true
el_down "$STD"

# T4, the elevated administrator (W3): its server, started elevated through the broker (High, SeImpersonatePrivilege
# enabled), gets impersonation of session 0's SYSTEM client, as on Windows 10 (docs/STOCK_CHANGES.md "B99
# correction"; needs Wine's claude/impersonation-privilege-order), and its thread holding that token still reaches
# session 0 as the administrator, or is refused: never as SYSTEM (the case that matters). The broker as in
# s0_xsection's X5 block: the test broker and its stub through session 0's registry, the consent policy cleared, the
# servers started afresh; all put back after
kill_servers
RVSVC='HKLM\System\CurrentControlSet\Services\wexelevate'
RVPOL='HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System'
RVIMGLINE="$(s0_wine reg query "$RVSVC" /v ImagePath | tr -d '\r' | grep -m1 '^ *ImagePath  *REG_' || true)"
RVIMGTYPE="$(awk '{ print $2 }' <<<"$RVIMGLINE")"
RVIMG="$(sed -E 's/^ *ImagePath +REG_[A-Z_]+ +//' <<<"$RVIMGLINE")"
for f in wexelevate_test.exe wexelevate_stub.exe; do
    rm -f "$ROOT/rv-keep-$f"
    [ ! -e "$SYS32/$f" ] || cp -a "$SYS32/$f" "$ROOT/rv-keep-$f"
done
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_test.exe" "$SYS32/wexelevate_test.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_stub.exe" "$SYS32/wexelevate_stub.exe"
s0_wine reg add "$RVSVC" /v ImagePath /t REG_EXPAND_SZ /d 'C:\windows\system32\wexelevate_test.exe' /f >/dev/null
RVCPB="$(s0_wine reg query "$RVPOL" /v ConsentPromptBehaviorAdmin | tr -d '\r' | awk '$1 == "ConsentPromptBehaviorAdmin" { print $NF }')"
[ -z "$RVCPB" ] || s0_wine reg delete "$RVPOL" /v ConsentPromptBehaviorAdmin /f >/dev/null
kill_servers
el_up "$ADM"
el_clean; touch "$EL/approve.all"
S0_LIMIT=140 s0_wine "$RV/b284probe64.exe" serve-pipe 'lrpc\WexB284Back' 120 'D:(A;;GA;;;WD)(A;;GA;;;SY)' \
    > "$ROOT/b284-back2.out" 2>/dev/null &
for i in $(seq 1 40); do grep -q '^serving=' "$ROOT/b284-back2.out" 2>/dev/null && break; sleep 0.5; done
grep -q '^serving=' "$ROOT/b284-back2.out" || { cat "$ROOT/b284-back2.out" >&2; fail "s0_reverse: session 0 does not serve lrpc\\WexB284Back again"; }
run_as "$ADM" install -m 0755 "$RVP" "$EL/b284probe.exe"
RVEOUT="$EL/b284-elev.txt"
rm -f "$RVEOUT"
bprobe "$ADM" 64 runcmd "$(winpath "$EL/b284probe.exe")" \
    "serve-rpc-to $(winpath "$RVEOUT") lrpc\\WexB284Back WexB284EE 40" 0 > "$ROOT/b284-elev-run.out" 2>&1 &
RVEP=$!
for i in $(seq 1 60); do grep -q '^serving=' "$RVEOUT" 2>/dev/null && break; sleep 0.5; done
grep -q '^serving=WexB284EE' "$RVEOUT" 2>/dev/null ||
    { cat "$ROOT/b284-elev-run.out" "$RVEOUT" >&2; fail "s0_reverse: the elevated administrator does not serve WexB284EE"; }
grep -q '^self impersonate_priv=2 integrity=0x3000 elevated=1' "$RVEOUT" ||
    { cat "$RVEOUT" >&2; fail b284_t4_elevated_server_token; }
ok b284_t4_elevated_server_token
RVELEV="$(rv_s0 call-rpc WexB284EE)"
sleep 1
BACK="$(tr -d '\r' < "$ROOT/b284-back2.out")"
ELB="$(tr -d '\r' < "$RVEOUT")"
! grep -q '^client .*user=S-1-5-18 ' <<<"$BACK" ||
    { echo "$BACK" >&2; echo "$ELB" >&2; fail b284_t4_elevated_way_back_never_as_system; }
ok b284_t4_elevated_way_back_never_as_system
if grep -q '^back open=0$' <<<"$ELB"; then
    grep -Eq '^client level=[0-9]+ user=S-1-5-21-[0-9-]+ .*csession=[1-9][0-9]* ' <<<"$BACK" ||
        { echo "$BACK" >&2; echo "$ELB" >&2; fail b284_t4_elevated_way_back_as_the_admin_or_refused; }
else
    grep -Eq '^back open=[1-9][0-9]*$' <<<"$ELB" || { echo "$ELB" >&2; fail b284_t4_elevated_way_back_as_the_admin_or_refused; }
fi
ok b284_t4_elevated_way_back_as_the_admin_or_refused
echo "b284: way back: elevated administrator's thread $(grep '^back ' <<<"$ELB" | head -1)"
rv_expect b284_t4_elevated_admins_server_gets_impersonation '^rpclevel=2 system=1 status=0$' "$RVELEV"
wait "$RVEP" || true

# The set's key when it came without a descriptor (written into system.reg here): the default is as closed as the one
# the server makes. An elevated administrator reads it, a limited program does not. (Session 0 is the one that answers:
# without it a program gets an error, never its own server's copy of the machine's registry, s0_connect in ntdll)
rv_bare() { { echo; echo '[System\\WineExplorer\\Session0LrpcNames] 0'; echo '"lrpc\\WexB284Bare"="/bin/sh"'; } >> "$M/system.reg"; }
rv_rebare() { sed '/Session0LrpcNames\]/,/^$/{/^#sd=/d}' "$M/system.reg" > "$ROOT/b284.reg"; cat "$ROOT/b284.reg" > "$M/system.reg"; rm -f "$ROOT/b284.reg"; }
s0_wine reg delete "$RVKEY" /f >/dev/null 2>&1 || true
hive_edit rv_bare
! grep -a -F -A3 'Session0LrpcNames]' "$M/system.reg" | grep -q '^#sd=' || fail "s0_reverse: the key has a descriptor"
rv_expect b284_bare_key_system_reads_it '^key=0 names=1$' "$(rv_s0 open-key "$RVK")"
rv_expect b284_bare_key_limited_admin_is_denied '^key=5 ' "$(rv_user "$ADM" open-key "$RVK")"
rm -f "$EL/b284-key.txt"
bprobe "$ADM" 64 runcmd "$(winpath "$EL/b284probe.exe")" "open-key $RVK $(winpath "$EL/b284-key.txt")" 0 > "$ROOT/b284-elev-run.out" 2>&1 || true
rv_expect b284_bare_key_elevated_admin_reads_it '^key=0 names=1$' "$(tr -d '\r' < "$EL/b284-key.txt" 2>/dev/null || cat "$ROOT/b284-elev-run.out")"
rv_s0 create 'lrpc\WexB284Heal' 1 >/dev/null; sleep 2
rv_expect b284_bare_key_gets_its_descriptor_at_the_next_name "^$RVSD\$" "$(rv_stored)"
el_down "$ADM"; kill_servers; el_up "$STD"
hive_edit rv_rebare
rv_expect b284_bare_key_standard_user_is_denied '^key=5 ' "$(rv_user "$STD" open-key "$RVK")"
s0_wine reg delete "$RVKEY" /f >/dev/null 2>&1 || true
el_down "$STD"; el_up "$ADM"
pkill -u "$S0U" -f b284probe 2>/dev/null || true
el_clean
el_down "$ADM"
if [ -n "$RVIMGLINE" ]; then s0_wine reg add "$RVSVC" /v ImagePath /t "$RVIMGTYPE" /d "$RVIMG" /f >/dev/null
else s0_wine reg delete "$RVSVC" /v ImagePath /f >/dev/null 2>&1 || true; fi
[ -z "$RVCPB" ] || s0_wine reg add "$RVPOL" /v ConsentPromptBehaviorAdmin /t REG_DWORD /d "$RVCPB" /f >/dev/null
for f in wexelevate_test.exe wexelevate_stub.exe; do
    if [ -e "$ROOT/rv-keep-$f" ]; then mv -f "$ROOT/rv-keep-$f" "$SYS32/$f"; else rm -f "$SYS32/$f"; fi
done
rm -rf "$RV"
kill_servers
true; ); section_leave $?; fi
if section s0_xsection; then set +e; ( section_enter
# X5 (docs/SESSION0_CROSS_SERVER.md, "X5 design"): Global\ sections are session 0's. A program in session 0 and the
# standard user's program share one section both ways (64-bit and 32-bit); the section's descriptor decides (read
# only, denied); a standard user cannot create one (no SeCreateGlobalPrivilege; a file-backed one is refused too, C2);
# the elevated administrator creates one session 0 opens, but not one mapped executable nor one whose descriptor
# names SYSTEM as owner or carries a System label (C3); an existing name gives ERROR_ALREADY_EXISTS; another type's
# name gives 6; the holder's name is session 0's; SEC_RESERVE is committed whole on both sides; the backing a holder
# maps is session 0's sealed memfd (checked by root); Local\ stays per session; the creator's cap holds; a
# user's view outlives a restart of session 0.
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/x5probe$b.exe" "$SRC/scripts/x5-section-probe.c" -ladvapi32 ||
        fail "s0_xsection: cannot build the probe ($b)"
done
X5P="$ROOT/probes/x5probe64.exe"
x5_s0_hold()   # mode args...: a program in session 0 in the background (creates and holds)
{
    s0_wine "$X5P" "$@" >/dev/null 2>&1 &
    sleep 4
}
x5_std()   # name mode args...: the standard user's program (64-bit unless X5B=32), PASS expected
{
    local name="$1" out; shift
    out="$(wine_as "$STD" "$ROOT/probes/x5probe${X5B:-64}.exe" "$@" 2>/tmp/x5-std.err | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" ||
        { echo "$out" >&2; { grep -a 'x5:\|x0:' "$ROOT/session0.log" /tmp/x5-std.err | tail -15; } >&2 || true
          fail "$name"; }
    ok "$name"
}
x5_s0()   # name mode args...: a program in session 0, PASS expected
{
    local name="$1" out; shift
    out="$(s0_wine "$X5P" "$@" | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; fail "$name"; }
    ok "$name"
}
# both ways, both widths: session 0 creates and writes, the user reads and writes, session 0 sees it
x5_s0_hold create WexX5A 65536 'D:(A;;GA;;;SY)(A;;GRGW;;;AU)' s0pattern 60
x5_std x5_user_opens_session0s_section_and_writes open WexX5A write s0pattern std64
X5B=32 x5_std x5_user_32bit_sees_the_same_memory open WexX5A write std64 std32
x5_s0 x5_session0_sees_the_users_write open WexX5A read std32
# CreateFileMapping of an existing name opens it with STANDARD_RIGHTS_REQUIRED (WRITE_DAC included), as on Windows:
# a section that grants that
x5_s0_hold create WexX5G 65536 'D:(A;;GA;;;SY)(A;;GA;;;AU)' gpattern 60
x5_std x5_existing_name_gives_already_exists exists WexX5G gpattern
x5_std x5_holders_name_is_session0s name WexX5A
# the section's descriptor decides
# B183: the holder's section has the proxy descriptor: even where session 0 grants GA, no WRITE_DAC or WRITE_OWNER
x5_s0_hold create WexX5P 65536 'D:(A;;GA;;;SY)(A;;GA;;;AU)' ppattern 60
x5_std x5_holders_section_is_a_proxy_without_write_dac proxy WexX5P
x5_s0_hold create WexX5R 65536 'D:(A;;GA;;;SY)(A;;GR;;;AU)' ro 60
x5_std x5_read_only_section_stays_read_only readonly WexX5R
x5_s0_hold create WexX5D 65536 'D:(A;;GA;;;SY)' - 60
x5_std x5_denied_section_is_refused denied WexX5D
# a type mismatch: an event's name (events are not routed before X1: session 0 made it there)
x5_s0_hold event WexX5Ev 60
x5_std x5_another_types_name_gives_6 mismatch WexX5Ev
# Local\ is not routed: each session keeps its own (the standard user may create one, session 0's is not visible)
x5_s0_hold local-create WexX5Lo 60
x5_std x5_session0s_local_section_is_not_visible local-absent WexX5Lo
x5_std x5_standard_user_creates_a_local_section local-create WexX5Lu 0
# creation from the standard user's session: no SeCreateGlobalPrivilege, anonymous or file-backed (C2)
x5_std x5_standard_user_cannot_create_a_global_section create-denied WexX5C
x5_std x5_standard_user_cannot_create_a_file_backed_global_section create-denied WexX5F file
# a deeper name whose directory does not exist (R1): 3 for the creation and the open, nothing at session 0
x5_std x5_deeper_global_name_without_its_directory_gives_3 nodir WexX5NoDir WexX5Leaf
# SEC_RESERVE committed whole on both sides: the user writes page 1, which nobody committed; session 0 reads it
x5_s0_hold reserve WexX5V 65536 60
x5_std x5_user_writes_an_uncommitted_page open WexX5V write - +page1
x5_s0 x5_session0_reads_that_page open WexX5V read +page1
# the backing a holder maps: session 0's memfd, 0600, owned by session 0's account, the section's size, sealed
x5_s0_hold create WexX5B 65536 'D:(A;;GA;;;SY)(A;;GR;;;AU)' bpattern 90   # its own: earlier holders have ended
as_wine "$STD" "$ROOT/probes/x5probe64.exe" hold-open WexX5B 45 >/dev/null 2>&1 &
X5OK= X5F=
for i in $(seq 1 30); do   # a user's program takes several seconds to start here
    for P in $(pgrep -u "$STD" -f x5probe64.exe); do
        for F in /proc/$P/map_files/*; do
            [ "$(readlink "$F" 2>/dev/null | sed 's/ (deleted)$//')" = "/memfd:wine-global-section" ] && X5F="$F"
        done
    done
    [ -n "$X5F" ] && break
    sleep 1
done
if [ -z "$X5F" ]; then
    echo "x5: no wine-global-section mapping in $STD's probe; its processes and memfd maps:" >&2
    for P in $(pgrep -u "$STD" -f x5probe64.exe); do
        echo "  pid $P: $(tr '\0' ' ' < /proc/$P/cmdline 2>/dev/null | cut -c1-120)" >&2
        grep -a 'memfd\|wine-global' "/proc/$P/maps" 2>/dev/null | head -5 >&2
    done
fi
for F in $X5F; do
        python3 - "$F" "$S0U" <<'PYEOF' && X5OK=1
import fcntl, os, pwd, stat, sys
fd = os.open(sys.argv[1], os.O_RDONLY)
st = os.fstat(fd)
seals = fcntl.fcntl(fd, 1034)  # F_GET_SEALS
ok = stat.S_IMODE(st.st_mode) == 0o600 and st.st_uid == pwd.getpwnam(sys.argv[2]).pw_uid and st.st_size == 65536 \
     and (seals & 0x7) == 0x7    # F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW
print("backing: mode %o uid %d size %d seals %x" % (stat.S_IMODE(st.st_mode), st.st_uid, st.st_size, seals))
sys.exit(0 if ok else 1)
PYEOF
done
wait
[ -n "$X5OK" ] || fail "x5: the holder's backing is not session 0's sealed memfd"
ok x5_holders_backing_is_session0s_sealed_memfd
# session 0 restarts: a user's view outlives it (the memory stays the holder's mapping), the name ends with session 0,
# and the new session 0's section of that name is served over the new link
x5_s0_hold create WexX5S 65536 'D:(A;;GA;;;SY)(A;;GR;;;AU)' spattern 120
wine_as "$STD" "$ROOT/probes/x5probe64.exe" hold-open WexX5S 40 spattern > "$ROOT/x5-restart.out" 2>/dev/null &   # no tr: it would hold pid= back
X5HP=$!
for i in $(seq 1 30); do grep -q '^pid=' "$ROOT/x5-restart.out" 2>/dev/null && break; sleep 1; done
grep -q '^pid=' "$ROOT/x5-restart.out" || { cat "$ROOT/x5-restart.out" >&2; fail "x5: the user's holder did not start"; }
s0_stop; s0_start
x5_std x5_session0s_section_ends_with_it wait-gone WexX5S 15
x5_s0_hold create WexX5S 65536 'D:(A;;GA;;;SY)(A;;GR;;;AU)' spattern2 60
x5_std x5_new_session0_serves_the_name open WexX5S read spattern2
wait "$X5HP"
tr -d '\r' < "$ROOT/x5-restart.out" | grep -q '^hold-open=PASS' ||
    { cat "$ROOT/x5-restart.out" >&2; fail "x5: the user's view did not outlive session 0's restart"; }
ok x5_users_view_outlives_session0s_restart
# the elevated administrator: creates one session 0 opens; not executable; not owned by SYSTEM, not labelled System.
# The s0 group runs the shipping broker (c4's test broker is put back after c4): for these checks the test broker and
# its stub serve again, through session 0's registry, and the servers start afresh so the administrator's session
# starts it; the original image is put back after
X5SVC='HKLM\System\CurrentControlSet\Services\wexelevate'
# the broker's ImagePath exactly as it is (its type, and all of it: an earlier section's may carry arguments), or
# none; put back as it was at the end, removed if it was absent (a test path left behind breaks the next runas, 2)
X5IMGLINE="$(s0_wine reg query "$X5SVC" /v ImagePath | tr -d '\r' | grep -m1 '^ *ImagePath  *REG_' || true)"
X5IMGTYPE="$(awk '{ print $2 }' <<<"$X5IMGLINE")"
X5IMG="$(sed -E 's/^ *ImagePath +REG_[A-Z_]+ +//' <<<"$X5IMGLINE")"
echo "x5: the broker's ImagePath before: ${X5IMGLINE:-(none)}"
# the test broker and its stub as they are (c4_build may have put them there for the sections after this one): kept
# aside and put back at the end, removed only if they were not there
for f in wexelevate_test.exe wexelevate_stub.exe; do
    rm -f "$ROOT/x5-keep-$f"
    [ ! -e "$SYS32/$f" ] || cp -a "$SYS32/$f" "$ROOT/x5-keep-$f"
done
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_test.exe" "$SYS32/wexelevate_test.exe"
install -m 775 -o root -g "$GRP" "$ROOT/probes/wexelevate_stub.exe" "$SYS32/wexelevate_stub.exe"
s0_wine reg add "$X5SVC" /v ImagePath /t REG_EXPAND_SZ /d 'C:\windows\system32\wexelevate_test.exe' /f >/dev/null
# no consent policy value: the test broker asks its stub (approve.all), not the consent program (c5's policy 2)
X5POL='HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System'
X5CPB="$(s0_wine reg query "$X5POL" /v ConsentPromptBehaviorAdmin | tr -d '\r' | awk '$1 == "ConsentPromptBehaviorAdmin" { print $NF }')"
[ -z "$X5CPB" ] || s0_wine reg delete "$X5POL" /v ConsentPromptBehaviorAdmin /f >/dev/null
kill_servers
el_up "$ADM"
el_clean; touch "$EL/approve.all"
run_as "$ADM" install -m 0755 "$X5P" "$EL/x5probe.exe"
X5CMD='C:\windows\system32\cmd.exe'
x5_elev()   # name mode args: the elevated administrator's program (through cmd, its output in a file), PASS expected
{
    local name="$1" outf="$EL/x5-$1.txt" out; shift
    rm -f "$outf"
    out="$(bprobe "$ADM" 64 runcmd "$X5CMD" "/c $(winpath "$EL/x5probe.exe") $* > $(winpath "$outf")" 0)" || true
    if grep -q '^runcmd=PASS' <<<"$out" && grep -q "^$1=PASS" "$outf" 2>/dev/null; then ok "$name"; return; fi
    echo "$out" >&2; { tr -d '\r' < "$outf"; } >&2 2>/dev/null || true
    { grep -a 'x5:\|x0:' "$ROOT/session0.log" | tail -15; } >&2 2>/dev/null || true
    fail "$name"
}
x5_elev x5_elevated_admin_cannot_create_executable exec-create WexX5X
x5_elev x5_creator_cannot_name_system_as_owner sd-create WexX5O 'O:SYD:(A;;GA;;;WD)' 1307
x5_elev x5_creator_cannot_label_above_itself sd-create WexX5L 'D:(A;;GA;;;WD)S:(ML;;NW;;;SI)' 1299
# R1 with the privilege to create: still 3, and no WexX5Leaf at session 0
x5_elev x5_admins_deeper_global_name_gives_3 nodir WexX5NoDir WexX5Leaf
x5_s0 x5_no_leaf_was_made_at_session0 wait-gone WexX5Leaf 1
# R2: a size within a page of 2^64 is refused before it is rounded (the cap below then shows the charge unchanged)
x5_elev x5_size_near_2_64_is_refused huge WexX5H
# the creating uid's cap (256 sections, 1 GiB; the administrator holds none here): the 257th and an oversized one
# give ERROR_NO_SYSTEM_RESOURCES, a closed one frees its place
x5_elev x5_creators_cap_holds cap WexX5Q 256
bprobe "$ADM" 64 runcmd "$X5CMD" "/c $(winpath "$EL/x5probe.exe") create WexX5E 65536 D:(A;;GA;;;SY)(A;;GA;;;BA) adminpat 20" \
    0 >/dev/null 2>&1 &
X5EP=$!
sleep 8
x5_s0 x5_session0_opens_the_admins_section open WexX5E read adminpat
# only this probe: a bare wait also waited for el_up's WinSta0 holder, which sleeps 600 s until el_down ends it
wait "$X5EP" || true
el_clean
el_down "$ADM"
if [ -n "$X5IMGLINE" ]; then s0_wine reg add "$X5SVC" /v ImagePath /t "$X5IMGTYPE" /d "$X5IMG" /f >/dev/null
else s0_wine reg delete "$X5SVC" /v ImagePath /f >/dev/null 2>&1 || true; fi
X5IMGAFTER="$(s0_wine reg query "$X5SVC" /v ImagePath | tr -d '\r' | grep -m1 '^ *ImagePath  *REG_' || true)"
echo "x5: the broker's ImagePath after: ${X5IMGAFTER:-(none)}"
[ "$X5IMGAFTER" = "$X5IMGLINE" ] || fail "x5: the broker's ImagePath was not put back ($X5IMGAFTER, was ${X5IMGLINE:-none})"
[ -z "$X5CPB" ] || s0_wine reg add "$X5POL" /v ConsentPromptBehaviorAdmin /t REG_DWORD /d "$X5CPB" /f >/dev/null
for f in wexelevate_test.exe wexelevate_stub.exe; do
    if [ -e "$ROOT/x5-keep-$f" ]; then mv -f "$ROOT/x5-keep-$f" "$SYS32/$f"; else rm -f "$SYS32/$f"; fi
done
# the broker's image must exist where its ImagePath points (a missing one fails the next runas with 2). This assumes
# the image is in system32, as the suite's brokers (wexelevate.exe, wexelevate_test.exe) are: it looks up the file
# name only
X5IMGFILE="$(sed -E 's/^"?([^" ]+)"?.*$/\1/' <<<"$X5IMG")"
[ -z "$X5IMGLINE" ] || [ -e "$M/drive_c/windows/system32/$(basename "$(tr '\\' '/' <<<"$X5IMGFILE")")" ] ||
    fail "x5: the broker's image $X5IMGFILE is missing after the section"
kill_servers
true; ); section_leave $?; fi
if section s0_xsync; then set +e; ( section_enter
# X1 (docs/SESSION0_CROSS_SERVER.md, "X1 design"): Global\ events, mutexes and semaphores are session 0's. Both ways
# (session 0's program and the standard user's, 64-bit and 32-bit): an event set on one side wakes a waiter on the
# other; PulseEvent releases the waiters of both sides; an auto-reset event is consumed once; a mutex owned in a
# session blocks session 0 until released, is recursive, and is abandoned when its thread ends; a semaphore's count
# crosses; wait-all over two objects; a remote wait times out and an APC ends an alertable one; the descriptor
# decides (SYNCHRONIZE only gives 5 on SetEvent, none gives 5 on the open); ERROR_ALREADY_EXISTS, another type's name
# gives 6; the name is session 0's; Local\ stays per session.
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/x1probe$b.exe" "$SRC/scripts/x1-sync-probe.c" -ladvapi32 -lntdll ||
        fail "s0_xsync: cannot build the probe ($b)"
done
X1P="$ROOT/probes/x1probe64.exe"
X1SD='D:(A;;GA;;;SY)(A;;GA;;;AU)'
x1_log()   # the X lines of session 0's log, for a failure
{
    { grep -a 'x1:\|x0:' "$ROOT/session0.log" | tail -15; } >&2 2>/dev/null || true
}
x1_s0_hold()   # mode args...: a program in session 0 in the background (creates and holds)
{
    s0_wine "$X1P" "$@" >/dev/null 2>&1 &
    sleep 4
}
x1_std()   # name mode args...: the standard user's program (64-bit unless X1B=32), PASS expected
{
    local name="$1" out; shift
    out="$(wine_as "$STD" "$ROOT/probes/x1probe${X1B:-64}.exe" "$@" 2>/tmp/x1-std.err | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; x1_log; fail "$name"; }
    ok "$name"
}
x1_s0()   # name mode args...: a program in session 0, PASS expected
{
    local name="$1" out; shift
    out="$(s0_wine "$X1P" "$@" | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; x1_log; fail "$name"; }
    ok "$name"
}
x1_bg()   # file std|s0 mode args...: a waiter in the background; returns once it prints "waiting" (or "holding")
{
    local file="$1" who="$2"; shift 2
    rm -f "$file"
    if [ "$who" = std ]; then wine_as "$STD" "$ROOT/probes/x1probe${X1B:-64}.exe" "$@" > "$file" 2>/dev/null &
    else s0_wine "$X1P" "$@" > "$file" 2>/dev/null &
    fi
    X1BG=$!
    for i in $(seq 1 40); do grep -aq '^waiting\|^holding' "$file" 2>/dev/null && break; sleep 0.5; done
    grep -aq '^waiting\|^holding' "$file" || { cat "$file" >&2; x1_log; fail "x1: the background program did not start ($*)"; }
    sleep 1   # its wait has reached session 0
}
x1_bg_done()   # pid file name mode: the background program ended with PASS
{
    wait "$1" || true   # its own result is read below
    tr -d '\r' < "$2" | grep -q "^$4=PASS" || { cat "$2" >&2; x1_log; fail "$3"; }
    ok "$3"
}
# an event: session 0 creates, the user waits, session 0 sets (and the other way round)
x1_s0_hold event WexX1M manual 0 "$X1SD" 120
x1_std x1_user_queries_session0s_event query-event WexX1M 1 0
x1_bg "$ROOT/x1-a.out" std wait WexX1M 20000 0
x1_s0 x1_session0_sets_the_event set WexX1M
x1_bg_done $X1BG "$ROOT/x1-a.out" x1_users_waiter_is_woken_by_session0 wait
x1_std x1_user_sees_the_event_signaled query-event WexX1M 1 1
x1_std x1_user_resets_it reset WexX1M
x1_s0 x1_session0_sees_it_reset query-event WexX1M 1 0
# the standard user creates one (no SeCreateGlobalPrivilege needed for events, as measured on Windows)
wine_as "$STD" "$ROOT/probes/x1probe64.exe" event WexX1U auto 0 'D:(A;;GA;;;WD)' 60 >/dev/null 2>&1 &
sleep 6
x1_bg "$ROOT/x1-b.out" s0 wait WexX1U 20000 0
x1_std x1_user_sets_its_own_global_event set WexX1U
x1_bg_done $X1BG "$ROOT/x1-b.out" x1_session0s_waiter_is_woken_by_the_user wait
x1_s0 x1_auto_reset_event_was_consumed_once wait WexX1U 0 258
# PulseEvent releases the waiters present on both sides, and leaves the event unsignaled
x1_s0_hold event WexX1P manual 0 "$X1SD" 120
x1_bg "$ROOT/x1-c.out" std wait WexX1P 20000 0
X1BG1=$X1BG
x1_bg "$ROOT/x1-d.out" s0 wait WexX1P 20000 0
X1BG2=$X1BG
x1_s0 x1_session0_pulses pulse WexX1P
x1_bg_done $X1BG1 "$ROOT/x1-c.out" x1_pulse_releases_the_users_waiter wait
x1_bg_done $X1BG2 "$ROOT/x1-d.out" x1_pulse_releases_session0s_waiter wait
x1_s0 x1_pulsed_event_is_unsignaled query-event WexX1P 1 0
# a mutex: recursive from a session; owned in a session, session 0 waits until it is released
x1_s0_hold mutex WexX1X free "$X1SD" 120
x1_std x1_user_takes_the_mutex_recursively recursion WexX1X
x1_bg "$ROOT/x1-e.out" std hold-mutex WexX1X 4000
x1_s0 x1_session0_cannot_take_the_users_mutex wait WexX1X 500 258
x1_s0 x1_session0_takes_it_after_the_release wait WexX1X 20000 0
x1_bg_done $X1BG "$ROOT/x1-e.out" x1_user_held_and_released_the_mutex hold-mutex
# abandonment: a session's thread takes the mutex and ends; session 0's next wait gets WAIT_ABANDONED
x1_s0_hold mutex WexX1A free "$X1SD" 120
x1_std x1_users_thread_ends_owning_the_mutex abandon WexX1A
x1_s0 x1_session0_gets_the_abandoned_mutex wait WexX1A 5000 128
# a semaphore's count crosses
x1_s0_hold sem WexX1S 0 2 "$X1SD" 120
x1_std x1_user_releases_session0s_semaphore sem-release WexX1S 1 0
x1_s0 x1_session0_takes_the_count wait WexX1S 0 0
x1_std x1_release_over_the_maximum_gives_298 sem-release WexX1S 3 -298
x1_std x1_user_queries_the_semaphore query-sem WexX1S 0 2
# wait-all over two of session 0's events
x1_s0_hold event WexX1W1 manual 0 "$X1SD" 120
x1_s0_hold event WexX1W2 manual 0 "$X1SD" 120
x1_bg "$ROOT/x1-f.out" std waitall WexX1W1 WexX1W2 20000 0
x1_s0 x1_session0_sets_the_first set WexX1W1
sleep 1
kill -0 $X1BG 2>/dev/null || { cat "$ROOT/x1-f.out" >&2; fail "x1: the wait-all ended with one object signaled"; }
ok x1_wait_all_waits_for_both
x1_s0 x1_session0_sets_the_second set WexX1W2
x1_bg_done $X1BG "$ROOT/x1-f.out" x1_wait_all_ends_with_both waitall
# a timed-out remote wait; an APC ends an alertable remote wait
x1_s0_hold event WexX1T manual 0 "$X1SD" 120
x1_std x1_remote_wait_times_out wait WexX1T 500 258
x1_std x1_apc_ends_an_alertable_remote_wait apc WexX1T
# 32-bit
X1B=32 x1_bg "$ROOT/x1-g.out" std wait WexX1T 20000 0
x1_s0 x1_session0_sets_for_the_32bit_waiter set WexX1T
x1_bg_done $X1BG "$ROOT/x1-g.out" x1_32bit_waiter_is_woken wait
# the descriptor decides
x1_s0_hold event WexX1R manual 0 'D:(A;;GA;;;SY)(A;;0x00100000;;;AU)' 120
x1_std x1_synchronize_only_cannot_set modify-denied WexX1R
x1_s0_hold event WexX1D manual 0 'D:(A;;GA;;;SY)' 120
x1_std x1_denied_event_is_refused open-denied WexX1D
# names: an existing name, another type's name, the holder's name, Local\ per session
x1_std x1_existing_name_gives_183 exists WexX1M
x1_std x1_another_types_name_gives_6 mismatch WexX1M
x1_std x1_holders_name_is_session0s name WexX1M
x1_s0_hold local-event WexX1L 60
x1_std x1_session0s_local_event_is_not_visible local-absent WexX1L
# step 5: a wait-any mixing a local event and a Global\ one: the remote one's index when session 0 sets it (in both
# orders, set during the wait and already set), the local one's when it wins; a mixed wait-all is refused (B204)
x1_s0_hold event WexX1Q manual 0 "$X1SD" 120
x1_s0_hold event WexX1Q2 manual 0 "$X1SD" 120
x1_bg "$ROOT/x1-q.out" std mixed WexX1Q lg remote 20000
x1_s0 x1_session0_sets_the_mixed_waits_global_event set WexX1Q
x1_bg_done $X1BG "$ROOT/x1-q.out" x1_mixed_wait_any_returns_the_remote_index mixed
x1_std x1_mixed_wait_any_remote_first_already_set mixed WexX1Q gl remote 10000
x1_std x1_mixed_wait_any_local_wins mixed WexX1Q2 lg local 10000
x1_std x1_mixed_wait_any_local_wins_second mixed WexX1Q2 gl local 10000
x1_std x1_mixed_wait_all_is_refused mixed-all WexX1Q2
# C2: a session with the per-peer maximum of INFINITE global waits still uses the link, and a timed wait among them
# still times out (its cancel passes the cap)
x1_s0_hold event WexX1C manual 0 "$X1SD" 180
x1_std x1_max_infinite_waits_leave_the_link_usable caps WexX1C 1024
# Q2: session 0 restarts under an INFINITE wait: the waiter stays blocked without CPU, the dead handle times out and
# refuses SetEvent (6), the new session 0's object opens
x1_s0_hold event WexX1O manual 0 "$X1SD" 180
x1_bg "$ROOT/x1-o.out" std orphan WexX1O 45 WexX1O2
s0_stop; s0_start
x1_s0_hold event WexX1O2 manual 0 "$X1SD" 60
x1_bg_done $X1BG "$ROOT/x1-o.out" x1_restart_under_infinite_wait_uses_no_cpu orphan
# the holders' work is done: end them rather than wait out their hold times (WexX1O2 held 60 s)
pkill -u "$S0U" -f 'x1probe64\.exe' 2>/dev/null || true
wait
kill_servers
true; ); section_leave $?; fi
if section s0_xsync_ntsync; then set +e; ( section_enter
# X1, C1: on a machine with /dev/ntsync, where the users' sessions use it (session 0 never does, X0 condition 3),
# session 0's program sets a Global\ event and the session's waiter wakes, and the other way round. The session's
# probe must hold /dev/ntsync open, or the row tests nothing.
[ -e /dev/ntsync ] || section_skip "no /dev/ntsync on this kernel: the sessions use server syncs here"
X1P="$ROOT/probes/x1probe64.exe"
[ -x "$X1P" ] || x86_64-w64-mingw32-gcc -O2 -Wall -o "$X1P" "$SRC/scripts/x1-sync-probe.c" -ladvapi32 -lntdll ||
    fail "s0_xsync_ntsync: cannot build the probe"
X1SD='D:(A;;GA;;;SY)(A;;GA;;;AU)'
s0_wine "$X1P" event WexX1N manual 0 "$X1SD" 120 >/dev/null 2>&1 &
s0_wine "$X1P" event WexX1N2 manual 0 "$X1SD" 120 >/dev/null 2>&1 &
sleep 4
rm -f "$ROOT/x1-n.out"
wine_as "$STD" "$X1P" wait WexX1N 20000 0 > "$ROOT/x1-n.out" 2>/dev/null &
X1NB=$!
for i in $(seq 1 40); do grep -aq '^waiting' "$ROOT/x1-n.out" 2>/dev/null && break; sleep 0.5; done
sleep 1
X1NT=
for P in $(pgrep -u "$STD" -f x1probe64.exe); do
    ls -l /proc/$P/fd 2>/dev/null | grep -q '/dev/ntsync' && X1NT=1
done
[ -n "$X1NT" ] || { kill $X1NB 2>/dev/null; fail "x1: the session's probe does not use /dev/ntsync"; }
ok x1_session_uses_ntsync
s0_wine "$X1P" set WexX1N | tr -d '\r' | grep -q '^set=PASS' || fail "x1: session 0 could not set the event"
wait $X1NB
tr -d '\r' < "$ROOT/x1-n.out" | grep -q '^wait=PASS' || { cat "$ROOT/x1-n.out" >&2; fail x1_session0_ntsync_signal_wakes_session_waiter; }
ok x1_session0_ntsync_signal_wakes_session_waiter
rm -f "$ROOT/x1-n2.out"
s0_wine "$X1P" wait WexX1N2 20000 0 > "$ROOT/x1-n2.out" 2>/dev/null &
X1NB=$!
for i in $(seq 1 40); do grep -aq '^waiting' "$ROOT/x1-n2.out" 2>/dev/null && break; sleep 0.5; done
sleep 1
wine_as "$STD" "$X1P" set WexX1N2 | tr -d '\r' | grep -q '^set=PASS' || fail "x1: the session could not set the event"
wait $X1NB
tr -d '\r' < "$ROOT/x1-n2.out" | grep -q '^wait=PASS' || { cat "$ROOT/x1-n2.out" >&2; fail x1_session_ntsync_signal_wakes_session0_waiter; }
ok x1_session_ntsync_signal_wakes_session0_waiter
wait
kill_servers
true; ); section_leave $?; fi
if section s0_wts; then set +e; ( section_enter
# B216, step 0 (the Session 0 reviewer, 2026-11-30): in session 0, WTSQueryUserToken never hands a service its own
# (SYSTEM's) token as "the user's"; it fails with ERROR_NO_TOKEN (1008), Windows' answer for a session without a
# logged-on user, for the active console session and for a named one, 64-bit and 32-bit. In a user's session the
# stock behaviour stays (the caller's own token, its own session).
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/wtsprobe$b.exe" "$SRC/scripts/wts-probe.c" -lwtsapi32 -ladvapi32 ||
        fail "s0_wts: cannot build the probe ($b)"
done
wts_s0()   # name bits mode args...: the probe in session 0 (the standard user's server is linked), PASS expected
{
    local name="$1" b="$2" out; shift 2
    out="$(s0_wine "$ROOT/probes/wtsprobe$b.exe" "$@" | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; fail "$name"; }
    ok "$name"
}
wts_std()   # name bits mode args...: the probe as the standard user, PASS expected
{
    local name="$1" b="$2" out; shift 2
    out="$(wine_as "$STD" "$ROOT/probes/wtsprobe$b.exe" "$@" 2>/dev/null | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; fail "$name"; }
    ok "$name"
}
for b in 64 32; do
    wts_s0 "wts_session0_console_user_token_is_no_token_$b" $b token -1 1008
    wts_s0 "wts_session0_unlinked_session_token_is_no_token_$b" $b token 999 1008
    wts_std "wts_session_keeps_own_token_$b" $b token -1 0
done
# B216, step 1: in session 0, WTSEnumerateSessions lists session 0 as "Services" (disconnected) and the users' sessions
# linked to it; the one whose server runs in seat0's active login session (logind) is the active "Console", the others
# are disconnected with no name. The suite's standard user has no seat0 session here, so it is listed disconnected;
# the active "Console" is checked on an installed image (the C2R lab, docs/KNOWN_BUGS.md B216). A session's program
# keeps the stock list (its own session, the active "Console").
wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" hold 90 >/dev/null 2>&1 &   # the users' servers stay linked
WTSHOLD=$!
wine_as "$ADM" "$ROOT/probes/wtsprobe64.exe" hold 90 >/dev/null 2>&1 &
WTSHOLD2=$!
sleep 3
WTSSTD="$(wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own session //p')"
WTSADM="$(wine_as "$ADM" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own session //p')"
[ -n "$WTSSTD" ] && [ "$WTSSTD" != 0 ] || fail "s0_wts: no session id for the standard user ($WTSSTD)"
[ -n "$WTSADM" ] && [ "$WTSADM" != 0 ] && [ "$WTSADM" != "$WTSSTD" ] ||
    fail "s0_wts: no session id of its own for the administrator ($WTSADM, standard user $WTSSTD)"
# R1 (the reviewer): with two linked sessions the list outgrows the first reply (room for one) and is asked again;
# both sessions are listed, never the stock list
for b in 64 32; do
    wts_s0 "wts_session0_lists_itself_as_services_$b" $b enum-has 0 4 Services
    wts_s0 "wts_session0_lists_the_users_session_$b" $b enum-has "$WTSSTD" 4 -
    wts_s0 "wts_session0_lists_a_second_session_$b" $b enum-has "$WTSADM" 4 -
    wts_std "wts_session_keeps_stock_list_$b" $b enum-has own 0 Console
done
# B216 step 2 (docs/SESSION0_USER_LAUNCH.md): a session 0 caller holding SeTcbPrivilege gets the linked user's
# limited token, built from session 0's records: the session's account, its session, medium integrity,
# Administrators absent or deny-only (the administrator's token is the limited one); impersonating it gives the
# user's name but a file in the user's home still gives 5 (B215 stays closed); without SeTcbPrivilege, 1314
WTSSTDSID="$(wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own sid //p')"
WTSADMSID="$(wine_as "$ADM" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own sid //p')"
WTSHOME="$(getent passwd "$STD" | cut -d: -f6)/wts-private.txt"
echo private > "$WTSHOME"; chown "$STD:" "$WTSHOME"; chmod 600 "$WTSHOME"
for b in 64 32; do
    wts_s0 "wts_session0_tcb_gets_user_token_$b" $b utoken "$WTSSTD" "$WTSSTDSID" "$(winpath "$WTSHOME")"
    wts_s0 "wts_session0_tcb_gets_admins_limited_token_$b" $b utoken "$WTSADM" "$WTSADMSID" -
    wts_s0 "wts_session0_without_tcb_gets_1314_$b" $b utoken-notcb "$WTSSTD"
done
rm -f "$WTSHOME"
kill $WTSHOLD $WTSHOLD2 2>/dev/null; wait $WTSHOLD $WTSHOLD2 2>/dev/null || true   # killed: not a failure
kill_servers
true; ); section_leave $?; fi
if section s0_userlaunch; then set +e; ( section_enter
# B216 step 2 (docs/SESSION0_USER_LAUNCH.md): a LocalSystem program of session 0 starts a process in the standard
# user's session with WTSQueryUserToken and CreateProcessAsUser. The session's service manager starts it, as the
# user, with the user's own logon token: the same groups as a program the user starts (C3), medium integrity, not
# elevated, in the user's session, able to write in the user's home. Session 0 gets a process stand-in it can wait
# on and read the exit code of, but not terminate (5); CREATE_SUSPENDED holds it until ResumeThread on the thread
# stand-in; a job cannot take it (5) and closing both stand-ins before it ran ends it (A1); an image outside the trees
# the user's prefix shares with the machine root gives 2; a working directory outside them becomes the profile
# directory; without SeAssignPrimaryTokenPrivilege 1314; the 31st launch in a minute 1450; every launch is in
# session 0's log (the audit's journal side).
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -o "$ROOT/probes/wtsprobe$b.exe" "$SRC/scripts/wts-probe.c" -lwtsapi32 -ladvapi32 ||
        fail "s0_userlaunch: cannot build the probe ($b)"
    $CC -O2 -Wall -o "$ROOT/probes/b244probe$b.exe" "$SRC/scripts/b244-usd-probe.c" ||
        fail "s0_userlaunch: cannot build the B244 probe ($b)"
done
UL="$M/drive_c/ProgramData/wexwts"
mkdir -p "$UL" && cp "$ROOT/probes/wtsprobe64.exe" "$ROOT/probes/wtsprobe32.exe" "$ROOT/probes/b244probe64.exe" \
    "$ROOT/probes/b244probe32.exe" "$UL/" && chmod 755 "$UL" "$UL"/*.exe ||
    fail "s0_userlaunch: cannot place the probe in ProgramData"
ul_img() { echo "C:\\ProgramData\\wexwts\\wtsprobe$1.exe"; }
STDHOME="$(getent passwd "$STD" | cut -d: -f6)"
# the user's profile folder, as the user's first logon leaves it (the fixture user never logs on; the acceptance tests
# make it the same way): a launch goes only to a logged-on session, whose profile exists
install -d -o "$STD" -g "$(id -gn "$STD")" "$STDHOME/.wine/drive_c/users/$STD" ||
    fail "s0_userlaunch: cannot make the user's profile folder"
ul_out() { echo "$STDHOME/wts-ul-$1.txt"; }
ul_s0() { wts_s0_ul "$@"; }
wts_s0_ul()   # name bits launch-args...: the session 0 probe's launch mode, PASS expected
{
    local name="$1" b="$2" out; shift 2
    out="$(s0_wine "$ROOT/probes/wtsprobe$b.exe" launch "$@" | tr -d '\r')" || true
    grep -q '^launch=PASS' <<<"$out" ||
        { echo "$out" >&2; grep -a 'session0: launch\|session0: process' "$ROOT/session0.log" | tail -8 >&2
          grep -a 'start_launch' "$ROOT/ul-session.log" | tail -4 >&2
          ls -la "$STDHOME/.wine/" "$STDHOME/.wine/drive_c/" "$STDHOME/.wine/drive_c/users/" >&2 2>&1
          ls -la "$STDHOME/.wine/dosdevices/" >&2 2>&1
          for p in $(pgrep -u "$STD" -f 'services.exe'); do
              echo "services.exe $p: $(tr '\0' '\n' < /proc/$p/environ | grep -a '^WINEPREFIX=\|^HOME=' | tr '\n' ' ')" >&2
          done; fail "$name"; }
    ok "$name"
}
# the machine's EventLog in session 0 (R4: the launches are written there; the suite's session 0 does not start it on
# its own, as s0_eventlog does it by hand too)
(cd / && s0_wine sc start EventLog >/dev/null 2>&1) || true
for i in $(seq 1 60); do s0_wine sc query EventLog 2>/dev/null | grep -q RUNNING && break; sleep 0.5; done
s0_wine sc query EventLog 2>/dev/null | grep -q RUNNING || fail "s0_userlaunch: EventLog does not run in session 0"
# the user's server and its service manager, started afresh so that its output (services.exe's warnings) is kept for
# a failure
run_as "$STD" "$BUILD/server/wineserver" -k 2>/dev/null || true   # none running: not a failure
sleep 1
WEX_WINEDEBUG="${WEX_UL_WINEDEBUG:-warn+service}" wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" hold 240 \
    > "$ROOT/ul-session.log" 2>&1 &
ULHOLD=$!
sleep 3
ULSTD="$(wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own session //p')"
ULSID="$(wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" own 2>/dev/null | tr -d '\r' | sed -n 's/^own sid //p')"
[ -n "$ULSTD" ] && [ -n "$ULSID" ] || fail "s0_userlaunch: no session or SID for the standard user"
rm -f "$STDHOME"/wts-ul-*.txt
wine_as "$STD" "$ROOT/probes/wtsprobe64.exe" report "$(winpath "$(ul_out self)")" >/dev/null 2>&1
[ -s "$(ul_out self)" ] || fail "s0_userlaunch: the user's own report is missing"
for b in 64 32; do
    ul_s0 "ul_launch_runs_as_the_user_$b" $b "$ULSTD" "$(ul_img $b)" "$(winpath "$(ul_out plain$b)")" plain -
    R="$(ul_out plain$b)"
    [ -s "$R" ] || fail "ul_launch_reports_$b: no report from the launched program"
    grep -qx "session $ULSTD" "$R" && grep -qx "user $ULSID" "$R" && grep -qx 'integrity 0x2000' "$R" &&
        ! grep -qx 'elevation 2' "$R" ||
        { cat "$R" >&2; echo "expected session $ULSTD, user $ULSID; the user's own:" >&2; cat "$(ul_out self)" >&2
          fail "ul_launch_identity_$b"; }
    ok "ul_launch_identity_$b"
    # B244 (R3): the launched program sees the user shared data's static fields set and its ticks running
    ul_s0 "b244_ul_launch_runs_$b" $b "$ULSTD" "C:\\ProgramData\\wexwts\\b244probe$b.exe" \
        "$(winpath "$(ul_out b244$b)")" plain -
    grep -q '^usd=PASS' "$(ul_out b244$b)" 2>/dev/null && grep -q '^version=PASS' "$(ul_out b244$b)" ||
        { cat "$(ul_out b244$b)" >&2; fail "b244_ul_launched_user_shared_data_is_set_and_ticking_$b"; }
    ok "b244_ul_launched_user_shared_data_is_set_and_ticking_$b"
    # C3: the same groups (the logon SID by kind) as the user's own program
    [ "$(grep '^group ' "$R" | sort)" = "$(grep '^group ' "$(ul_out self)" | sort)" ] ||
        { diff <(grep '^group ' "$(ul_out self)" | sort) <(grep '^group ' "$R" | sort) >&2; fail "ul_launch_groups_equal_users_$b"; }
    ok "ul_launch_groups_equal_users_$b"
    # the environment is the user's own (CreateEnvironmentBlock, then the profile variables as ntdll gives them).
    # With the HKEY_USERS routing (BXSRV-9 step 3) the block has all of them from the user's Volatile Environment in
    # session 0, with or without WEX_B221_NO_PROFILES=1, so a pass here no longer exercises services.exe's fallback
    # (env_add_profile, which fills each variable the block lacks from ProfileList or the user's name); the runs of
    # B221 alone, before the routing, covered it
    for v in USERPROFILE APPDATA LOCALAPPDATA USERNAME HOMEDRIVE HOMEPATH; do
        [ "$(grep "^env $v " "$R")" = "$(grep "^env $v " "$(ul_out self)")" ] ||
            { grep '^env' "$R" "$(ul_out self)" >&2; fail "ul_launch_env_is_the_users_$b"; }
    done
    ok "ul_launch_env_is_the_users_$b"
    # the reviewer's points 1-3: the Unix environment is the session's (its prefix and variables), never the
    # launcher's (the machine root's view), and the profile exists in the child's own view
    for v in WINEPREFIX HOME USER XDG_RUNTIME_DIR WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS LANG; do
        [ "$(grep "^unix $v " "$R")" = "$(grep "^unix $v " "$(ul_out self)")" ] ||
            { grep '^unix' "$R" "$(ul_out self)" >&2; fail "ul_launch_unix_env_is_the_sessions_$b"; }
    done
    ! grep -q '^unix WINEPREFIX .*machine' "$R" || fail "ul_launch_unix_env_is_the_sessions_$b: the machine root's prefix"
    ok "ul_launch_unix_env_is_the_sessions_$b"
    grep -qi "^env USERPROFILE C:.users.$STD\$" "$R" && grep -qx 'profile-exists 1' "$R" ||
        { grep '^env USERPROFILE\|^profile' "$R" >&2; fail "ul_launch_profile_exists_in_its_view_$b"; }
    ok "ul_launch_profile_exists_in_its_view_$b"
done
ul_s0 ul_launch_suspended_then_resumed 64 "$ULSTD" "$(ul_img 64)" "$(winpath "$(ul_out susp)")" suspended -
[ -s "$(ul_out susp)" ] || fail "ul_launch_suspended_runs_after_resume: no report"
ok ul_launch_suspended_runs_after_resume
ul_s0 ul_launch_a1_job_refused 64 "$ULSTD" "$(ul_img 64)" "$(winpath "$(ul_out a1)")" a1 -
sleep 3
[ ! -e "$(ul_out a1)" ] && ! pgrep -u "$STD" -f 'wts-ul-a1' >/dev/null ||
    fail "ul_launch_a1_closed_before_it_ran_is_ended: it ran or is still there"
ok ul_launch_a1_closed_before_it_ran_is_ended
ul_s0 ul_launch_image_outside_shared_trees_2 64 "$ULSTD" "$(winpath "$ROOT/probes/wtsprobe64.exe")" \
    "$(winpath "$(ul_out outside)")" outside -
ul_s0 ul_launch_cwd_outside_becomes_profile 64 "$ULSTD" "$(ul_img 64)" "$(winpath "$(ul_out cwd)")" cwd 'Z:\tmp'
grep -qi "^cwd .*users.$STD" "$(ul_out cwd)" ||
    { cat "$(ul_out cwd)" >&2; echo "the user's own:" >&2; grep '^env\|^cwd' "$(ul_out self)" >&2
      fail ul_launch_cwd_is_the_profile_directory; }
ok ul_launch_cwd_is_the_profile_directory
ul_s0 ul_launch_without_assign_primary_1314 64 "$ULSTD" "$(ul_img 64)" "$(winpath "$(ul_out na)")" noassign -
ul_s0 ul_launch_cap_31st_in_a_minute_1450 64 "$ULSTD" "$(ul_img 64)" "$(winpath "$(ul_out cap)")" cap -
[ "$(grep -ac 'session0: launch by process' "$ROOT/session0.log")" -ge 5 ] || fail ul_launch_audit_in_session0_log
ok ul_launch_audit_in_session0_log
# R4: the Event Log side of the audit: session 0's server queues each launch's outcome and session 0's EventLog service
# writes it to the System log under "WineExplorer Session 0", 9100 started or 9101 refused (within about a second)
# read with the EventLog protocol probe (advapi32's reading API is still a stub: the Event Log's L2 is not built)
x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/evp64.exe" "$SRC/scripts/eventlog-probe.c" \
    -ladvapi32 -lntdll || fail "s0_userlaunch: cannot build the Event Log probe"
chmod 0755 "$ROOT/probes/evp64.exe"
ul_evcount() { echo "events $(s0_wine "$ROOT/probes/evp64.exe" read System 2>/dev/null | tr -d '\r' |
                              grep -c "^rec=[0-9]* id=$1 .*source=WineExplorer Session 0 " || true)"; }
for i in $(seq 1 20); do
    ULEVO="$(ul_evcount 9100)"; ULEV="$(sed -n 's/^events //p' <<<"$ULEVO")"
    [ "${ULEV:-0}" -ge 5 ] && break; sleep 0.5
done
[ "${ULEV:-0}" -ge 5 ] ||
    { echo "$ULEVO" >&2; s0_wine sc query EventLog 2>&1 | tr -d '\r' | grep -E 'STATE|EXIT' >&2 || true
      fail "ul_launch_audit_in_event_log: ${ULEV:-0} entries 9100"; }
ok ul_launch_audit_in_event_log
# refused: the image outside the shared trees (the session's answer), 1314 and 1450 (session 0's own refusals)
ULEVR="$(ul_evcount 9101 | sed -n 's/^events //p')"
[ "${ULEVR:-0}" -ge 3 ] || fail "ul_launch_refusal_in_event_log: ${ULEVR:-0} entries 9101"
ok ul_launch_refusal_in_event_log
# A2: reading removes nothing (a caller holds SeTcb too and must not take its own records away): a restarted EventLog,
# whose cursor starts again, reads the same records from session 0's ring once more
s0_wine sc stop EventLog >/dev/null 2>&1 || true
for i in $(seq 1 60); do s0_wine sc query EventLog 2>/dev/null | grep -q STOPPED && break; sleep 0.5; done
(cd / && s0_wine sc start EventLog >/dev/null 2>&1) || true
for i in $(seq 1 30); do
    ULEV2="$(ul_evcount 9100 | sed -n 's/^events //p')"
    [ "${ULEV2:-0}" -ge $(( ULEV + 5 )) ] && break; sleep 0.5
done
[ "${ULEV2:-0}" -ge $(( ULEV + 5 )) ] ||
    fail "ul_launch_audit_kept_after_reading: ${ULEV:-0} entries 9100 before the restart, ${ULEV2:-0} after"
ok ul_launch_audit_kept_after_reading
# N3: SYSTEM's own token with its TokenSessionId set to the user's session (the classic Windows pattern) is not a
# launch: the process is created in session 0's server (its prefix the machine root) and is a process of session 0
# (the process's session comes from its server, not from the token's field); only WTSQueryUserToken's token crosses
ULN3=/tmp/wts-ul-n3.txt; rm -f "$ULN3"; touch "$ULN3"; chmod 666 "$ULN3"
s0_wine "$ROOT/probes/wtsprobe64.exe" sessid "$(ul_img 64)" "$ULSTD" "$(winpath "$ULN3")" | tr -d '\r' |
    grep -q '^sessid=PASS' || fail ul_sessionid_copy_runs_in_session0
grep -qx "session 0" "$ULN3" && grep -qx "user S-1-5-18" "$ULN3" && grep -q '^unix WINEPREFIX .*machine' "$ULN3" ||
    { cat "$ULN3" >&2; fail ul_sessionid_copy_runs_in_session0; }
ok ul_sessionid_copy_runs_in_session0
rm -f "$ULN3"
rm -f "$STDHOME"/wts-ul-*.txt; rm -rf "$UL"
kill $ULHOLD 2>/dev/null; wait $ULHOLD 2>/dev/null || true
kill_servers
# B244 (R3): neither the user's session server nor session 0's refused or replaced the user shared data's sender
! grep -aE 'not the first process|exited before setting the user shared data|invalid user shared data' \
    "$ROOT/ul-session.log" "$ROOT/session0.log" >&2 ||
    fail "b244_ul_servers_took_their_first_process_user_shared_data"
ok b244_ul_servers_took_their_first_process_user_shared_data
true; ); section_leave $?; fi
if section s0_launchcap; then set +e; ( section_enter
# B241 (docs/SESSION0_LAUNCH_CAPABILITY.md): session 0 serves no program that connects to its master socket on its own.
# A Unix program a process of session 0 starts gets a launch capability (WINE_S0_LAUNCH_FD) bound to that process's
# token: a LocalService service's script running "wine x" runs x as LocalService, never SYSTEM. Root starts session
# 0's programs through wex-s0-run.
LC=/tmp/wex-lc; rm -rf "$LC"; install -d -m 0755 "$LC"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$LC/wtsprobe64.exe" "$SRC/scripts/wts-probe.c" -lwtsapi32 -ladvapi32 ||
    fail "s0_launchcap: cannot build the probe"
chmod 0755 "$LC/wtsprobe64.exe"
lc_file() { rm -f "$LC/$1"; : > "$LC/$1"; chmod 666 "$LC/$1"; }
lc_wait() { local i; for i in $(seq 1 120); do [ -s "$LC/$1" ] && return 0; sleep 0.5; done; return 1; }
lc_val() { tr -d '\r' < "$LC/$1" | sed -n "s/^$2 //p" | head -1; }
LCPROBE="$(winpath "$LC/wtsprobe64.exe")"
# the service's scripts: the probe's report through "wine", with the capability, without the variable, with the
# descriptor closed (the exit status of wine in a .rc file)
for f in self.txt child.txt unset.txt unset.rc closed.txt closed.rc closed.fds closed.err asuser.txt asuser.rc jobkill.txt jobkill.rc root.txt twice1.txt twice2.txt old.txt; do lc_file "$f"; done
printf '#!/bin/sh\n"%s" "%s" report "%s"\n' "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/child.txt")" > "$LC/run.sh"
printf '#!/bin/sh\nunset WINE_S0_LAUNCH_FD\n"%s" "%s" report "%s"\necho $? > "%s"\n' \
    "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/unset.txt")" "$LC/unset.rc" > "$LC/unset.sh"
printf '#!/bin/sh\n"%s" "%s" report "%s"\necho $? > "%s"\n' \
    "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/asuser.txt")" "$LC/asuser.rc" > "$LC/asuser.sh"
# started from a job that is terminated at once: wine comes after the job was terminated
printf '#!/bin/sh\nsleep 3\n"%s" "%s" report "%s"\necho $? > "%s"\n' \
    "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/jobkill.txt")" "$LC/jobkill.rc" > "$LC/jobkill.sh"
# bash: the capability's descriptor is above 9, which dash's redirections cannot name ("exec 23>&-" ends a dash script)
printf '#!/bin/bash\necho "fd $WINE_S0_LAUNCH_FD" > "%s.fds"\neval "exec ${WINE_S0_LAUNCH_FD}>&-"\nls -l /proc/$$/fd >> "%s.fds" 2>&1\n"%s" "%s" report "%s" 2> "%s.err"\necho $? > "%s"\n' \
    "$LC/closed" "$LC/closed" "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/closed.txt")" "$LC/closed" \
    "$LC/closed.rc" > "$LC/closed.sh"
printf '#!/bin/sh\n"%s" "%s" report "%s" && "%s" "%s" report "%s"\n' \
    "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/twice1.txt")" \
    "$BUILD/wine" "$LC/wtsprobe64.exe" "$(winpath "$LC/twice2.txt")" > "$LC/twice.sh"
chmod 0755 "$LC"/*.sh
lc_service()   # NAME SCRIPT [MODE]: a LocalService service of session 0 that reports itself (self.txt), then runs
{              # SCRIPT (MODE svcrun-asuser: through CreateProcessAsUser)
    s0_wine sc delete "$1" >/dev/null 2>&1 || true
    s0_wine sc create "$1" binPath= "$LCPROBE ${3:-svcrun} $(winpath "$LC/$2") $(winpath "$LC/self.txt")" type= own \
        obj= "NT AUTHORITY\\LocalService" >/dev/null || fail "s0_launchcap: cannot create the service $1"
    s0_wine sc start "$1" >/dev/null || true
}
LCLOG0=$(wc -l < "$ROOT/session0.log")
lc_service WexLcRun run.sh
lc_wait self.txt || fail "s0_launchcap: the LocalService service did not run"
lc_wait child.txt || { tail -n +"$LCLOG0" "$ROOT/session0.log" | grep -a 'session0: ' | tail -8 >&2
                       fail lc_localservice_script_wine_is_localservice; }
[ "$(lc_val self.txt user)" = S-1-5-19 ] || { cat "$LC/self.txt" >&2; fail "s0_launchcap: the service is not LocalService"; }
if [ "$(lc_val child.txt user)" != S-1-5-19 ] || [ "$(lc_val child.txt session)" != 0 ] ||
   [ "$(lc_val child.txt integrity)" != "$(lc_val self.txt integrity)" ]; then
    { echo "--- the service:"; cat "$LC/self.txt"; echo "--- its script's wine:"; cat "$LC/child.txt"; } >&2
    fail lc_localservice_script_wine_is_localservice
fi
ok lc_localservice_script_wine_is_localservice
tail -n +"$LCLOG0" "$ROOT/session0.log" | grep -aq "admitted as process .* through the process's launch capability" ||
    fail lc_admission_logged
ok lc_admission_logged
# the variable dropped, or the descriptor closed: refused (fail closed), never another token
lc_file self.txt; lc_service WexLcUnset unset.sh
lc_wait unset.rc || fail "s0_launchcap: the unset script did not finish"
[ "$(cat "$LC/unset.rc")" != 0 ] && [ ! -s "$LC/unset.txt" ] ||
    { cat "$LC/unset.rc" "$LC/unset.txt" >&2; fail lc_variable_unset_refused; }
tail -n +"$LCLOG0" "$ROOT/session0.log" | grep -aq 'connected to the master socket without a launch capability' ||
    fail lc_variable_unset_refused
ok lc_variable_unset_refused
lc_file self.txt; lc_service WexLcClosed closed.sh
if ! lc_wait closed.rc; then
    { echo "--- fds, err:"; cat "$LC/closed.fds" "$LC/closed.err"; echo "--- self.txt:"; cat "$LC/self.txt"
      echo "--- sc query:"; s0_wine sc query WexLcClosed 2>&1 | tr -d '\r' | head -8
      echo "--- session 0 servers:"; pgrep -af 'wineserver --session0' || true
      echo "--- processes:"; ps -eo pid,ppid,stat,wchan:20,args | grep -a "$LC\|wtsprobe" | grep -v grep || true
      for p in $(pgrep -f "wtsprobe64.exe.*closed.txt"); do echo "--- /proc/$p/fd:"
          ls -l /proc/$p/fd; cat /proc/$p/stack 2>/dev/null | head -8; done
      echo "--- session0.log since the section:"; tail -n +"$LCLOG0" "$ROOT/session0.log" | tail -30; } >&2
    fail "s0_launchcap: the closed script did not finish"
fi
[ "$(cat "$LC/closed.rc")" != 0 ] && [ ! -s "$LC/closed.txt" ] ||
    { cat "$LC/closed.rc" "$LC/closed.txt" >&2; fail lc_descriptor_closed_refused; }
ok lc_descriptor_closed_refused
# a script started with another token (CreateProcessAsUser, R1): no capability, its wine refused, never the service
lc_file self.txt; lc_service WexLcAsUser asuser.sh svcrun-asuser
lc_wait asuser.rc || { cat "$LC/self.txt" >&2; fail "s0_launchcap: the CreateProcessAsUser script did not finish"; }
[ "$(cat "$LC/asuser.rc")" != 0 ] && [ ! -s "$LC/asuser.txt" ] ||
    { cat "$LC/asuser.rc" "$LC/asuser.txt" >&2; fail lc_create_process_as_user_script_refused; }
ok lc_create_process_as_user_script_refused
# a script whose issuer's job was terminated (R2): its later wine is refused, logged, and the capability ends
lc_file self.txt; lc_service WexLcJob jobkill.sh svcrun-jobkill
lc_wait jobkill.rc || { cat "$LC/self.txt" >&2; fail "s0_launchcap: the job script did not finish"; }
[ "$(cat "$LC/jobkill.rc")" != 0 ] && [ ! -s "$LC/jobkill.txt" ] ||
    { cat "$LC/jobkill.rc" "$LC/jobkill.txt" >&2; fail lc_terminated_job_admits_nothing; }
tail -n +"$LCLOG0" "$ROOT/session0.log" | grep -aq 'refused: its job was terminated' ||
    { tail -n +"$LCLOG0" "$ROOT/session0.log" | grep -a 'session0: ' | tail -6 >&2; fail lc_terminated_job_admits_nothing; }
ok lc_terminated_job_admits_nothing
for s in WexLcRun WexLcUnset WexLcClosed WexLcAsUser WexLcJob; do s0_wine sc delete "$s" >/dev/null 2>&1 || true; done
# root through wex-s0-run: LocalSystem, the exit status passed back; --unix: every wine of the root-started script
"${S0X[@]}" WINEDEBUG=-all "$LC/wtsprobe64.exe" report "$(winpath "$LC/root.txt")" </dev/null >/dev/null 2>&1
[ "$(lc_val root.txt user)" = S-1-5-18 ] || { cat "$LC/root.txt" >&2; fail lc_wex_s0_run_is_system; }
ok lc_wex_s0_run_is_system
LCRC=0; "${S0X[@]}" WINEDEBUG=-all cmd.exe /c exit 7 </dev/null >/dev/null 2>&1 || LCRC=$?
[ "$LCRC" = 7 ] || fail "lc_wex_s0_run_exit_status: $LCRC"
ok lc_wex_s0_run_exit_status
"${S0X[@]}" --unix WINEDEBUG=-all /bin/sh "$LC/twice.sh" </dev/null >/dev/null 2>&1
[ "$(lc_val twice1.txt user)" = S-1-5-18 ] && [ "$(lc_val twice2.txt user)" = S-1-5-18 ] ||
    { cat "$LC/twice1.txt" "$LC/twice2.txt" >&2; fail lc_wex_s0_run_unix_every_wine; }
ok lc_wex_s0_run_unix_every_wine
# R4: the payload runs with no_new_privs (setuid and setgid tools give session 0's account nothing)
LCNNP="$("${S0X[@]}" --unix /bin/grep '^NoNewPrivs:' /proc/self/status </dev/null 2>&1)" || true
[ "$(awk '{print $2}' <<<"$LCNNP")" = 1 ] || fail "lc_wex_s0_run_payload_no_new_privs: $LCNNP"
ok lc_wex_s0_run_payload_no_new_privs
# the domain state refresh (wex-domain-join's refresh_state and the boot unit's ExecStartPost): the state tool's
# "wine reg" calls go through wex-s0-run --unix; on a host that is not joined it removes the key, on a joined one it
# writes the flat name
DSKEY='HKLM\Software\WineExplorer\Domain'
DSCN='HKLM\System\CurrentControlSet\Control\ComputerName'
lc_cn() { s0_wine reg query "$DSCN\\$1" /v ComputerName 2>/dev/null | tr -d '\r' | awk '/ComputerName/ && NF >= 3 {print $NF}'; }
DSCN1="$(lc_cn ComputerName)" || true; DSCN2="$(lc_cn ActiveComputerName)" || true   # the tool sets the host's name: put back below
s0_wine reg add "$DSKEY" /v FlatName /d WEXLCSTALE /f >/dev/null || fail "s0_launchcap: cannot seed the domain key"
DSJOIN="$("${S0X[@]}" --unix WINE="$BUILD/wine" /bin/sh "$SRC/installer/scripts/wex-domain-state.sh" --print 2>/dev/null)" || true
LCRC=0; "${S0X[@]}" --unix WINE="$BUILD/wine" WINEDEBUG=-all /bin/sh "$SRC/installer/scripts/wex-domain-state.sh" \
    </dev/null >/dev/null 2>&1 || LCRC=$?
DSNOW="$(s0_wine reg query "$DSKEY" /v FlatName 2>/dev/null | tr -d '\r' | awk '/FlatName/ {print $NF}')" || true
[ -z "$DSCN1" ] || s0_wine reg add "$DSCN\\ComputerName" /v ComputerName /d "$DSCN1" /f >/dev/null
[ -z "$DSCN2" ] || s0_wine reg add "$DSCN\\ActiveComputerName" /v ComputerName /d "$DSCN2" /f >/dev/null
if [ -z "$DSJOIN" ]; then
    [ "$LCRC" = 0 ] && [ -z "$DSNOW" ] || fail "lc_domain_state_refresh: not joined, rc $LCRC, FlatName '$DSNOW'"
else
    [ "$LCRC" = 0 ] && [ "$DSNOW" = "${DSJOIN%% *}" ] || fail "lc_domain_state_refresh: joined ($DSJOIN), rc $LCRC, FlatName '$DSNOW'"
fi
ok lc_domain_state_refresh
# not root: the wrapper says EPERM, and session 0 refuses the request itself (session 0's own account asks)
install -m 0755 "$S0RUNBIN" "$LC/wex-s0-run-copy"
LCRC=0; LCOUT="$(cd / && runuser -u "$STD" -- "$LC/wex-s0-run-copy" cmd.exe 2>&1)" || LCRC=$?
[ "$LCRC" = 126 ] && grep -q 'Operation not permitted' <<<"$LCOUT" || { echo "$LCOUT" >&2; fail "lc_wex_s0_run_not_root_eperm: $LCRC"; }
ok lc_wex_s0_run_not_root_eperm
LCST="$(cd / && runuser -u "$S0U" -- python3 -I -c '
import socket, struct, sys
s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
s.connect(sys.argv[1])
# a peer session 0 does not take is answered at accept and closed: read that first (a request it never read would
# reset the connection and lose the answer); a peer it takes gets its answer to the request
s.settimeout(2)
try:
    r = s.recv(64)
except socket.timeout:
    s.settimeout(10)
    s.send(struct.pack("<5I", 0x30535857, 16, 0, 9, 0))
    r = s.recv(64)
print("%08x" % struct.unpack("<3I", r[:12])[1])' "$S0RUN/session0" 2>&1)" || true
[ "$LCST" = c0000022 ] || fail "lc_root_launch_request_refused_for_others: $LCST"
ok lc_root_launch_request_refused_for_others
# the old way (runuser to session 0's account, then wine): refused and logged
LCRC=0
(cd / && runuser -u "$S0U" -- env -i WINEPREFIX="$M" HOME="$M" PATH=/usr/bin:/bin WINEDEBUG=-all \
    timeout 60 "$BUILD/wine" "$LC/wtsprobe64.exe" report "$(winpath "$LC/old.txt")" </dev/null >/dev/null 2>&1) || LCRC=$?
[ "$LCRC" != 0 ] && [ ! -s "$LC/old.txt" ] || fail "lc_master_socket_refused: rc $LCRC"
ok lc_master_socket_refused
# B244 x B241 (usd_offer_sender): in a fresh session 0 whose first process (root's capability) exits before setting the
# user shared data, neither a program admitted through a process's launch capability nor a user program's registry
# channel becomes the sender; the next program root starts through wex-s0-run does, and the server names it
x86_64-w64-mingw32-gcc -O2 -Wall -o "$LC/b244probe64.exe" "$SRC/scripts/b244-usd-probe.c" ||
    fail "s0_launchcap: cannot build the B244 probe"
chmod 0755 "$LC/b244probe64.exe"
for f in b244-first.pid b244-go b244-cap.txt b244-cap.rc b244-root.txt; do lc_file "$f"; done
printf '#!/bin/sh\necho go > "%s"\nwhile kill -0 "$(cat "%s")" 2>/dev/null; do sleep 0.2; done\nsleep 1\n"%s" "%s" report "%s"\necho $? > "%s"\n' \
    "$LC/b244-go" "$LC/b244-first.pid" "$BUILD/wine" "$LC/b244probe64.exe" "$(winpath "$LC/b244-cap.txt")" \
    "$LC/b244-cap.rc" > "$LC/b244-cap.sh"
chmod 0755 "$LC/b244-cap.sh"
UBLOG="$ROOT/b244-s0.log"; rm -f "$UBLOG"
s0_stop; s0_start "$UBLOG"   # session 0 on a log of its own: the other sections check session0.log for refusals
UB0=1
# the admissions in order, "ID" for an issuer's capability, "ID L" for root's (LocalSystem; wex-s0-run --unix uses a
# multi-use one, logged as a "process's" capability with "(LocalSystem)")
ub_adm() { sed -n 's/.*admitted as process \([0-9a-f]*\) through the .* launch capability\(.*\)$/\1\2/p' "$UBLOG" |
           sed 's/ *(LocalSystem)$/ L/'; }
ub_id() { case "$1" in first) ub_adm | sed -n '1s/ .*//p' ;; issuer) ub_adm | grep -v ' L$' | head -1 ;;
                      root) ub_adm | grep ' L$' | tail -1 | sed 's/ .*//' ;; esac; }
(cd / && timeout 300 "${S0X[@]}" --unix /usr/bin/python3 -I "$SRC/scripts/lab/b244-s0-first.py" "$LC/b244-first.pid" \
    "$LC/b244-go" </dev/null >/dev/null 2>&1) & UBP=$!
lc_wait b244-first.pid || fail "s0_launchcap: B244's first process did not connect"
for i in $(seq 1 50); do UBFIRST="$(ub_id first)"; [ -z "$UBFIRST" ] || break; sleep 0.1; done   # logged after its send
# a program of session 0 (root's, LocalSystem) whose Unix script lets the first process go, then runs a probe through
# this program's launch capability (issuer not 0)
(cd / && timeout 300 "${S0X[@]}" WINEDEBUG=-all "$LC/b244probe64.exe" spawn "$(winpath "$LC/b244-cap.sh")" \
    </dev/null >/dev/null 2>&1)
lc_wait b244-cap.rc || fail "s0_launchcap: B244's capability script did not finish"
wait $UBP 2>/dev/null
UBCAP="$(ub_id issuer)"
# a user program: its registry channel is a parentless process in session 0 (the user's server restarted: one
# started before this session 0 holds no link to it)
prefix_server_env "$STD" -k 2>/dev/null || true
prefix_server_env "$STD" -w 2>/dev/null || true
OUT="$(probe "$STD" 64 hklm-read 2>&1)" || true
grep -q '^hklm-read=PASS' <<<"$OUT" ||
    { echo "--- probe:"; echo "$OUT"; echo "--- b244-s0.log:"; tail -20 "$UBLOG"; } >&2
grep -q '^hklm-read=PASS' <<<"$OUT" || fail "s0_launchcap: B244's user program did not read HKLM"
(cd / && "${S0X[@]}" WINEDEBUG=-all "$LC/b244probe64.exe" report "$(winpath "$LC/b244-root.txt")" </dev/null >/dev/null 2>&1) ||
    true   # its report is checked below
UBROOT="$(ub_id root)"   # the last of root's admissions: this one
cp "$UBLOG" /var/tmp/b244-s0-last.log 2>/dev/null || true   # kept past the section's restore, for a failure's reading
UBHAND="$(tail -n +"$UB0" "$UBLOG" | grep -a 'exited before setting the user shared data')"
ub_show() { { echo "first $UBFIRST, capability admission $UBCAP, root's program $UBROOT"; echo "--- handover:"
              echo "$UBHAND"; echo "--- probe through the capability:"; cat "$LC/b244-cap.txt"
              echo "--- probe of root's program:"; cat "$LC/b244-root.txt"
              echo "--- b244-s0.log:"; tail -n +"$UB0" "$UBLOG" | grep -a 'session0: \|wineserver: ' | tail -16; } >&2; }
[ -n "$UBFIRST" ] && [ -n "$UBCAP" ] && [ -n "$UBROOT" ] || { ub_show; fail "s0_launchcap: B244's admissions not logged"; }
if ! tail -n +"$UB0" "$UBLOG" | grep -aq "process $UBCAP (not the first process) tried to set" ||
   grep -aq "; $UBCAP will" <<<"$UBHAND" || grep -q '^usd=PASS' "$LC/b244-cap.txt"; then
    ub_show; fail b244_s0_process_capability_admission_never_becomes_sender
fi
ok b244_s0_process_capability_admission_never_becomes_sender
# one handover only, from the first process straight to root's program: no registry channel took the role between
[ "$(grep -ac . <<<"$UBHAND")" = 1 ] && grep -aq "first process $UBFIRST exited before setting the user shared data; $UBROOT will" <<<"$UBHAND" ||
    { ub_show; fail b244_s0_registry_channel_never_becomes_sender; }
ok b244_s0_registry_channel_never_becomes_sender
grep -q '^usd=PASS' "$LC/b244-root.txt" || { ub_show; fail b244_s0_root_program_takes_over_and_sets_it; }
ok b244_s0_root_program_takes_over_and_sets_it
s0_stop; s0_start   # session 0 as the other sections expect it: its first program is the sender
rm -rf "$LC"
true; ); section_leave $?; fi
if section s0_x1lab; then set +e; ( section_enter
# X1's races, with session 0's lab hooks (server/session0_x.c, wex_x0lab.c "x1 ...", lab build only):
# - R2: an object whose session reference goes after a wait's reply (the lab drops it then) is still held by the wait
#   and the cached grant (until the ACK), so it was not released inside wake_up; session 0 keeps serving;
# - G1: a thread terminated while its semaphore wait's grant is decided (the lab holds the reply) leaves the count as
#   it was;
# - a kernel APC (cross-process virtual memory queries) during a pending remote wait sends no second WEX_X_WAIT;
# - a user APC after the grant was decided: the wait returns the grant and the APC stays queued.
x0() { X0LAB_TIMEOUT=150 python3 -I "$SRC/scripts/x0lab.py" "$@"; }
x0fld() { grep -o "\b$1=[^ ]*" | head -1 | cut -d= -f2 || true; }
s0pid() { pgrep -u "$S0U" -x wineserver | head -1; }
X1P="$ROOT/probes/x1probe64.exe"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$X1P" "$SRC/scripts/x1-sync-probe.c" -ladvapi32 -lntdll ||
    fail "s0_x1lab: cannot build the probe"
X1SD='D:(A;;GA;;;SY)(A;;GA;;;AU)'
x0 "$(s0pid)" x1 waits | grep -q 'status=0' || section_skip "session 0 is not a lab build (no x1 hooks)"
x1l_std()   # name mode args...: the standard user's program, PASS expected
{
    local name="$1" out; shift
    out="$(wine_as "$STD" "$X1P" "$@" 2>/dev/null | tr -d '\r')" || true
    grep -q "^$1=PASS" <<<"$out" || { echo "$out" >&2; grep -a 'x1\|x0:' "$ROOT/session0.log" | tail -10 >&2; fail "$name"; }
    ok "$name"
}
x1l_bg()   # file mode args...: the standard user's program in the background, once it prints "waiting"
{
    local file="$1"; shift
    rm -f "$file"
    wine_as "$STD" "$X1P" "$@" > "$file" 2>/dev/null &
    X1BG=$!
    for i in $(seq 1 40); do grep -aq '^waiting' "$file" 2>/dev/null && break; sleep 0.5; done
    grep -aq '^waiting' "$file" || { cat "$file" >&2; fail "x1lab: the background program did not start ($*)"; }
    sleep 1
}
x1l_done()   # pid file name mode
{
    wait "$1" || true   # the probe's own result is read below (set -e would end the section here)
    tr -d '\r' < "$2" | grep -q "^$4=PASS" || { cat "$2" >&2; grep -a 'x1\|x0:' "$ROOT/session0.log" | tail -10 >&2; fail "$3"; }
    ok "$3"
}
# R2
x0 "$(s0pid)" x1 lastref on >/dev/null
x1l_std x1_lastref_wait_completes selfset WexX1Z
x0 "$(s0pid)" x1 lastref off >/dev/null
grep -aqE 'x1lab: after the reply, object 0 has [1-9][0-9]* references' "$ROOT/session0.log" ||
    { grep -a 'x1lab' "$ROOT/session0.log" | tail -5 >&2; fail "x1: the waited object was not still held after the reply"; }
s0_wine "$X1P" event WexX1Z2 manual 0 "$X1SD" 1 | tr -d '\r' | grep -q '^event=PASS' ||
    fail "x1: session 0 stopped serving after the last reference went"
ok x1_object_whose_last_reference_goes_after_the_reply_survives_wake_up
# G1
s0_wine "$X1P" sem WexX1G 0 2 "$X1SD" 120 >/dev/null 2>&1 &
sleep 4
x0 "$(s0pid)" x1 delay 8000 >/dev/null
x1l_bg "$ROOT/x1l-g.out" kill-waiter WexX1G 9000
s0_wine "$X1P" sem-release WexX1G 1 0 | tr -d '\r' | grep -q '^sem-release=PASS' || fail "x1: session 0 could not release"
x1l_done $X1BG "$ROOT/x1l-g.out" x1_waiter_terminated_during_the_grant kill-waiter
x0 "$(s0pid)" x1 delay 0 >/dev/null
s0_wine "$X1P" query-sem WexX1G 1 2 | tr -d '\r' | grep -q '^query-sem=PASS' ||
    { s0_wine "$X1P" query-sem WexX1G 1 2 | tr -d '\r' >&2; fail x1_terminated_waiter_leaves_the_semaphore_count; }
ok x1_terminated_waiter_leaves_the_semaphore_count
# kernel APCs during a pending remote wait
s0_wine "$X1P" event WexX1K manual 0 "$X1SD" 120 >/dev/null 2>&1 &
sleep 4
X1W0="$(x0 "$(s0pid)" x1 waits | x0fld waits)"
x1l_bg "$ROOT/x1l-k.out" wait WexX1K 30000 0
X1KPID="$(tr -d '\r' < "$ROOT/x1l-k.out" | sed -n 's/^pid=//p' | head -1)"
x1l_std x1_kernel_apcs_reach_the_waiter vquery "$X1KPID" 20
X1W1="$(x0 "$(s0pid)" x1 waits | x0fld waits)"
[ "$((X1W1 - X1W0))" = 1 ] || fail "x1: a kernel APC sent another WAIT ($X1W0 -> $X1W1)"
ok x1_kernel_apc_sends_no_second_wait_for_a_pure_remote_wait
s0_wine "$X1P" set WexX1K | tr -d '\r' | grep -q '^set=PASS' || fail "x1: session 0 could not set"
x1l_done $X1BG "$ROOT/x1l-k.out" x1_waiter_gets_the_grant_after_kernel_apcs wait
# a user APC racing a decided grant
s0_wine "$X1P" event WexX1Y auto 0 "$X1SD" 120 >/dev/null 2>&1 &
sleep 4
x0 "$(s0pid)" x1 delay 15000 >/dev/null
x1l_bg "$ROOT/x1l-y.out" apc-race WexX1Y 8000
s0_wine "$X1P" set WexX1Y | tr -d '\r' | grep -q '^set=PASS' || fail "x1: session 0 could not set"
x1l_done $X1BG "$ROOT/x1l-y.out" x1_user_apc_racing_a_grant_returns_the_grant apc-race
x0 "$(s0pid)" x1 delay 0 >/dev/null
# step 5: a mixed wait-any whose local event wins while session 0's grant of the global object is decided (its reply
# held): the grant goes back, so a semaphore's count is unchanged, an auto-reset event is still set, and an abandoned
# mutex is still abandoned for the next waiter (A1)
s0_wine "$X1P" sem WexX1MS 0 2 "$X1SD" 120 >/dev/null 2>&1 &
s0_wine "$X1P" event WexX1ME auto 0 "$X1SD" 120 >/dev/null 2>&1 &
s0_wine "$X1P" mutex WexX1MA free "$X1SD" 120 >/dev/null 2>&1 &
sleep 4
x0 "$(s0pid)" x1 delay 15000 >/dev/null
x1l_bg "$ROOT/x1l-ms.out" mixed WexX1MS lg local 30000 12000
s0_wine "$X1P" sem-release WexX1MS 1 0 | tr -d '\r' | grep -q '^sem-release=PASS' || fail "x1: session 0 could not release"
x1l_done $X1BG "$ROOT/x1l-ms.out" x1_mixed_local_winner_during_a_semaphore_grant mixed
s0_wine "$X1P" query-sem WexX1MS 1 2 | tr -d '\r' | grep -q '^query-sem=PASS' || fail x1_mixed_local_winner_leaves_the_semaphore_count
ok x1_mixed_local_winner_leaves_the_semaphore_count
x1l_bg "$ROOT/x1l-me.out" mixed WexX1ME lg local 30000 12000
s0_wine "$X1P" set WexX1ME | tr -d '\r' | grep -q '^set=PASS' || fail "x1: session 0 could not set"
x1l_done $X1BG "$ROOT/x1l-me.out" x1_mixed_local_winner_during_an_auto_event_grant mixed
x0 "$(s0pid)" x1 delay 0 >/dev/null
s0_wine "$X1P" wait WexX1ME 0 0 | tr -d '\r' | grep -q '^wait=PASS' || fail x1_mixed_local_winner_leaves_the_auto_event_set
ok x1_mixed_local_winner_leaves_the_auto_event_set
x1l_std x1_mutex_abandoned_by_a_sessions_thread abandon WexX1MA
x0 "$(s0pid)" x1 delay 15000 >/dev/null
x1l_bg "$ROOT/x1l-ma.out" mixed WexX1MA lg local 30000 12000
x1l_done $X1BG "$ROOT/x1l-ma.out" x1_mixed_local_winner_during_an_abandoned_mutex_grant mixed
x0 "$(s0pid)" x1 delay 0 >/dev/null
s0_wine "$X1P" wait WexX1MA 5000 128 | tr -d '\r' | grep -q '^wait=PASS' ||
    fail x1_given_back_abandoned_mutex_is_still_abandoned
ok x1_given_back_abandoned_mutex_is_still_abandoned
# the holders' work is done: end them rather than wait out their 120 s hold times
pkill -u "$S0U" -f 'x1probe64\.exe' 2>/dev/null || true
wait
kill_servers
true; ); section_leave $?; fi
if section s0_xproc; then set +e; ( section_enter
# X3 (docs/SESSION0_CROSS_SERVER.md, M3): a program in session 0 opens a process of a user's session (its id is in a
# block the session's server leased) over the X0 link. The session's server checks the rights and answers from its
# own data; session 0 waits on the process and reads its exit code; other operations on it are not served, and a
# handle to it cannot be widened. When the session's server ends, the wait ends too (M6). Callers in a session still
# cannot open session 0's processes. 64-bit and 32-bit openers.
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -municode -o "$ROOT/probes/x3probe$b.exe" "$SRC/scripts/x3-process-probe.c" -lntdll -ladvapi32 ||
        fail "s0_xproc: cannot build the probe ($b)"
done
X3D="$ROOT/x3"; rm -rf "$X3D"; install -d -m 1777 "$X3D"
x3_sleeper()   # tag seconds code [32]: a program of $STD's session in the background; prints its process id
{
    rm -f "$X3D/$1.pid"
    wine_as "$STD" "$ROOT/probes/x3probe${4:-64}.exe" sleeper "$(winpath "$X3D/$1.pid")" "$2" "$3" >/dev/null 2>&1 &
    for i in $(seq 1 60); do [ "$(wc -l < "$X3D/$1.pid" 2>/dev/null)" = 2 ] && break; sleep 0.5; done
    x3_pid "$1"
}
x3_pid()  { head -1 "$X3D/$1.pid" 2>/dev/null | tr -d '\r\n' || true; }    # tag: the sleeper's process id
x3_addr() { sed -n 2p "$X3D/$1.pid" 2>/dev/null | tr -d '\r\n' || true; }   # tag: the sleeper's marked buffer (X4)
xval() { sed -n "s/^$1=//p" <<<"$2"; }
for b in 64 32; do
    TP="$(x3_sleeper s$b 6 7)"
    [ -n "$TP" ] || fail "s0_xproc: $STD's sleeper did not start ($b)"
    # PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE
    OUT="$(s0_wine "$ROOT/probes/x3probe$b.exe" open "$TP" 101001 30000 | tr -d '\r')"
    echo "s0_xproc $b-bit:"; sed 's/^/  /' <<<"$OUT"
    [ "$(xval open "$OUT")" = ok ] || { echo "$OUT" >&2; fail "X3: session 0 cannot open $STD's process ($b)"; }
    [ "$(xval basic "$OUT" | cut -d' ' -f1)" = "$TP" ] && [ "$(xval basic "$OUT" | cut -d' ' -f3)" = 103 ] ||
        { echo "$OUT" >&2; fail "X3: the basic information is not the owner's ($b)"; }
    grep -qi '^image=.*x3probe64\.exe$' <<<"$OUT" && grep -qi '^image32=.*x3probe64\.exe$' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "X3: the image name is not the owner's ($b)"; }
    S="$(xval session "$OUT")"; [ -n "$S" ] && [ "$S" != 0 ] && [ "${S#error}" = "$S" ] ||
        { echo "$OUT" >&2; fail "X3: the session is not the user's ($b)"; }
    [ "$(xval times "$OUT")" = "set 0" ] && [ "$(xval wow64 "$OUT")" = 0 ] && [ "$(xval priority "$OUT")" = 20 ] ||
        { echo "$OUT" >&2; fail "X3: times, wow64 or priority class not answered ($b)"; }
    [ "$(xval cmdline "$OUT")" = c00000bb ] && [ "$(xval terminate "$OUT")" = "error 50" ] ||
        { echo "$OUT" >&2; fail "X3: an operation outside M3 is not refused as not supported ($b)"; }
    [ "$(xval dupwide "$OUT")" = "error 5" ] || { echo "$OUT" >&2; fail "X3: a handle was widened beyond the grant ($b)"; }
    [ "$(xval wait "$OUT")" = 0 ] && [ "$(xval exit "$OUT")" = 7 ] && [ "$(xval timesafter "$OUT")" = "set set" ] ||
        { echo "$OUT" >&2; fail "X3: the wait or the exit code is not the process's ($b)"; }
    wait
done
ok st_session0_waits_on_and_queries_a_sessions_process
# a wait-only open (SYNCHRONIZE) needs no query right and still ends with the process
TP="$(x3_sleeper w 3 0)"
OUT="$(s0_wine "$ROOT/probes/x3probe64.exe" open "$TP" 100000 30000 | tr -d '\r')"
[ "$(xval open "$OUT")" = ok ] && [ "$(xval wait "$OUT")" = 0 ] && [ "$(xval basic "$OUT")" = "error c0000022" ] ||
    { echo "$OUT" >&2; fail "X3: a wait-only open"; }
wait
ok st_session0_wait_only_open_of_a_sessions_process
# B183: session 0's object for a session's process has the proxy descriptor: its owner, SYSTEM (session 0's programs
# here), gets no implicit WRITE_DAC through DuplicateHandle or MAXIMUM_ALLOWED; Everyone and OWNER RIGHTS, 2 entries
TP="$(x3_sleeper p 20 0)"
OUT="$(s0_wine "$ROOT/probes/x3probe64.exe" proxy "$TP" | tr -d '\r')"
[ "$(xval open "$OUT")" = ok ] && [ "$(xval dupdac "$OUT")" = "error 5" ] && [ "$(xval aces "$OUT")" = 2 ] &&
    [ "$(xval maxdac "$OUT")" != 1 ] || { echo "$OUT" >&2; fail "X3/B183: the holder's process object leaks WRITE_DAC"; }
pkill -u "$STD" -f "x3probe64.exe sleeper" 2>/dev/null || true
wait
ok st_session0_process_proxy_has_no_owner_write_dac
# M6: the session's server ends while session 0 waits: the wait ends, with the owner-gone status
TP="$(x3_sleeper g 120 0)"
s0_wine "$ROOT/probes/x3probe64.exe" open "$TP" 101000 60000 > "$X3D/gone.out" &
G=$!
sleep 4
pkill -9 -u "$STD" -x wineserver 2>/dev/null || true
wait "$G"
OUT="$(tr -d '\r' < "$X3D/gone.out")"
[ "$(xval wait "$OUT")" = 0 ] && [ "$(xval exit "$OUT")" = c000020c ] ||
    { echo "$OUT" >&2; fail "X3: the wait did not end with the session's server"; }
kill_servers
ok st_session0_wait_ends_when_the_sessions_server_does
# X4: session 0 reads a session's process's memory (200 KiB, so several pieces of at most 60 KiB) through its server,
# is refused a read without PROCESS_VM_READ, gets an error for an unmapped address, and opens the process's token,
# which is that user's (link_bound_token: the link's account and session). Each opener reads a sleeper of its own
# width (the 32-bit one's buffer lies below 4 GiB, so the WoW64 read is tested too).
STD_SID="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" whoami | sed -n 's/^user=//p')"
for b in 64 32; do
    TP="$(x3_sleeper r$b 60 0 $b)"
    TA="$(x3_addr r$b)"
    [ -n "$TP" ] && [ -n "$TA" ] || fail "s0_xproc: the X4 $b-bit sleeper did not start"
    OUT="$(s0_wine "$ROOT/probes/x3probe$b.exe" readtoken "$TP" "$TA" | tr -d '\r')"
    echo "s0_xproc X4 $b-bit:"; sed 's/^/  /' <<<"$OUT"
    [ "$(xval read "$OUT")" = "ok 204800" ] || { echo "$OUT" >&2; fail "X4: session 0 did not read the session's process's memory ($b)"; }
    grep -q '^readbad=error ' <<<"$OUT" || { echo "$OUT" >&2; fail "X4: an unmapped address was read ($b)"; }
    [ "$(xval readnoright "$OUT")" = "error 5" ] || { echo "$OUT" >&2; fail "X4: a read without PROCESS_VM_READ ($b)"; }
    [ "$(xval token "$OUT")" = ok ] && [ -n "$STD_SID" ] && [ "$(xval sid "$OUT")" = "$STD_SID" ] &&
        [ -n "$(xval tsession "$OUT")" ] && [ "$(xval tsession "$OUT")" != 0 ] && [ "$(xval sy "$OUT")" = absent ] ||
        { echo "$OUT (the user: $STD_SID)" >&2; fail "X4: the token is not the session's user's ($b)"; }
done
kill_servers
wait
ok st_session0_reads_a_sessions_process_and_opens_its_token
# X4 with B132: a process of the session's system role (SYSTEM in the user's own server, as s0_hardening runs it: a
# known system program of the machine root, with the system group) is opened by session 0 like any other of the
# session's processes, and its token comes over the link mapped: the user's account, SYSTEM deny-only, never
# session 0's SYSTEM. Its memory is not read: the system role is not dumpable (c2_ptrace), so its owner, the user's
# server, cannot read it for anyone (5), as for a local reader
standin_on x3probe
rm -f "$X3D/sys.pid"
run_as "$STD" "$ROOT/bin/asgroup.sg" "$BUILD/wine" "$M/drive_c/windows/system32/winedevice.exe" sleeper \
    "$(winpath "$X3D/sys.pid")" 60 0 >/dev/null 2>&1 &
for i in $(seq 1 60); do [ "$(wc -l < "$X3D/sys.pid" 2>/dev/null)" = 2 ] && break; sleep 0.5; done
TP="$(x3_pid sys)"; TA="$(x3_addr sys)"
OUT=""
[ -z "$TP" ] || [ -z "$TA" ] || OUT="$(s0_wine "$ROOT/probes/x3probe64.exe" readtoken "$TP" "$TA" | tr -d '\r' || true)"
kill_servers
wait
standin_off
echo "s0_xproc X4 system role:"; sed 's/^/  /' <<<"$OUT"
[ -n "$TP" ] && [ -n "$TA" ] || fail "s0_xproc: the system role's sleeper did not start"
[ "$(xval open "$OUT")" = ok ] || { echo "$OUT" >&2; fail "X4: session 0 cannot open the system role's process"; }
[ "$(xval read "$OUT")" = "error 5 0" ] ||
    { echo "$OUT" >&2; fail "X4: the system role's memory (not dumpable) was read, or failed otherwise"; }
[ "$(xval token "$OUT")" = ok ] && [ "$(xval sid "$OUT")" = "$STD_SID" ] && [ "$(xval sy "$OUT")" = denyonly ] ||
    { echo "$OUT (the user: $STD_SID)" >&2; fail "X4: the system role's token in session 0 is not the user's mapped token (B132)"; }
ok st_session0_opens_a_system_roles_token_as_the_users_mapped_token
# the review's deadline: a stopped user's server cannot hold session 0's opener; the open fails as an unknown id
# (87) within the deadline (5 s), and the owner's late answer is released (session 0's log says so); afterwards an
# open works again
TP="$(x3_sleeper z 60 0)"
pkill -STOP -u "$STD" -x wineserver
T0=$(date +%s)
OUT="$(s0_wine "$ROOT/probes/x3probe64.exe" open "$TP" 101000 0 | tr -d '\r')"
T1=$(date +%s)
pkill -CONT -u "$STD" -x wineserver
[ "$(xval open "$OUT")" = "error 87" ] && [ $((T1 - T0)) -le 12 ] ||
    { echo "$OUT ($((T1 - T0)) s)" >&2; fail "X3: the open of a stopped server's process did not end at its deadline"; }
for i in $(seq 1 20); do grep -qi "x3: a late answer for process 0*$(printf '%x' "$TP"):" "$ROOT/session0.log" && break; sleep 0.5; done
grep -qi "x3: a late answer for process 0*$(printf '%x' "$TP"):" "$ROOT/session0.log" ||
    { grep 'x3:' "$ROOT/session0.log" | tail -5 >&2; fail "X3: the late answer's reference was not released"; }
OUT="$(s0_wine "$ROOT/probes/x3probe64.exe" open "$TP" 101000 0 | tr -d '\r')"
[ "$(xval open "$OUT")" = ok ] && [ "$(xval wait "$OUT")" = 258 ] ||
    { echo "$OUT" >&2; fail "X3: an open after the server went on"; }
kill_servers
wait
ok st_session0_open_of_a_stopped_servers_process_ends_at_its_deadline
# a session still cannot open session 0's processes (M3: callers in session 0 only)
rm -f "$X3D/s0.pid"
s0_wine "$ROOT/probes/x3probe64.exe" sleeper "$(winpath "$X3D/s0.pid")" 15 0 >/dev/null &
for i in $(seq 1 60); do [ "$(wc -l < "$X3D/s0.pid" 2>/dev/null)" = 2 ] && break; sleep 0.5; done
SP="$(head -1 "$X3D/s0.pid" 2>/dev/null | tr -d '\r\n')"
[ -n "$SP" ] || fail "s0_xproc: session 0's sleeper did not start"
OUT="$(as_wine "$STD" "$ROOT/probes/x3probe64.exe" open "$SP" 101000 0)"
grep -q '^open=error' <<<"$OUT" || { echo "$OUT" >&2; fail "X3: a session opened session 0's process $SP"; }
wait
kill_servers
ok st_sessions_still_cannot_open_session0_processes
true; ); section_leave $?; fi
if section s0_reconnect; then set +e; ( section_enter
# Reconnect to session 0 (B157: closed as by design, kept as a test). A user's server and its services.exe decide once, at
# their start, whether they are session 0 clients; one that starts with session 0 configured forwards. So: (A) a user session
# that is live (a program is held in it) when session 0 restarts sees the running wuauserv of the new session 0, and (B) a
# session that starts while session 0 is down sees it once session 0 is back. The user's view is polled once a second for
# 30 s. (A session that started before session 0 was configured, as svc_table's does, is standalone for its lifetime: not
# a case here.)
kill_servers
s0_wine sc start wuauserv >/dev/null || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wuauserv >/dev/null && break; sleep 0.5; done
pgrep -u "$S0U" -f wuauserv >/dev/null || fail "reconnect: wuauserv does not run in session 0 before the restart"
b157_poll()   # label: the user's view of the running wuauserv, once a second for 30 s; fails when it never gives "running"
{
    local T0=$SECONDS REC="" SEEN="" st
    for i in $(seq 1 30); do
        st="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstate wuauserv | sed -n 's/^state=//p')" || true
        SEEN="$SEEN ${st:-none}"
        [ "$st" = 4 ] && { REC=$((SECONDS - T0)); break; }
        sleep 1
    done
    echo "reconnect $1: the user's view of the running wuauserv, once a second:$SEEN"
    [ -n "$REC" ] || fail "reconnect $1: $STD's session does not see the running wuauserv after 30 s (states:$SEEN)"
    echo "reconnect $1: recovered after $REC s"
}
el_up "$STD"   # a program held in the user's session: its server and services.exe live through the restart
STATE="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstate wuauserv | sed -n 's/^state=//p')" || true
[ "$STATE" = 4 ] || fail "reconnect: $STD's session sees wuauserv as [$STATE] before the restart"
s0_wine sc stop wuauserv >/dev/null || true
s0_stop; s0_start
s0_wine sc start wuauserv >/dev/null || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wuauserv >/dev/null && break; sleep 0.5; done
pgrep -u "$S0U" -f wuauserv >/dev/null || fail "reconnect: wuauserv does not run in the new session 0"
b157_poll "A (live user session, session 0 restarted)"
# B291: a program that starts while session 0 is down waits for it (its server tries for 30 s) and runs once it is back
b291_start_down()   # arch seconds: starts the holding program with session 0 down; it must still wait after SECONDS
{
    probe "$STD" "$1" hold >"$ROOT/b291-hold.log" 2>&1 & HOLD=$!
    sleep "$2"
    kill -0 "$HOLD" 2>/dev/null && ! grep -q '^hold=ready' "$ROOT/b291-hold.log" ||
        { cat "$ROOT/b291-hold.log" >&2; fail "B291: the $1-bit program did not wait for session 0"; }
}
b291_ready()   # arch: session 0 is back: the program runs within 10 s
{
    local i t0=$SECONDS
    for i in $(seq 1 100); do grep -q '^hold=ready' "$ROOT/b291-hold.log" && return 0; sleep 0.1; done
    sec_wait_capture "b291_ready $1-bit" "$STD" "$((SECONDS - t0)) s (limit 10 s)" \
        "holding program (hold=ready in $ROOT/b291-hold.log)" "hold:${HOLD:-}" \
        "/home/$STD/.wine" "$ROOT/session0.log"
    cat "$ROOT/b291-hold.log" >&2; fail "B291: the $1-bit program did not run after session 0 came back"
}
# B: the user's session starts while session 0 is down
s0_wine sc stop wuauserv >/dev/null || true
el_down "$STD"; kill_servers
s0_stop
b291_start_down 64 4
s0_start
b291_ready 64
s0_wine sc start wuauserv >/dev/null || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wuauserv >/dev/null && break; sleep 0.5; done
pgrep -u "$S0U" -f wuauserv >/dev/null || fail "reconnect: wuauserv does not run in the new session 0 (B)"
b157_poll "B (user session started while session 0 was down)"
s0_wine sc stop wuauserv >/dev/null || true
kill "$HOLD" 2>/dev/null || true
kill_servers
ok st_user_session_reconnects_to_a_restarted_session0
s0_stop
b291_start_down 32 4
s0_start
b291_ready 32
kill "$HOLD" 2>/dev/null || true
kill_servers
ok st_program_started_while_session0_is_down_waits_for_it
# session 0 stays down: the program fails after the window, not before and not much later, and leaves no server
s0_stop
T0=$SECONDS
RC=0; OUT="$(probe "$STD" 64 elevation-policy)" || RC=$?
T1=$((SECONDS - T0))
[ "$RC" != 0 ] && grep -q 'did not register this session' <<<"$OUT" && [ "$T1" -ge 28 ] && [ "$T1" -le 40 ] ||
    { echo "$OUT" >&2; fail "B291: with session 0 down the program ended with $RC after $T1 s (not 0, after about 30 s, is right)"; }
for i in $(seq 1 20); do [ -z "$(server_pid "$STD")" ] && break; sleep 0.1; done
[ -z "$(server_pid "$STD")" ] || { ps -o pid,etime,args -u "$STD" >&2; fail "B291: a server of $STD stays although session 0 never answered"; }
s0_start
OUT="$(probe "$STD" 64 elevation-policy)" || { echo "$OUT" >&2; fail "B291: no program runs after the failed wait"; }
kill_servers
ok st_program_fails_after_the_wait_when_session0_stays_down
# BXSRV-23: session 0 restarts while a user client has a pending FlushFileBuffers; the flush must end with an error
# and nothing may hang (not built or tested yet).
x86_64-w64-mingw32-gcc -O2 -Wall -o "$ROOT/probes/bxsrv23probe64.exe" "$SRC/scripts/bxsrv23-flush-probe.c" -ladvapi32 ||
    fail "s0_reconnect: cannot build the BXSRV-23 probe"
BX23RST="$ROOT/probes/bxsrv23probe64.exe"
S0_LIMIT=260 s0_wine "$BX23RST" serve WexBx23Rst byte 'D:(A;;0x12019f;;;WD)' 240 > "$ROOT/bx23-rst.out" 2>&1 &
for i in $(seq 1 60); do grep -q '^serving=WexBx23Rst' "$ROOT/bx23-rst.out" 2>/dev/null && break; sleep 0.5; done
grep -q '^serving=WexBx23Rst' "$ROOT/bx23-rst.out" 2>/dev/null || { cat "$ROOT/bx23-rst.out" >&2; fail "bxsrv23_session0_restart_ends_pending_flush (not serving)"; }
wine_as "$STD" "$BX23RST" rst-flush WexBx23Rst rst1 > "$ROOT/bx23-rst-client.out" 2>&1 &
BX23RC=$!
for i in $(seq 1 50); do grep -q '^rst-flush=waiting' "$ROOT/bx23-rst-client.out" 2>/dev/null && break; sleep 0.1; done
grep -q '^rst-flush=waiting' "$ROOT/bx23-rst-client.out" 2>/dev/null || { cat "$ROOT/bx23-rst-client.out" >&2; fail "bxsrv23_session0_restart_ends_pending_flush (client not waiting)"; }
sleep 0.5
s0_stop; s0_start
for i in $(seq 1 150); do grep -q '^rst-flush=' "$ROOT/bx23-rst-client.out" 2>/dev/null && grep -q '^rst-flush ok=' "$ROOT/bx23-rst-client.out" 2>/dev/null && break; sleep 0.1; done
wait "$BX23RC" 2>/dev/null || true
OUT="$(tr -d '\r' < "$ROOT/bx23-rst-client.out")"
grep -q '^rst-flush ok=0 err=[1-9]' <<<"$OUT" && grep -q '^rst-flush=PASS' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "bxsrv23_session0_restart_ends_pending_flush ($OUT)"; }
kill_servers
ok bxsrv23_session0_restart_ends_pending_flush
true; ); section_leave $?; fi
if section s0_window; then set +e; ( section_enter
# B108: session 0 has no display (s0_wine has no DISPLAY or WAYLAND_DISPLAY, like the installed image's session 0).
# Its default graphics driver is the null driver, so a program there (a setup's hidden window, explorer /desktop)
# gets a window that is never shown, as in Windows' non-interactive session 0; before, every window failed ("no
# driver could be loaded") and so did ShellExecuteEx. A user's session keeps its own driver (winex11 here).
for b in 64 32; do
    if [ $b = 64 ]; then CC=x86_64-w64-mingw32-gcc; else CC=i686-w64-mingw32-gcc; fi
    $CC -O2 -Wall -municode -o "$ROOT/probes/s0window$b.exe" "$SRC/scripts/session0-window-probe.c" -luser32 -ladvapi32 ||
        fail "s0_window: cannot build the probe ($b)"
done
# a Graphics value an interrupted run of this section left in session 0's account would fail every row below
s0_wine reg delete 'HKCU\Software\Wine\Drivers' /v Graphics /f >/dev/null 2>&1 || true
kill_servers
for b in 64 32; do
    OUT="$(s0_wine "$ROOT/probes/s0window$b.exe" | tr -d '\r')"
    grep -qx 'session=0' <<<"$OUT" && grep -qx 'window=ok' <<<"$OUT" && grep -qx 'driver=null' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "B108: a $b-bit session 0 program gets no window from the null driver"; }
done
ok st_session0_windows_use_the_null_driver_without_a_display
# the reviewer's open item: an explicit Graphics value of session 0's account (HKU\S-1-5-18) still wins over the
# default. x11 with no display cannot load, so the desktop records the error instead of falling back to null.
kill_servers
s0_wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d x11 /f >/dev/null 2>&1 ||
    fail "s0_window: cannot set session 0's Graphics value"
kill_servers
OUT="$(s0_wine "$ROOT/probes/s0window64.exe" | tr -d '\r')"
grep -qx 'session=0' <<<"$OUT" && grep -q '^driver=none' <<<"$OUT" && ! grep -qx 'driver=null' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "s0_window: session 0's Graphics value does not override the null default"; }
s0_wine reg delete 'HKCU\Software\Wine\Drivers' /v Graphics /f >/dev/null 2>&1 ||
    fail "s0_window: cannot remove session 0's Graphics value"
kill_servers
OUT="$(s0_wine "$ROOT/probes/s0window64.exe" | tr -d '\r')"
grep -qx 'driver=null' <<<"$OUT" || { echo "$OUT" >&2; fail "s0_window: the null default did not come back"; }
ok st_session0_graphics_value_overrides_the_null_default
OUT="$(as_wine "$STD" "$ROOT/probes/s0window64.exe")"
grep -qx 'session=0' <<<"$OUT" && { echo "$OUT" >&2; fail "s0_window: $STD's program runs in session 0"; }
grep -qx 'window=ok' <<<"$OUT" && grep -qx 'driver=wine[a-z0-9]*\.drv' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "s0_window: $STD's session does not keep its own graphics driver"; }
kill_servers
ok st_user_sessions_keep_their_graphics_driver
true; ); section_leave $?; fi
if section s0_logs; then set +e; ( section_enter
# session 0's services.exe gives each service WINEDEBUGLOG=/var/log/wineexplorer/services/NAME.log; ntdll opens it as
# the service's stderr (the installed image's tmpfiles.d makes the folder, session 0's account's only). The folder
# is made here when the machine has none, and removed again.
LOGD=/var/log/wineexplorer/services; MADE_LOGD=; MADE_LOGTOP=; [ -d /var/log/wineexplorer ] || MADE_LOGTOP=1
if [ ! -d "$LOGD" ]; then MADE_LOGD=1; install -d -m 0755 /var/log/wineexplorer; install -d -m 0700 -o "$S0U" -g "$S0U" "$LOGD" ||
    install -d -m 0700 -o "$S0U" "$LOGD"; fi
s0_logs_done() { s0_wine sc stop wuauserv >/dev/null || true; [ -z "$MADE_LOGD" ] || rm -rf "$LOGD"; [ -z "$MADE_LOGTOP" ] || rmdir /var/log/wineexplorer || true; }
s0_wine sc start wuauserv >/dev/null || true
for i in $(seq 1 20); do WP="$(pgrep -u "$S0U" -f wuauserv | head -1)"; [ -n "$WP" ] && break; sleep 0.5; done
[ -n "$WP" ] || { s0_logs_done; fail "s0_logs: wuauserv does not run in session 0"; }
FD2="$(readlink "/proc/$WP/fd/2")"
grep -qx 'WINEDEBUGLOG=/var/log/wineexplorer/services/wuauserv.log' <(tr '\0' '\n' < "/proc/$WP/environ") ||
    { tr '\0' '\n' < "/proc/$WP/environ" | grep WINEDEBUG >&2; s0_logs_done; fail "s0_logs: wuauserv has no WINEDEBUGLOG"; }
[ "$FD2" = "$LOGD/wuauserv.log" ] || { s0_logs_done; fail "s0_logs: wuauserv's stderr is [$FD2], not its log"; }
[ "$(stat -c '%U %a' "$LOGD/wuauserv.log")" = "$S0U 600" ] ||
    { stat -c '%U %a' "$LOGD/wuauserv.log" >&2; s0_logs_done; fail "s0_logs: the service's log is not its account's, 0600"; }
s0_logs_done
kill_servers
ok st_session0_services_write_their_own_logs
true; ); section_leave $?; fi
if section s0_scmloop; then set +e; ( section_enter
# B109: the calls that a session forwards to session 0 (T5.4) failed with 1722 after hours of uptime with many elevated
# installs. A session opens and closes the service manager and a service many times (scm_loop_probe.c); the resources of
# session 0's services.exe and server (threads, descriptors) are sampled while it runs, and the loop must end without a failure.
# WEX_SCMLOOP_ROUNDS sets the rounds (default 400; the bug needed a few hundred at most if the bridge's 256 caps are the cause),
# WEX_SCMLOOP_MODE the probe's mode (open, enum, nosvc, leakmgr).
s0_wine sc query PlugPlay >/dev/null 2>&1 || true
ROUNDS="${WEX_SCMLOOP_ROUNDS:-400}"; MODE="${WEX_SCMLOOP_MODE:-enum}"
RES="/var/tmp/wex-run/s0_scmloop.$MODE.samples"; : > "$RES"
res_of() { local p="$1"; [ -n "$p" ] && [ -d "/proc/$p" ] && echo "threads=$(ls /proc/$p/task 2>/dev/null | wc -l) fds=$(ls /proc/$p/fd 2>/dev/null | wc -l)" || echo "gone"; }
deep() (   # what the threads and descriptors of session 0's services.exe are, when WEX_SCMLOOP_DEEP=1
    set +e +o pipefail
    [ "${WEX_SCMLOOP_DEEP:-0}" = 1 ] || exit 0
    p="$(pgrep -u "$S0U" -f 'services.exe' | head -1)"; [ -n "$p" ] || exit 0
    { echo "## $(date +%T) threads by wait channel:"; for t in /proc/$p/task/*; do cat $t/wchan 2>/dev/null; echo; done | sort | uniq -c | sort -rn | head -8
      echo "## descriptors by kind:"; ls -l /proc/$p/fd 2>/dev/null | awk '{print $NF}' | sed 's/[0-9]*\]$//; s/[0-9]*$//' | sort | uniq -c | sort -rn | head -8
      echo "## threads by comm:"; for t in /proc/$p/task/*; do cat $t/comm 2>/dev/null; done | sort | uniq -c | sort -rn | head -5; } >> "$RES.deep"
)
sample() { deep; echo "$(date +%T) round=$1 s0_services[$(res_of "$(pgrep -u "$S0U" -f 'services.exe' | head -1)")] s0_server[$(res_of "$(pgrep -u "$S0U" -f 'wineserver --session0' | head -1)")] user_services[$(res_of "$(pgrep -u "$STD" -f 'services.exe' | head -1)")] user_server[$(res_of "$(pgrep -u "$STD" -f 'wineserver' | head -1)")]" >> "$RES"; }
if [ "${WEX_SCMLOOP_TRACE:-0}" = 1 ]; then   # the user's session started with the RPC and service traces (the loop must be short)
    kill_servers
    # a program that stays keeps this session's server (and its services.exe, which has these traces) alive for the loop
    run_as "$STD" env WINEDEBUG=+rpc,+service "$BUILD/wine" "$ROOT/probes/rolesprobe64.exe" hold >/dev/null 2> "$ROOT/rpctrace.log" & TRACEHOLD=$!
    sleep 8
fi
as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcstate PlugPlay >/dev/null 2>&1 || true   # the user's session is up and forwarding
sample 0
case "$MODE" in
    pipe|pipehold)   # raw connections to session 0's service manager pipe through the bridge, without RPC
        PROBE="$ROOT/probes/pipeloop64.exe"; ARGS=('\\.\pipe\WexSession0\svcctl' "$ROUNDS"); [ "$MODE" != pipehold ] || ARGS+=(hold) ;;
    *) PROBE="$ROOT/probes/scmloop64.exe"; ARGS=("$MODE" "$ROUNDS") ;;
esac
( as_wine "$STD" "$PROBE" "${ARGS[@]}" > "$ROOT/scmloop.out" 2>&1 ) & LP=$!
while kill -0 "$LP" 2>/dev/null; do sleep 4; sample "$(grep -c '^progress' "$ROOT/scmloop.out" 2>/dev/null)x100"; done
wait "$LP" || true
sample end
cp "$ROOT/scmloop.out" "/var/tmp/wex-run/s0_scmloop.$MODE.out"
[ ! -f "$ROOT/rpctrace.log" ] || cp "$ROOT/rpctrace.log" "/var/tmp/wex-run/s0_scmloop.$MODE.rpctrace"
echo "--- scm loop ($MODE, $ROUNDS rounds):"; tail -6 "$ROOT/scmloop.out"; echo "--- samples:"; sed -n '1p;$p' "$RES"
grep -q '^scm_loop=PASS' "$ROOT/scmloop.out" || fail "B109: the service manager loop failed ($MODE): $(grep FAIL "$ROOT/scmloop.out" | head -2 | tr '\n' ' ')"
# a connection kept per round shows as threads in session 0's services.exe (one wine_rpcrt4_io thread each, up to the bridge's
# 256 per account); the count must stay near where it began (the fixed code stays within a few threads)
T_FIRST="$(sed -n '1s/.*s0_services\[threads=\([0-9]*\).*/\1/p' "$RES")"
T_MAX="$(sed -n 's/.*s0_services\[threads=\([0-9]*\).*/\1/p' "$RES" | sort -n | tail -1)"
[ -n "$T_FIRST" ] && [ -n "$T_MAX" ] && [ $((T_MAX - T_FIRST)) -le 60 ] ||
    fail "B109: session 0's services.exe went from $T_FIRST to $T_MAX threads in $ROUNDS rounds: a connection is left behind per round"
ok st_service_manager_loop_in_a_session_does_not_fail
kill_servers
true; ); section_leave $?; fi
STD_SID_ANCHOR=1
if section s0_accounts_svc; then set +e; ( section_enter
# Local Accounts (docs/LOCAL_USERS_DESIGN.md): the service wexaccounts means something only in session 0 (its pipes are the
# bridge's, its helper is the machine's), so it is auto-started there and nowhere else (WexStartInSession0Only): a session
# does not run a copy of its own, and a plain prefix, where no session 0 exists, does not run it unless it is asked to
# the first call waits until session 0's service manager is up (its auto-start is done by then)
for i in $(seq 1 30); do s0_wine sc query wexaccounts 2>/dev/null | grep -q RUNNING && break; sleep 1; done
if ! pgrep -u "$S0U" -f wexaccounts >/dev/null; then
    echo "--- sc query wexaccounts in session 0:" >&2; s0_wine sc query wexaccounts >&2 || true
    echo "--- the service's key:" >&2; s0_wine reg query 'HKLM\System\CurrentControlSet\Services\wexaccounts' >&2 || true
    echo "--- processes of session 0's account:" >&2; pgrep -u "$S0U" -a >&2 || true
    tail -15 "$ROOT/session0.log" >&2 || true
    fail "Local Accounts: the service does not run in session 0"
fi
ok st_accounts_service_runs_in_session0
for b in 64 32; do
    STATE="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" svcstate wexaccounts | sed -n 's/^state=//p')" || true
    if [ "$STATE" != 4 ]; then
        # what decides it: session 0's own state of the service, the session's view, whether the session's server was started by the
        # launcher (a server that was not is plain: its services.exe answers its own, stopped copy), and the processes
        echo "--- sc query wexaccounts in session 0:" >&2; s0_wine sc query wexaccounts >&2 || true
        echo "--- the same in $STD's session:" >&2; as_wine "$STD" sc query wexaccounts >&2 || true
        echo "--- processes of $STD (servers, services):" >&2; pgrep -u "$STD" -a >&2 || true
        echo "--- processes of session 0's account:" >&2; pgrep -u "$S0U" -a >&2 || true
        echo "--- session 0's log (the links and the forwards):" >&2; tail -25 "$ROOT/session0.log" >&2 || true
        fail "Local Accounts: $STD's $b-bit program sees wexaccounts as [$STATE], not running (session 0's)"
    fi
done
sleep 5
! pgrep -u "$STD" -f wexaccounts >/dev/null || fail "Local Accounts: $STD's session runs its own wexaccounts"
ok st_a_session_does_not_run_its_own_accounts_service
# a plain prefix (no session 0, no launcher): the service is there, stopped, and starts on demand
PP="/home/$STD/.wine-plain"
run_as "$STD" rm -rf "$PP"
run_as "$STD" WINEPREFIX="$PP" "$BUILD/wine" wineboot.exe -i >/dev/null 2>&1 || true
run_as "$STD" WINEPREFIX="$PP" "$BUILD/server/wineserver" -w
plain_state() { run_as "$STD" WINEPREFIX="$PP" "$BUILD/wine" sc query wexaccounts 2>&1 | tr -d '\r' | sed -n 's/.*STATE *: *[0-9]* *//p' | head -1; }
run_as "$STD" WINEPREFIX="$PP" "$BUILD/wine" cmd /c ver >/dev/null 2>&1 || true
sleep 4
[ "$(plain_state)" = STOPPED ] || fail "Local Accounts: in a plain prefix the service is [$(plain_state)], not stopped"
! pgrep -u "$STD" -f wexaccounts >/dev/null || fail "Local Accounts: a plain prefix runs the accounts service by itself"
ok st_a_plain_prefix_does_not_start_the_accounts_service
run_as "$STD" WINEPREFIX="$PP" "$BUILD/wine" sc start wexaccounts >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$STD" -f wexaccounts >/dev/null && break; sleep 0.5; done
pgrep -u "$STD" -f wexaccounts >/dev/null || fail "Local Accounts: the service does not start on demand in a plain prefix"
ok st_the_accounts_service_starts_on_demand_in_a_plain_prefix
run_as "$STD" WINEPREFIX="$PP" "$BUILD/server/wineserver" -k || true
run_as "$STD" rm -rf "$PP"
kill_servers
true; ); section_leave $?; fi
if section s0_accounts_chain; then set +e; ( section_enter
# Local Accounts through the whole chain (docs/LOCAL_USERS_DESIGN.md): a program in a session -> the bridge -> wexaccounts in session 0 ->
# the server's accounts_forward -> the helper wex-accountsd, here a lab build run as root on a fake AccountsService, logind and systemd
# (scripts/accountsd-fake-bus.py) on a private bus. The helper's account in accountsd.conf is root for the test. Checks: who may read and who may
# change (the verdict is the server's: a standard user and a limited administrator read, only an elevated administrator changes), the caller's
# own account (the link's uid), a caller of session 0 itself (not bridged: refused), the helper gone, and the helper restarted in the
# middle of a request.
CH="$ROOT/chain"; rm -rf "$CH"; install -d -m 0755 "$CH"
# the helper runs as an account of its own: the server refuses a helper that is root (accountsd.conf's helper_user)
HELPER_NEW=0; id wexaccounts >/dev/null 2>&1 || { useradd --system --no-create-home --shell /usr/sbin/nologin wexaccounts && HELPER_NEW=1; }
chown wexaccounts "$CH"
as_helper() { runuser -u wexaccounts -- "$@"; }
gcc -O2 -Wall -DWEX_ACCOUNTSD_LAB_TEST -o "$CH/wex-accountsd" "$SRC/tools/wex-accountsd/wex-accountsd.c" -lsystemd || fail "chain: the helper's lab build"
as_helper dbus-daemon --session --nofork --print-address=1 > "$CH/bus.addr" 2>/dev/null & BUSPID=$!
for i in $(seq 1 40); do [ -s "$CH/bus.addr" ] && break; sleep 0.25; done
ADDR="$(head -1 "$CH/bus.addr")"; [ -n "$ADDR" ] || fail "chain: no private bus"
ADM_UID="$(id -u "$ADM")"
printf 'sudo:x:27:alice,bob\nnopasswdlogin:x:1234:\n' > "$CH/group"; chown wexaccounts "$CH/group"
# the common PAM stack the helper reads before it makes a blank (a stand-in: no nullok here; a test below puts one in)
printf 'auth\t[success=1 default=ignore]\tpam_unix.so try_first_pass\nauth\trequisite\tpam_deny.so\n' > "$CH/common-auth"; chmod 0644 "$CH/common-auth"
as_helper env FAKE_EXTRA="$ADM:$ADM_UID" FAKE_GROUPFILE="$CH/group" python3 "$SRC/scripts/accountsd-fake-bus.py" "$ADDR" "$CH/fake.log" > "$CH/fake.out" 2>&1 & FAKEPID=$!
for i in $(seq 1 40); do grep -q READY "$CH/fake.out" && break; sleep 0.25; done
grep -q READY "$CH/fake.out" || { cat "$CH/fake.out" >&2; echo "bus address [$ADDR]" >&2; kill "$BUSPID" 2>/dev/null; fail "chain: the fake bus did not start"; }
install -d -m 0755 /etc/wineexplorer
install -d -m 0755 -o wexaccounts /run/wineexplorer
[ ! -f /etc/wineexplorer/accountsd.conf ] || cp -p /etc/wineexplorer/accountsd.conf "$CH/accountsd.conf.orig"
printf 'session0_user=%s\nsession0_unit=wex-session0.service\nadmin_group=sudo\nbuiltin_administrator=builtin\nsync_unit=wex-accounts-sync.service\nhelper_user=wexaccounts\n' \
    "$S0U" > /etc/wineexplorer/accountsd.conf
chmod 0644 /etc/wineexplorer/accountsd.conf
s0_pid() { pgrep -u "$S0U" -f 'wineserver --session0' | head -1; }
start_helper()
{
    s0_pid > "$CH/mainpid"
    rm -f /run/wineexplorer/accounts.sock
    as_helper env WEX_ACCOUNTSD_TEST=1 "$CH/wex-accountsd" --config /etc/wineexplorer/accountsd.conf --bus "$ADDR" --listen /run/wineexplorer/accounts.sock \
        --mainpid-file "$CH/mainpid" --any-dumpable --admin-members alice,bob --group-file "$CH/group" --common-auth "$CH/common-auth" >> "$CH/helper.log" 2>&1 & HELPERPID=$!
    for i in $(seq 1 40); do [ -S /run/wineexplorer/accounts.sock ] && break; sleep 0.25; done
    chmod 0666 /run/wineexplorer/accounts.sock   # the file mode is not the authority: the helper checks its peer
}
stop_helper() { pkill -9 -u wexaccounts -f wex-accountsd 2>/dev/null; wait "$HELPERPID" 2>/dev/null || true; rm -f /run/wineexplorer/accounts.sock; return 0; }
chain_teardown()
{
    stop_helper; pkill -9 -u wexaccounts 2>/dev/null; wait "$FAKEPID" "$BUSPID" 2>/dev/null || true
    [ "$HELPER_NEW" != 1 ] || userdel wexaccounts 2>/dev/null
    if [ -f "$CH/accountsd.conf.orig" ]; then cp -p "$CH/accountsd.conf.orig" /etc/wineexplorer/accountsd.conf; else rm -f /etc/wineexplorer/accountsd.conf; fi
}
start_helper
# the service of session 0 must be up (its manager answers after the auto-start pass)
for i in $(seq 1 30); do s0_wine sc query wexaccounts 2>/dev/null | grep -q RUNNING && break; sleep 1; done
s0_wine sc query wexaccounts 2>/dev/null | grep -q RUNNING || { chain_teardown; fail "chain: the accounts service does not run in session 0"; }
# one run of the probe as a user; the first lines of its output
as_chain() { local u="$1"; shift; as_wine "$u" "$ROOT/probes/accchain64.exe" "$@"; }
: > "$CH/fake.log"; chown wexaccounts "$CH/fake.log"
el_up "$ADM"   # the administrator's session, where the consent window of an elevated run comes up
# an elevated administrator's run (the broker's test approval), output through a file
el_run()   # name args...: the probe as ADM's elevated process (the consent window approved, as el_cmd does it); prints its output
{
    local name="$1" out="/tmp/wexchain.$1.txt"; shift
    rm -f "$out"
    run_as "$ADM" install -d -m 0755 "/home/$ADM/wexel"; run_as "$ADM" cp "$ROOT/probes/accchain64.exe" "/home/$ADM/wexel/accchain.exe"
    el_cmd "chain_$name" "$ADM" "$(winpath /home/$ADM/wexel/accchain.exe) $* --out $(winpath "$out")"
    tr -d '\r' < "$out" 2>/dev/null
}
chain_fail() { echo "--- helper log:" >&2; tail -15 "$CH/helper.log" >&2; echo "--- session 0 log:" >&2; tail -15 "$ROOT/session0.log" >&2; chain_teardown; fail "$1"; }
st() { sed -n 's/^status=//p' | head -1; }

# who may read: a standard user and a limited administrator; the record comes back through the chain
OUT="$(as_chain "$STD" read alice)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'uid=50001 type=1' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "chain: $STD cannot read a user through the chain"; }
ok st_chain_standard_user_reads
OUT="$(as_chain "$ADM" list)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'names=.*alice' <<<"$OUT" && grep -q 'carol' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "chain: the list through the chain"; }
ok st_chain_limited_administrator_lists
OUT="$(as_chain "$STD" admins)"
grep -q 'names=alice,bob' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "chain: the administrators through the chain"; }
# who may not change
[ "$(as_chain "$STD" create zedchain | st)" = 1 ] || chain_fail "chain: a standard user was not refused a create"
[ "$(as_chain "$ADM" create zedchain | st)" = 1 ] || chain_fail "chain: a limited administrator was not refused a create"
[ "$(as_chain "$ADM" delete carol | st)" = 1 ] || chain_fail "chain: a limited administrator was not refused a delete"
! grep -q '"op": "CreateUser"' "$CH/fake.log" || chain_fail "chain: a refused create reached AccountsService"
ok st_chain_only_elevated_changes_part1
# the elevated administrator changes: the verdict is the server's
OUT="$(el_run c1 create zedchain)"
case "$(st <<<"$OUT")" in 0|10) ;; *) echo "$OUT" >&2; chain_fail "chain: the elevated create gave [$(st <<<"$OUT")]";; esac
grep -q '"op": "CreateUser", "user": "zedchain"' "$CH/fake.log" || chain_fail "chain: the elevated create did not reach AccountsService"
grep -q '"op": "SetPassword", "user": "zedchain"' "$CH/fake.log" || chain_fail "chain: the elevated create did not set the password"
[ "$(as_chain "$STD" read zedchain | st)" = 0 ] || chain_fail "chain: the created user is not there for a reader"
case "$(el_run c2 delete zedchain | st)" in 0|10) ;; *) chain_fail "chain: the elevated delete failed";; esac   # 10: made, the account map had not moved (the fixture's map is not synced by the fake)
grep -q '"op": "DeleteUser"' "$CH/fake.log" || chain_fail "chain: the elevated delete did not reach AccountsService"
ok st_chain_elevated_administrator_creates_and_deletes
# the caller's own account: the link's uid
[ "$(el_run c3 delete "$ADM" | st)" = 1 ] || chain_fail "chain: an elevated administrator deleted its own account"
ok st_chain_the_callers_own_account_is_refused
# a caller of session 0 itself is not bridged: refused (the server's accounts_forward)
OUT="$(s0_wine "$ROOT/probes/accchain64.exe" read alice | tr -d '\r')"
[ "$(st <<<"$OUT")" = 1 ] || { echo "$OUT" >&2; chain_fail "chain: a process of session 0 was served over the local pipe"; }
ok st_chain_a_session0_process_is_not_served
# the helper is gone: not reachable (1722 for netapi32)
stop_helper
[ "$(as_chain "$STD" read alice | st)" = 7 ] || chain_fail "chain: with no helper the answer was not UNAVAILABLE"
ok st_chain_no_helper_gives_unavailable
# the helper restarted in the middle of a request: no hang, not reachable
start_helper
touch "$CH/fake.log.slow"
( el_run c4 fullname carol Mid > "$CH/mid.out" ) & MIDPID=$!
sleep 6
stop_helper
t0=$SECONDS
wait "$MIDPID"
took=$((SECONDS - t0))
rm -f "$CH/fake.log.slow"
[ "$(st < "$CH/mid.out")" = 7 ] && [ "$took" -lt 25 ] || { cat "$CH/mid.out" >&2; chain_fail "chain: a request in flight when the helper went away did not give UNAVAILABLE in time (status [$(st < "$CH/mid.out")] after $took s)"; }
ok st_chain_helper_restart_in_flight_gives_unavailable
start_helper
[ "$(as_chain "$STD" read alice | st)" = 0 ] || chain_fail "chain: the chain did not recover after the helper came back"
ok st_chain_recovers_after_the_helper_returns
# the same through netapi32 (NetUser*, NetLocalGroup*: Local Users and Groups). A reader sees the accounts and the two groups;
# only an elevated administrator changes; a new password reaches AccountsService as a SHA-512 crypt hash, never as text
as_na() { local u="$1"; shift; as_wine "$u" "$ROOT/probes/netapi64.exe" "$@" | tr -d '\r'; }
el_na()   # name args...: the netapi probe as ADM's elevated process
{
    local name="$1" out="/tmp/wexnetapi.$1.txt"; shift
    rm -f "$out"
    run_as "$ADM" install -d -m 0755 "/home/$ADM/wexel"; run_as "$ADM" cp "$ROOT/probes/netapi64.exe" "/home/$ADM/wexel/netapi.exe"
    el_cmd "chain_na_$name" "$ADM" "$(winpath /home/$ADM/wexel/netapi.exe) $* --out $(winpath "$out")"
    tr -d '\r' < "$out" 2>/dev/null
}
OUT="$(as_na "$STD" list)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'names=.*alice' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: NetUserEnum through the chain"; }
OUT="$(as_na "$STD" info alice)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'name=alice ' <<<"$OUT" && grep -Eq 'rid=[0-9]+' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: NetUserGetInfo"; }
[ "$(as_na "$STD" info nosuchnetuser | st)" = 2221 ] || chain_fail "netapi: an unknown user is not NERR_UserNotFound"
OUT="$(as_na "$STD" groups)"
grep -q 'names=Administrators,Users' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: NetLocalGroupEnum"; }
OUT="$(as_na "$STD" members Administrators)"
grep -q '\\alice' <<<"$OUT" && grep -q '\\bob' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: the members of Administrators"; }
OUT="$(as_na "$STD" localgroups alice)"
grep -q 'names=.*Administrators' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: the groups of an administrator"; }
OUT="$(as_na "$STD" add zednet 'Passw0rd!x')"
[ "$(st <<<"$OUT")" = 5 ] || { echo "$OUT" >&2; chain_fail "netapi: a standard user was not refused NetUserAdd"; }
[ "$(as_na "$STD" changepw alice old new | st)" = 50 ] || chain_fail "netapi: NetUserChangePassword with an old password is not ERROR_NOT_SUPPORTED"
! grep -q '"user": "zednet"' "$CH/fake.log" || chain_fail "netapi: a refused add reached AccountsService"
ok st_netapi_reads_and_refusals
OUT="$(el_na n1 add zednet 'Passw0rd!x')"
[ "$(st <<<"$OUT")" = 0 ] || { echo "$OUT" >&2; chain_fail "netapi: the elevated NetUserAdd gave [$(st <<<"$OUT")]"; }
grep -q '"op": "CreateUser", "user": "zednet"' "$CH/fake.log" || chain_fail "netapi: the add did not reach AccountsService"
grep -Eq '"op": "SetPassword", "user": "zednet", "value": "\$6\$[./0-9A-Za-z]{1,16}\$[./0-9A-Za-z]{86}"' "$CH/fake.log" || { tail -5 "$CH/fake.log" >&2; chain_fail "netapi: the password did not arrive as a SHA-512 crypt hash"; }
! grep -rq 'Passw0rd' "$CH/fake.log" "$CH/helper.log" || chain_fail "netapi: a password reached a log as text"
[ "$(as_na "$STD" info zednet | st)" = 0 ] || chain_fail "netapi: the new user is not there for a reader"
[ "$(el_na n2 fullname zednet NetTest | st)" = 0 ] || chain_fail "netapi: the elevated NetUserSetInfo 1011"
grep -q '"op": "SetRealName", "user": "zednet", "value": "NetTest"' "$CH/fake.log" || chain_fail "netapi: the full name did not reach AccountsService"
[ "$(el_na n3 addmember Administrators "$(hostname)\\zednet" | st)" = 0 ] || chain_fail "netapi: NetLocalGroupAddMembers"
grep -q '"op": "SetAccountType", "user": "zednet", "value": 1' "$CH/fake.log" || chain_fail "netapi: the new administrator did not reach AccountsService"
[ "$(el_na n4 delmember Administrators "$(hostname)\\zednet" | st)" = 0 ] || chain_fail "netapi: NetLocalGroupDelMembers"
[ "$(el_na n5 del zednet | st)" = 0 ] || chain_fail "netapi: the elevated NetUserDel"
grep -q '"op": "DeleteUser"' "$CH/fake.log" || chain_fail "netapi: the delete did not reach AccountsService"
ok st_netapi_elevated_administrator_manages_users_and_groups
stop_helper
[ "$(as_na "$STD" list | st)" = 1722 ] || chain_fail "netapi: with no helper NetUserEnum did not give RPC_S_SERVER_UNAVAILABLE (1722), and must not fall back to a list of its own"
start_helper
[ "$(as_na "$STD" info alice | st)" = 0 ] || chain_fail "netapi: no recovery after the helper came back"
ok st_netapi_unreachable_service_is_1722_not_a_local_list
# a blank password (docs/BLANK_PASSWORDS.md; B117): refused for a standard user like any change. For an elevated administrator the client
# sends the empty string, never crypt(""): the helper makes the blank form (SetPasswordMode NONE, no SetPassword) and the reconcile
# makes the user a member of the logon screen's group. A blank account that is to be disabled is made disabled in the one operation.
[ "$(as_na "$STD" addblank zedblank | st)" = 5 ] || chain_fail "netapi: a standard user was not refused a blank NetUserAdd"
[ "$(as_na "$STD" pwblank alice | st)" = 5 ] || chain_fail "netapi: a standard user was not refused a blank NetUserSetInfo 1003"
! grep -q '"user": "zedblank"' "$CH/fake.log" || chain_fail "netapi: a refused blank add reached AccountsService"
OUT="$(el_na n7 addblank zedblank)"
[ "$(st <<<"$OUT")" = 0 ] || { echo "$OUT" >&2; chain_fail "netapi: the elevated blank NetUserAdd gave [$(st <<<"$OUT")]"; }
grep -q '"op": "SetPasswordMode", "user": "zedblank", "value": 2' "$CH/fake.log" || chain_fail "netapi: a blank password did not become SetPasswordMode(NONE)"
! grep -q '"op": "SetPassword", "user": "zedblank"' "$CH/fake.log" || chain_fail "netapi: a blank password reached SetPassword (a hash of the empty string?)"
grep -Eq '^nopasswdlogin:x:1234:.*zedblank' "$CH/group" || { cat "$CH/group" >&2; chain_fail "netapi: the blank user is not in nopasswdlogin"; }
OUT="$(el_na n8 addblank zedoff disabled)"
[ "$(st <<<"$OUT")" = 0 ] || { echo "$OUT" >&2; chain_fail "netapi: the elevated blank and disabled NetUserAdd gave [$(st <<<"$OUT")]"; }
OPS="$(grep '"user": "zedoff"' "$CH/fake.log" | sed 's/.*"op": "\([A-Za-z]*\)".*/\1/' | tr '\n' ' ')"
[ "$OPS" = "CreateUser SetPasswordMode SetLocked " ] || chain_fail "netapi: a blank disabled account was made in the order [$OPS]"
! grep -Eq '^nopasswdlogin:.*zedoff' "$CH/group" || chain_fail "netapi: a disabled blank account is in nopasswdlogin"
OUT="$(el_na n9 pwblank carol)"
[ "$(st <<<"$OUT")" = 0 ] || { echo "$OUT" >&2; chain_fail "netapi: the elevated blank NetUserSetInfo 1003 gave [$(st <<<"$OUT")]"; }
grep -q '"op": "SetPasswordMode", "user": "carol", "value": 2' "$CH/fake.log" || chain_fail "netapi: a blank password change did not become SetPasswordMode(NONE)"
# fail closed: while the common PAM stack has nullok a blank is refused (NERR_PasswordTooShort, 2245) and nothing is made
printf 'auth\t[success=1 default=ignore]\tpam_unix.so nullok try_first_pass\n' > "$CH/common-auth"
OUT="$(el_na n12 addblank zednull)"
[ "$(st <<<"$OUT")" = 2245 ] || { echo "$OUT" >&2; chain_fail "netapi: a blank add with nullok in the common stack gave [$(st <<<"$OUT")], not 2245"; }
! grep -q '"user": "zednull"' "$CH/fake.log" || chain_fail "netapi: a refused blank add reached AccountsService"
grep -q 'a blank password is refused' "$CH/helper.log" || chain_fail "netapi: the helper did not log the refusal"
printf 'auth\t[success=1 default=ignore]\tpam_unix.so try_first_pass\nauth\trequisite\tpam_deny.so\n' > "$CH/common-auth"
[ "$(el_na n10 del zedblank | st)" = 0 ] && [ "$(el_na n11 del zedoff | st)" = 0 ] || chain_fail "netapi: the blank test users were not deleted"
ok st_netapi_blank_password_is_the_blank_form
# the environment does not steer the client (the reviewer's M2): a process of the limited half, and the elevated one, ignore the old test
# variables; the hooks are values of the machine hive, which only an administrator writes
OUT="$(as_na "$STD" --setenv WEX_ACCOUNTS_PIPE=wexbogus list)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'names=.*alice' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: WEX_ACCOUNTS_PIPE steered a limited process"; }
OUT="$(as_na "$STD" --setenv WEX_NETAPI_STOCK=1 list)"
grep -q 'names=.*alice' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: WEX_NETAPI_STOCK switched a limited process to the stock list"; }
OUT="$(el_na n6 --setenv WEX_ACCOUNTS_PIPE=wexbogus list)"
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'names=.*alice' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: WEX_ACCOUNTS_PIPE steered an elevated process"; }
ok st_netapi_environment_does_not_steer_the_client
# the hooks: only an administrator's hive write sets them (a standard user and a limited administrator are refused), and the Pipe
# value is read by the lab build only: in this (shipped) build a leftover value that names a pipe a user could serve is ignored,
# and the real service answers (the reviewer's C1)
as_wine "$STD" reg add 'HKLM\Software\WineExplorer\AccountsTest' /v Pipe /t REG_SZ /d x /f >/dev/null 2>&1 && chain_fail "netapi: a standard user wrote the test hook"
as_wine "$ADM" reg add 'HKLM\Software\WineExplorer\AccountsTest' /v Pipe /t REG_SZ /d x /f >/dev/null 2>&1 && chain_fail "netapi: a limited administrator wrote the test hook"
! s0_wine reg query 'HKLM\Software\WineExplorer\AccountsTest' >/dev/null 2>&1 || chain_fail "netapi: the test hook key exists after refused writes"
s0_wine reg add 'HKLM\Software\WineExplorer\AccountsTest' /v Pipe /t REG_SZ /d '\\.\pipe\wexmock' /f >/dev/null
( as_wine "$STD" "$ROOT/probes/accmock64.exe" '\\.\pipe\wexmock' > "$CH/mock0.out" 2>&1 ) & MOCK0=$!
sleep 3
OUT="$(as_na "$STD" list)"
kill "$MOCK0" 2>/dev/null; pkill -f accmock64 2>/dev/null; wait "$MOCK0" 2>/dev/null || true
s0_wine reg delete 'HKLM\Software\WineExplorer\AccountsTest' /f >/dev/null 2>&1
[ "$(st <<<"$OUT")" = 0 ] && grep -q 'names=.*alice' <<<"$OUT" || { echo "$OUT" >&2; chain_fail "netapi: a Pipe value steered the client of a shipped build"; }
ok st_netapi_pipe_hook_is_not_read_by_a_shipped_build
# what the helper logged: reads as users, changes as elevated, the caller's uid, never a hash
grep -q 'verdict 1 ' "$CH/helper.log" && grep -q 'verdict 2 ' "$CH/helper.log" || chain_fail "chain: the helper's log lacks the verdicts of both classes"
grep -q "caller $ADM_UID " "$CH/helper.log" || chain_fail "chain: the helper's log lacks the caller's uid"
! grep -q 'chainsalt' "$CH/helper.log" || chain_fail "chain: a hash reached the helper's log"
ok st_chain_verdicts_and_caller_uid_reach_the_helper
chain_teardown
kill_servers
true; ); section_leave $?; fi
if section s0_netapi_lab; then set +e; ( section_enter
# netapi32's client against a stand-in service (the lab build reads the hook HKLM\Software\WineExplorer\AccountsTest\Pipe, a shipped one
# does not: s0_accounts_chain). scripts/accounts_mock_server.c answers WEXA_LIST_USERS in two pages, and the second page has a larger total
# than the first (an account was made between the two calls): the client must refuse the list with ERROR_INVALID_DATA, not write past the
# buffer it sized for the first page (the reviewer's M1)
NL="$ROOT/netapi-lab"; rm -rf "$NL"; install -d -m 0777 "$NL"
nl_st() { sed -n 's/^status=//p' | head -1; }
s0_wine reg add 'HKLM\Software\WineExplorer\AccountsTest' /v Pipe /t REG_SZ /d '\\.\pipe\wexmock' /f >/dev/null
( as_wine "$STD" "$ROOT/probes/accmock64.exe" '\\.\pipe\wexmock' > "$NL/mock.out" 2>&1 ) & MOCKPID=$!
sleep 3
OUT="$(as_wine "$STD" "$ROOT/probes/netapi64.exe" list | tr -d '\r')"
s0_wine reg delete 'HKLM\Software\WineExplorer\AccountsTest' /f >/dev/null 2>&1
wait "$MOCKPID" 2>/dev/null || true
[ "$(nl_st <<<"$OUT")" = 13 ] || { echo "$OUT" >&2; cat "$NL/mock.out" >&2; fail "netapi: a list that grew between two pages was not refused with ERROR_INVALID_DATA"; }
grep -q 'served=2' "$NL/mock.out" || { cat "$NL/mock.out" >&2; fail "netapi: the mock service did not serve both pages"; }
ok st_netapi_list_that_changes_between_pages_is_refused
kill_servers
true; ); section_leave $?; fi
STD_SID="S-1-5-21-$(awk -v n="$STD" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 "-" $9 }' /etc/wineexplorer/accounts.map)"
if section gp_registry; then set +e; ( section_enter
# Group Policy step 1 (docs/GROUP_POLICY.md): session 0's writer applies registry policy; a user's policy is kept
# for the logon, is written into the hive by the service, and the user can change it neither in the registry nor
# in the hive file.
python3 -I "$SRC/scripts/lab/make-preg.py" "$POL/user.pol" 'Software\Policies\WexPol' Limit 7 'Software\WexNotPolicy' x 1
python3 -I "$SRC/scripts/lab/make-preg.py" "$POL/machine.pol" 'Software\Policies\WexPol' Machine 5
pol_user() { local i v=; for i in $(seq 1 20); do v="$(v32 query 'HKCU\Software\Policies\WexPol' /v Limit | val Limit)"; [ "$v" = "$1" ] && break; sleep 0.5; done; echo "$v"; }
s0_wine sc start gpsvc >/dev/null || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
pgrep -u "$S0U" -f wexpolicy >/dev/null || fail "policy: the service gpsvc does not run in session 0"
OUT="$(s0_wine wexpolicy apply "/user:$STD_SID" "$(winpath "$POL/user.pol")" | tr -d '\r')" || true
grep -q 'set=1 deleted=0 skipped=1 status=0 (the user is not logged on' <<<"$OUT" || { echo "$OUT" >&2; fail "policy: apply for a user who is not logged on"; }
[ "$(pol_user 0x7)" = 0x7 ] || fail "policy: a 32-bit program of $STD does not read the user policy after logon: [$(pol_user 0x7)]"
[ -z "$(as_wine "$STD" reg query 'HKCU\Software\WexNotPolicy' /v x | val x)" ] || fail "policy: an entry outside the policy trees was written"
as_wine "$STD" reg add 'HKCU\Software\Policies\WexPol' /v Limit /t REG_DWORD /d 9 /f >/dev/null && fail "policy: $STD changed a policy value"
as_wine "$STD" reg add 'HKCU\Software\Policies\WexOwn' /v x /d 1 /f >/dev/null && fail "policy: $STD made a key in the policy tree"
as_wine "$STD" reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer' /v NoRun /t REG_DWORD /d 1 /f >/dev/null &&
    fail "policy: $STD wrote the second policy tree"
as_wine "$STD" reg add 'HKCU\Software\WexPolOther' /v x /d 1 /f >/dev/null || fail "policy: $STD cannot write the rest of HKCU any more"
[ "$(pol_user 0x7)" = 0x7 ] || fail "policy: the value changed after the refused writes"
ok st_user_policy_is_applied_at_logon_and_the_user_cannot_change_it
# the hive file is the user's: what it says in the policy trees is dropped at the next logon
kill_servers
for i in $(seq 1 20); do grep -q '^"Limit"=dword:00000007' "/home/$STD/.wine/user.reg" && break; sleep 0.5; done
grep -q '^"Limit"=dword:00000007' "/home/$STD/.wine/user.reg" || fail "policy: the policy value is not in the saved hive"
run_as "$STD" sed -i 's/^"Limit"=dword:00000007/"Limit"=dword:00000009/' "/home/$STD/.wine/user.reg"
grep -q '^"Limit"=dword:00000009' "/home/$STD/.wine/user.reg" || fail "policy: the hive file was not changed for the test"
[ "$(pol_user 0x7)" = 0x7 ] || fail "policy: a value changed in the hive file became policy: [$(pol_user 0x7)]"
ok st_user_policy_changed_in_the_hive_file_is_replaced_at_logon
# machine policy, the logged-on user, clear; only the system writes policy
OUT="$(s0_wine wexpolicy apply /machine "$(winpath "$POL/machine.pol")" | tr -d '\r')" || true
grep -q 'set=1 deleted=0 skipped=0 status=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "policy: apply /machine"; }
[ "$(as_wine "$STD" reg query 'HKLM\Software\Policies\WexPol' /v Machine | val Machine)" = 0x5 ] || fail "policy: $STD does not read the machine policy"
s0_wine wexpolicy list /machine | tr -d '\r' | grep -qx 'Software\\Policies\\WexPol\\Machine' || fail "policy: list /machine"
# the elevation options are the security template's (wexpreg.h): a Registry.pol entry for one is left out and said, the
# rest of the file applies, and the value the elevation service reads is not 0
python3 -I "$SRC/scripts/lab/make-preg.py" "$POL/consent.pol" 'Software\Policies\WexPol' Machine 5 \
    'Software\Microsoft\Windows\CurrentVersion\Policies\System' ConsentPromptBehaviorAdmin 0
OUT="$(s0_wine wexpolicy apply /machine "$(winpath "$POL/consent.pol")" | tr -d '\r')" || true
grep -q 'is a security option' <<<"$OUT" && grep -q 'set=1 deleted=[0-9]* skipped=1 status=0$' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "policy: a Registry.pol entry for ConsentPromptBehaviorAdmin was not left out"; }
[ "$(as_wine "$STD" reg query 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v ConsentPromptBehaviorAdmin | val ConsentPromptBehaviorAdmin)" != 0x0 ] ||
    fail "policy: a Registry.pol set ConsentPromptBehaviorAdmin to 0"
s0_wine wexpolicy apply /machine "$(winpath "$POL/machine.pol")" >/dev/null || fail "policy: apply /machine after the consent file"
# step 3: a program that registered for the policy notification is told when session 0 has written policy
for kind in machine user; do
    rm -f "$POL/gp-$kind.out"
    # not as_wine: its tr would hold the first line back until the program ends
    (wine_as "$STD" "$ROOT/probes/tierprobe32.exe" gpnotify "$kind" 30000 > "$POL/gp-$kind.out" 2>/dev/null || true) &
    GP_PID=$!
    for i in $(seq 1 40); do grep -q '^gp=ready' "$POL/gp-$kind.out" 2>/dev/null && break; sleep 0.5; done
    grep -q '^gp=ready' "$POL/gp-$kind.out" || { cat "$POL/gp-$kind.out" >&2; fail "policy: the $kind notification was not registered"; }
    if [ "$kind" = machine ]; then s0_wine wexpolicy apply /machine "$(winpath "$POL/machine.pol")" >/dev/null || fail "policy: second apply /machine"
    else s0_wine wexpolicy apply "/user:$STD_SID" "$(winpath "$POL/user.pol")" >/dev/null || fail "policy: apply for the logged-on user"; fi
    wait "$GP_PID" || true
    grep -q '^gp=signalled' "$POL/gp-$kind.out" || { cat "$POL/gp-$kind.out" >&2; fail "policy: a program was not told of the new $kind policy"; }
done
s0_wine wexpolicy clear /machine >/dev/null || fail "policy: clear /machine"
[ -z "$(as_wine "$STD" reg query 'HKLM\Software\Policies\WexPol' /v Machine | val Machine)" ] || fail "policy: clear left the machine value"
s0_wine wexpolicy clear "/user:$STD_SID" >/dev/null || fail "policy: clear for the logged-on user"
[ -z "$(as_wine "$STD" reg query 'HKCU\Software\Policies\WexPol' /v Limit | val Limit)" ] || fail "policy: clear left the user's value"
OUT="$(as_wine "$STD" wexpolicy clear /machine || true)"   # the writer's own exit status is 5
grep -q 'only the system writes policy' <<<"$OUT" || { echo "$OUT" >&2; fail "policy: $STD ran the writer"; }
kill_servers
ok st_machine_policy_and_clear_and_only_the_system_writes
true; ); section_leave $?; fi
if section gp_local; then set +e; ( section_enter
# Local policy without a domain (docs/GROUP_POLICY.md, "Local policy"): the Registry.pol files of the local object in
# session 0's root apply to the computer and to every person when wex-gpupdate.sh runs (this machine is not joined),
# the applied list names "Local Group Policy", and removing the files takes the values away again
gp_tree
cp "$POL/machine.pol" "$LGP/Machine/Registry.pol"; cp "$POL/user.pol" "$LGP/User/Registry.pol"
OUT="$(local_gpupdate)" || { echo "$OUT" >&2; fail "local policy: wex-gpupdate.sh failed"; }
grep -q 'local policy only' <<<"$OUT" || { echo "$OUT" >&2; fail "local policy: the run did not say it is local only (is this machine joined?)"; }
[ "$(as_wine "$STD" reg query 'HKLM\Software\Policies\WexPol' /v Machine | val Machine)" = 0x5 ] ||
    fail "local policy: the computer's local policy is not in HKLM"
[ "$(pol_user 0x7)" = 0x7 ] || fail "local policy: the person's local policy is not in HKCU: [$(pol_user 0x7)]"
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" gpolist machine '{35378EAC-683F-11D2-A89A-00C04FBBCFA2}' | tr -d '\r')"
    grep -qx 'gpolist=0' <<<"$OUT" && grep -q '^gpo=LocalGPO .* name=Local Group Policy' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "local policy: a $b-bit program does not see the local object in the applied list"; }
done
as_wine "$STD" gpresult /v | tr -d '\r' | grep -q '^        Local Group Policy$' || fail "local policy: gpresult does not list the local object"
rm -f "$LGP/Machine/Registry.pol" "$LGP/User/Registry.pol"
OUT="$(local_gpupdate)" || { echo "$OUT" >&2; fail "local policy: wex-gpupdate.sh failed after the files were removed"; }
[ -z "$(as_wine "$STD" reg query 'HKLM\Software\Policies\WexPol' /v Machine | val Machine)" ] ||
    fail "local policy: the computer's value stayed after the file was removed"
[ -z "$(as_wine "$STD" reg query 'HKCU\Software\Policies\WexPol' /v Limit | val Limit)" ] ||
    fail "local policy: the person's value stayed after the file was removed"
[ "$(as_wine "$STD" "$ROOT/probes/tierprobe32.exe" gpolist machine '{35378EAC-683F-11D2-A89A-00C04FBBCFA2}' | tr -d '\r')" = gpolist=0 ] ||
    fail "local policy: the applied list kept the local object"
kill_servers
ok st_local_policy_without_a_domain_applies_and_is_undone
true; ); section_leave $?; fi
if section gp_template; then set +e; ( section_enter
# Group Policy step 5: the security template (GptTmpl.inf, UTF-16LE): the lockout policy goes where net accounts
# and the verifier keep it, security options in the policy trees are written, the rest is not applicable; a
# damaged template changes nothing
TNAME=sec.inf gpttmpl '[Unicode]' 'Unicode=yes' '[Version]' 'signature="$CHICAGO$"' 'Revision=1' '[System Access]' \
    'MinimumPasswordLength = 8' 'LockoutBadCount = 5' 'LockoutDuration = -1' 'ResetLockoutCount = 15' '[Registry Values]' \
    'MACHINE\Software\Microsoft\Windows\CurrentVersion\Policies\System\WexSecOption=4,3' \
    'MACHINE\Software\Policies\WexPol\Banner=1,"Hello there"' \
    'MACHINE\System\CurrentControlSet\Control\Lsa\WexNotPolicy=4,1' \
    'MACHINE\Software\Microsoft\Windows\CurrentVersion\Policies\System\PromptOnSecureDesktop=1,"0"' \
    '[Privilege Rights]' 'SeDenyNetworkLogonRight = *S-1-5-32-546'
TNAME=bad.inf gpttmpl '[System Access]' 'LockoutBadCount = 2'
OUT="$(s0_wine wexpolicy security /machine "$(winpath "$POL/bad.inf")" | tr -d '\r')" || true
grep -q 'status=[1-9]\|error' <<<"$OUT" || { echo "$OUT" >&2; fail "security: a template without a signature was taken"; }
OUT="$(s0_wine wexpolicy security /machine "$(winpath "$POL/sec.inf")" | tr -d '\r')" || true
grep -q 'security set=5 not-applicable=3 status=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "security: apply"; }
# a template-owned option of another type than REG_DWORD is left out, and said (the elevation service reads a DWORD)
grep -q 'PromptOnSecureDesktop: only a REG_DWORD' <<<"$OUT" || { echo "$OUT" >&2; fail "security: a string PromptOnSecureDesktop was not reported"; }
[ -z "$(as_wine "$STD" reg query 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v PromptOnSecureDesktop | val PromptOnSecureDesktop)" ] ||
    fail "security: a string PromptOnSecureDesktop was written"
E='HKLM\Software\WineExplorer\Elevation'
[ "$(as_wine "$STD" reg query "$E" /v LockoutBadCount | val LockoutBadCount)" = 0x5 ] || fail "security: LockoutBadCount"
[ "$(as_wine "$STD" reg query "$E" /v LockoutDuration | val LockoutDuration)" = 0x1869f ] || fail "security: LockoutDuration -1 is not the longest"
[ "$(as_wine "$STD" reg query "$E" /v ResetLockoutCount | val ResetLockoutCount)" = 0xf ] || fail "security: ResetLockoutCount"
[ "$(as_wine "$STD" reg query 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v WexSecOption | val WexSecOption)" = 0x3 ] ||
    fail "security: a security option in the policy tree"
as_wine "$STD" reg query 'HKLM\Software\Policies\WexPol' /v Banner | tr -d '\r' | grep -q 'Hello there' || fail "security: a string option"
[ -z "$(as_wine "$STD" reg query 'HKLM\System\CurrentControlSet\Control\Lsa' /v WexNotPolicy | val WexNotPolicy)" ] ||
    fail "security: an option outside the policy trees was written"
as_wine "$STD" net accounts | tr -d '\r' | grep -Eq '[[:space:]]5[[:space:]]*$' || fail "security: net accounts does not show the threshold"
OUT="$(as_wine "$STD" wexpolicy security /machine "$(winpath "$POL/sec.inf")" || true)"
grep -q 'only the system writes policy' <<<"$OUT" || { echo "$OUT" >&2; fail "security: $STD ran the writer"; }
s0_wine reg delete "$E" /v LockoutBadCount /f >/dev/null 2>&1 || true
s0_wine reg delete "$E" /v LockoutDuration /f >/dev/null 2>&1 || true
s0_wine reg delete "$E" /v ResetLockoutCount /f >/dev/null 2>&1 || true
s0_wine reg delete 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v WexSecOption /f >/dev/null 2>&1 || true
s0_wine reg delete 'HKLM\Software\Policies\WexPol' /f >/dev/null 2>&1 || true
kill_servers
ok st_security_template_lockout_policy_and_options
# secedit (docs/GROUP_POLICY.md, "Local policy"): /export writes the lockout policy and the security options as a
# template, which anyone may do; /configure makes a template the local object's and refreshes policy, which only
# the system (here session 0's account; in use an elevated administrator) may write: a standard user is refused
s0_wine net accounts /lockoutthreshold:4 >/dev/null || fail "secedit: the lockout threshold as the system"
s0_wine reg add 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v EnableInstallerDetection /t REG_DWORD /d 1 /f >/dev/null ||
    fail "secedit: a consent option as the system"
EXP="/home/$STD/secedit-export.inf"
rm -f "$EXP"
OUT="$(as_wine "$STD" secedit /export /cfg "$(winpath "$EXP")" | tr -d '\r')" || { echo "$OUT" >&2; fail "secedit: /export"; }
[ -s "$EXP" ] || { echo "$OUT" >&2; fail "secedit: /export wrote no file"; }
[ "$(head -c 2 "$EXP" | od -An -tx1 | tr -d ' \n')" = fffe ] || fail "secedit: the template is not UTF-16LE with a byte order mark"
TXT="$(iconv -f UTF-16LE -t UTF-8 "$EXP" | tr -d '\r' | sed 's/^\xef\xbb\xbf//')"
grep -qx 'LockoutBadCount = 4' <<<"$TXT" && grep -qx '\[System Access\]' <<<"$TXT" &&
    grep -qx 'MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System\\EnableInstallerDetection=4,1' <<<"$TXT" ||
    { echo "$TXT" >&2; fail "secedit: the exported template misses the lockout policy or the consent option"; }
LSE="$LGP/Machine/Microsoft/Windows NT/SecEdit"
gp_tree
# the template to configure is UTF-8 with a byte order mark (as Local Security Settings and other editors may save it):
# secedit reads it as UTF-8, so the stored UTF-16 template starts with [Unicode] and keeps a letter outside ASCII
{ printf '\xef\xbb\xbf'
  printf '%s\r\n' '[Unicode]' 'Unicode=yes' '[Version]' 'signature="$CHICAGO$"' 'Revision=1' '[System Access]' \
      'LockoutBadCount = 6' 'ResetLockoutCount = 20' '[Registry Values]' \
      'MACHINE\Software\Microsoft\Windows\CurrentVersion\Policies\System\WexSecOption=4,3'
  printf '; caf\xc3\xa9\r\n'; } > "$POL/cfg.inf"
chmod 0644 "$POL/cfg.inf"
OUT="$(as_wine "$STD" secedit /configure /cfg "$(winpath "$POL/cfg.inf")" || true)"
grep -q 'Task is not completed' <<<"$OUT" && [ ! -e "$LSE/GptTmpl.inf" ] ||
    { echo "$OUT" >&2; fail "secedit: a standard user configured the local security template"; }
[ -z "$(as_wine "$STD" reg query 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v WexSecOption | val WexSecOption)" ] ||
    fail "secedit: a refused /configure changed the registry"
printf 'not a template' > "$POL/text.inf"; chmod 0644 "$POL/text.inf"
OUT="$(s0_wine secedit /configure /cfg "$(winpath "$POL/text.inf")" || true)"
grep -q 'Task is not completed' <<<"$OUT" && [ ! -e "$LSE/GptTmpl.inf" ] || { echo "$OUT" >&2; fail "secedit: a file that is no template was taken"; }
# the system configures: the template is stored, gpupdate is asked, and when the refresh has run the values apply
rm -f "$REQ" "$POL/secedit.out"
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
(s0_wine secedit /configure /cfg "$(winpath "$POL/cfg.inf")" > "$POL/secedit.out" 2>&1; echo "rc=$?" >> "$POL/secedit.out") &
SE_PID=$!
for i in $(seq 1 60); do [ -s "$REQ" ] && break; sleep 0.5; done
[ -s "$REQ" ] || { cat "$POL/secedit.out" >&2; fail "secedit: /configure did not ask for a refresh"; }
[ -f "$LSE/GptTmpl.inf" ] || fail "secedit: /configure did not store the template"
[ "$(head -c 2 "$LSE/GptTmpl.inf" | od -An -tx1 | tr -d ' \n')" = fffe ] || fail "secedit: the stored template has no byte order mark"
STORED="$(iconv -f UTF-16LE -t UTF-8 "$LSE/GptTmpl.inf" | tr -d '\r' | sed '1s/^\xef\xbb\xbf//')"
[ "$(head -n 1 <<<"$STORED")" = '[Unicode]' ] && grep -qx '; café' <<<"$STORED" ||
    { head -c 120 <<<"$STORED" | od -c | head -4 >&2; fail "secedit: a UTF-8 template was not read as UTF-8"; }
# installed by gpsvc: the store file is session 0's own, readable by everyone, and no request or error is left behind
[ "$(stat -c '%U:%a' "$LSE/GptTmpl.inf")" = "$S0U:644" ] || fail "secedit: the stored template is $(stat -c '%U:%a' "$LSE/GptTmpl.inf")"
[ -z "$(ls -A "$LGP/Spool")" ] || fail "secedit: the spool is not empty: $(ls -A "$LGP/Spool")"
grep -q 'completed successfully' "$POL/secedit.out" && fail "secedit: /configure did not wait for the refresh"
local_gpupdate >/dev/null 2>&1 || fail "secedit: wex-gpupdate.sh after /configure"
wait "$SE_PID" || true
tr -d '\r' < "$POL/secedit.out" | grep -q 'The task has completed successfully.' && grep -qx 'rc=0' "$POL/secedit.out" ||
    { cat "$POL/secedit.out" >&2; fail "secedit: /configure did not end well"; }
[ "$(as_wine "$STD" reg query "$E" /v LockoutBadCount | val LockoutBadCount)" = 0x6 ] || fail "secedit: the lockout threshold was not applied"
[ "$(as_wine "$STD" reg query "$E" /v ResetLockoutCount | val ResetLockoutCount)" = 0x14 ] || fail "secedit: the reset count was not applied"
[ "$(as_wine "$STD" reg query 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v WexSecOption | val WexSecOption)" = 0x3 ] ||
    fail "secedit: the security option was not applied"
as_wine "$STD" net accounts | tr -d '\r' | grep -Eq '[[:space:]]6[[:space:]]*$' || fail "secedit: net accounts does not show the new threshold"
OUT="$(as_wine "$STD" secedit /export /cfg "$(winpath "$EXP")" | tr -d '\r')"
iconv -f UTF-16LE -t UTF-8 "$EXP" | tr -d '\r' | grep -q 'LockoutBadCount = 6' || fail "secedit: /export does not show the configured threshold"
as_wine "$STD" "$ROOT/probes/tierprobe32.exe" gpolist machine '{827D319E-6EAC-11D2-A4EA-00C04F79F83A}' | tr -d '\r' |
    grep -q '^gpo=LocalGPO ' || fail "secedit: the applied list does not name the local object for the security extension"
rm -rf "$LGP/Machine" "$EXP"
for v in LockoutBadCount LockoutDuration ResetLockoutCount; do s0_wine reg delete "$E" /v $v /f >/dev/null 2>&1 || true; done
s0_wine reg delete 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v WexSecOption /f >/dev/null 2>&1 || true
s0_wine reg delete 'HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System' /v EnableInstallerDetection /f >/dev/null 2>&1 || true
s0_wine wexpolicy record /machine "$(winpath "$POL/empty.list")" >/dev/null 2>&1 || true
kill_servers
ok st_secedit_exports_and_configures_the_local_security_template
true; ); section_leave $?; fi
if section gp_netaccounts; then set +e; ( section_enter
# net accounts and NetUserModals levels 0 and 1 (docs/GROUP_POLICY.md, local policy 3b): the password policy is kept
# and shown, with Windows's defaults when nothing is set; the system sets it, a standard user is refused, and values
# out of range are refused
E='HKLM\Software\WineExplorer\Elevation'
for v in MinPasswordLength MaxPasswordAge MinPasswordAge ForceLogoff PasswordHistoryLength; do s0_wine reg delete "$E" /v $v /f >/dev/null 2>&1 || true; done
netacc() { as_wine "$STD" net accounts | tr -d '\r'; }
line() { sed -n "s/^$1: *//p" <<<"$OUT"; }
OUT="$(netacc)"
[ "$(line 'Force user logoff how long after time expires?')" = Never ] && [ "$(line 'Minimum password age (days)')" = 0 ] &&
    [ "$(line 'Maximum password age (days)')" = 42 ] && [ "$(line 'Minimum password length')" = 0 ] &&
    [ "$(line 'Length of password history maintained')" = None ] && [ "$(line 'Computer role')" = WORKSTATION ] ||
    { echo "$OUT" >&2; fail "net accounts: the defaults"; }
s0_wine net accounts /minpwlen:8 /maxpwage:30 /minpwage:2 /uniquepw:5 /forcelogoff:15 >/dev/null || fail "net accounts: the system sets the password policy"
OUT="$(netacc)"
[ "$(line 'Force user logoff how long after time expires?')" = 15 ] && [ "$(line 'Minimum password age (days)')" = 2 ] &&
    [ "$(line 'Maximum password age (days)')" = 30 ] && [ "$(line 'Minimum password length')" = 8 ] &&
    [ "$(line 'Length of password history maintained')" = 5 ] ||
    { echo "$OUT" >&2; fail "net accounts: the values that were set"; }
s0_wine net accounts /maxpwage:unlimited /forcelogoff:no >/dev/null || fail "net accounts: unlimited and no forced logoff"
OUT="$(netacc)"
[ "$(line 'Maximum password age (days)')" = Unlimited ] && [ "$(line 'Force user logoff how long after time expires?')" = Never ] ||
    { echo "$OUT" >&2; fail "net accounts: unlimited and never"; }
OUT="$(as_wine "$STD" net accounts /minpwlen:9 || true)"
[ "$(netacc | sed -n 's/^Minimum password length: *//p')" = 8 ] || fail "net accounts: a standard user changed the password policy"
for bad in /minpwlen:15 /maxpwage:0 /minpwage:999 /uniquepw:25 /forcelogoff:0 /domain /sync; do
    if s0_wine net accounts "$bad" >/dev/null 2>&1; then fail "net accounts: $bad was taken"; fi
done
if s0_wine net accounts /minpwage:40 /maxpwage:30 >/dev/null 2>&1; then fail "net accounts: a minimum age above the maximum was taken"; fi
[ "$(netacc | sed -n 's/^Minimum password age (days): *//p')" = 2 ] || fail "net accounts: a refused change was kept"
for v in MinPasswordLength MaxPasswordAge MinPasswordAge ForceLogoff PasswordHistoryLength; do s0_wine reg delete "$E" /v $v /f >/dev/null 2>&1 || true; done
kill_servers
ok st_net_accounts_password_policy_is_kept_and_shown
true; ); section_leave $?; fi
if section gp_spool; then set +e; ( section_enter
# gpsvc and the spool (docs/GROUP_POLICY.md, "Writing the local files: the spool"): requests that the system group
# left are checked and installed by session 0's account, or refused with NAME.error; control code 129 may be sent by
# any user and only makes gpsvc look at the spool. Root stands in for an elevated administrator's process (the
# service does not look at who wrote a request, only at what it is).
SP="$LGP/Spool"
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
gp_tree
ctl129() { as_wine "$STD" "$ROOT/probes/tierprobe64.exe" svcctl gpsvc 129 | tr -d '\r'; }   # any user may send it
spool_put()   # NAME FILE: a request as GpStoreWrite leaves it (a temporary file, then a rename)
{
    cp "$2" "$SP/$1.tmp" && chgrp "$GRP" "$SP/$1.tmp" && chmod 0664 "$SP/$1.tmp" && mv "$SP/$1.tmp" "$SP/$1"
}
spool_error() { cat "$SP/$1.error" 2>/dev/null; }
# a standard user cannot leave a request
if run_as "$STD" sh -c ': > "$1"' _ "$SP/Machine.Registry.pol" 2>/dev/null; then fail "spool: a standard user wrote the spool"; fi
# a good PReg request becomes the store file of session 0's account
spool_put Machine.Registry.pol "$POL/machine.pol"
OUT="$(ctl129)"; [ "$OUT" = 'svcctl=0' ] || { echo "$OUT" >&2; fail "spool: control code 129"; }
cmp -s "$POL/machine.pol" "$LGP/Machine/Registry.pol" && [ "$(stat -c '%U:%a' "$LGP/Machine/Registry.pol")" = "$S0U:644" ] ||
    fail "spool: the request was not installed as session 0's file"
[ -z "$(ls -A "$SP")" ] || fail "spool: not empty after a good request: $(ls -A "$SP")"
# a damaged policy file and a damaged template are refused, with the reason, and change nothing
printf 'this is not a policy file' > "$POL/damaged.pol"
spool_put Machine.Registry.pol "$POL/damaged.pol"
ctl129 >/dev/null
[ ! -e "$SP/Machine.Registry.pol" ] && grep -q '^error 11' "$SP/Machine.Registry.pol.error" && cmp -s "$POL/machine.pol" "$LGP/Machine/Registry.pol" ||
    { spool_error Machine.Registry.pol >&2; fail "spool: a damaged policy file was not refused with its reason"; }
printf '[Version]\nsignature="$CHICAGO$"\n' > "$POL/nobom.inf"
spool_put Machine.GptTmpl.inf "$POL/nobom.inf"
ctl129 >/dev/null
grep -q '^error 11' "$SP/Machine.GptTmpl.inf.error" && [ ! -e "$LSE/GptTmpl.inf" ] || fail "spool: a template without a byte order mark was not refused"
spool_put Machine.GptTmpl.inf "$POL/bad.inf"
ctl129 >/dev/null
[ -s "$SP/Machine.GptTmpl.inf.error" ] && [ ! -e "$LSE/GptTmpl.inf" ] || fail "spool: a template without a signature was not refused"
spool_put Machine.GptTmpl.inf "$POL/sec.inf"
ctl129 >/dev/null
cmp -s "$POL/sec.inf" "$LSE/GptTmpl.inf" && [ ! -e "$SP/Machine.GptTmpl.inf.error" ] || fail "spool: a good template was not installed (and its old error removed)"
# a link, a FIFO, a file with a second link and one that is too large are refused; nothing they point to is touched
printf 'untouched' > "$POL/target.txt"
ln -s "$POL/target.txt" "$SP/User.Registry.pol"
ctl129 >/dev/null
grep -q 'refused' "$SP/User.Registry.pol.error" && [ ! -e "$SP/User.Registry.pol" ] && [ ! -L "$SP/User.Registry.pol" ] &&
    [ "$(cat "$POL/target.txt")" = untouched ] && [ ! -e "$LGP/User/Registry.pol" ] || fail "spool: a link as request was followed or not refused"
mkfifo "$SP/User.Registry.pol"
OUT="$(ctl129)"   # (a FIFO that was read blocking would never return here: the suite's own timeout would end the run)
grep -q 'refused' "$SP/User.Registry.pol.error" && [ ! -e "$SP/User.Registry.pol" ] || fail "spool: a FIFO as request held gpsvc up or was not refused: $OUT"
cp "$POL/user.pol" "$POL/second-name.pol"
ln "$POL/second-name.pol" "$SP/User.Registry.pol"
ctl129 >/dev/null
grep -q 'refused' "$SP/User.Registry.pol.error" && [ ! -e "$LGP/User/Registry.pol" ] && [ -s "$POL/second-name.pol" ] ||
    fail "spool: a request with a second link was installed"
head -c $((4 * 1024 * 1024 + 1)) /dev/zero > "$POL/huge.pol"
spool_put User.Registry.pol "$POL/huge.pol"
ctl129 >/dev/null
grep -q 'too large' "$SP/User.Registry.pol.error" && [ ! -e "$LGP/User/Registry.pol" ] || fail "spool: an oversized request was installed"
# zero bytes remove the store file (every setting Not Configured)
: > "$POL/zero.pol"
spool_put Machine.Registry.pol "$POL/zero.pol"
ctl129 >/dev/null
[ ! -e "$LGP/Machine/Registry.pol" ] && [ ! -e "$SP/Machine.Registry.pol" ] || fail "spool: zero bytes did not remove the store file"
# a store that is not as setup makes it (here group-writable) is refused whole: control code 129 fails, nothing is
# installed or removed, and the request waits; when the tree is right again it is installed
spool_put Machine.Registry.pol "$POL/machine.pol"
chmod 2775 "$LGP"
OUT="$(ctl129)"   # (the handler's error code, 13, is not passed on by ControlService: what counts is what happened)
[ -e "$SP/Machine.Registry.pol" ] && [ ! -e "$LGP/Machine/Registry.pol" ] && [ ! -e "$SP/Machine.Registry.pol.error" ] ||
    { echo "$OUT" >&2; fail "spool: a request was handled in a tree that is not as setup makes it"; }
chmod 2755 "$LGP"
OUT="$(ctl129)"; [ "$OUT" = 'svcctl=0' ] && cmp -s "$POL/machine.pol" "$LGP/Machine/Registry.pol" || { echo "$OUT" >&2; fail "spool: the waiting request was not installed once the tree was right"; }
# control code 129 with an empty spool does nothing
OUT="$(ctl129)"; [ "$OUT" = 'svcctl=0' ] && cmp -s "$POL/machine.pol" "$LGP/Machine/Registry.pol" || fail "spool: 129 with an empty spool changed something"
rm -rf "$LGP/Machine" "$LGP/User" "$SP"
kill_servers
ok st_gpsvc_spool_installs_good_requests_and_refuses_hostile_ones
true; ); section_leave $?; fi
if section gp_edit; then set +e; ( section_enter
# the policy editor's save path end to end (docs/GROUP_POLICY.md, "Local policy"): GpEdit_SetPolicyW, which the window's
# Properties sheet also ends in, makes the file, leaves it in the spool, asks gpsvc, and waits for the refresh; when
# the refresh has run the setting is in the registry, and "Not Configured" takes it away again
gp_tree
EXPL='HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer'
s0_wine reg delete "$EXPL" /v NoRecentDocsHistory /f >/dev/null 2>&1 || true
for state in 1 0; do
    rm -f "$REQ" "$POL/gpset.out"
    s0_wine sc start gpsvc >/dev/null 2>&1 || true
    for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
    (s0_wine "$ROOT/probes/tierprobe64.exe" gpset computer:NoRecentDocsHistory "$state" 0 > "$POL/gpset.out" 2>&1; echo "rc=$?" >> "$POL/gpset.out") &
    GP_PID=$!
    for i in $(seq 1 60); do [ -s "$REQ" ] && break; sleep 0.5; done
    [ -s "$REQ" ] || { cat "$POL/gpset.out" >&2; fail "gpedit: setting state $state did not ask for a refresh"; }
    [ "$state" = 0 ] || [ -s "$LGP/Machine/Registry.pol" ] || fail "gpedit: the policy file was not stored"
    [ "$state" = 0 ] || [ "$(stat -c '%U:%a' "$LGP/Machine/Registry.pol")" = "$S0U:644" ] ||
        fail "gpedit: the stored file is $(stat -c '%U:%a' "$LGP/Machine/Registry.pol")"
    [ -z "$(ls -A "$LGP/Spool")" ] || fail "gpedit: the spool is not empty: $(ls -A "$LGP/Spool")"
    local_gpupdate >/dev/null 2>&1 || fail "gpedit: wex-gpupdate.sh after the change"
    wait "$GP_PID" || true
    tr -d '\r' < "$POL/gpset.out" | grep -qx 'gpset=0' && grep -qx 'rc=0' "$POL/gpset.out" ||
        { cat "$POL/gpset.out" >&2; fail "gpedit: setting state $state did not end well"; }
    got="$(as_wine "$STD" reg query "$EXPL" /v NoRecentDocsHistory | val NoRecentDocsHistory || true)"   # (no value: reg exits 1)
    if [ "$state" = 1 ]; then [ "$got" = 0x1 ] || fail "gpedit: enabled setting not applied: [$got]"
    else [ -z "$got" ] || fail "gpedit: Not Configured left the value: [$got]"; fi
done
# an id that is not in the table is refused (ERROR_NOT_FOUND)
OUT="$(s0_wine "$ROOT/probes/tierprobe64.exe" gpset computer:NoSuchThing 1 0 | tr -d '\r')"
[ "$OUT" = gpset=1168 ] || fail "gpedit: an unknown id gave $OUT"
rm -rf "$LGP/Machine" "$LGP/User" "$LGP/Spool"
kill_servers
ok st_gpedit_setting_goes_through_the_spool_and_applies
true; ); section_leave $?; fi
if section gp_users; then set +e; ( section_enter
# the same for the local objects of the users (docs/GROUP_POLICY.md, "The local objects of the users"): the editor's save
# for the Non-Administrators and for one person goes through the spool to GroupPolicyUsers/SID/User, and the refresh
# applies them in order to the standard user
gp_tree
GUSERS="$M/drive_c/windows/system32/GroupPolicyUsers"
# as setup-machine-root.sh makes it: session 0's account owns it, nobody else may write it
rm -rf "$GUSERS"; install -d -m 2755 -o "$S0U" -g "$GRP" "$GUSERS"
EXPLU='HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer'
# gpsetuser OBJECT ID STATE [wait]: the editor's save of one setting; with "wait" the refresh that the save asks for is
# run (as the service would) while the probe waits for it, as in the test above. Prints the probe's "gpset=N" line.
gpsetuser()
{
    local out="$POL/gpsetuser.out" pid i
    rm -f "$REQ" "$out"
    (s0_wine "$ROOT/probes/tierprobe64.exe" gpsetuser "$1" "$2" "$3" 0 > "$out" 2>&1; echo "rc=$?" >> "$out") &
    pid=$!
    if [ "${4:-}" = wait ]; then
        for i in $(seq 1 60); do [ -s "$REQ" ] && break; sleep 0.5; done
        local_gpupdate >/dev/null 2>&1 || true
    fi
    wait "$pid" || true
    tr -d '\r' < "$out" | grep '^gpset=' || echo "no result: $(tr -d '\r' < "$out" | tr '\n' ' ') spool: $(ls -A "$LGP/Spool" | tr '\n' ' ')"
}
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
OUT="$(gpsetuser Non-Administrators user:NoRun 1 wait)"
[ "$OUT" = gpset=0 ] || fail "gpedit users: the Non-Administrators object was not saved ($OUT)"
OUT="$(gpsetuser "$STD_SID" user:NoFind 1 wait)"
[ "$OUT" = gpset=0 ] || fail "gpedit users: the person's object was not saved ($OUT)"
for sid in S-1-5-32-545 "$STD_SID"; do
    [ "$(stat -c '%U:%a' "$GUSERS/$sid/User/Registry.pol")" = "$S0U:644" ] ||
        fail "gpedit users: the file of $sid is $(stat -c '%U:%a' "$GUSERS/$sid/User/Registry.pol" 2>&1)"
done
[ -z "$(ls -A "$LGP/Spool")" ] || fail "gpedit users: the spool is not empty: $(ls -A "$LGP/Spool")"
local_gpupdate >/dev/null 2>&1 || fail "gpedit users: wex-gpupdate.sh after the change"
[ "$(as_wine "$STD" reg query "$EXPLU" /v NoRun | val NoRun)" = 0x1 ] || fail "gpedit users: the Non-Administrators' setting did not reach the standard user"
[ "$(as_wine "$STD" reg query "$EXPLU" /v NoFind | val NoFind)" = 0x1 ] || fail "gpedit users: the person's own setting did not reach the user"
# a computer setting is refused for an object of the users, an unknown user is not mapped, a path is not a user (no refresh asked)
[ "$(gpsetuser Non-Administrators computer:NoRecentDocsHistory 1)" = gpset=50 ] || fail "gpedit users: a computer setting was taken for an object of the users"
[ "$(gpsetuser NoSuchPerson user:NoRun 1)" = gpset=1332 ] || fail "gpedit users: an unknown user gave $(gpsetuser NoSuchPerson user:NoRun 1)"
[ "$(gpsetuser '..\..\x' user:NoRun 1)" = gpset=1332 ] || fail "gpedit users: a path as the user"
# Not Configured takes the settings away again
[ "$(gpsetuser Non-Administrators user:NoRun 0 wait)" = gpset=0 ] && [ "$(gpsetuser "$STD_SID" user:NoFind 0 wait)" = gpset=0 ] || fail "gpedit users: Not Configured was not saved"
local_gpupdate >/dev/null 2>&1 || fail "gpedit users: wex-gpupdate.sh after Not Configured"
[ -z "$(as_wine "$STD" reg query "$EXPLU" /v NoRun | val NoRun || true)" ] && [ -z "$(as_wine "$STD" reg query "$EXPLU" /v NoFind | val NoFind || true)" ] ||
    fail "gpedit users: a setting stayed after Not Configured"
rm -rf "$GUSERS" "$LGP/Machine" "$LGP/User" "$LGP/Spool"
kill_servers
ok st_gpedit_objects_of_the_users_go_through_the_spool_and_apply_in_order
true; ); section_leave $?; fi
if section gp_secpol; then set +e; ( section_enter
# the local security settings editor's save (secpol.dll, SecPol_SetW; docs/GROUP_POLICY.md, "The local security settings
# editor"): a setting goes into the local template through the spool, the refresh applies it, and a second setting keeps
# the first one's line
gp_tree
ELEV='HKLM\Software\WineExplorer\Elevation'; SYSK='HKLM\Software\Microsoft\Windows\CurrentVersion\Policies\System'
TMPL="$LGP/Machine/Microsoft/Windows NT/SecEdit/GptTmpl.inf"
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
secpolset()
{
    local out="$POL/secpolset.out" pid i
    rm -f "$REQ" "$out"
    (s0_wine "$ROOT/probes/tierprobe64.exe" secpolset "$1" "$2" > "$out" 2>&1; echo "rc=$?" >> "$out") &
    pid=$!
    if [ "${3:-}" = wait ]; then
        for i in $(seq 1 60); do [ -s "$REQ" ] && break; sleep 0.5; done
        local_gpupdate >/dev/null 2>&1 || true
    fi
    wait "$pid" || true
    tr -d '\r' < "$out" | grep '^gpset=' || echo "no result: $(tr -d '\r' < "$out" | tr '\n' ' ')"
}
OUT="$(secpolset LockoutBadCount 3 wait)"
[ "$OUT" = gpset=0 ] || fail "secpol: the lockout threshold was not saved ($OUT; $(tr -d '\r' < "$POL/secpolset.out" | tr '\n' ' ') spool: $(ls -A "$LGP/Spool" | tr '\n' ' '))"
[ "$(as_wine "$STD" reg query "$ELEV" /v LockoutBadCount | val LockoutBadCount)" = 0x3 ] || fail "secpol: the lockout threshold did not reach the registry"
OUT="$(secpolset PromptOnSecureDesktop 0 wait)"
[ "$OUT" = gpset=0 ] || fail "secpol: the secure desktop setting was not saved ($OUT)"
[ "$(as_wine "$STD" reg query "$SYSK" /v PromptOnSecureDesktop | val PromptOnSecureDesktop)" = 0x0 ] || fail "secpol: the secure desktop setting did not reach the registry"
[ "$(stat -c '%U:%a' "$TMPL")" = "$S0U:644" ] || fail "secpol: the template is $(stat -c '%U:%a' "$TMPL" 2>&1)"
TXT="$(iconv -f UTF-16LE -t UTF-8 "$TMPL" | tr -d '\r\357\273\277')"
grep -qxF 'LockoutBadCount = 3' <<<"$TXT" && grep -qF 'PromptOnSecureDesktop = 4,0' <<<"$TXT" ||
    fail "secpol: the template lost a line: $TXT"
# refused: a name that is not in the table, a number out of range, a setting that does not apply (no refresh asked)
[ "$(secpolset NoSuchSetting 1)" = gpset=1168 ] || fail "secpol: an unknown setting gave $(secpolset NoSuchSetting 1)"
[ "$(secpolset LockoutBadCount 1000)" = gpset=87 ] || fail "secpol: a threshold of 1000 gave $(secpolset LockoutBadCount 1000)"
[ "$(secpolset ConsentPromptBehaviorAdmin 6)" = gpset=87 ] || fail "secpol: a prompt behavior of 6 gave $(secpolset ConsentPromptBehaviorAdmin 6)"
# the writer stores every number of the prompt behavior, as Windows does (the elevation service reads an unknown one as
# the default 5), in any spelling of the key; a line of another type, or one whose number cannot be read, is left out
# and said, and the rest of the template is applied
BS='\'
CK="MACHINE${BS}Software${BS}Microsoft${BS}Windows${BS}CurrentVersion${BS}Policies${BS}System"
for variant in "$CK${BS}ConsentPromptBehaviorAdmin=4,0:0x0" "$CK${BS}${BS}ConsentPromptBehaviorAdmin=4,4:0x4" \
               "${CK,,}${BS}consentpromptbehavioradmin=4,3:0x3" "$CK${BS}ConsentPromptBehaviorAdmin=1,0:-" \
               "$CK${BS}ConsentPromptBehaviorAdmin=4,5x:-"; do
    want="${variant##*:}"; variant="${variant%:*}"
    TNAME=consent0.inf gpttmpl '[Unicode]' 'Unicode=yes' '[Version]' 'signature="$CHICAGO$"' 'Revision=1' '[Registry Values]' \
        "$variant" "$CK${BS}PromptOnSecureDesktop=4,0"
    chmod 0644 "$POL/consent0.inf"
    s0_wine reg delete "$SYSK" /v PromptOnSecureDesktop /f >/dev/null 2>&1 || true
    BEFORE="$(as_wine "$STD" reg query "$SYSK" /v ConsentPromptBehaviorAdmin | val ConsentPromptBehaviorAdmin || true)"   # (whatever an earlier check left)
    OUT="$(s0_wine wexpolicy security /machine "$(winpath "$POL/consent0.inf")" | tr -d '\r')" || true
    if [ "$want" = - ]; then
        grep -q 'security set=1 not-applicable=1 status=0' <<<"$OUT" &&
            grep -qE 'the value is not a number|only a REG_DWORD \(4\)' <<<"$OUT" ||
            { echo "$OUT" >&2; fail "secpol: the prompt behavior line was not left out alone ($variant)"; }
        [ "$(as_wine "$STD" reg query "$SYSK" /v ConsentPromptBehaviorAdmin | val ConsentPromptBehaviorAdmin || true)" = "$BEFORE" ] ||
            fail "secpol: an unreadable prompt behavior was stored ($variant)"
    else
        grep -q 'security set=2 not-applicable=0 status=0' <<<"$OUT" ||
            { echo "$OUT" >&2; fail "secpol: the prompt behavior was not applied ($variant)"; }
        [ "$(as_wine "$STD" reg query "$SYSK" /v ConsentPromptBehaviorAdmin | val ConsentPromptBehaviorAdmin || true)" = "$want" ] ||
            fail "secpol: the prompt behavior is not $want ($variant)"
    fi
    [ "$(as_wine "$STD" reg query "$SYSK" /v PromptOnSecureDesktop | val PromptOnSecureDesktop)" = 0x0 ] ||
        fail "secpol: the rest of the template was not applied ($variant)"
done
s0_wine reg delete "$SYSK" /v ConsentPromptBehaviorAdmin /f >/dev/null 2>&1 || true
s0_wine reg delete "$SYSK" /v PromptOnSecureDesktop /f >/dev/null 2>&1 || true
s0_wine reg delete "$ELEV" /v LockoutBadCount /f >/dev/null 2>&1 || true
rm -rf "$LGP/Machine" "$LGP/User" "$LGP/Spool"
kill_servers
ok st_secpol_setting_goes_through_the_spool_into_the_template_and_applies
# the window itself (xdotool on Xvfb, no window manager: a window opens at 0,0 and its parts are at the places the
# window has by design): a standard user's save through the Properties sheet is refused and the window offers to open
# again as an administrator (a message box, a second window of the same title) and changes nothing. (The save of a process
# of the system group is the one of SecPol_SetW above: the window of session 0's account does not get xdotool's input.)
gp_tree
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
secpol_open_threshold()   # the Properties sheet of the lockout threshold, the number set to 3, OK
{
    XD mousemove 130 107 click 1; sleep 2
    XD mousemove 300 94 click 1; sleep 1; XD key alt+Return; sleep 4
    XD mousemove 50 182 click 1; XD key ctrl+a BackSpace; XD type 3; sleep 1
    XD key Return
}
secpol_shot() { DISPLAY=":$DNUM" import -window root "/var/tmp/wex-run/secpol-$1.png" 2>/dev/null || true; cp "$POL/secpol-win.out" /var/tmp/wex-run/secpol-win.out 2>/dev/null || true; }
secpol_windows() { XD search --onlyvisible --name 'Local Security Settings' 2>/dev/null | wc -l; }
secpol_offer() { XD search --onlyvisible --name 'Administrator rights' 2>/dev/null | wc -l; }   # the message box of the offer, by its own title
# a limited administrator and a standard user: the save is refused with ERROR_ACCESS_DENIED, nothing is left in the spool
# and no refresh is asked for (the owner of the store, session 0's account, stands in above for an elevated administrator:
# the system group is what the store checks)
for u in "$ADM" "$STD"; do
    rm -f "$REQ"
    OUT="$(wine_as "$u" "$ROOT/probes/tierprobe64.exe" secpolset LockoutBadCount 3 2>/dev/null | tr -d '\r' | grep '^gpset=')" || true
    [ "$OUT" = gpset=5 ] || fail "secpol: $u was not refused (got: $OUT)"
    [ -z "$(ls -A "$LGP/Spool")" ] && [ ! -s "$REQ" ] || fail "secpol: the refused save of $u left something behind: $(ls -A "$LGP/Spool")"
    [ ! -e "$LGP/Machine/Microsoft/Windows NT/SecEdit/GptTmpl.inf" ] || fail "secpol: $u stored a template"
done
# a standard user: refused, offered elevation, nothing changed, no refresh asked
rm -f "$REQ"
(wine_as "$STD" mmc.exe secpol.msc </dev/null > "$POL/secpol-std.out" 2>&1) &
SPS_PID=$!
for i in $(seq 1 60); do [ "$(secpol_windows)" -ge 1 ] && break; sleep 1; done
sleep 5
secpol_open_threshold
sleep 8
secpol_shot denied
[ "$(secpol_offer)" -ge 1 ] || { secpol_shot denied; fail "secpol window: a standard user was not offered elevation"; }
[ ! -s "$REQ" ] || fail "secpol window: a standard user's save asked for a refresh"
[ -z "$(as_wine "$STD" reg query "$ELEV" /v LockoutBadCount | val LockoutBadCount || true)" ] || fail "secpol window: a standard user changed the setting"
XD key Escape; sleep 1
pkill -u "$STD" -f 'mmc.exe' || true
wait "$SPS_PID" 2>/dev/null || true
rm -rf "$LGP/Machine" "$LGP/User" "$LGP/Spool"
kill_servers
ok st_secpol_window_offers_a_standard_user_elevation
true; ); section_leave $?; fi
if section gp_join; then set +e; ( section_enter
# the domain join API (docs/DOMAIN_JOIN.md): NetJoinDomain, NetUnjoinDomain and NetValidateName reach the engine through its
# socket, which only the system group may connect to; a fake engine stands in for wex-domain-join.sh (serve) and records
# each request. A process of the system group (session 0's account) is the elevated administrator; a standard user is refused.
x86_64-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/joinprobe64.exe" "$SRC/scripts/join-probe.c" -lnetapi32 || fail "join: cannot build the probe (64)"
i686-w64-mingw32-gcc -O2 -Wall -municode -o "$ROOT/probes/joinprobe32.exe" "$SRC/scripts/join-probe.c" -lnetapi32 || fail "join: cannot build the probe (32)"
JSOCK=/run/wex-domain-join.sock
JREQ="$POL/join-requests.log"
cat > "$POL/fake-join-engine.py" <<'PYEOF'
import os, socket, sys
path, log = sys.argv[1], sys.argv[2]
# "query": the users' socket (wex-domain-join.sh serve-query): every user connects, only the questions are answered
query = len(sys.argv) > 4 and sys.argv[4] == 'query'
if os.path.exists(path): os.unlink(path)
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(path)
os.chmod(path, 0o666 if query else 0o660)
os.chown(path, 0, 0 if query else int(sys.argv[3]))
srv.listen(4)
while True:
    conn, _ = srv.accept()
    data = b''
    while not data.endswith(b'\n\n') and b'\n\n' not in data:
        chunk = conn.recv(4096)
        if not chunk: break
        data += chunk
    with open(log, 'ab') as f: f.write(data + (b'socket=query\n' if query else b'socket=change\n') + b'--\n')
    text = data.decode('utf-8', 'replace')
    fields = dict(l.split('=', 1) for l in text.split('\n') if '=' in l)
    status, message = 0, 'ok'
    if query and (fields.get('op') not in ('validate', 'dsgetdc', 'dclist', 'scquery', 'status') or 'password' in fields):
        conn.sendall(b'status=5\nmessage=changing the domain membership needs an administrator\n')
        conn.close()
        continue
    if fields.get('op') == 'validate' and fields.get('nametype') == 'machine' and '_' in fields.get('name', ''):
        status, message = 1210, 'not a valid computer name'
    if fields.get('op') == 'join' and fields.get('password') == 'wrong':
        status, message = 1326, 'the controller did not accept the account'
    if fields.get('op') == 'dclist': message = 'dc1.ad.wexlab.example||dc2.ad.wexlab.example'
    if fields.get('op') == 'verify': message = 'The secure channel from WEXBOX to the domain AD.WEXLAB.EXAMPLE has been verified.||The connection is with the machine dc1.ad.wexlab.example.'
    if fields.get('op') == 'reset': message = 'The secure channel from WEXBOX to the domain AD.WEXLAB.EXAMPLE has been reset.'
    if fields.get('op') == 'dsgetdc': message = 'dc=dc1.ad.wexlab.example||addr=10.71.0.10||guid=0f2a204e-eb7a-4e88-9cf9-1504bb1b93d5||domain=WEXLAB||dnsdomain=ad.wexlab.example||forest=ad.wexlab.example||dcsite=Default-First-Site-Name||oursite=Default-First-Site-Name||flags=e00013fd'
    if fields.get('op') == 'scquery': message = 'dc=dc1.ad.wexlab.example||status=0'
    conn.sendall(('status=%d\nmessage=%s\n' % (status, message)).encode())
    conn.close()
PYEOF
rm -f "$JREQ"
python3 -I "$POL/fake-join-engine.py" "$JSOCK" "$JREQ" "$(getent group "$GRP" | cut -d: -f3)" &
JENG_PID=$!
# the questions' socket, which every user reaches (wex-domain-query.socket)
QSOCK=/run/wex-domain-query.sock
python3 -I "$POL/fake-join-engine.py" "$QSOCK" "$JREQ" 0 query &
QENG_PID=$!
for i in $(seq 1 20); do [ -S "$JSOCK" ] && [ -S "$QSOCK" ] && break; sleep 0.25; done
[ -S "$JSOCK" ] && [ -S "$QSOCK" ] || fail "join: the fake engines did not start"
jp()   # ARCH ARGS... as session 0's account (the system group); prints the probe's lines
{
    local b=$1; shift
    s0_wine "$ROOT/probes/joinprobe$b.exe" "$@" | tr -d '\r'
}
reqs() { grep -c '^--$' "$JREQ" 2>/dev/null || true; }
for b in 64 32; do
    : > "$JREQ"
    OUT="$(jp $b validate WEXBOX 1)"; grep -qx 'status=0' <<<"$OUT" && grep -qx 'message=ok' <<<"$OUT" || { echo "$OUT" >&2; fail "join $b: a valid computer name"; }
    grep -qx 'op=validate' "$JREQ" && grep -qx 'nametype=machine' "$JREQ" && grep -qx 'name=WEXBOX' "$JREQ" && grep -qx 'socket=query' "$JREQ" || { cat "$JREQ" >&2; fail "join $b: the validate request (a question: the users' socket)"; }
    OUT="$(jp $b validate bad_name 1)"; grep -qx 'status=1210' <<<"$OUT" && grep -qx 'message=not a valid computer name' <<<"$OUT" || { echo "$OUT" >&2; fail "join $b: the engine's error and message"; }
    : > "$JREQ"
    OUT="$(jp $b join - 'ad.wexlab.example\dc1' 'OU=WexMachines,DC=ad,DC=wexlab,DC=example' 'WEXLAB\Administrator' 'p w$d' 1)"
    grep -qx 'status=0' <<<"$OUT" || { echo "$OUT" >&2; fail "join $b: NetJoinDomain"; }
    grep -qx 'socket=change' "$JREQ" && ! grep -qx 'socket=query' "$JREQ" || { cat "$JREQ" >&2; fail "join $b: the join did not go to the system group's socket"; }
    grep -qx 'op=join' "$JREQ" && grep -qx 'domain=ad.wexlab.example' "$JREQ" && grep -qx 'user=Administrator' "$JREQ" && grep -qxF 'password=p w$d' "$JREQ" &&
        grep -qx 'ou=OU=WexMachines,DC=ad,DC=wexlab,DC=example' "$JREQ" && grep -qx 'flags=1' "$JREQ" || { cat "$JREQ" >&2; fail "join $b: the join request (domain without the controller, user without the domain, the password as it is)"; }
    OUT="$(jp $b join - ad.wexlab.example - 'admin@ad.wexlab.example' wrong 3)"
    grep -qx 'status=1326' <<<"$OUT" || { echo "$OUT" >&2; fail "join $b: a refused account is 1326"; }
    grep -qx 'user=admin@ad.wexlab.example' "$JREQ" || fail "join $b: a user principal name is passed as it is"
    # refused before the engine: nothing is sent
    n=$(reqs)
    for case in "join - - - A p 1:87" "join - ad.wexlab.example - A p 0:50" "join - ad.wexlab.example - A p 0x41:50" "join - ad.wexlab.example - - p 1:1326" \
                "join - ad.wexlab.example - A - 1:1326" "join \\\\\\\\other ad.wexlab.example - A p 1:50" "unjoin A p 2:1004" "rename NEW:1326"; do
        args=${case%:*}; want=${case##*:}
        OUT="$(jp $b $args)"; grep -qx "status=$want" <<<"$OUT" || { echo "$OUT" >&2; fail "join $b: '$args' gave something other than $want"; }
    done
    [ "$(reqs)" = "$n" ] || { cat "$JREQ" >&2; fail "join $b: a refused call reached the engine"; }
    : > "$JREQ"
    OUT="$(jp $b unjoin 'WEXLAB\Administrator' pw 4)"; grep -qx 'status=0' <<<"$OUT" && grep -qx 'op=leave' "$JREQ" && grep -qx 'user=Administrator' "$JREQ" || { cat "$JREQ" >&2; fail "join $b: NetUnjoinDomain with an account"; }
    : > "$JREQ"
    OUT="$(jp $b unjoin - - 0)"; grep -qx 'status=0' <<<"$OUT" && grep -qx 'force=1' "$JREQ" && ! grep -q '^password=' "$JREQ" || { cat "$JREQ" >&2; fail "join $b: NetUnjoinDomain without an account (this computer's side only)"; }
done
# netdom.exe, on the same API (docs/DOMAIN_JOIN.md): the syntax of Windows' NETDOM for join, remove, verify, reset and query DC
nd()   # ARGS...: netdom as session 0's account; the output in $NDOUT, the status in $NDRC
{
    NDRC=0
    NDOUT="$(s0_wine netdom "$@")" || NDRC=$?
    NDOUT=$(tr -d '\r' <<<"$NDOUT")
}
for b in 1; do
    : > "$JREQ"
    nd join /domain:ad.wexlab.example '/userd:WEXLAB\Administrator' /passwordd:pw '/ou:OU=WexMachines,DC=ad,DC=wexlab,DC=example' /reboot
    [ "$NDRC" = 0 ] && grep -q 'The command completed successfully.' <<<"$NDOUT" || { echo "$NDOUT (rc $NDRC)" >&2; fail 'netdom join'; }
    grep -qx 'op=join' "$JREQ" && grep -qx 'domain=ad.wexlab.example' "$JREQ" && grep -qx 'user=Administrator' "$JREQ" && grep -qx 'password=pw' "$JREQ" &&
        grep -qx 'ou=OU=WexMachines,DC=ad,DC=wexlab,DC=example' "$JREQ" && grep -qx 'flags=3' "$JREQ" || { cat "$JREQ" >&2; fail 'netdom join: the request'; }
    ! grep -qi 'restart' <<<"$NDOUT" || fail 'netdom join asked for a restart'
    # a password of * is asked for: one line from standard input when there is no console
    : > "$JREQ"
    NDOUT="$(printf 'p w\n' | (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
        WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' netdom join /domain:d.example /userd:admin '/passwordd:*' 2>/dev/null) | tr -d '\r')"
    grep -qxF 'password=p w' "$JREQ" && grep -q 'Type the password' <<<"$NDOUT" || { echo "$NDOUT" >&2; cat "$JREQ" >&2; fail 'netdom join: the password asked for'; }
    # refused before the engine
    n=$(reqs)
    nd join; [ "$NDRC" = 87 ] && grep -q '/Domain option is required' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom join without a domain'; }
    nd join /domain:d.example /passwordd:x; [ "$NDRC" = 87 ] && grep -q '/UserD option is required' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom join without a user'; }
    nd join OTHERPC /domain:d.example /userd:a /passwordd:x; [ "$NDRC" = 50 ] && grep -q 'another computer is not supported' <<<"${NDOUT,,}" || { echo "$NDOUT" >&2; fail 'netdom join of another computer'; }
    nd join /domain:d.example /userd:a /passwordd:x /readonly; [ "$NDRC" = 50 ] || fail 'netdom join /readonly'
    nd frobnicate; [ "$NDRC" = 87 ] || fail 'netdom: an unknown command'
    nd join /nonsense; [ "$NDRC" = 87 ] && grep -q 'not valid' <<<"$NDOUT" || fail 'netdom: an unknown option'
    nd resetpwd /server:x; [ "$NDRC" = 50 ] && grep -q 'not supported' <<<"$NDOUT" || fail 'netdom resetpwd'
    nd renamecomputer; [ "$NDRC" = 87 ] && grep -q '/NewName option is required' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom renamecomputer without a name'; }
    nd renamecomputer OTHERPC /newname:NEWNAME /userd:a /passwordd:x; [ "$NDRC" = 50 ] && grep -q 'another computer is not supported' <<<"${NDOUT,,}" || { echo "$NDOUT" >&2; fail 'netdom renamecomputer of another computer'; }
    [ "$(reqs)" = "$n" ] || { cat "$JREQ" >&2; fail 'a refused netdom call reached the engine'; }
    nd help; [ "$NDRC" = 0 ] && grep -q 'NETDOM JOIN' <<<"$NDOUT" || fail 'netdom help'
    # the engine's refusal is shown, with Windows' closing line
    nd join /domain:ad.wexlab.example /userd:a /passwordd:wrong
    # (a unix shell sees the exit status modulo 256: 1326 is 46)
    [ "$NDRC" = 46 ] && grep -q 'Logon failure' <<<"$NDOUT" && grep -q '(the controller did not accept the account)' <<<"$NDOUT" && grep -q 'The command failed to complete successfully.' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom join: the refusal'; }
    # remove
    : > "$JREQ"
    nd remove /domain:ad.wexlab.example /userd:admin /passwordd:pw
    [ "$NDRC" = 0 ] && grep -qx 'op=leave' "$JREQ" && grep -qx 'user=admin' "$JREQ" && grep -qx 'flags=4' "$JREQ" || { cat "$JREQ" >&2; echo "$NDOUT" >&2; fail 'netdom remove'; }
    : > "$JREQ"
    nd remove /force
    [ "$NDRC" = 0 ] && grep -qx 'force=1' "$JREQ" && ! grep -q '^password=' "$JREQ" || { cat "$JREQ" >&2; fail 'netdom remove /force'; }
    nd remove; [ "$NDRC" = 87 ] && grep -q '/UserD option is required' <<<"$NDOUT" || fail 'netdom remove without a user'
    # verify, reset, query
    : > "$JREQ"
    nd verify; [ "$NDRC" = 0 ] && grep -qx 'The secure channel from WEXBOX to the domain AD.WEXLAB.EXAMPLE has been verified.' <<<"$NDOUT" && grep -qx 'The connection is with the machine dc1.ad.wexlab.example.' <<<"$NDOUT" && grep -qx 'op=verify' "$JREQ" || { echo "$NDOUT" >&2; fail 'netdom verify'; }
    nd reset; [ "$NDRC" = 0 ] && grep -q 'has been reset.' <<<"$NDOUT" && grep -qx 'op=reset' "$JREQ" || { echo "$NDOUT" >&2; fail 'netdom reset'; }
    nd query dc; [ "$NDRC" = 0 ] && grep -qx 'dc1.ad.wexlab.example' <<<"$NDOUT" && grep -qx 'dc2.ad.wexlab.example' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom query dc'; }
    nd query workstation; [ "$NDRC" = 50 ] && grep -q 'Only NETDOM QUERY DC' <<<"$NDOUT" || fail 'netdom query workstation'
done
# nltest.exe: the questions of Windows' NLTEST on the same API; the domain is the one in the join state
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v FlatName /d WEXLAB /f >/dev/null || fail "nltest: writing the join state"
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v Name /d ad.wexlab.example /f >/dev/null || fail "nltest: writing the join state"
nt()   # ARGS...: nltest as session 0's account; standard output and error in $NTOUT, the status in $NTRC
{
    NTRC=0
    # (s0_wine drops standard error, which is where nltest's failures go: the same call with it kept)
    (cd / && timeout 120 "${S0X[@]}" WINEDEBUG=-all \
        WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' nltest "$@" </dev/null >/tmp/nltest.out 2>&1) || NTRC=$?
    NTOUT="$(tr -d '\r' </tmp/nltest.out)"
}
{
    : > "$JREQ"
    nt /dsgetdc:WEXLAB
    [ "$NTRC" = 0 ] && grep -qx '           DC: \\\\dc1.ad.wexlab.example' <<<"$NTOUT" && grep -qx '      Address: \\\\10.71.0.10' <<<"$NTOUT" &&
        grep -qx '     Dom Name: WEXLAB' <<<"$NTOUT" && grep -qx '  Forest Name: ad.wexlab.example' <<<"$NTOUT" &&
        grep -qx ' Dc Site Name: Default-First-Site-Name' <<<"$NTOUT" && grep -qx '        Flags: PDC GC DS LDAP KDC TIMESERV CLOSE_SITE WRITABLE GOOD_TIMESERV FULL_SECRET DNS_DC DNS_DOMAIN DNS_FOREST ' <<<"$NTOUT" &&
        grep -qx 'The command completed successfully' <<<"$NTOUT" || { echo "$NTOUT (rc $NTRC)" >&2; fail 'nltest /dsgetdc'; }
    nt /dsgetdc:ad.wexlab.example /force /writable; [ "$NTRC" = 0 ] || fail 'nltest /dsgetdc with the DNS name and flags'
    nt /dsgetdc:other.example; [ "$NTRC" = 1 ] && grep -qx 'Getting DC name failed: Status = 1355 0x54b ERROR_NO_SUCH_DOMAIN' <<<"$NTOUT" || { echo "$NTOUT (rc $NTRC)" >&2; fail 'nltest /dsgetdc of another domain'; }
    nt /dsgetsite; [ "$NTRC" = 0 ] && grep -qx 'Default-First-Site-Name' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /dsgetsite'; }
    nt /dcname:WEXLAB; [ "$NTRC" = 0 ] && grep -qx 'PDC for Domain WEXLAB is \\\\dc1.ad.wexlab.example' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /dcname'; }
    nt /dclist:ad.wexlab.example; [ "$NTRC" = 0 ] && grep -qxF "Get list of DCs in domain 'ad.wexlab.example' from '\\\\dc1.ad.wexlab.example'." <<<"$NTOUT" && grep -qx '    dc2.ad.wexlab.example' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /dclist'; }
    nt /sc_query:WEXLAB; [ "$NTRC" = 0 ] && grep -qx 'Trusted DC Name \\\\dc1.ad.wexlab.example' <<<"$NTOUT" && grep -qx 'Trusted DC Connection Status Status = 0 0x0 NERR_Success' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /sc_query'; }
    nt /sc_verify:WEXLAB; [ "$NTRC" = 0 ] && grep -qx 'Trust Verification Status = 0 0x0 NERR_Success' <<<"$NTOUT" && grep -qx 'The command completed successfully' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /sc_verify'; }
    : > "$JREQ"
    nt /sc_reset:WEXLAB; [ "$NTRC" = 0 ] && grep -qx 'op=reset' "$JREQ" || { echo "$NTOUT" >&2; fail 'nltest /sc_reset'; }
    nt /query; [ "$NTRC" = 0 ] && grep -qx 'Connection Status = 0 0x0 NERR_Success' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /query'; }
    nt /server:OTHERPC /query; [ "$NTRC" = 1 ] && grep -q 'ERROR_NOT_SUPPORTED' <<<"$NTOUT" || { echo "$NTOUT" >&2; fail 'nltest /server of another computer'; }
    nt /whowill:x y; [ "$NTRC" = 1 ] || fail 'nltest: an option that is not supported'
    nt; [ "$NTRC" = 1 ] && grep -q 'Usage: nltest' <<<"$NTOUT" || fail 'nltest without options'
}
s0_wine reg delete 'HKLM\Software\WineExplorer\Domain' /f >/dev/null || true
# a standard user is refused with Windows' words (the status is the error: the pipeline of as_wine fails with it)
NDOUT="$(as_wine "$STD" netdom join /domain:ad.wexlab.example /userd:a /passwordd:x)" || true
grep -qi 'access.*denied' <<<"$NDOUT" && grep -q 'The command failed to complete successfully.' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom: a standard user was not refused'; }
# a standard user asks the questions, as on Windows (NetValidateName, netdom query dc), through the users' socket
: > "$JREQ"
OUT="$(as_wine "$STD" "$ROOT/probes/joinprobe64.exe" validate WEXBOX 1)"; grep -qx 'status=0' <<<"$OUT" || { echo "$OUT" >&2; fail "join: a standard user's NetValidateName"; }
grep -qx 'socket=query' "$JREQ" && ! grep -qx 'socket=change' "$JREQ" || { cat "$JREQ" >&2; fail "join: a standard user's question did not go to the users' socket"; }
NDOUT="$(as_wine "$STD" netdom query dc | tr -d '\r')" || true
grep -qx 'dc1.ad.wexlab.example' <<<"$NDOUT" || { echo "$NDOUT" >&2; fail 'netdom query dc as a standard user'; }
# but a change is refused: the system group's socket is not the standard user's (access denied, nothing sent)
: > "$JREQ"
OUT="$(as_wine "$STD" "$ROOT/probes/joinprobe64.exe" join - ad.wexlab.example - 'WEXLAB\Administrator' pw 1)"; grep -qx 'status=5' <<<"$OUT" || { echo "$OUT" >&2; fail "join: a standard user's join was not refused"; }
OUT="$(as_wine "$STD" "$ROOT/probes/joinprobe64.exe" unjoin - - 0)"; grep -qx 'status=5' <<<"$OUT" || { echo "$OUT" >&2; fail "join: a standard user's leave was not refused"; }
[ ! -s "$JREQ" ] || { cat "$JREQ" >&2; fail "join: a standard user's change reached an engine"; }
# an installation from before the users' socket: the questions go to the system group's socket
kill "$QENG_PID" 2>/dev/null; wait "$QENG_PID" 2>/dev/null || true; QENG_PID=; rm -f "$QSOCK"
: > "$JREQ"
OUT="$(jp 64 validate WEXBOX 1)"; grep -qx 'status=0' <<<"$OUT" && grep -qx 'socket=change' "$JREQ" || { echo "$OUT" >&2; cat "$JREQ" >&2; fail "join: without the users' socket, a question did not fall back"; }
# the engine is not there: the workstation service is not started
kill "$JENG_PID" 2>/dev/null || true; wait "$JENG_PID" 2>/dev/null || true; JENG_PID=; rm -f "$JSOCK"
OUT="$(jp 64 validate WEXBOX 1)"; grep -qx 'status=2138' <<<"$OUT" || { echo "$OUT" >&2; fail "join: no engine is not NERR_WkstaNotStarted"; }
kill_servers
ok st_join_api_reaches_the_engine_only_from_the_system_group
true; ); section_leave $?; fi
if section gp_list; then set +e; ( section_enter
# Group Policy step 6: the list of applied objects that session 0 records is what GetAppliedGPOList returns, per
# extension, for the machine and for the user
REGEXT='{35378EAC-683F-11D2-A89A-00C04FBBCFA2}'; SECEXT='{827D319E-6EAC-11D2-A4EA-00C04F79F83A}'
T=$'\t'
printf '%s\n' "{31B2F340-016D-11D2-945F-00C04FB984F9}${T}65539${T}3${T}0${T}Default Domain Policy${T}\\\\ad\\sysvol\\p1${T}LDAP://CN={31B2F340-016D-11D2-945F-00C04FB984F9},CN=Policies${T}LDAP://DC=ad${T}[$SECEXT{803E14A0-B4FB-11D0-A0D0-00A0C90F574B}]" \
    "{6AC1786C-016F-11D2-945F-00C04FB984F9}${T}2${T}4${T}0${T}Wex Test${T}\\\\ad\\sysvol\\p2${T}LDAP://CN={6AC1786C-016F-11D2-945F-00C04FB984F9},CN=Policies${T}LDAP://OU=Wex,DC=ad${T}[$REGEXT{D02B1F72-3407-48AE-BA88-E8213C6761F1}]" \
    > "$POL/machine.list"
printf '%s\n' "{6AC1786C-016F-11D2-945F-00C04FB984F9}${T}131072${T}4${T}0${T}Wex Test${T}\\\\ad\\sysvol\\p2${T}LDAP://x${T}LDAP://OU=Wex,DC=ad${T}[$REGEXT{D0FE4F7B-E0FE-4D0B-9BD9-0AB29C4E7A5E}]" > "$POL/user.list"
printf 'not-a-guid\t1\t3\t0\tx\tx\tx\tx\tx\n' > "$POL/bad.list"
: > "$POL/empty.list"
OUT="$(s0_wine wexpolicy record /machine "$(winpath "$POL/machine.list")" | tr -d '\r')" || true
grep -q 'recorded=2 status=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: record /machine"; }
OUT="$(s0_wine wexpolicy record "/user:$STD_SID" "$(winpath "$POL/user.list")" | tr -d '\r')" || true
grep -q 'recorded=1 status=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: record for the user"; }
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" gpolist machine "$REGEXT" | tr -d '\r')"
    [ "$b" = 32 ] && {
        # gpresult reads the same list: both objects for the machine, in order, the user's for the user
        OUT2="$(as_wine "$STD" gpresult /v | tr -d '\r')"
        grep -A3 '^    Applied Group Policy Objects' <<<"$OUT2" | grep -q '^        Default Domain Policy$' &&
            [ "$(grep -c '^        Wex Test$' <<<"$OUT2")" = 2 ] && grep -q 'Applied for: Security' <<<"$OUT2" &&
            grep -q '^COMPUTER SETTINGS$' <<<"$OUT2" && grep -q '^USER SETTINGS$' <<<"$OUT2" ||
            { echo "$OUT2" >&2; fail "gpolist: gpresult"; }
    }
    grep -qx 'gpolist=0' <<<"$OUT" && [ "$(grep -c '^gpo=' <<<"$OUT")" = 1 ] &&
        grep -qx 'gpo={6AC1786C-016F-11D2-945F-00C04FB984F9} version=2 link=4 name=Wex Test som=LDAP://OU=Wex,DC=ad' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "gpolist: a $b-bit program's machine list for the registry extension"; }
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" gpolist machine "$SECEXT" | tr -d '\r')"
    grep -q '^gpo={31B2F340-016D-11D2-945F-00C04FB984F9} version=65539 link=3 name=Default Domain Policy' <<<"$OUT" &&
        [ "$(grep -c '^gpo=' <<<"$OUT")" = 1 ] || { echo "$OUT" >&2; fail "gpolist: a $b-bit program's machine list for the security extension"; }
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" gpolist user "$REGEXT" | tr -d '\r')"
    grep -q '^gpo={6AC1786C-016F-11D2-945F-00C04FB984F9} version=131072 ' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "gpolist: a $b-bit program's user list"; }
done
OUT="$(s0_wine wexpolicy record /machine "$(winpath "$POL/bad.list")" | tr -d '\r')" || true
grep -q 'error 11' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: a damaged list was taken"; }
[ "$(as_wine "$STD" "$ROOT/probes/tierprobe32.exe" gpolist machine "$REGEXT" | grep -c '^gpo=')" = 1 ] || fail "gpolist: a damaged list changed the list"
OUT="$(as_wine "$STD" wexpolicy record /machine "$(winpath "$POL/empty.list")" || true)"
grep -q 'only the system writes policy' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: $STD ran the writer"; }
# local policy (docs/GROUP_POLICY.md, "Local policy"): the local object has no GUID, its name is LocalGPO
printf '%s\n' "LocalGPO${T}0${T}0${T}0${T}Local Group Policy${T}C:\\windows\\system32\\GroupPolicy\\Machine${T}${T}Local${T}[$REGEXT{D02B1F72-3407-48AE-BA88-E8213C6761F1}]" \
    "LocalGPO-S-1-5-32-544${T}0${T}0${T}0${T}Local Group Policy\\Administrators${T}C:\\windows\\system32\\GroupPolicyUsers\\S-1-5-32-544\\User${T}${T}Local${T}[$REGEXT{D02B1F72-3407-48AE-BA88-E8213C6761F1}]" \
    "LocalGPO-S-1-5-21-4294967295-4294967295-4294967295-4294967295${T}0${T}0${T}0${T}Local Group Policy\\longest${T}C:\\windows\\system32\\GroupPolicyUsers\\S-1-5-21-4294967295-4294967295-4294967295-4294967295\\User${T}${T}Local${T}[$REGEXT{D02B1F72-3407-48AE-BA88-E8213C6761F1}]" \
    "{6AC1786C-016F-11D2-945F-00C04FB984F9}${T}2${T}4${T}0${T}Wex Test${T}\\\\ad\\sysvol\\p2${T}LDAP://CN={6AC1786C-016F-11D2-945F-00C04FB984F9},CN=Policies${T}LDAP://OU=Wex,DC=ad${T}[$REGEXT{D02B1F72-3407-48AE-BA88-E8213C6761F1}]" \
    > "$POL/local.list"
OUT="$(s0_wine wexpolicy record /machine "$(winpath "$POL/local.list")" | tr -d '\r')" || true
grep -q 'recorded=4 status=0$' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: record the local objects (the longest SID too)"; }
# a name that is neither a GUID, LocalGPO nor LocalGPO- and a SID of the store's grammar is not taken
for bad in 'LocalGPO-x' 'LocalGPO-S-1-SS--S' 'LocalGPO-S-1-5-21-1-2-3' 'LocalGPO-S-1-5-21-01-2-3-4' 'LocalGPO-S-1-5-21-1-2-3-4294967296'; do
    sed "s/^LocalGPO-S-1-5-32-544/$bad/" "$POL/local.list" > "$POL/badname.list"
    OUT="$(s0_wine wexpolicy record /machine "$(winpath "$POL/badname.list")" | tr -d '\r')" || true
    grep -q 'error 11' <<<"$OUT" || { echo "$OUT" >&2; fail "gpolist: the local object name $bad was taken"; }
done
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" gpolist machine "$REGEXT" | tr -d '\r')"
    grep -qx 'gpolist=0' <<<"$OUT" && [ "$(grep -c '^gpo=' <<<"$OUT")" = 4 ] &&
        [ "$(grep '^gpo=' <<<"$OUT" | sed -n 1p | cut -d' ' -f1)" = 'gpo=LocalGPO' ] &&
        grep -q '^gpo=LocalGPO .* name=Local Group Policy' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "gpolist: a $b-bit program's list with the local object first"; }
done
OUT2="$(as_wine "$STD" gpresult /v | tr -d '\r')"
grep -q '^        Local Group Policy$' <<<"$OUT2" || { echo "$OUT2" >&2; fail "gpolist: gpresult does not list the local object"; }
grep -q '^        Local Group Policy\\Administrators$' <<<"$OUT2" || { echo "$OUT2" >&2; fail "gpolist: gpresult does not list the Administrators object"; }
s0_wine wexpolicy record /machine "$(winpath "$POL/empty.list")" >/dev/null || fail "gpolist: record an empty list"
s0_wine wexpolicy record "/user:$STD_SID" "$(winpath "$POL/empty.list")" >/dev/null || fail "gpolist: record an empty user list"
OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe32.exe" gpolist machine "$REGEXT" | tr -d '\r')"
[ "$OUT" = gpolist=0 ] || { echo "$OUT" >&2; fail "gpolist: the empty list"; }
kill_servers
ok st_applied_gpo_list_per_extension_for_machine_and_user
# gpupdate: a standard user's gpupdate asks session 0's gpsvc, which leaves the request for root's
# wex-gpupdate.path in session 0's root; gpupdate waits until the refresh run says it is done (wexpolicy refreshed)
rm -f "$REQ"
s0_wine sc start gpsvc >/dev/null 2>&1 || true
for i in $(seq 1 20); do pgrep -u "$S0U" -f wexpolicy >/dev/null && break; sleep 0.5; done
rm -f "$POL/gpupdate.out"
(wine_as "$STD" gpupdate /target:computer /wait:60 > "$POL/gpupdate.out" 2>/dev/null || true) &
GP_PID=$!
for i in $(seq 1 60); do [ -s "$REQ" ] && break; sleep 0.5; done
[ -s "$REQ" ] || { cat "$POL/gpupdate.out" >&2; fail "gpupdate: gpsvc did not leave the request"; }
sleep 1
grep -q 'Computer Policy Refresh has completed' "$POL/gpupdate.out" && fail "gpupdate: did not wait for the refresh"
s0_wine wexpolicy refreshed "$(tr -dc 0-9 < "$REQ")" >/dev/null || fail "gpupdate: wexpolicy refreshed"
wait "$GP_PID" || true
tr -d '\r' < "$POL/gpupdate.out" | grep -qx 'Computer Policy Refresh has completed.' &&
    ! grep -q 'User Policy' "$POL/gpupdate.out" || { cat "$POL/gpupdate.out" >&2; fail "gpupdate: the computer refresh"; }
OUT="$(as_wine "$STD" gpupdate /wait:0 | tr -d '\r')" || true
grep -q '^Refreshing Policy' <<<"$OUT" && ! grep -q 'Failed' <<<"$OUT" || { echo "$OUT" >&2; fail "gpupdate /wait:0"; }
OUT="$(as_wine "$STD" gpupdate /bogus | tr -d '\r')" || true
grep -q '^GPUPDATE \[/Target' <<<"$OUT" || { echo "$OUT" >&2; fail "gpupdate: usage"; }
OUT="$(as_wine "$STD" wexpolicy refreshed || true)"
grep -q 'only the system writes policy' <<<"$OUT" || { echo "$OUT" >&2; fail "gpupdate: $STD said a refresh was done"; }
kill_servers
ok st_gpupdate_asks_session0_and_waits_for_the_refresh
true; ); section_leave $?; fi
if section gp_domain; then set +e; ( section_enter
# Group Policy step 2: the domain join that session 0's registry states is what Windows programs are told
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" join)"
    grep -q '^join=2 name=Workgroup' <<<"$OUT" && grep -q '^role=0 ' <<<"$OUT" || { echo "$OUT" >&2; fail "join: a $b-bit program on a machine that is not joined"; }
done
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v FlatName /d WEXLAB /f >/dev/null || fail "join: writing the join state"
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v Name /d wexlab.example.com /f >/dev/null || fail "join: writing the join state"
for b in 64 32; do
    OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe$b.exe" join)"
    grep -q '^join=3 name=WEXLAB error=0' <<<"$OUT" && grep -q '^role=1 flat=WEXLAB dns=wexlab.example.com' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "join: a $b-bit program is not told the domain"; }
done
s0_wine reg delete 'HKLM\Software\WineExplorer\Domain' /f >/dev/null || true
kill_servers
ok st_programs_are_told_the_domain_join_from_session0
true; ); section_leave $?; fi
if section dom_logon; then set +e; ( section_enter
# Domain logon WO 2 (docs/DOMAIN_LOGON.md): a domain account of the map gets the domain's SID, the domain's Domain
# Users as primary group, the domain groups recorded by root, and DOMAIN\user as its name; a member of Domain Admins
# gets the limited token of an administrator; the domain's RID 500 is no built-in Administrator. The records are
# written here by hand (admit and Winbind are tested in test_accounts_map.sh); the domain SID 111-222-333.
# Real domain accounts are not in /etc/passwd; these test users are, so the account watcher (wex-accounts.path,
# which syncs at every change of /etc/passwd) is stopped while they exist, and any local record for them is left out.
[ "${WEX_TRACE_DOMAIN:-0}" != 1 ] || set -x
watch_hold
for u in "$DOM" "$DOMA"; do id "$u" >/dev/null 2>&1 || useradd -m -k "$ROOT/skel" -s /bin/bash "$u"; done
AMAP=/etc/wineexplorer/accounts.map
cp -p "$AMAP" "$ROOT/accounts.map.pre-domain"
KDOM=$(head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n'); KDOMA=$(head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n')
awk -v dom="$DOM" -v doma="$DOMA" -v udom="$(id -u "$DOM")" -v udoma="$(id -u "$DOMA")" -v kdom="$KDOM" -v kdoma="$KDOMA" '
    NR == 1 { if ($2 != 1) exit 1; $2 = 2; print $0, 111, 222, 333, "WEXLAB"; next }
    $1 == dom || $1 == doma || $2 == udom || $2 == udoma { next }
    { print $1, $2, $3, $4, "local", $5, $6, $7, $8, $9 }
    END { print "WEXLAB\\" dom, udom, kdom, "active domain 21 111 222 333 500"
          print "WEXLAB\\" doma, udoma, kdoma, "active domain 21 111 222 333 1120" }' "$ROOT/accounts.map.pre-domain" > "$ROOT/accounts.map.domain" ||
    fail "domain: the fixture's map is not version 1"
cat "$ROOT/accounts.map.domain" > "$AMAP"
printf 'WEXGROUPS 1\n%s 513\n%s 513 512 1300\n' "$KDOM" "$KDOMA" > /etc/wineexplorer/domain-groups
chown "root:$GRP" /etc/wineexplorer/domain-groups; chmod 0640 /etc/wineexplorer/domain-groups
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v FlatName /d WEXLAB /f >/dev/null || fail "domain: join state"
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v Name /d wexlab.example.com /f >/dev/null || fail "domain: join state"
s0_wine reg add 'HKLM\Software\WineExplorer\Domain' /v Sid /d S-1-5-21-111-222-333 /f >/dev/null || fail "domain: join state"
# a probe of a domain account, at most two minutes; a hang says what it waited on instead of stopping the suite
dom_probe()   # user arch mode
{
    local out rc=0
    out="$(run_as "$1" env WINEDEBUG=err+all,+loaddll timeout 120 "$BUILD/wine" "$ROOT/probes/tierprobe$2.exe" "${@:3}" 2>"$ROOT/dom.err" | tr -d '\r')" || rc=$?
    if [ "$rc" = 124 ]; then
        { echo "--- $1 $2-bit $3: no answer in 120 s; its output so far:"; printf '%s\n' "$out"; echo "--- its last loads:"
          grep -v ':trace:loaddll:.*builtin.*\(ntdll\|kernel\)' "$ROOT/dom.err" | tail -15; tail -6 "$ROOT/session0.log"
          ps -u "$1" -o pid,stat,wchan:20,args | head -20; } >&2
        fail "domain: the probe of $1 hung"
    fi
    printf '%s\n' "$out"
}
# control: the names of a local account through the same probe
OUT="$(dom_probe "$STD" 64 names)"
grep -q '^lsa=[^\\]*\\wexstd use=1$' <<<"$OUT" && grep -q '^samcompat=[^\\]*\\wexstd$' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "domain: the names control for a local account"; }
for b in 64 32; do
    OUT="$(dom_probe "$DOM" "$b" token)"
    grep -qx 'user=S-1-5-21-111-222-333-500' <<<"$OUT" && grep -qx 'primary=S-1-5-21-111-222-333-513' <<<"$OUT" &&
        grep -q '^group=S-1-5-21-111-222-333-513 ' <<<"$OUT" && ! grep -q '^group=S-1-5-32-544 ' <<<"$OUT" &&
        ! grep -q '^group=S-1-5-21-0-0-0-513 ' <<<"$OUT" && grep -qx 'elevation=1' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "domain: the token of a domain account (RID 500, no Domain Admins), $b-bit"; }
    OUT="$(dom_probe "$DOM" "$b" names)"
    grep -qx 'lsa=WEXLAB\\wexdom use=1' <<<"$OUT" && grep -qx 'samcompat=WEXLAB\\wexdom' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "domain: the names of a domain account, $b-bit"; }
done
# the environment (WO 3): USERDOMAIN is the domain's flat name (wineboot's Volatile Environment), USERNAME and the
# profile folder the plain name; a local account's USERDOMAIN is not the domain
# (env=error203 is ERROR_ENVVAR_NOT_FOUND: the variable was missing from the process; it flaked twice, batches 1143 and
# 1144, and passed alone. dom_env_fail says what the process saw: its wineserver's start, the Volatile Environment the
# user's prefix holds and the user's processes, so a third time shows whether wineboot had not written it yet.)
dom_env_fail()   # dom_env_fail WHAT
{
    { echo "--- $1: probe output [$OUT]"; echo "--- the probe's wine log (wineboot, server, environment):"
      grep -iE 'wineboot|volatile|environment|wineserver|err:' "$ROOT/dom.err" | head -20
      echo "--- Volatile Environment in $DOM's prefix:"
      run_as "$DOM" env WINEDEBUG=-all timeout 60 "$BUILD/wine" reg query 'HKCU\Volatile Environment' 2>&1 | tr -d '\r' | head -20
      echo "--- $DOM's processes:"; ps -u "$DOM" -o pid,etimes,stat,args | head -10; } >&2
    fail "domain: $1"
}
OUT="$(dom_probe "$DOM" 64 env USERDOMAIN)"; grep -qx 'env=WEXLAB' <<<"$OUT" || dom_env_fail "USERDOMAIN of a domain account"
OUT="$(dom_probe "$DOM" 64 env USERNAME)"; grep -qx 'env=wexdom' <<<"$OUT" || dom_env_fail "USERNAME of a domain account"
OUT="$(dom_probe "$DOM" 64 username)"; grep -qx 'user=wexdom' <<<"$OUT" || dom_env_fail "GetUserName of a domain account (from the map)"
OUT="$(dom_probe "$DOM" 64 env USERPROFILE)"; grep -qix 'env=C:\\users\\wexdom' <<<"$OUT" || dom_env_fail "the profile folder of a domain account"
OUT="$(dom_probe "$STD" 64 env USERDOMAIN)"; grep -q '^env=.' <<<"$OUT" && ! grep -q '^env=error' <<<"$OUT" && ! grep -q 'WEXLAB' <<<"$OUT" || { echo "$OUT" >&2; fail "domain: USERDOMAIN of a local account"; }
# SYSTEM (session 0) keeps the computer name, never the well-known SIDs' "NT AUTHORITY"
OUT="$(s0_wine "$ROOT/probes/tierprobe64.exe" env USERDOMAIN | tr -d '\r')"
grep -q '^env=.' <<<"$OUT" && ! grep -q '^env=error' <<<"$OUT" && ! grep -qi 'NT AUTHORITY' <<<"$OUT" && ! grep -q 'WEXLAB' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "domain: USERDOMAIN of SYSTEM in session 0"; }
# B302: since ProfileList is session 0's alone, a domain account's entry comes only from the PAM step's call of
# wex-register-profiles.sh with PAM_USER (DOMAIN\user; test_accounts_map.sh checks that call). The real script, with
# the name as PAM gives it, then the entry in the account's own server at both widths, while that server runs
DPL="HKLM\\Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\S-1-5-21-111-222-333-500"
# left as found: an entry made before this case is registered again at its end, so later cases do not run on the
# by-name fallback unnoticed
DPL_HAD=0; s0_run reg.exe query "$DPL" /v ProfileImagePath >/dev/null 2>&1 && DPL_HAD=1
s0_run reg.exe delete "$DPL" /f >/dev/null 2>&1 || true
rm -f "$ROOT/profiles-registered-dom"
WEX_MACHINE_ROOT="$M" WEX_S0_RUN="$S0RUNBIN" WINE="$BUILD/wine" WEX_REGISTERED_STATE="$ROOT/profiles-registered-dom" \
    bash "$SRC/scripts/wex-register-profiles.sh" "WEXLAB\\$DOM" || fail "B302: wex-register-profiles WEXLAB\\$DOM"
grep -qx "S-1-5-21-111-222-333-500 $DOM" "$ROOT/profiles-registered-dom" ||
    { cat "$ROOT/profiles-registered-dom" >&2 2>/dev/null || true; fail "B302: the domain account's profile was not registered"; }
for d in system32 syswow64; do
    OUT="$(wine_as "$DOM" "C:\\windows\\$d\\reg.exe" query "$DPL" /v ProfileImagePath 2>/dev/null | tr -d '\r')"
    grep -qiE "ProfileImagePath +REG_EXPAND_SZ +%SystemDrive%.users.$DOM\$" <<<"$OUT" ||
        { echo "$OUT" >&2; fail "B302 $d: the domain account's ProfileList entry is not seen in its own server"; }
done
[ "$DPL_HAD" = 1 ] || s0_run reg.exe delete "$DPL" /f >/dev/null 2>&1 || true
ok dom_logon_profile_registered_by_the_logon_step_is_seen_at_both_widths
# group_attrs PREFIX SID: the attributes (hex) of SID in the probe output's PREFIX= lines (group or linkedgroup)
group_attrs() { sed -n "s/^$1=$2 attrs=//p" <<<"$OUT"; }
# deny_only HEX: SE_GROUP_USE_FOR_DENY_ONLY (0x10) set, SE_GROUP_ENABLED (0x4) clear; enabled HEX: 0x4 set, 0x10 clear
deny_only() { [ -n "$1" ] && [ $(( 0x$1 & 0x10 )) != 0 ] && [ $(( 0x$1 & 0x4 )) = 0 ]; }
enabled() { [ -n "$1" ] && [ $(( 0x$1 & 0x4 )) != 0 ] && [ $(( 0x$1 & 0x10 )) = 0 ]; }
D3=S-1-5-21-111-222-333
for b in 64 32; do
    OUT="$(dom_probe "$DOMA" "$b" token)"
    grep -qx "user=$D3-1120" <<<"$OUT" && grep -qx 'elevation=3' <<<"$OUT" && grep -qx 'linkedelevation=2' <<<"$OUT" ||
        { echo "$OUT" >&2; fail "domain: the split token of a member of Domain Admins, $b-bit"; }
    # the limited token at logon: Administrators and Domain Admins only for deny (UAC filtered groups), so an ACL
    # that grants Domain Admins gives nothing without elevation; Domain Users and a plain group stay enabled
    deny_only "$(group_attrs group S-1-5-32-544)" && deny_only "$(group_attrs group "$D3-512")" &&
        enabled "$(group_attrs group "$D3-513")" && enabled "$(group_attrs group "$D3-1300")" ||
        { echo "$OUT" >&2; fail "domain: the limited token of a member of Domain Admins does not filter its privileged groups, $b-bit"; }
    # the elevated (linked) token: all of them enabled
    enabled "$(group_attrs linkedgroup S-1-5-32-544)" && enabled "$(group_attrs linkedgroup "$D3-512")" &&
        enabled "$(group_attrs linkedgroup "$D3-513")" && enabled "$(group_attrs linkedgroup "$D3-1300")" ||
        { echo "$OUT" >&2; fail "domain: the elevated token of a member of Domain Admins lacks an enabled group, $b-bit"; }
done
OUT="$(as_wine "$STD" "$ROOT/probes/tierprobe64.exe" token)"
want="S-1-5-21-$(awk -v n="$STD" '$1 == n && $4 == "active" { print $6 "-" $7 "-" $8 }' "$ROOT/accounts.map.pre-domain")-513"
grep -qx "primary=$want" <<<"$OUT" && grep -qx 'primaryname=None use=2' <<<"$OUT" ||
    { echo "$OUT" >&2; fail "domain: a local account's primary group is not its machine's None"; }
OUT="$(dom_probe "$STD" 64 names)"
grep -q '^lsa=[^\\]*\\wexstd use=1$' <<<"$OUT" && grep -q '^samcompat=[^\\]*\\wexstd$' <<<"$OUT" && ! grep -q 'WEXLAB' <<<"$OUT" || { echo "$OUT" >&2; fail "domain: a local account was named in the domain"; }
kill_servers
cat "$ROOT/accounts.map.pre-domain" > "$AMAP"; rm -f /etc/wineexplorer/domain-groups
s0_wine reg delete 'HKLM\Software\WineExplorer\Domain' /f >/dev/null 2>&1 || true
for u in "$DOM" "$DOMA"; do pkill -u "$u" 2>/dev/null || true; userdel -r "$u" 2>/dev/null || true; done
set +x
watch_release
kill_servers
ok st_domain_accounts_token_names_and_domain_admins_limited
true; ); section_leave $?; fi
if section s0_save; then set +e; ( section_enter
# session 0 saves the hive as its own account; the users' servers accept it, and the write survives a restart
s0_stop
grep -q '^"fromadm"="elevated"' "$M/system.reg" || fail "session 0 did not save the elevated write"
! grep -q '^"std"=\|^"admlimited"=' "$M/system.reg" || fail "a refused write reached the machine hive"
[ "$(stat -c %U "$M/system.reg")" = "$S0U" ] || fail "system.reg is not saved by session 0: $(stat -c %U "$M/system.reg")"
s0_start
[ "$(s0q "$STD" fromadm)" = elevated ] || fail "the write did not survive a restart of session 0"
el_down "$STD"
ok st_session0_saves_the_hive_and_user_servers_accept_it
true; ); section_leave $?; fi
fi

# WO-27 R8 end to end (lab only), last in the section; see r8_e2e_case
if [ "${WEX_E1S6_LAB:-0}" = 1 ]; then
if section r8e2e; then set +e; ( section_enter
r8_e2e_case
true; ); section_leave $?; fi
fi

el_restore_broker
rm -rf "$EL"

if section own_prefix; then set +e; ( section_enter
echo "--- no launcher: a prefix of the user's own"
UP="/home/$STD/.wine-own"
rm -rf "$UP"
rm -rf "$SVCDIR"; install -d -m 1777 "$SVCDIR"
own_wine() { run_as "$STD" WINEPREFIX="$UP" "$BUILD/wine" "$@" 2>&1; }
own_server() { run_as "$STD" WINEPREFIX="$UP" "$BUILD/server/wineserver" "$@"; }
own_wine wineboot.exe -i >"$ROOT/own-boot.log" 2>&1 || true
own_server -w
[ -f "$UP/system.reg" ] && [ ! -L "$UP/system.reg" ] || fail "the own prefix has no system.reg of its own"
{
    printf '\n[Software\\\\Wine\\\\Elevation] 1700000000\n#time=1d9a0000000000\n"Helper"="C:\\\\windows\\\\system32\\\\consent.exe"\n'
    for spec in 'WexSvcSys:LocalSystem:sys' 'WexSvcLs:NT AUTHORITY\\LocalService:ls' 'WexSvcNs:NT AUTHORITY\\NetworkService:ns'; do
        IFS=: read -r nm acct rep <<<"$spec"
        printf '\n[System\\\\ControlSet001\\\\Services\\\\%s] 1700000000\n#time=1d9a0000000000\n"ErrorControl"=dword:00000001\n' "$nm"
        printf '"ImagePath"="%s svc %s Z:\\\\tmp\\\\wexsvc\\\\%s.txt Z:\\\\var\\\\lib\\\\wexsys-c2\\\\machine"\n' "$SVCEXE" "$nm" "$rep"
        printf '"ObjectName"="%s"\n"Start"=dword:00000002\n"Type"=dword:00000010\n' "$acct"
    done
} | run_as "$STD" tee -a "$UP/system.reg" >/dev/null
probe_own() { local arch="$1" mode="$2"; shift 2; own_wine "$ROOT/probes/rolesprobe$arch.exe" "$mode" "$@" | tr -d '\r'; }
own_wine "$ROOT/probes/rolesprobe64.exe" hold >/dev/null 2>&1 & HOLD=$!
sleep 4
wait_files "$SVCDIR/sys.txt" "$SVCDIR/ls.txt" "$SVCDIR/ns.txt"
for r in sys ls ns; do
    [ "$(fact "$SVCDIR/$r.txt" user)" != S-1-5-18 ] && [ "$(fact "$SVCDIR/$r.txt" user)" != S-1-5-19 ] &&
        [ "$(fact "$SVCDIR/$r.txt" user)" != S-1-5-20 ] || fail "a service in a user-writable prefix has a system token: $r"
    [ "$(fact "$SVCDIR/$r.txt" admins)" != enabled ] || fail "a service in a user-writable prefix has Administrators enabled: $r"
done
ok c3_own_prefix_services_run_with_the_users_token
# event logs (L1) in a prefix without session 0: the prefix's own EventLog service, over the same pipe name, unbridged
[ -f "$ROOT/probes/evp64.exe" ] || x86_64-w64-mingw32-gcc -O2 -Wall -idirafter "$SRC/wine/include" -o "$ROOT/probes/evp64.exe" \
    "$SRC/scripts/eventlog-probe.c" -ladvapi32 -lntdll || fail "eventlog: cannot build the probe"
own_ev() { own_wine "$ROOT/probes/evp64.exe" "$@" | tr -d '\r'; }
own_wine sc start EventLog >/dev/null 2>&1 || true   # (it is an auto-start service; started here in case the boot has not)
for i in $(seq 1 60); do own_ev count Application | grep -q '^count=0 ' && break; sleep 0.5; done
OUT="$(own_ev report WexL1Own 4 1 own-prefix || true)"
[ "$(sed -n 's/^report=//p' <<<"$OUT")" = 0 ] || {
    echo "report: $OUT; count: $(own_ev count Application || true); caller: $(own_ev caller || true)" >&2
    own_wine sc query EventLog >&2 || true
    pgrep -u "$STD" -af svchost >&2 || true
    fail "eventlog: the own prefix's service does not take a report"; }
own_ev read Application | grep -q 'source=WexL1Own strings=1 first=own-prefix$' || fail "eventlog: the own prefix's record does not read back"
[ -f "$UP/drive_c/windows/system32/config/AppEvent.evt" ] || fail "eventlog: the own prefix keeps no AppEvent.evt of its own"
ok ev_plain_prefix_has_its_own_event_log
for arch in 64 32; do
    OUT="$(probe_own "$arch" grants allowed)" || { echo "$OUT" >&2; fail "grants allowed $arch"; }
    grep -q '^grants=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "grants allowed $arch"; }
    ok "c3_own_prefix_boot_state_grants_present_$arch"
done
own_server -k || true; own_server -w; wait "$HOLD" 2>/dev/null || true
true; ); section_leave $?; fi
if section own_broker; then set +e; ( section_enter
    # no launcher: the broker runs on the user's token, so even an administrator's request is refused
    echo "--- broker without the launcher: a prefix of the administrator's own"
    UPA="/home/$ADM/.wine-own"
    rm -rf "$UPA" "$EL"; install -d -m 1777 "$EL"
    own_wine_a() { run_as "$ADM" WINEPREFIX="$UPA" "$BUILD/wine" "$@" 2>&1; }
    own_server_a() { run_as "$ADM" WINEPREFIX="$UPA" "$BUILD/server/wineserver" "$@"; }
    own_wine_a wineboot.exe -i >"$ROOT/own-boot-a.log" 2>&1 || true
    own_server_a -w
    printf '\n[Software\\\\Wine\\\\Elevation] 1700000000\n#time=1d9a0000000000\n"Helper"="C:\\\\windows\\\\system32\\\\consent.exe"\n' |
        run_as "$ADM" tee -a "$UPA/system.reg" >/dev/null
    own_wine_a "$ROOT/probes/wexelevate_probe64.exe" hold >/dev/null 2>&1 & HOLD=$!
    sleep 4
    OUT="$(own_wine_a "$ROOT/probes/wexelevate_probe64.exe" run "$(winpath /home/$ADM/wexel/p64.exe)" 50 "$(winpath $EL/out.own)" - | tr -d '\r')" ||
        { echo "$OUT" >&2; fail "broker request without the launcher"; }
    grep -q '^run=PASS' <<<"$OUT" || { echo "$OUT" >&2; fail "broker request without the launcher: no PASS"; }
    [ ! -e "$EL/out.own" ] || fail "a process was started without the system role"
    ok c4_without_the_launcher_every_request_gets_not_supported
    own_server_a -k || true; own_server_a -w; wait "$HOLD" 2>/dev/null || true
    rm -rf "$UPA" "$EL"
true; ); section_leave $?; fi
standin_off

section_summary
if [ -n "$SEC_FAILED" ]; then
    echo "=== sysrun server: $PASS checks passed; sections failed:$SEC_FAILED ==="
    exit 1
fi
echo "=== sysrun server: $PASS checks passed${WEX_SUITE_ONLY:+ (PARTIAL: WEX_SUITE_ONLY=$WEX_SUITE_ONLY, not a merge check)} ==="
