# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# B229 N2 probe: does Windows refuse DeploymentOptions.DevelopmentMode with E_INVALIDARG only in
# PackageManager.AddPackageAsync, or in the other install entry points too?
# Black box: WinRT calls only, with a Uri that does not exist, so nothing installs.
# Run as: powershell.exe -NoProfile -File n2probe.ps1 [out.tsv]   (64-bit)
#         %SystemRoot%\SysWOW64\WindowsPowerShell\v1.0\powershell.exe -NoProfile -File n2probe.ps1 [out.tsv]   (32-bit)
param([string]$Out = '')
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
[void][Windows.Management.Deployment.PackageManager,Windows.Management.Deployment,ContentType=WindowsRuntime]
[void][Windows.Management.Deployment.DeploymentResult,Windows.Management.Deployment,ContentType=WindowsRuntime]
[void][Windows.Management.Deployment.DeploymentProgress,Windows.Management.Deployment,ContentType=WindowsRuntime]
$haveOptions = $true
try { [void][Windows.Management.Deployment.AddPackageOptions,Windows.Management.Deployment,ContentType=WindowsRuntime] } catch { $haveOptions = $false }
$haveStageOptions = $true; $haveRegisterOptions = $true
try { [void][Windows.Management.Deployment.StagePackageOptions,Windows.Management.Deployment,ContentType=WindowsRuntime] } catch { $haveStageOptions = $false }
try { [void][Windows.Management.Deployment.RegisterPackageOptions,Windows.Management.Deployment,ContentType=WindowsRuntime] } catch { $haveRegisterOptions = $false }
$pm = New-Object Windows.Management.Deployment.PackageManager
$bits = if ([IntPtr]::Size -eq 8) { 64 } else { 32 }
$empty = [Uri[]]@()
$noStrings = [string[]]@()
$none = [Windows.Management.Deployment.DeploymentOptions]::None
$dev = [Windows.Management.Deployment.DeploymentOptions]::DevelopmentMode
$uris = @{ appx = [Uri]'file:///C:/wex-n2-nonexistent/bogus.appx'; manifest = [Uri]'file:///C:/wex-n2-nonexistent/AppxManifest.xml' }
$volume = $null
try { $volume = $pm.GetDefaultPackageVolume() } catch { }

# AsTask<DeploymentResult, DeploymentProgress> for IAsyncOperationWithProgress
$asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.IsGenericMethod -and
    $_.GetGenericArguments().Count -eq 2 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperationWithProgress`2' } | Select-Object -First 1
$asTask = $asTask.MakeGenericMethod([Windows.Management.Deployment.DeploymentResult], [Windows.Management.Deployment.DeploymentProgress])

function Hex($v) { '0x{0:X8}' -f ([int]$v) }
function Describe-Exception($ex) {
    $inner = $ex
    while ($inner.InnerException) { $inner = $inner.InnerException }
    return ('{0} {1}' -f (Hex $inner.HResult), ($inner.Message -replace '[\t\r\n]+', ' ').Trim())
}
function Probe($name, $uriName, $optName, [scriptblock]$call) {
    $r = ''
    try {
        $op = & $call
        $task = $asTask.Invoke($null, @(, $op))
        if (-not $task.Wait(60000)) { $r = 'returned op, no completion in 60 s' }
        elseif ($task.IsFaulted) { $r = 'op failed ' + (Describe-Exception $task.Exception) }
        else {
            $res = $task.Result
            $r = 'op ok, extended ' + (Hex $res.ExtendedErrorCode.HResult) + ' ' + (([string]$res.ErrorText) -replace '[\t\r\n]+', ' ').Trim()
        }
    } catch {
        $r = 'threw ' + (Describe-Exception $_.Exception)
    }
    "{0}`t{1}`t{2}`t{3}`t{4}" -f $bits, $name, $uriName, $optName, $r
}

$rows = New-Object System.Collections.Generic.List[string]
$rows.Add("bits`tcall`turi`toptions`tresult")
foreach ($uriName in 'appx', 'manifest') {
    $u = $uris[$uriName]
    foreach ($optName in 'None', 'DevelopmentMode') {
        $o = if ($optName -eq 'None') { $none } else { $dev }
        $rows.Add((Probe 'AddPackageAsync' $uriName $optName { $pm.AddPackageAsync($u, $empty, $o) }))
        $rows.Add((Probe 'RegisterPackageAsync' $uriName $optName { $pm.RegisterPackageAsync($u, $empty, $o) }))
        $rows.Add((Probe 'StagePackageAsync' $uriName $optName { $pm.StagePackageAsync($u, $empty, $o) }))
        $rows.Add((Probe 'UpdatePackageAsync' $uriName $optName { $pm.UpdatePackageAsync($u, $empty, $o) }))
        if ($volume) {
            # "AddPackageToVolumeAsync" / "StagePackageToVolumeAsync" are the AddPackageAsync / StagePackageAsync overloads that take a volume
            $rows.Add((Probe 'AddPackageAsync(volume)' $uriName $optName { $pm.AddPackageAsync($u, $empty, $o, $volume) }))
            $rows.Add((Probe 'StagePackageAsync(volume)' $uriName $optName { $pm.StagePackageAsync($u, $empty, $o, $volume) }))
            $rows.Add((Probe 'AddPackageAsync(7 args)' $uriName $optName { $pm.AddPackageAsync($u, $empty, $o, $volume, $noStrings, $empty, $empty) }))
            $rows.Add((Probe 'StagePackageAsync(7 args)' $uriName $optName { $pm.StagePackageAsync($u, $empty, $o, $volume, $noStrings, $empty, $empty) }))
            $rows.Add((Probe 'RequestAddPackageAsync' $uriName $optName { $pm.RequestAddPackageAsync($u, $empty, $o, $volume, $noStrings, $empty) }))
        } else {
            $rows.Add("$bits`tvolume-calls`t$uriName`t$optName`tskipped: no default volume")
        }
        $rows.Add((Probe 'RequestAddPackageAsync(null volume)' $uriName $optName { $pm.RequestAddPackageAsync($u, $empty, $o, $null, $noStrings, $empty) }))
        if ($haveOptions) {
            $opts = New-Object Windows.Management.Deployment.AddPackageOptions
            $opts.DeveloperMode = ($optName -eq 'DevelopmentMode')
            $rows.Add((Probe 'AddPackageByUriAsync' $uriName ('DeveloperMode=' + $opts.DeveloperMode) { $pm.AddPackageByUriAsync($u, $opts) }))
        }
        if ($haveStageOptions) {
            $sopts = New-Object Windows.Management.Deployment.StagePackageOptions
            $sopts.DeveloperMode = ($optName -eq 'DevelopmentMode')
            $rows.Add((Probe 'StagePackageByUriAsync' $uriName ('DeveloperMode=' + $sopts.DeveloperMode) { $pm.StagePackageByUriAsync($u, $sopts) }))
        }
        if ($haveRegisterOptions) {
            $ropts = New-Object Windows.Management.Deployment.RegisterPackageOptions
            $ropts.DeveloperMode = ($optName -eq 'DevelopmentMode')
            $rows.Add((Probe 'RegisterPackageByUriAsync' $uriName ('DeveloperMode=' + $ropts.DeveloperMode) { $pm.RegisterPackageByUriAsync($u, $ropts) }))
        }
    }
}
if (-not $haveOptions) { $rows.Add("$bits`tAddPackageByUriAsync`t-`t-`tAddPackageOptions type not available on this Windows") }
$rows
if ($Out) { $rows | Set-Content -Encoding UTF8 -Path $Out }
