#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# bxdom.sh base|make|up|down|sh dc COMMAND|sh pc COMMAND: the lab domain BXLAB of BXSRV-12 (docs/DPAPI_SECRETS.md 4.9.7) on wexgpo3, in /root/bxdom.
# A controller (dc) and a member (pc), each a small Debian of its own with its own network, process and mount namespace; the two are joined by one
# cable and by nothing else: no way out, none into the machine. Throwaway names; the passwords are random, in pw/, and never printed.
#   up ro   the same with a second, read-only controller (ro); made and joined the first time. Only after down: the cable is another one then
#   base    makes the small Debian that both are copied from (debootstrap; samba from backports), once
set -u
D=/root/bxdom; R=BXLAB.TEST; r=bxlab.test
pid() { cat $D/$1.pid 2>/dev/null; }
alive() { local p; p=$(pid $1); [ -n "$p" ] && [ -d /proc/$p ]; }
in_() { local m=$1; shift; nsenter -t "$(pid $m)" -m -u -i -n -p -r -w env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C "$@"; }
hold()   # MACHINE: its namespaces, kept by one sleeping process
{
    alive $1 && return
    rm -f $D/$1.pid
    setsid unshare --net --uts --ipc --mount --pid --fork --propagation private bash -c "
        m=$D/$1; mount --bind \$m \$m; mount -t proc proc \$m/proc; mount -t tmpfs tmpfs \$m/run; mount -t tmpfs tmpfs \$m/tmp; mkdir -p \$m/run/samba
        mount --rbind /dev \$m/dev; hostname $1; exec chroot \$m sleep infinity" </dev/null >/dev/null 2>&1 &
    for _ in $(seq 50); do p=$(pgrep -f "^sleep infinity$" | while read -r q; do [ "$(readlink /proc/$q/root)" = "$D/$1" ] && echo $q; done | head -1); [ -z "$p" ] || break; sleep 0.1; done
    [ -n "${p:-}" ] || { echo "$1: no namespace"; exit 1; }; echo $p > $D/$1.pid
}
net()
{
    in_ dc ip link show bx0 >/dev/null 2>&1 && return
    nsenter -t "$(pid dc)" -n ip link add bx0 type veth peer name bx0 netns "$(pid pc)"
    for m in dc:1 pc:2; do in_ ${m%:*} sh -c "ip link set lo up; ip addr add 10.77.0.${m#*:}/24 dev bx0; ip link set bx0 up"; done
}
# with a third machine the controller's end of the cable is a small switch
net_ro()
{
    ! in_ dc ip link show bx0 >/dev/null 2>&1 || { in_ ro ip link show bx0 >/dev/null 2>&1 && return; echo "down first"; exit 1; }
    in_ dc sh -c "ip link add bx0 type bridge; ip link set lo up; ip addr add 10.77.0.1/24 dev bx0; ip link set bx0 up"
    for m in pc:2 ro:3; do
        nsenter -t "$(pid dc)" -n ip link add "to-${m%:*}" type veth peer name bx0 netns "$(pid ${m%:*})"
        in_ dc sh -c "ip link set to-${m%:*} master bx0; ip link set to-${m%:*} up"
        in_ ${m%:*} sh -c "ip link set lo up; ip addr add 10.77.0.${m#*:}/24 dev bx0; ip link set bx0 up"
    done
}
answers() { for _ in $(seq 60); do in_ $1 smbclient -N -L $1 2>/dev/null | grep -q sysvol && break; sleep 0.5; done; in_ $1 smbclient -N -L $1 2>/dev/null | grep -q sysvol; }
samba_up() { in_ $1 sh -c 'grep -qs samba /proc/$(cat /run/samba/samba.pid 2>/dev/null || echo none)/cmdline || samba -D'; answers $1; }
case "$1" in
base)
    B=$D/base; [ ! -d $B ] || { echo "it is there"; exit 1; }; mkdir -p $D; chmod 700 $D
    nice -n 19 debootstrap --variant=minbase --include=ca-certificates,iproute2 trixie $B http://deb.debian.org/debian > $D/base.log 2>&1 || { tail -5 $D/base.log; exit 1; }
    echo 'deb http://deb.debian.org/debian trixie-backports main' > $B/etc/apt/sources.list.d/backports.list
    printf '#!/bin/sh\nexit 101\n' > $B/usr/sbin/policy-rc.d; chmod 755 $B/usr/sbin/policy-rc.d      # no service starts in here by itself
    chroot $B apt-get update -q >> $D/base.log 2>&1
    nice -n 19 chroot $B env DEBIAN_FRONTEND=noninteractive apt-get install -yq --no-install-recommends -t trixie-backports samba-ad-dc samba-ad-provision samba winbind \
        libnss-winbind libpam-winbind python3-samba krb5-user smbclient ldb-tools python3-cryptography >> $D/base.log 2>&1 || { tail -8 $D/base.log; exit 1; } ;;
make)
    [ ! -e $D/dc/var/lib/samba/private/sam.ldb ] || { echo "it is there"; exit 1; }
    mkdir -p $D/pw; chmod 700 $D/pw
    for m in dc pc; do
        [ -d $D/$m ] || cp -a $D/base $D/$m
        printf '127.0.0.1 localhost\n10.77.0.1 dc.%s dc\n10.77.0.2 pc.%s pc\n' $r $r > $D/$m/etc/hosts; rm -f $D/$m/etc/resolv.conf $D/$m/etc/samba/smb.conf; printf 'search %s\nnameserver 10.77.0.1\n' $r > $D/$m/etc/resolv.conf
        printf '[libdefaults]\n default_realm = %s\n dns_lookup_kdc = true\n dns_lookup_realm = false\n rdns = false\n' $R > $D/$m/etc/krb5.conf
    done
    hold dc; hold pc; net
    in_ dc samba-tool domain provision --realm=$R --domain=BXLAB --server-role=dc --dns-backend=SAMBA_INTERNAL --host-name=dc --host-ip=10.77.0.1 --option="interfaces=lo bx0" --option="bind interfaces only=yes" > $D/provision.log 2>&1 ||
        { tail -5 $D/provision.log; exit 1; }
    grep -v -i 'password' $D/provision.log | tail -4; chmod 600 $D/provision.log
    sed -i '/dns forwarder/d' $D/dc/etc/samba/smb.conf ;;
up)
    if [ "${2:-}" = ro ]; then
        if [ ! -d $D/ro ]; then
            cp -a $D/base $D/ro; cp $D/pc/etc/krb5.conf $D/ro/etc/krb5.conf; rm -f $D/ro/etc/resolv.conf $D/ro/etc/samba/smb.conf; cp $D/pc/etc/resolv.conf $D/ro/etc/resolv.conf
        fi
        for m in dc pc ro; do grep -q ' ro$' $D/$m/etc/hosts || printf '10.77.0.1 dc.%s dc\n10.77.0.2 pc.%s pc\n10.77.0.3 ro.%s ro\n' $r $r $r > $D/$m/etc/hosts; grep -q localhost $D/$m/etc/hosts || echo '127.0.0.1 localhost' >> $D/$m/etc/hosts; done
        hold dc; hold pc; hold ro; net_ro; samba_up dc || { echo "the controller does not answer"; exit 1; }
        if [ ! -e $D/ro/var/lib/samba/private/sam.ldb ] || [ ! -e $D/ro/joined ]; then
            in_ dc sh -c "rm -f /root/admin.keytab; samba-tool domain exportkeytab /root/admin.keytab --principal=administrator@$R" >/dev/null 2>&1; install -m 600 $D/dc/root/admin.keytab $D/ro/root/admin.keytab
            in_ ro env KRB5CCNAME=FILE:/root/admin.cc sh -c "kinit -k -t /root/admin.keytab administrator@$R && samba-tool domain join $r RODC --server=dc.$r --use-krb5-ccache=FILE:/root/admin.cc --option='interfaces=lo bx0' --option='bind interfaces only=yes'; s=\$?; kdestroy; rm -f /root/admin.keytab; exit \$s" > $D/ro.log 2>&1 && touch $D/ro/joined ||
                { chmod 600 $D/ro.log; grep -vi password $D/ro.log | tail -8; exit 1; }
        fi
        samba_up ro && echo "both controllers answer" || echo "the read-only controller does not answer"
        exit
    fi
    hold dc; hold pc; net
    in_ dc sh -c 'grep -qs samba /proc/$(cat /run/samba/samba.pid 2>/dev/null || echo none)/cmdline || samba -D'; for _ in $(seq 60); do in_ dc smbclient -N -L dc 2>/dev/null | grep -q sysvol && break; sleep 0.5; done
    in_ dc smbclient -N -L dc 2>/dev/null | grep -q sysvol && echo "the controller answers" || echo "the controller does not answer" ;;
down) for m in ro pc dc; do ! alive $m || { p=$(pid $m); kill -KILL "$(awk '{print $4}' /proc/$p/stat)" $p 2>/dev/null; }; rm -f $D/$m.pid; done; echo down ;;
sh) m=$2; shift 2; in_ $m "$@" ;;
esac
