# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# U1 guest: the probe's list sessions with xamlshim-<Zip>, x64 and x86, run names tbr<n> on; each run is checked against
# the Uno.UI.dll under test (-Want, its SHA-256) and the tally of valid and invalid runs ends the output.
param([int]$n = 360, [string]$Zip = 'itt', [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{64}$')][string]$Want)
$i = 'D:\WSL\g4b2-xfer\items'; $x = 'D:\WSL\g4b2-xfer'
$valid = 0; $invalid = @()
& { $ErrorActionPreference = 'Continue'
foreach ($a in 'x64', 'x86') { & "$x\u1push.ps1" "xamlshim-$Zip-win-$a.zip" "xamlshim-$Zip-win-$a.zip" | Out-Host }
$runs = @(@('x64','biglistnobivkeys1000'),@('x86','biglistnobivkeys1000'),@('x64','biglistnobiv1000'),@('x86','biglistnobiv1000'),@('x64','biglistdellast1000'),@('x86','biglistdellast1000'),@('x64','biglistdel1000'),@('x64','biglistheld1000'),@('x64','biglistmove1000'),@('x64','biglistkeys1000'),@('x64','biglistwheel1000'),@('x86','biglistdel1000'),@('x86','biglistheld1000'),@('x86','biglistmove1000'),@('x86','biglistkeys1000'),@('x86','biglistwheel1000'))
foreach ($r in $runs) {
    $name = "tbr$n"; $n++; "### $($r[1]) $($r[0]) ($name)"
    & "$i\itrun-big-1217.ps1" -Name $name -Arch $r[0] -Zip $Zip -Session $r[1] -Want $Want
    if ($LASTEXITCODE -eq 0) { $valid++ } else { $invalid += $name }
}
"runs: $valid valid, $($invalid.Count) RUN INVALID$(if ($invalid) { ' (' + ($invalid -join ', ') + ')' })" }
if ($invalid) { exit 1 }
exit 0
