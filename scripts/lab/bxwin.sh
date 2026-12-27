#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# bxwin.sh: a Windows Server of the lab as a domain controller of a throwaway domain (docs/LABS.md, docs/DPAPI_SECRETS.md 4.9.12), on wexgpo2 with QEMU, in
# /root/bxwin. Its network is a namespace of its own with a switch and nothing else: no way out. The evaluation ISO is the owner's download; the evaluation's
# licence is accepted, and there is no product key, no activation and no telemetry consent. The administrator's password is random, in pw/ (root only), and
# never printed; commands go over ssh with a key made here. Nothing of Microsoft's is in this file or comes out of the machine but names and numbers.
#   install NAME      an empty disk, the installation without anybody at the screen (about 15 minutes), then off, with the snapshot "installed"
#   start NAME | stop NAME | state
#   ps NAME FILE ...  runs a PowerShell file of ours there, as the administrator
#   snap NAME TAG | back NAME TAG     (the machine off)
#   shot NAME FILE    its screen, a PNG
#   ns COMMAND ...    in the network's namespace
#   promote NAME      makes it the only controller of the new domain BXWIN (bxwin.test); its snapshots are the caller's
#   user NAME USER [FILE]    makes a throwaway account there, or gives it a new password: random (pw/USER), or the one in FILE
#   member up|join|down|sh COMMAND ...    a computer of the domain: the small Debian of bxdom.sh (its folder "base", copied to /root/bxwin/pc), 10.78.0.2
set -u
D=/root/bxwin; ISO=${BXWIN_ISO:-/mnt/d/WSL/ms-server-eval/server2025-eval-en.iso}; NS=bxwin
umask 077; mkdir -p $D/pw
net()
{
    ip netns list | grep -q "^$NS\b" || ip netns add $NS
    ip netns exec $NS ip link show bx0 >/dev/null 2>&1 || ip netns exec $NS sh -c 'ip link set lo up; ip link add bx0 type bridge; ip addr add 10.78.0.1/24 dev bx0; ip link set bx0 up'
}
addr() { case $1 in bxwin1) echo 10.78.0.10 ;; bxwin2) echo 10.78.0.11 ;; bxwin3) echo 10.78.0.12 ;; *) echo "bxwin1, bxwin2 or bxwin3" >&2; exit 2 ;; esac; }
pid() { cat "$D/$1.pid" 2>/dev/null; }
alive() { local p; p=$(pid "$1"); [ -n "$p" ] && grep -qs "$1.qcow2" "/proc/$p/cmdline"; }
run()   # NAME [more options]
{
    local n=$1 ip; shift; ip=$(addr "$n"); ! alive "$n" || { echo "$n runs"; return 0; }; net
    ip netns exec $NS sh -c "ip link del t-$n 2>/dev/null; ip tuntap add t-$n mode tap; ip link set t-$n master bx0; ip link set t-$n up"
    ip netns exec $NS nice -n 10 qemu-system-x86_64 -name "$n" -M q35 -accel kvm -cpu host,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 2 -m 4096 -rtc base=utc \
        -drive file="$D/$n.qcow2",if=none,id=d0,discard=unmap -device ide-hd,drive=d0,bus=ide.0 -netdev tap,id=n0,ifname="t-$n",script=no,downscript=no \
        -device e1000e,netdev=n0,mac=52:54:00:78:00:"${ip##*.}" -vga std -display none -monitor unix:"$D/$n.mon",server,nowait -pidfile "$D/$n.pid" -daemonize "$@"
}
monitor() { python3 -I - "$D/$1.mon" "$2" <<'E'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.2); s.recv(4096); s.sendall(sys.argv[2].encode() + b'\n'); time.sleep(1.5)
E
}
SSH="-i $D/key -o StrictHostKeyChecking=no -o UserKnownHostsFile=$D/known -o ConnectTimeout=5 -o BatchMode=yes -o LogLevel=ERROR"
answers() { ip netns exec $NS ssh $SSH "administrator@$(addr "$1")" exit >/dev/null 2>&1; }
wait_up() { local i; for i in $(seq "${2:-120}"); do answers "$1" && return 0; alive "$1" || return 1; sleep 5; done; return 1; }
wait_off() { local i; for i in $(seq "${2:-60}"); do alive "$1" || return 0; sleep 5; done; return 1; }
# ---- the member, as in bxdom.sh
PC=$D/pc
mpid() { cat $D/pc.pid 2>/dev/null; }
malive() { local p; p=$(mpid); [ -n "$p" ] && [ -d "/proc/$p" ]; }
in_pc() { nsenter -t "$(mpid)" -m -u -i -n -p -r -w env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C "$@"; }
member_up()
{
    [ -d $PC ] || { echo "no $PC: copy bxdom.sh's base there"; exit 1; }; net; ! malive || return 0
    chmod 755 $PC; umask 022; printf '127.0.0.1 localhost\n10.78.0.2 pc.bxwin.test pc\n' > $PC/etc/hosts; rm -f $PC/etc/resolv.conf; printf 'search bxwin.test\nnameserver 10.78.0.10\noptions timeout:2 attempts:1\n' > $PC/etc/resolv.conf
    printf '[libdefaults]\n default_realm = BXWIN.TEST\n dns_lookup_kdc = true\n dns_lookup_realm = false\n rdns = false\n' > $PC/etc/krb5.conf
    printf '[global]\n    security = ads\n    realm = BXWIN.TEST\n    workgroup = BXWIN\n    netbios name = PC\n    kerberos method = secrets and keytab\n    idmap config * : backend = tdb\n    idmap config * : range = 3000-7999\n    idmap config BXWIN : backend = rid\n    idmap config BXWIN : range = 100000-199999\n    winbind offline logon = yes\n    winbind refresh tickets = yes\n' > $PC/etc/samba/smb.conf
    ip netns exec $NS setsid unshare --net --uts --ipc --mount --pid --fork --propagation private bash -c "
        mount --bind $PC $PC; mount -t proc proc $PC/proc; mount -t tmpfs tmpfs $PC/run; mount -t tmpfs tmpfs $PC/tmp; mkdir -p $PC/run/samba
        mount --rbind /dev $PC/dev; hostname pc; exec chroot $PC sleep infinity" </dev/null >/dev/null 2>&1 &
    local p=; for _ in $(seq 50); do p=$(pgrep -f '^sleep infinity$' | while read -r q; do [ "$(readlink /proc/$q/root)" = $PC ] && echo $q; done | head -1); [ -z "$p" ] || break; sleep 0.1; done
    [ -n "$p" ] || { echo "the member has no namespace"; exit 1; }; echo $p > $D/pc.pid
    ip netns exec $NS sh -c "ip link del t-pc 2>/dev/null; ip link add t-pc type veth peer name bx0 netns $p; ip link set t-pc master bx0; ip link set t-pc up"
    in_pc sh -c 'ip link set lo up; ip addr add 10.78.0.2/24 dev bx0; ip link set bx0 up'
}
# a PowerShell file with a secret in it: there, run, and gone on both sides
ps_secret() { local n=$1 f=$2; ip netns exec $NS scp -q $SSH "$f" "administrator@$(addr "$n"):C:/bx/s.ps1"; rm -f "$f"; ip netns exec $NS ssh $SSH "administrator@$(addr "$n")" 'try { powershell -NoProfile -ExecutionPolicy Bypass -File C:\bx\s.ps1 } finally { Remove-Item C:\bx\s.ps1 }'; }
case ${1:-} in
promote)
    N=$2; [ -s $D/pw/recovery ] || printf 'Bx8-%s\n' "$(head -c 24 /dev/urandom | base64 | tr -d '/+=' | cut -c1-24)" > $D/pw/recovery
    F=$(mktemp); { printf "\$p = ConvertTo-SecureString '%s' -AsPlainText -Force\n" "$(cat $D/pw/recovery)"; cat <<'E'
$ProgressPreference = 'SilentlyContinue'; $ErrorActionPreference = 'Stop'
"feature: $((Install-WindowsFeature AD-Domain-Services -IncludeManagementTools).ExitCode)"
$r = Install-ADDSForest -DomainName bxwin.test -DomainNetbiosName BXWIN -SafeModeAdministratorPassword $p -InstallDns -Force -NoRebootOnCompletion -WarningAction SilentlyContinue
"forest: $($r.Status)"
E
    } > "$F"; ps_secret "$N" "$F" ;;
user)
    N=$2; U=$3; if [ -n "${4:-}" ]; then cat "$4" > "$D/pw/$U"; else printf 'Bx9-%s\n' "$(head -c 24 /dev/urandom | base64 | tr -d '/+=' | cut -c1-24)" > "$D/pw/$U"; fi
    F=$(mktemp); { printf "\$u = '%s'; \$p = ConvertTo-SecureString '%s' -AsPlainText -Force\n" "$U" "$(cat "$D/pw/$U")"; cat <<'E'
if (Get-ADUser -Filter "SamAccountName -eq '$u'") { Set-ADAccountPassword $u -Reset -NewPassword $p; "new password: $u" }
else { New-ADUser $u -SamAccountName $u -UserPrincipalName "$u@bxwin.test" -AccountPassword $p -Enabled $true -PasswordNeverExpires $true; "made: $u" }
E
    } > "$F"; ps_secret "$N" "$F" ;;
member) case $2 in
    up) member_up; echo "the member is up: $(in_pc getent hosts bxwin.test | head -1)" ;;
    join) member_up; in_pc sh -c 'cat > /root/.pw; chmod 600 /root/.pw' < $D/pw/bxwin1
        in_pc env KRB5CCNAME=FILE:/root/admin.cc sh -c 'kinit administrator@BXWIN.TEST < /root/.pw >/dev/null; s=$?; rm -f /root/.pw; [ $s = 0 ] || { echo "no ticket"; exit 1; }; net ads join --use-kerberos=required --no-dns-updates 2>&1 | tail -2; net ads keytab create --use-kerberos=required >/dev/null 2>&1; kdestroy; net ads testjoin' ;;
    down) ! malive || kill -KILL "$(awk '{print $4}' /proc/$(mpid)/stat)" "$(mpid)" 2>/dev/null; rm -f $D/pc.pid; echo down ;;
    sh) shift 2; in_pc "$@" ;;
    esac ;;
install)
    N=$2; IP=$(addr "$N"); [ ! -e "$D/$N.qcow2" ] || { echo "there is a disk: $D/$N.qcow2"; exit 1; }
    [ -s $D/key ] || ssh-keygen -q -t ed25519 -N '' -C bxwin -f $D/key
    [ -s "$D/pw/$N" ] || printf 'Bx7-%s\n' "$(head -c 24 /dev/urandom | base64 | tr -d '/+=' | cut -c1-24)" > "$D/pw/$N"
    C=$(mktemp -d); trap 'rm -rf "$C"' EXIT
    python3 -I - "$N" "$D/pw/$N" "$C/autounattend.xml" <<'E'
import sys
name, pw = sys.argv[1], open(sys.argv[2]).read().strip()
def c(which, inner): return ('<component name="Microsoft-Windows-%s" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">%s</component>' % (which, inner))
secret = '<Value>%s</Value><PlainText>true</PlainText>' % pw
open(sys.argv[3], 'w').write('<?xml version="1.0" encoding="utf-8"?><unattend xmlns="urn:schemas-microsoft-com:unattend" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State">'
 '<settings pass="windowsPE">' + c('International-Core-WinPE', '<SetupUILanguage><UILanguage>en-US</UILanguage></SetupUILanguage><InputLocale>en-US</InputLocale><SystemLocale>en-US</SystemLocale><UILanguage>en-US</UILanguage><UserLocale>en-US</UserLocale>')
 + c('Setup', '<DiskConfiguration><Disk wcm:action="add"><DiskID>0</DiskID><WillWipeDisk>true</WillWipeDisk><CreatePartitions><CreatePartition wcm:action="add"><Order>1</Order><Type>Primary</Type><Extend>true</Extend></CreatePartition></CreatePartitions>'
   '<ModifyPartitions><ModifyPartition wcm:action="add"><Order>1</Order><PartitionID>1</PartitionID><Format>NTFS</Format><Letter>C</Letter><Active>true</Active></ModifyPartition></ModifyPartitions></Disk></DiskConfiguration>'
   '<ImageInstall><OSImage><InstallFrom><MetaData wcm:action="add"><Key>/IMAGE/INDEX</Key><Value>1</Value></MetaData></InstallFrom><InstallTo><DiskID>0</DiskID><PartitionID>1</PartitionID></InstallTo></OSImage></ImageInstall>'
   '<UserData><AcceptEula>true</AcceptEula><FullName>lab</FullName><Organization>lab</Organization></UserData><DynamicUpdate><Enable>false</Enable></DynamicUpdate>') + '</settings>'
 '<settings pass="specialize">' + c('Shell-Setup', '<ComputerName>%s</ComputerName><TimeZone>UTC</TimeZone>' % name.upper()) + '</settings>'
 '<settings pass="oobeSystem">' + c('Shell-Setup', '<OOBE><HideEULAPage>true</HideEULAPage><ProtectYourPC>3</ProtectYourPC></OOBE><UserAccounts><AdministratorPassword>%s</AdministratorPassword></UserAccounts>'
   '<AutoLogon><Enabled>true</Enabled><Username>Administrator</Username><LogonCount>1</LogonCount><Password>%s</Password></AutoLogon>'
   '<FirstLogonCommands><SynchronousCommand wcm:action="add"><Order>1</Order><CommandLine>cmd /c for %%d in (D E F G) do if exist %%d:\\bxfirst.ps1 powershell -NoProfile -ExecutionPolicy Bypass -File %%d:\\bxfirst.ps1</CommandLine></SynchronousCommand></FirstLogonCommands>' % (secret, secret)) + '</settings></unattend>')
E
    cat > "$C/bxfirst.ps1" <<E
\$key = '$(cat $D/key.pub)'; \$ip = '$IP'
E
    cat >> "$C/bxfirst.ps1" <<'E'
# the address, the clock (the machine's is UTC), ssh with our key, nothing that calls home
$if = (Get-NetAdapter | Select-Object -First 1).ifIndex
Set-NetIPInterface -InterfaceIndex $if -Dhcp Disabled
New-NetIPAddress -InterfaceIndex $if -IPAddress $ip -PrefixLength 24 | Out-Null
reg add HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation /v RealTimeIsUniversal /t REG_DWORD /d 1 /f
reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\DataCollection /v AllowTelemetry /t REG_DWORD /d 0 /f
Set-Service wuauserv -StartupType Disabled
New-Item -ItemType Directory -Force C:\ProgramData\ssh, C:\bx | Out-Null
Set-Content -Encoding ascii C:\ProgramData\ssh\administrators_authorized_keys $key
icacls C:\ProgramData\ssh\administrators_authorized_keys /inheritance:r /grant 'Administrators:F' /grant 'SYSTEM:F'
New-Item -Path HKLM:\SOFTWARE\OpenSSH -Force | Out-Null
New-ItemProperty -Path HKLM:\SOFTWARE\OpenSSH -Name DefaultShell -Value C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -PropertyType String -Force | Out-Null
Set-Service sshd -StartupType Automatic; Start-Service sshd
New-NetFirewallRule -Name bxssh -DisplayName bxssh -Direction Inbound -Protocol TCP -LocalPort 22 -Action Allow -Profile Any | Out-Null
New-NetFirewallRule -Name bxping -DisplayName bxping -Direction Inbound -Protocol ICMPv4 -IcmpType 8 -Action Allow -Profile Any | Out-Null
Stop-Computer -Force
E
    sed -i 's/$/\r/' "$C/bxfirst.ps1"; xorriso -as mkisofs -quiet -J -r -V BXCFG -o "$D/$N-cfg.iso" "$C" 2>/dev/null
    qemu-img create -q -f qcow2 "$D/$N.qcow2" 40G
    run "$N" -boot order=cd -drive file="$ISO",if=none,id=c0,media=cdrom,readonly=on -device ide-cd,drive=c0,bus=ide.1 -drive file="$D/$N-cfg.iso",if=none,id=c1,media=cdrom,readonly=on -device ide-cd,drive=c1,bus=ide.2 || exit 1
    T=$(date +%s); wait_off "$N" 720 || { echo "not finished after an hour"; exit 1; }
    rm -f "$D/$N-cfg.iso"          # (it held the password)
    qemu-img snapshot -c installed "$D/$N.qcow2"; echo "installed in $((($(date +%s) - T) / 60)) min; the disk uses $(du -h "$D/$N.qcow2" | cut -f1)" ;;
start) run "$2" && wait_up "$2" && echo "$2 answers" || { echo "$2 does not answer"; exit 1; } ;;
stop) alive "$2" || { echo "$2 is off"; exit 0; }; ip netns exec $NS ssh $SSH "administrator@$(addr "$2")" "Stop-Computer -Force" >/dev/null 2>&1 || monitor "$2" system_powerdown; wait_off "$2" 60 && echo "$2 is off" || { echo "$2 does not stop"; exit 1; } ;;
state) for n in bxwin1 bxwin2 bxwin3; do [ ! -e "$D/$n.qcow2" ] || echo "$n: $(alive $n && echo on || echo off), snapshots: $(qemu-img snapshot -U -l "$D/$n.qcow2" 2>/dev/null | awk 'NR > 2 { print $2 }' | tr '\n' ' ')"; done ;;
ps) N=$2; F=$3; shift 3; B=$(basename "$F"); ip netns exec $NS scp -q $SSH "$F" "administrator@$(addr "$N"):C:/bx/$B" && ip netns exec $NS ssh $SSH "administrator@$(addr "$N")" "powershell -NoProfile -ExecutionPolicy Bypass -File C:\\bx\\$B $*" ;;
snap) ! alive "$2" || { echo "stop it first"; exit 1; }; qemu-img snapshot -c "$3" "$D/$2.qcow2" ;;
back) ! alive "$2" || { echo "stop it first"; exit 1; }; qemu-img snapshot -a "$3" "$D/$2.qcow2" ;;
shot) monitor "$2" "screendump $D/shot.ppm"; python3 -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2])' $D/shot.ppm "$3" ;;
wait) wait_up "$2" "${3:-120}" && echo "$2 answers" ;;
ns) shift; net; ip netns exec $NS "$@" ;;
*) sed -n '10,17p' "$0"; exit 2 ;;
esac
