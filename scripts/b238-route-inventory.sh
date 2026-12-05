#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# b238-route-inventory.sh [ALLOWED_GROUP...]: B238 WO-0a, the route inventory of docs/PROTECTED_PROCESSES.md
# ("Routes to an unconfined process of session 0's account"). Run as root on an installed, running machine.
# Read-only: it lists, it changes nothing (the only processes it starts as session 0's account are `find` and
# `test` under setpriv, which check access with access(2) and open nothing).
#
# Output: one line per entry, "INV <section> <key> | <detail>". docs/PROTECTED_PROCESSES_INVENTORY.md gives each
# (section, key) a disposition; scripts/lab/b238-route-inventory-vm.sh checks that every line has one.
#
# ALLOWED_GROUP: the supplementary-group allow-list of the account (default: wexsys wexsession0).
set -u
export LC_ALL=C
ACCT=${WEX_SESSION0_USER:-wexsys}
ALLOW=("$@")
[ ${#ALLOW[@]} -eq 0 ] && ALLOW=(wexsys wexsession0)

inv() {   # inv SECTION KEY DETAIL...
    local sec=$1 key=$2; shift 2
    local detail="$*"
    key=${key// /_}
    detail=${detail//$'\n'/ }
    printf 'INV %s %s | %s\n' "$sec" "$key" "$detail"
}

echo "B238-INVENTORY-BEGIN $(date -u +%Y-%m-%dT%H:%M:%SZ) $(hostname)"

# ---- kernel (also the WO-0b rerun's inputs) ----
inv kernel release "$(uname -r)"
inv kernel cmdline "$(cat /proc/cmdline)"
inv kernel lsm "$(cat /sys/kernel/security/lsm 2>/dev/null || echo unknown)"
for s in kernel.yama.ptrace_scope fs.suid_dumpable vm.unprivileged_userfaultfd kernel.unprivileged_bpf_disabled \
         kernel.io_uring_disabled kernel.unprivileged_userns_clone user.max_user_namespaces kernel.kptr_restrict \
         kernel.dmesg_restrict kernel.perf_event_paranoid; do
    inv sysctl "$s" "$(sysctl -n "$s" 2>/dev/null || echo absent)"
done
cfg=/boot/config-$(uname -r)
for c in CONFIG_SECURITY_LANDLOCK CONFIG_SECCOMP_FILTER CONFIG_IA32_EMULATION CONFIG_X86_X32_ABI CONFIG_USERFAULTFD \
         CONFIG_PROC_MEM_ALWAYS_FORCE CONFIG_PROC_MEM_FORCE_PTRACE CONFIG_PROC_MEM_NO_FORCE CONFIG_SECURITY_YAMA \
         CONFIG_LSM CONFIG_CGROUPS CONFIG_IO_URING; do
    inv kconfig "$c" "$( (grep -E "^$c=|^# $c is not set" "$cfg" 2>/dev/null || echo "no $cfg") | head -1)"
done

# ---- the account ----
if ! pw=$(getent passwd "$ACCT"); then
    inv account passwd "no $ACCT account"
else
    inv account passwd "$pw"
    home=$(cut -d: -f6 <<<"$pw")
    inv account home "$home $(stat -c '%U:%G %a' "$home" 2>/dev/null || echo missing)"
    inv account shell "$(cut -d: -f7 <<<"$pw")"
    inv account password "$(passwd -S "$ACCT" 2>/dev/null | awk '{print $2}')"
    uid=$(cut -d: -f3 <<<"$pw")
    for g in $(id -Gn "$ACCT"); do
        ok=no; for a in "${ALLOW[@]}"; do [ "$g" = "$a" ] && ok=yes; done
        inv groups "$g" "allow-listed=$ok"
    done
    for f in .ssh/authorized_keys .forward .config/systemd/user .local/share/dbus-1/services .dbus .profile .bashrc; do
        [ -e "$home/$f" ] && inv home-file "$f" "$(stat -c '%U:%G %a' "$home/$f")"
    done

    # processes with any thread whose real, effective or saved uid is the account's
    for st in /proc/[0-9]*/task/[0-9]*/status; do
        u=$(awk '/^Uid:/{print $2, $3, $4}' "$st" 2>/dev/null) || continue
        case " $u " in *" $uid "*) ;; *) continue ;; esac
        p=${st#/proc/}; p=${p%%/*}
        echo "$p"
    done | sort -un | while read -r p; do
        comm=$(cat "/proc/$p/comm" 2>/dev/null) || continue
        cg=$(sed -n 's/^0:://p' "/proc/$p/cgroup" 2>/dev/null)
        caps=$(awk '/^(Groups|CapPrm|CapEff|CapInh|CapBnd|CapAmb|NoNewPrivs|Seccomp):/{printf "%s%s ", $1, $2}' "/proc/$p/status" 2>/dev/null)
        inv process "$comm" "pid $p cgroup $cg $caps"
    done

    systemctl is-enabled "user@$uid.service" >/dev/null 2>&1 && inv usermgr "user@$uid" "$(systemctl is-enabled "user@$uid.service" 2>&1)"
    st=$(systemctl show -p ActiveState --value "user@$uid.service" 2>/dev/null)
    inv usermgr "user@$uid.state" "${st:-unknown} (enabled: $(systemctl is-enabled "user@$uid.service" 2>&1))"
    inv usermgr linger "$( [ -e "/var/lib/systemd/linger/$ACCT" ] && echo present || echo absent)"
    inv usermgr runtime-bus "$( [ -e "/run/user/$uid/bus" ] && echo present || echo absent)"
    for p in $(pgrep -u "$uid" dbus-daemon 2>/dev/null); do
        inv usermgr "dbus-daemon" "pid $p $(tr '\0' ' ' < "/proc/$p/cmdline")"
    done
fi

# ---- setuid and setgid files, file capabilities (local file systems only: never network or host mounts) ----
mounts=$(awk '$3 ~ /^(ext[234]|xfs|btrfs|vfat|tmpfs)$/ && $2 !~ /^\/(proc|sys|mnt)/ {print $2}' /proc/mounts | sort -u)
for m in $mounts; do
    find "$m" -xdev -type f -perm /6000 2>/dev/null
done | sort -u | while read -r f; do
    inv setid "$f" "$(stat -c '%A %U:%G' "$f") $(dpkg -S "$f" 2>/dev/null | head -1 | cut -d: -f1)"
done
if command -v getcap >/dev/null; then
    for m in $mounts; do
        find "$m" -xdev -type f -perm /111 -exec getcap {} + 2>/dev/null
    done | sort -u | while read -r f c; do inv filecaps "$f" "$c"; done
else
    inv filecaps getcap "not installed"
fi

# ---- system D-Bus activation: every activatable name to its file, User= and systemd unit ----
dirs=(/usr/local/share/dbus-1/system-services /usr/share/dbus-1/system-services /lib/dbus-1/system-services
      /etc/dbus-1/system-services /run/dbus-1/system-services)
for c in /usr/share/dbus-1/system.conf /etc/dbus-1/system.conf /usr/share/dbus-1/system.d/*.conf /etc/dbus-1/system.d/*.conf; do
    [ -f "$c" ] && for d in $(grep -o '<servicedir>[^<]*</servicedir>' "$c" | sed 's/<[^>]*>//g'); do dirs+=("$d"); done
done
names=$(busctl --system call org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus ListActivatableNames 2>/dev/null \
        | tr ' ' '\n' | sed -n 's/^"\(.*\)"$/\1/p')
[ -z "$names" ] && inv dbus ListActivatableNames "no answer from the system bus"
for n in $names; do
    case "$n" in org.freedesktop.DBus) continue ;; esac
    file=
    for d in "${dirs[@]}"; do
        for f in "$d"/*.service; do
            [ -f "$f" ] && grep -qx "Name=$n" "$f" && { file=$f; break 2; }
        done
    done
    if [ -z "$file" ]; then inv dbus "$n" "no activation file found"; continue; fi
    user=$(sed -n 's/^User=//p' "$file" | head -1)
    unit=$(sed -n 's/^SystemdService=//p' "$file" | head -1)
    uu=; [ -n "$unit" ] && uu=$(systemctl show -p User -p DynamicUser -p LoadState "$unit" 2>/dev/null | sed 's/^/unit/' | tr '\n' ' ')
    inv dbus "$n" "file $file User=${user:-} SystemdService=${unit:-} $uu"
done

# ---- socket, timer and path units: trigger and the triggered service's User= ----
for t in socket timer path; do
    systemctl list-units --all --no-legend --plain --type="$t" 2>/dev/null | awk '{print $1}' > /tmp/b238-u.$$
    systemctl list-unit-files --no-legend --type="$t" 2>/dev/null | awk '{print $1}' >> /tmp/b238-u.$$
    sort -u /tmp/b238-u.$$ | grep -v '@\.' | while read -r u; do
        [ -n "$u" ] || continue
        trig=$(systemctl show -p Triggers --value "$u" 2>/dev/null)
        en=$(systemctl is-enabled "$u" 2>/dev/null)
        act=$(systemctl show -p ActiveState --value "$u" 2>/dev/null)
        extra=
        case "$t" in
            socket) extra="listen=$(systemctl show -p Listen --value "$u" 2>/dev/null | tr '\n' ' ') accept=$(systemctl show -p Accept --value "$u" 2>/dev/null) mode=$(systemctl show -p SocketMode --value "$u" 2>/dev/null) socketuser=$(systemctl show -p SocketUser --value "$u" 2>/dev/null) socketgroup=$(systemctl show -p SocketGroup --value "$u" 2>/dev/null)" ;;
            path) extra="paths=$(systemctl show -p Paths --value "$u" 2>/dev/null)" ;;
        esac
        su=; for s in $trig; do su="$su $s:User=$(systemctl show -p User --value "$s" 2>/dev/null),Dyn=$(systemctl show -p DynamicUser --value "$s" 2>/dev/null)"; done
        if [ "$t" = socket ] && [ -z "$trig" ]; then
            # Accept=yes: the triggered service is the template NAME@.service, one instance per connection
            tpl=${u%.socket}@.service
            tu=$(systemctl cat "$tpl" 2>/dev/null | sed -n 's/^\(User\|DynamicUser\)=/\1=/p' | tr '\n' ',')
            su=" $tpl:${tu:-User=,}"
        fi
        inv unit "$u" "$en/$act triggers$su $extra"
    done
    rm -f /tmp/b238-u.$$
done

# ---- PAM stacks, in order (includes expanded one level by name) ----
for f in /etc/pam.d/*; do
    [ -f "$f" ] || continue
    seq=$(grep -Ev '^[[:space:]]*(#|$)' "$f" | awk '{ m=$3; if ($1 ~ /^@include/) m="@" $2; else if ($2 ~ /^\[/) { for (i=2;i<=NF;i++) if ($i ~ /\]$/) { m=$(i+1); break } } printf "%s:%s ", $1, m }')
    mark=
    grep -q pam_exec "$f" && mark="$mark pam_exec"
    grep -q pam_access "$f" && mark="$mark pam_access"
    grep -q pam_systemd "$f" && mark="$mark pam_systemd"
    inv pam "${f##*/}" "${mark:+[${mark# }] }$seq"
done
inv pam access.conf "$(grep -Ev '^[[:space:]]*(#|$)' /etc/security/access.conf 2>/dev/null | tr '\n' ';')"

# ---- cron and at ----
for b in cron crond anacron atd at crontab batch; do
    p=$(command -v "$b" 2>/dev/null) && inv cron "$b" "$p"
done
for f in /etc/cron.allow /etc/cron.deny /etc/at.allow /etc/at.deny; do
    [ -e "$f" ] && inv cron "$f" "$(tr '\n' ' ' < "$f")"
done
for d in /var/spool/cron/crontabs /var/spool/cron/atjobs /var/spool/cron/atspool /var/spool/at; do
    [ -d "$d" ] && inv cron "$d" "$(ls -A "$d" | tr '\n' ' ')"
done
[ -e /etc/crontab ] && inv cron /etc/crontab "present"
for d in /etc/cron.d /etc/cron.hourly /etc/cron.daily /etc/cron.weekly /etc/cron.monthly; do
    [ -d "$d" ] && for f in "$d"/*; do [ -f "$f" ] && inv cron "$f" "$(stat -c '%U %a' "$f")"; done
done

# ---- udev rules that run programs or start units ----
for d in /usr/lib/udev/rules.d /lib/udev/rules.d /etc/udev/rules.d /run/udev/rules.d; do
    [ -d "$d" ] || continue
    for f in "$d"/*.rules; do
        [ -f "$f" ] || continue
        grep -oE '(RUN(\{[a-z]+\})?|PROGRAM|IMPORT\{program\}|ENV\{SYSTEMD_WANTS\}|ENV\{SYSTEMD_USER_WANTS\})\+?="[^"]*"' "$f" \
            | sed -E 's/="([^ "]*)[^"]*"$/ \1/' | sort -u | while read -r k prog; do
            inv udev "${f##*/}:${k%+}" "$prog"
        done
    done
done | sort -u

# ---- NetworkManager dispatcher scripts ----
for d in /etc/NetworkManager/dispatcher.d /etc/NetworkManager/dispatcher.d/pre-up.d \
         /etc/NetworkManager/dispatcher.d/pre-down.d /etc/NetworkManager/dispatcher.d/no-wait.d \
         /usr/lib/NetworkManager/dispatcher.d /usr/lib/NetworkManager/dispatcher.d/pre-up.d \
         /usr/lib/NetworkManager/dispatcher.d/pre-down.d /usr/lib/NetworkManager/dispatcher.d/no-wait.d; do
    [ -d "$d" ] || continue
    for f in "$d"/*; do
        [ -f "$f" ] || continue
        reads=$(grep -oE 'CONNECTION_[A-Z_]+|DEVICE_[A-Z_]+|DHCP4?6?_[A-Z_]+|IP4_[A-Z_]+|IP6_[A-Z_]+|VPN_[A-Z_]+' "$f" | sort -u | tr '\n' ' ')
        inv nm-dispatcher "$f" "$(stat -c '%U %a' "$f") reads: ${reads:-none} runs: $(grep -oE 'run-parts[^;]*|exec [^ ;]*' "$f" | head -3 | tr '\n' ';')"
    done
done

# ---- CUPS, MTA, ptrace and crash helpers ----
if [ -d /usr/lib/cups/backend ]; then
    for f in /usr/lib/cups/backend/*; do inv cups "${f##*/}" "$(stat -c '%U %a' "$f")"; done
else
    inv cups backends "not installed"
fi
for b in sendmail exim exim4 postfix procmail msmtp nullmailer-inject; do
    p=$(command -v "$b" 2>/dev/null) && inv mta "$b" "$p"
done
[ -e /usr/sbin/sendmail ] || inv mta sendmail "not installed"
for b in gdb systemd-coredump apport abrt-hook-ccpp; do
    p=$(command -v "$b" 2>/dev/null || ls /usr/lib/systemd/$b 2>/dev/null) && inv crash "$b" "$p"
done
inv crash core_pattern "$(cat /proc/sys/kernel/core_pattern)"

# ---- devices and cgroups the account can reach (access(2) as the account, nothing opened) ----
inv device /dev/userfaultfd "$(stat -c '%A %U:%G' /dev/userfaultfd 2>/dev/null || echo absent)"
if [ -n "${uid:-}" ] && command -v setpriv >/dev/null; then
    asacct=(setpriv --reuid "$ACCT" --regid "$(id -g "$ACCT")" --init-groups --inh-caps=-all --bounding-set=-all --)
    "${asacct[@]}" find /dev \( -type c -o -type b \) \( -readable -o -writable \) -printf '%p %M %u:%g\n' 2>/dev/null \
        | sort | while read -r f rest; do inv device "$f" "$rest"; done
    "${asacct[@]}" find /sys/fs/cgroup -writable -printf '%p %M %u:%g\n' 2>/dev/null \
        | sort | while read -r f rest; do inv cgroup "$f" "$rest"; done
    find /sys/fs/cgroup -uid "$uid" -printf '%p %M owner\n' 2>/dev/null | sort | while read -r f rest; do inv cgroup-owned "$f" "$rest"; done
fi

echo "B238-INVENTORY-DONE"
