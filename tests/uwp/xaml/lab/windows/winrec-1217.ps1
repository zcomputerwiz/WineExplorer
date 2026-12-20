# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
<#
Windows recordings of the XAML probe's sessions in a Windows lab VM, over either transport:
  -Transport VirtualBox  VBoxManage: the shared folder (host D:\WSL\cw10b-xfer, guest \\vboxsvr\xfer), the guest
                         script started by typing into the Run box (scancodes), screenshots with screenshotpng
  -Transport HyperV      PowerShell Direct (Invoke-Command/New-PSSession -VMName with the lab credential) to copy files
                         in and out; the guest script started in the lab user's interactive session by a scheduled task
                         (a PowerShell Direct session has no desktop); host screenshots from
                         Msvm_VirtualSystemManagementService.GetVirtualSystemThumbnailImage; Msvm_Keyboard only for the
                         key that wakes the screen
The probe's own input (keys, wheel) is sent inside the VM by the guest script (winrec-guest.ps1).

A recording counts only when the guest's output starts with this run's nonce, the SHA-256 of the guest script and of
the package the host copied in, and an installed package of the probe version under test; otherwise "RUN INVALID:
<reason>" goes at the top of the output file and the script exits 1. When the guest's progress file stops growing for
60 s (its clock stopped), the run is aborted, the VM powered off and, with -Snapshot, restored.

The lab password is read from -PwFile into a credential and never printed. Snapshots and checkpoints are only restored
while the VM is off; none are taken. The VM is left powered off.
usage: winrec-1217.ps1 -Transport HyperV -VmName Win10-B -Tag big3 [-Sessions a,b] [-Snapshot NAME] [-DryRun]
#>
param(
    [Parameter(Mandatory)][ValidateSet('VirtualBox', 'HyperV')][string]$Transport,
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_-]+$')][string]$VmName,
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9-]+$')][string]$Tag,
    [string[]]$Sessions = @('biglistheld1000', 'biglistwheel1000', 'biglistmove1000', 'biglistdel1000'),
    [ValidatePattern('^1\.0\.[0-9]+\.0$')][string]$Probe = '1.0.76.0',
    # VirtualBox: a snapshot; Hyper-V: a checkpoint. Restored before the run and after an abort; none when empty.
    [ValidatePattern('^[A-Za-z0-9_-]*$')][string]$Snapshot = '',
    [int]$Cpus = 4,
    [string]$User = 'lab',
    [string]$PwFile = 'C:\Users\Owner\msisamples\lab-win10.pw',
    [string]$VBoxShare = 'D:\WSL\cw10b-xfer',
    [string]$GuestDir = 'C:\Users\lab\winrec',
    [int]$BootSeconds = 240,
    # yes: the guest script parks the pointer in the screen's top right corner before each session (winrec-guest.ps1)
    [ValidateSet('yes', 'no')][string]$Park = 'yes',
    # where the guest's wheel session leaves the pointer (winrec-guest.ps1 -WheelPark)
    [ValidateSet('topright', 'bottomright')][string]$WheelPark = 'topright',
    # yes: the guest presses Shift before each session, so a session never starts right after mouse input
    [ValidateSet('yes', 'no')][string]$KeyFirst = 'yes',
    # Host: Shift from the host (Msvm_Keyboard, VBoxManage) to wake the screen before the guest script starts; None: no key
    [ValidateSet('Host', 'None')][string]$Wake = 'Host',
    # Hyper-V without Hyper-V rights in this shell's token: run this script whole inside a job of the broker task
    # (BrokerTask runs BrokerDir\job.ps1 once when started and writes job.out and job.done "rc=N"); one job at a time,
    # held by BrokerDir\busy.lock
    [switch]$ViaBroker,
    [string]$BrokerDir = 'D:\WSL\hyperv\broker',
    [ValidatePattern('^[A-Za-z0-9_-]+$')][string]$BrokerTask = 'WexHyperVBroker',
    [int]$BrokerTimeout = 2400,
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$i = 'D:\WSL\g4b2-xfer\items'
$vb = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
$pk = "D:\DeepThought\wt-titlebar\tests\uwp\xaml\cx-probe\build\package\XamlProbe_${Probe}_x64_Test\XamlProbe_${Probe}_x64.msix"
$guestScript = Join-Path $PSScriptRoot 'winrec-guest.ps1'
$outFile = Join-Path $i "win10-$Tag.txt"
$picDir = Join-Path $i "win10-$Tag-pics"
$nonce = [guid]::NewGuid().ToString('N')
$sessionList = ($Sessions | ForEach-Object { $_ -split ',' } | Where-Object { $_ }) -join ','
if ($sessionList -notmatch '^[A-Za-z0-9,]+$') { throw "session names are letters and digits: $sessionList" }
if (Test-Path -LiteralPath $outFile) { throw "$outFile exists: give the recording a new -Tag" }
foreach ($f in $pk, $guestScript, $PwFile) { if (-not (Test-Path -LiteralPath $f)) { throw "missing $f" } }
$hostMsix = (Get-FileHash -LiteralPath $pk -Algorithm SHA256).Hash.ToLowerInvariant()
$hostScript = (Get-FileHash -LiteralPath $guestScript -Algorithm SHA256).Hash.ToLowerInvariant()
$gdir = if ($Transport -eq 'VirtualBox') { '\\vboxsvr\xfer' } else { $GuestDir }

function Say([string]$m) { "$(Get-Date -f HH:mm:ss) $m" }
function Get-Load { (Get-CimInstance Win32_Processor | Measure-Object LoadPercentage -Average).Average }
function Get-LabCredential {
    $pw = ConvertTo-SecureString ([IO.File]::ReadAllText($PwFile).Trim()) -AsPlainText -Force
    New-Object Management.Automation.PSCredential($User, $pw)
}
function Invoke-VBox { & { $ErrorActionPreference = 'Continue'; & $vb @args 2>&1 } @args }
function Get-HvSystem { Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_ComputerSystem -Filter "ElementName='$VmName'" }

# ---- transport: state, restore, start, stop
function Get-VmState {
    if ($Transport -eq 'VirtualBox') {
        $s = Invoke-VBox showvminfo $VmName --machinereadable | Select-String '^VMState="?([a-z]+)'
        if ($s) { $s.Matches[0].Groups[1].Value } else { 'unknown' }
    } else { "$((Get-VM -Name $VmName).State)".ToLowerInvariant() }
}
function Test-VmOff { (Get-VmState) -match '^(poweroff|saved|aborted|off)$' }
function Restore-LabSnapshot {
    if (-not $Snapshot) { return }
    if (-not (Test-VmOff)) { throw "restore of $Snapshot refused: $VmName is not off" }
    if ($Transport -eq 'VirtualBox') { Invoke-VBox snapshot $VmName restore $Snapshot | Select-Object -Last 1 }
    else { Hyper-V\Restore-VMSnapshot -VMName $VmName -Name $Snapshot -Confirm:$false; Say "checkpoint $Snapshot restored" }
}
function Set-VmCpus {
    if ($Transport -eq 'VirtualBox') {
        $c = (Invoke-VBox showvminfo $VmName --machinereadable | Select-String '^cpus=(\d+)').Matches[0].Groups[1].Value
        if ($c -ne "$Cpus") { Invoke-VBox modifyvm $VmName --cpus $Cpus | Out-Host; Say "vCPUs $c set to $Cpus" } else { Say "vCPUs $Cpus" }
    } else {
        $c = (Get-VMProcessor -VMName $VmName).Count
        if ($c -ne $Cpus) { Set-VMProcessor -VMName $VmName -Count $Cpus; Say "vCPUs $c set to $Cpus" } else { Say "vCPUs $Cpus" }
    }
}
function Start-LabVm {
    if ($Transport -eq 'VirtualBox') { Invoke-VBox startvm $VmName --type headless | Select-Object -Last 1 }
    else { Start-VM -Name $VmName; Say "$VmName started" }
}
function Stop-LabVm {
    if ($Transport -eq 'VirtualBox') {
        Invoke-VBox guestcontrol $VmName run --username $User --passwordfile $PwFile --exe 'C:\Windows\System32\shutdown.exe' -- shutdown /s /t 0 | Out-Null
        for ($k = 0; $k -lt 24 -and -not (Test-VmOff); $k++) { Start-Sleep 5 }
        if (-not (Test-VmOff)) { Invoke-VBox controlvm $VmName poweroff | Out-Null; Start-Sleep 5 }
    } else {
        Stop-VM -Name $VmName -Force -ErrorAction SilentlyContinue
        if (-not (Test-VmOff)) { Stop-VM -Name $VmName -TurnOff -Force; Start-Sleep 3 }
    }
    Say "$VmName $(Get-VmState)"
}

# ---- transport: files in and out
$script:hv = $null
function Get-HvSession {
    if (-not $script:hv -or $script:hv.State -ne 'Opened') { $script:hv = New-PSSession -VMName $VmName -Credential (Get-LabCredential) }
    $script:hv
}
function Copy-ToVm([string]$Local, [string]$Name) {
    if ($Transport -eq 'VirtualBox') { Copy-Item -LiteralPath $Local -Destination (Join-Path $VBoxShare $Name) -Force }
    else { Copy-Item -LiteralPath $Local -Destination "$GuestDir\$Name" -ToSession (Get-HvSession) -Force }
}
function Copy-FromVm([string]$Name, [string]$Local) {
    # $false when the guest has no such file
    if ($Transport -eq 'VirtualBox') {
        $p = Join-Path $VBoxShare $Name; if (-not (Test-Path -LiteralPath $p)) { return $false }
        Copy-Item -LiteralPath $p -Destination $Local -Force; return $true
    }
    $s = Get-HvSession
    if (-not (Invoke-Command -Session $s { param($p) Test-Path -LiteralPath $p } -ArgumentList "$GuestDir\$Name")) { return $false }
    Copy-Item -Path "$GuestDir\$Name" -Destination $Local -FromSession $s -Force; $true
}
function Get-VmFileLength([string]$Name) {
    if ($Transport -eq 'VirtualBox') { $p = Join-Path $VBoxShare $Name; if (Test-Path -LiteralPath $p) { (Get-Item -LiteralPath $p).Length } else { 0 } }
    else { Invoke-Command -Session (Get-HvSession) { param($p) if (Test-Path -LiteralPath $p) { (Get-Item -LiteralPath $p).Length } else { 0 } } -ArgumentList "$GuestDir\$Name" }
}
function Get-VmShots([string]$To) {
    New-Item -ItemType Directory -Force $To | Out-Null
    if ($Transport -eq 'VirtualBox') { Copy-Item (Join-Path $VBoxShare 'shot-*.png') $To -ErrorAction SilentlyContinue; return }
    $s = Get-HvSession
    foreach ($n in (Invoke-Command -Session $s { param($d) Get-ChildItem -LiteralPath $d -Filter 'shot-*.png' | ForEach-Object Name } -ArgumentList $GuestDir)) {
        Copy-Item -Path "$GuestDir\$n" -Destination $To -FromSession $s -Force
    }
}
function Clear-VmDir {
    if ($Transport -eq 'VirtualBox') {
        Get-ChildItem -LiteralPath $VBoxShare -File | Where-Object Name -match '^(rec-.*\.txt|shot-.*\.png|probe\.msix|winrec-guest\.ps1)$' | Remove-Item -Force
    } else {
        Invoke-Command -Session (Get-HvSession) { param($d) New-Item -ItemType Directory -Force $d | Out-Null; Get-ChildItem -LiteralPath $d -File | Remove-Item -Force } -ArgumentList $GuestDir
    }
}

# ---- transport: the screen, a key, the guest script on the desktop
function Save-HostShot([string]$Png) {
    if ($Transport -eq 'VirtualBox') { Invoke-VBox controlvm $VmName screenshotpng $Png | Out-Null; return }
    $ns = 'root\virtualization\v2'; $cs = Get-HvSystem
    $head = Get-CimAssociatedInstance -InputObject $cs -ResultClassName Msvm_VideoHead | Select-Object -First 1
    $w = [int]$head.CurrentHorizontalResolution; $h = [int]$head.CurrentVerticalResolution
    $sd = Get-CimAssociatedInstance -InputObject $cs -ResultClassName Msvm_VirtualSystemSettingData | Where-Object VirtualSystemType -eq 'Microsoft:Hyper-V:System:Realized' | Select-Object -First 1
    $svc = Get-CimInstance -Namespace $ns -ClassName Msvm_VirtualSystemManagementService
    $r = Invoke-CimMethod -InputObject $svc -MethodName GetVirtualSystemThumbnailImage -Arguments @{ TargetSystem = $sd; WidthPixels = [uint16]$w; HeightPixels = [uint16]$h }
    if ($r.ReturnValue -ne 0 -or -not $r.ImageData) { Say "no thumbnail (return $($r.ReturnValue))"; return }
    Add-Type -AssemblyName System.Drawing
    # RGB565, one row after the other
    $bmp = New-Object Drawing.Bitmap $w, $h, ([Drawing.Imaging.PixelFormat]::Format16bppRgb565)
    $lock = $bmp.LockBits((New-Object Drawing.Rectangle 0, 0, $w, $h), [Drawing.Imaging.ImageLockMode]::WriteOnly, $bmp.PixelFormat)
    for ($y = 0; $y -lt $h; $y++) { [Runtime.InteropServices.Marshal]::Copy([byte[]]$r.ImageData, $y * $w * 2, [IntPtr]($lock.Scan0.ToInt64() + $y * $lock.Stride), $w * 2) }
    $bmp.UnlockBits($lock); $bmp.Save($Png, [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
function Send-WakeKey {
    # Shift, to wake the screen before the guest script starts
    if ($Transport -eq 'VirtualBox') { Invoke-VBox controlvm $VmName keyboardputscancode 2a aa | Out-Null; return }
    $kb = Get-CimAssociatedInstance -InputObject (Get-HvSystem) -ResultClassName Msvm_Keyboard | Select-Object -First 1
    [void](Invoke-CimMethod -InputObject $kb -MethodName PressKey -Arguments @{ keyCode = [uint32]0x10 })
}
function Wait-VmReady {
    if ($Transport -eq 'VirtualBox') { Start-Sleep $BootSeconds; return $true }
    for ($t = 0; $t -lt $BootSeconds; $t += 10) {
        try {
            $s = Get-HvSession
            # the lab user's desktop: explorer.exe in an interactive session (autologon)
            if (Invoke-Command -Session $s { @(Get-Process explorer -ErrorAction SilentlyContinue | Where-Object SessionId -gt 0).Count -gt 0 }) { return $true }
        } catch { $script:hv = $null }
        Start-Sleep 10
    }
    $false
}
function Start-GuestScript([int]$Try) {
    $argsLine = "-NoProfile -WindowStyle Minimized -ExecutionPolicy Bypass -File $gdir\winrec-guest.ps1 -Dir $gdir -Nonce $nonce -Sessions $sessionList -Park $Park -WheelPark $WheelPark -KeyFirst $KeyFirst"
    if ($Transport -eq 'VirtualBox') {
        # Win+R, the command line, Enter (the VM's keyboard; injection inside the VM only)
        Invoke-VBox controlvm $VmName keyboardputscancode e0 5b 13 93 e0 db | Out-Null; Start-Sleep 2
        Invoke-VBox controlvm $VmName keyboardputstring "powershell $argsLine" | Out-Null; Start-Sleep 1
        Invoke-VBox controlvm $VmName keyboardputscancode 1c 9c | Out-Null; Start-Sleep 3
        Save-HostShot (Join-Path $picDir "host-try$Try.png")
        return
    }
    # a task in the lab user's interactive session; removed by Remove-GuestTask
    Invoke-Command -Session (Get-HvSession) {
        param($u, $a)
        $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $a
        $pr = New-ScheduledTaskPrincipal -UserId $u -LogonType Interactive
        Register-ScheduledTask -TaskName 'WexWinRec' -Action $act -Principal $pr -Force | Out-Null
        Start-ScheduledTask -TaskName 'WexWinRec'
    } -ArgumentList $User, $argsLine
    Save-HostShot (Join-Path $picDir "host-try$Try.png")
}
function Stop-GuestTry {
    if ($Transport -eq 'VirtualBox') { Invoke-VBox controlvm $VmName keyboardputscancode 01 81 | Out-Null; Start-Sleep 5 }
}
function Remove-GuestTask {
    if ($Transport -eq 'HyperV' -and $script:hv) {
        try { Invoke-Command -Session $script:hv { Unregister-ScheduledTask -TaskName 'WexWinRec' -Confirm:$false -ErrorAction SilentlyContinue } } catch { }
    }
}

# ---- through the broker: this script again, whole, in the broker's job; its output in items\winrec-TAG.log
if ($ViaBroker) {
    if ($Transport -ne 'HyperV') { throw '-ViaBroker is for -Transport HyperV' }
    $log = Join-Path $i "winrec-$Tag.log"
    $call = "& '$PSCommandPath' -Transport HyperV -VmName '$VmName' -Tag '$Tag' -Sessions '$sessionList' -Probe '$Probe' -Cpus $Cpus -User '$User' -PwFile '$PwFile' -GuestDir '$GuestDir' -BootSeconds $BootSeconds -Park $Park -WheelPark $WheelPark -KeyFirst $KeyFirst -Wake $Wake"
    if ($Snapshot) { $call += " -Snapshot '$Snapshot'" }
    foreach ($v in $PSCommandPath, $User, $PwFile, $GuestDir) { if ($v -match "'") { throw "a quote in $v" } }
    $job = "# winrec-1217.ps1 -ViaBroker, $(Get-Date -f s), tag $Tag`n`$ErrorActionPreference = 'Continue'`n$call *> '$log'`nexit `$LASTEXITCODE`n"
    if ($DryRun) { Say "dry run: the broker job would be:"; $job; exit 0 }
    $lock = Join-Path $BrokerDir 'busy.lock'
    try { $fs = [IO.File]::Open($lock, 'CreateNew', 'Write') } catch { Say "the broker is busy (${lock}: $(Get-Content -LiteralPath $lock -ErrorAction SilentlyContinue)); not started"; exit 1 }
    $b = [Text.Encoding]::UTF8.GetBytes("winrec-1217.ps1 tag $Tag, $(Get-Date -f s)"); $fs.Write($b, 0, $b.Length); $fs.Dispose()
    try {
        foreach ($f in 'job.out', 'job.done') { $p = Join-Path $BrokerDir $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
        [IO.File]::WriteAllText((Join-Path $BrokerDir 'job.ps1'), $job)
        Start-ScheduledTask -TaskName $BrokerTask
        Say "broker job started ($BrokerTask), log $log"
        $done = Join-Path $BrokerDir 'job.done'
        for ($t = 0; $t -lt $BrokerTimeout -and -not (Test-Path -LiteralPath $done); $t += 10) { Start-Sleep 10 }
        if (-not (Test-Path -LiteralPath $done)) { Say "RUN INVALID: the broker job did not finish in $BrokerTimeout s (the VM may still be running; see $log)"; exit 1 }
        $rc = (Get-Content -LiteralPath $done -Raw).Trim(); Say "broker $rc"
        Get-Content -LiteralPath (Join-Path $BrokerDir 'job.out') -ErrorAction SilentlyContinue | Select-Object -Last 5
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log }
        if ($rc -ne 'rc=0') { exit 1 }
        exit 0
    } finally { Remove-Item -LiteralPath $lock -Force -ErrorAction SilentlyContinue }
}

# ---- the run
Say "$Transport $VmName, probe $Probe, sessions $sessionList, nonce $nonce"
Say "host msix $hostMsix, guest script $hostScript"
if ($DryRun) { Say "dry run: $VmName not touched; output would go to $outFile"; exit 0 }
if ($Transport -eq 'HyperV') { Import-Module Hyper-V -ErrorAction Stop }
if (-not (Test-VmOff)) { Say "$VmName is $(Get-VmState): in use, not touched"; exit 0 }
New-Item -ItemType Directory -Force $picDir | Out-Null
Restore-LabSnapshot
Set-VmCpus
Say "host load $(Get-Load)%"
Start-LabVm
$result = $null; $why = $null
try {
    if (-not (Wait-VmReady)) { $why = "$VmName did not reach the lab user's desktop in $BootSeconds s"; throw $why }
    Clear-VmDir
    Copy-ToVm $pk 'probe.msix'; Copy-ToVm $guestScript 'winrec-guest.ps1'
    if ($Wake -eq 'Host') { Send-WakeKey; Start-Sleep 3 }
    $started = $false
    for ($try = 1; $try -le 4 -and -not $started; $try++) {
        Start-GuestScript $try
        for ($k = 0; $k -lt 15 -and -not $started; $k++) { Start-Sleep 3; $started = (Get-VmFileLength 'rec-progress.txt') -gt 0 }
        if ($started) { Say "started at try $try" } else { Stop-GuestTry }
    }
    if (-not $started) { $why = 'the guest script did not start'; throw $why }
    # the guest appends to rec-progress.txt each second: 60 s without growth means its clock stopped
    $seen = 0; $still = 0; $done = $false
    for ($k = 0; $k -lt 200; $k++) {
        Start-Sleep 5
        if ((Get-VmFileLength 'rec-out.txt') -gt 0) { $done = $true; break }
        $len = Get-VmFileLength 'rec-progress.txt'
        if ($len -ne $seen) { $seen = $len; $still = 0 } else { $still += 5 }
        if ($still -ge 60) { $why = "no guest progress for 60 s (clock stopped?), host load $(Get-Load)%"; break }
    }
    if (-not $done -and -not $why) { $why = 'no result in 1000 s' }
    Start-Sleep 2
    [void](Copy-FromVm 'rec-progress.txt' (Join-Path $picDir 'rec-progress.txt'))
    if ($done) { [void](Copy-FromVm 'rec-out.txt' $outFile) } else { [void](Copy-FromVm 'rec-part.txt' (Join-Path $picDir 'rec-part.txt')) }
    Get-VmShots $picDir
} catch {
    if (-not $why) { $why = "the run failed: $($_.Exception.Message)" }
} finally {
    if ($why) { try { Save-HostShot (Join-Path $picDir 'host-stalled.png') } catch { Say "no host picture: $($_.Exception.Message)" } }
    Remove-GuestTask
    if ($script:hv) { Remove-PSSession $script:hv -ErrorAction SilentlyContinue; $script:hv = $null }
    Stop-LabVm
    if ($why -and $Snapshot) { Restore-LabSnapshot }
}

# ---- does it count
$lines = if (Test-Path -LiteralPath $outFile) { @(Get-Content -LiteralPath $outFile) } else { @() }
function Get-Field([string]$Pattern) { $l = $lines | Where-Object { $_ -match $Pattern } | Select-Object -First 1; if ($l) { ($l -split '\s+')[-1] } }
if (-not $why) {
    if ((Get-Field '^run nonce ') -ne $nonce) { $why = "the output is not this run's (nonce $(Get-Field '^run nonce '), this run's $nonce)" }
    elseif ((Get-Field '^guest script sha256 ') -ne $hostScript) { $why = "the guest ran another winrec-guest.ps1 ($(Get-Field '^guest script sha256 '), the host's $hostScript)" }
    elseif ((Get-Field '^guest msix sha256 ') -ne $hostMsix) { $why = "the guest installed another package ($(Get-Field '^guest msix sha256 '), the host's $hostMsix)" }
    elseif ((Get-Field '^guest package ') -notmatch "_$([regex]::Escape($Probe))_") { $why = "the installed probe is $(Get-Field '^guest package '), not $Probe" }
}
if ($why) {
    $msg = "RUN INVALID: $why"
    [IO.File]::WriteAllText($outFile, $msg + "`n" + (($lines -join "`n") + "`n"))
    $msg; exit 1
}
"run ok nonce $nonce, probe $Probe, msix $hostMsix"
$lines | Where-Object { $_ -notmatch '^mem' }
"pictures: $(@(Get-ChildItem -LiteralPath $picDir -Filter 'shot-*.png').Count)"
exit 0
