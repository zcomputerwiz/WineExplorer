# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# A run counts only if the guest had the shim under test: the guest's summary (fs-guest.sh) gives the SHA-256 of the
# Uno.UI.dll in the zip it used and of every Uno.UI.dll installed in the prefix; all must equal the one in the host's
# zip. Prints "shim ok <hash>" or "RUN INVALID: <reason>" (also put at the top of the run's output file).
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$Zip)
Add-Type -AssemblyName System.IO.Compression.FileSystem
$z = [IO.Compression.ZipFile]::OpenRead($Zip)
try {
    $e = $z.Entries | Where-Object FullName -eq 'XamlShim/Uno.UI.dll'
    $ms = New-Object IO.MemoryStream; $st = $e.Open(); $st.CopyTo($ms); $st.Dispose()
} finally { $z.Dispose() }
$want = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($ms.ToArray())).Replace('-', '').ToLowerInvariant()
$lines = if (Test-Path $Out) { Get-Content $Out } else { @() }
$zipLine = $lines | Where-Object { $_ -match '^guest zip Uno\.UI\.dll ' } | Select-Object -First 1
$installed = @($lines | Where-Object { $_ -match '^guest installed Uno\.UI\.dll ' })
$why = $null
if (-not $zipLine) { $why = 'the guest reported no shim (old fs-guest.sh, or the run did not get that far)' }
elseif (($zipLine -split ' ')[3] -ne $want) { $why = "the guest's zip has Uno.UI.dll $(($zipLine -split ' ')[3]), the host's $want (push refused or skipped?)" }
elseif ($installed.Count -eq 0) { $why = 'no Uno.UI.dll installed in the guest prefix' }
else {
    foreach ($l in $installed) { if (($l -split ' ')[3] -ne $want) { $why = "installed $(($l -split '\s+', 5)[4]) has $(($l -split ' ')[3]), the host's zip $want"; break } }
}
if ($why) {
    $msg = "RUN INVALID: $why"
    [IO.File]::WriteAllText($Out, $msg + "`n" + (($lines -join "`n") + "`n"))
    $msg
} else {
    "shim ok $want"
}
