# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# A run counts only if the guest ran the shim under test, in this run. All of these must hold:
#   the host's zip holds the Uno.UI.dll under test (-Want, from the build);
#   the run's summary has this run's nonce (-Nonce; a reused run name gives an older summary);
#   the guest's zip file is the host's zip file (SHA-256 of the whole file, so a stale XamlShim.dll cannot pass);
#   the Uno.UI.dll in the guest's zip and every one installed in the guest's prefix is -Want.
# The guest's lines come from fs-guest.sh. Prints "shim ok <hash> nonce <nonce>", or "RUN INVALID: <reason>", which also
# goes at the top of the run's output file.
param(
    [Parameter(Mandatory)][string]$Out,
    [Parameter(Mandatory)][string]$Zip,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{64}$')][string]$Want,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$Nonce
)
. "$PSScriptRoot\lab-common-1217.ps1"
$lines = if (Test-Path -LiteralPath $Out) { @(Get-Content -LiteralPath $Out) } else { @() }
$field = { param($l, $n) (($l -split '\s+')[$n]) }
$why = $null
$hostDll = if (Test-Path -LiteralPath $Zip) { Get-LabZipEntrySha256 $Zip } else { $null }
$hostZip = if (Test-Path -LiteralPath $Zip) { Get-LabSha256 $Zip } else { $null }
$nonceLine = $lines | Where-Object { $_ -match '^run nonce ' } | Select-Object -First 1
$fileLine = $lines | Where-Object { $_ -match '^guest zip file ' } | Select-Object -First 1
$zipLine = $lines | Where-Object { $_ -match '^guest zip Uno\.UI\.dll ' } | Select-Object -First 1
$installed = @($lines | Where-Object { $_ -match '^guest installed Uno\.UI\.dll ' })
if (-not $hostDll) { $why = "the host's zip $Zip is missing or has no XamlShim/Uno.UI.dll" }
elseif ($hostDll -ne $Want) { $why = "the host's zip $Zip has Uno.UI.dll $hostDll, not the build under test $Want" }
elseif (-not $nonceLine) { $why = 'the summary has no run nonce (not this run, or the run did not get that far)' }
elseif ((& $field $nonceLine 2) -ne $Nonce) { $why = "the summary is another run's (nonce $(& $field $nonceLine 2), this run's $Nonce)" }
elseif (-not $fileLine) { $why = "the guest reported no zip file hash" }
elseif ((& $field $fileLine 3) -ne $hostZip) { $why = "the guest's zip file is $(& $field $fileLine 3), the host's $hostZip (push refused or skipped?)" }
elseif (-not $zipLine) { $why = 'the guest reported no Uno.UI.dll in its zip' }
elseif ((& $field $zipLine 3) -ne $Want) { $why = "the guest's zip has Uno.UI.dll $(& $field $zipLine 3), not $Want" }
elseif ($installed.Count -eq 0) { $why = 'no Uno.UI.dll installed in the guest prefix' }
else {
    foreach ($l in $installed) {
        if ((& $field $l 3) -ne $Want) { $why = "installed $(($l -split '\s+', 5)[4]) has $(& $field $l 3), not $Want"; break }
    }
}
if ($why) {
    $msg = "RUN INVALID: $why"
    [IO.File]::WriteAllText($Out, $msg + "`n" + (($lines -join "`n") + "`n"))
    $msg
} else {
    "shim ok $Want nonce $Nonce"
}
