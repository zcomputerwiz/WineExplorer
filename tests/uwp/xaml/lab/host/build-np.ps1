# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# the test XamlShim of D:\DeepThought\uno-xbg for both widths, self-tested, packed as xamlshim-it-win-*.zip, pushed to the U1 guest
$s='C:\Users\Owner\AppData\Local\Temp\claude\f10dd599a76cdd8a\cc6dd05f-7e73-49f2-be6b-aa4119777252\scratchpad'; $x='D:\WSL\g4b2-xfer'
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;$env:PATH"
& "$s\acc-build.ps1" | Select-String 'rc|exit|failed|FAIL|error' | ForEach-Object Line
$out86 = "$s\quickpub-x86\XamlShim"
dotnet publish D:\DeepThought\uno-xbg\wex\XamlShim -c Release -f net10.0-desktop -r win-x86 --self-contained -o $out86 -nologo -v q | Select-String ': error '
"x86 publish rc $LASTEXITCODE"
python "$s\icu86.py" $out86
$p = Start-Process "$out86\XamlShim.exe" -ArgumentList '--classes', "`"$out86\classes.txt`"" -Wait -PassThru -NoNewWindow; "classes rc $($p.ExitCode)"
$p = Start-Process "$out86\XamlShim.exe" -ArgumentList '--selftest', "`"$s\selftest-x86.txt`"" -Wait -PassThru -NoNewWindow; "x86 selftest rc $($p.ExitCode)"
# the base archives are read only here (component-cache is frozen): the copies from the last release
python "$s\tb_zip.py" $out86 "$x\xamlshim-tb-win-x86.zip" "$x\xamlshim-it-win-x86.zip"
python "$s\tb_zip.py" "$s\quickpub-cp\XamlShim" "$x\xamlshim-tb-win-x64.zip" "$x\xamlshim-it-win-x64.zip"
Get-ChildItem "$x\xamlshim-it-win-*.zip" | ForEach-Object { "$($_.Name) $($_.Length)" }
