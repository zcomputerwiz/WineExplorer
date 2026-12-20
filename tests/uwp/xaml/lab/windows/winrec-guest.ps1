# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Windows lab VM, in the lab user's interactive session (started by winrec-1217.ps1): installs the probe package from
# DIR, runs each session alone with the probe's memory each second, sends the keys or the wheel a session waits for
# (inside the VM only, SendInput to the foreground window), takes the session's pictures, and writes into DIR:
#   rec-progress.txt  a line each second (the host aborts when it stops growing: the guest's clock stopped)
#   rec-part.txt      the output so far, rec-out.txt the whole output (written last)
#   shot-SESSION.png  pictures
# The output starts with what the host checks before the run counts: this run's nonce, the SHA-256 of this script and
# of the package the guest installed, and the installed package's full name.
param(
    [Parameter(Mandatory)][string]$Dir,
    [Parameter(Mandatory)][string]$Nonce,
    # comma-separated (powershell -File passes one string)
    [Parameter(Mandatory)][string]$Sessions,
    [string]$Family = 'WineExplorer.XamlProbe_neb1jjyzpw9ht',
    # yes: the pointer goes to the screen's top right corner, away from the probe's window (top left) and from the
    # taskbar, before each session starts; the output says where it was and what was under it
    [ValidateSet('yes', 'no')][string]$Park = 'yes',
    # where the wheel session leaves the pointer: topright, or bottomright (the corner over the taskbar's Show desktop
    # button, as before 2026-12-19 k-runs; kept to reproduce big1)
    [ValidateSet('topright', 'bottomright')][string]$WheelPark = 'topright',
    # yes: Shift (SendInput, inside the VM) just before each session starts, so the last input is the keyboard's. A
    # session that follows mouse input (the wheel session) otherwise starts with the focus "by pointer" (k3, k4 runs
    # 2026-12-19), where the probe expects the start Windows gives after keyboard input
    [ValidateSet('yes', 'no')][string]$KeyFirst = 'yes'
)
$ErrorActionPreference = 'Continue'
$pg = Join-Path $Dir 'rec-progress.txt'
Set-Content $pg "start $(Get-Date -f HH:mm:ss)"
$msix = Join-Path $Dir 'probe.msix'
Get-Process XamlProbe -ErrorAction SilentlyContinue | Stop-Process -Force
Add-AppxPackage $msix -ForceApplicationShutdown
$pkg = Get-AppxPackage -Name ($Family -split '_')[0] | Select-Object -First 1
$out = @(
    "run nonce $Nonce",
    "guest script sha256 $((Get-FileHash -LiteralPath $PSCommandPath -Algorithm SHA256).Hash.ToLowerInvariant())",
    "guest msix sha256 $((Get-FileHash -LiteralPath $msix -Algorithm SHA256).Hash.ToLowerInvariant())",
    "guest package $($pkg.PackageFullName)",
    "guest windows $([Environment]::OSVersion.Version)"
)
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type -Namespace Vm -Name In -MemberDefinition @"
[DllImport("user32.dll")] static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
[DllImport("user32.dll")] static extern void mouse_event(uint flags, int dx, int dy, int data, UIntPtr extra);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out RECT r);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr w, System.Text.StringBuilder s, int n);
[StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
public static string Under() { POINT p; GetCursorPos(out p); var s = new System.Text.StringBuilder(256); GetClassName(WindowFromPoint(p), s, 256); var f = new System.Text.StringBuilder(256); GetClassName(GetForegroundWindow(), f, 256); return "cursor " + p.X + "," + p.Y + " over " + s + ", foreground " + f; }
public static void Key(byte vk) { keybd_event(vk, 0, 0, UIntPtr.Zero); keybd_event(vk, 0, 2, UIntPtr.Zero); }
public static void Wheel(int delta) { mouse_event(0x0800, 0, 0, delta, UIntPtr.Zero); }
public static void Click() { mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero); System.Threading.Thread.Sleep(50); mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero); }
"@
function Save-Shot([string]$Name) {
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; $m = New-Object Drawing.Bitmap $b.Width, $b.Height
    [Drawing.Graphics]::FromImage($m).CopyFromScreen(0, 0, 0, 0, $m.Size); $m.Save((Join-Path $Dir "shot-$Name.png"))
}
$ls = "$env:LOCALAPPDATA\Packages\$Family\LocalState"
New-Item -ItemType Directory -Force $ls | Out-Null
foreach ($s in @($Sessions -split ',' | Where-Object { $_ })) {
    $sent = $false
    Remove-Item "$ls\*.txt" -ErrorAction SilentlyContinue
    New-Item -ItemType File -Force "$ls\$s.txt" | Out-Null
    $out += "pointer before $s`: $([Vm.In]::Under())"
    if ($Park -eq 'yes') {
        $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; [void][Vm.In]::SetCursorPos($b.Width - 1, 0); Start-Sleep -Milliseconds 200
        $out += "pointer parked for $s`: $([Vm.In]::Under())"
    }
    if ($KeyFirst -eq 'yes') { [Vm.In]::Key(0x10); Start-Sleep -Milliseconds 200; $out += "last input before ${s}: keyboard (Shift)" }
    Add-Content $pg "$s launch $(Get-Date -f HH:mm:ss)"
    Start-Process "shell:AppsFolder\$Family!App"
    for ($k = 1; $k -le 40; $k++) {
        Start-Sleep 1
        $p = Get-Process XamlProbe -ErrorAction SilentlyContinue | Select-Object -First 1
        $all = @(Get-Content "$ls\xamlprobe.txt" -ErrorAction SilentlyContinue); $last = $all | Select-Object -Last 1
        Add-Content $pg "$s $k $([bool]$p) $last"
        # the ready line may be followed by focus events within the same second
        $ready = ($all -match 'ready$') -join ' '
        $cue = @($all -match ' (input ready: |click ready at )') | Select-Object -First 1
        if ($cue) { $ready = "$cue" }
        if (-not $sent -and $ready -match 'keys ready') {
            $sent = $true; Start-Sleep -Milliseconds 500; [Vm.In]::Key(0x28); Start-Sleep -Milliseconds 1500; [Vm.In]::Key(0x09); Add-Content $pg "$s keys sent"
        }
        # ViewProbe: "input ready: KEYS" (each key 1.5 s apart) or "click ready at client X,Y, screen X,Y"
        if (-not $sent -and $ready -match 'input ready: ([A-Za-z ]+)$') {
            $sent = $true; $vk = @{ Tab = 0x09; Left = 0x25; Up = 0x26; Right = 0x27; Down = 0x28 }; Start-Sleep -Milliseconds 500
            foreach ($kn in ($matches[1].Trim() -split ' ')) { [Vm.In]::Key($vk[$kn]); Start-Sleep -Milliseconds 1500 }
            Add-Content $pg "$s input sent"
        }
        if (-not $sent -and $ready -match 'click ready at client \d+,\d+, screen (\d+),(\d+)') {
            $sent = $true; Start-Sleep -Milliseconds 500; [void][Vm.In]::SetCursorPos([int]$matches[1], [int]$matches[2]); Start-Sleep -Milliseconds 300
            Add-Content $pg "$s click at $($matches[1]),$($matches[2]); $([Vm.In]::Under())"; [Vm.In]::Click(); Start-Sleep -Milliseconds 1500; Save-Shot $s
            $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; [void][Vm.In]::SetCursorPos($b.Width - 1, 0); Add-Content $pg "$s click sent"
        }
        if (-not $sent -and $ready -match 'wheel ready') {
            $sent = $true; $r = New-Object Vm.In+RECT; [void][Vm.In]::GetWindowRect([Vm.In]::GetForegroundWindow(), [ref]$r)
            # the list: 600x500 at the content's top left, below the title bar
            [void][Vm.In]::SetCursorPos($r.Left + 300, $r.Top + 32 + 250); Start-Sleep -Milliseconds 300
            Add-Content $pg "$s window $($r.Left),$($r.Top),$($r.Right),$($r.Bottom); $([Vm.In]::Under())"
            for ($w = 0; $w -lt 40; $w++) { [Vm.In]::Wheel(-120); Start-Sleep -Milliseconds 25 }
            Start-Sleep -Milliseconds 1500; Save-Shot $s
            $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; [void][Vm.In]::SetCursorPos($b.Width - 1, $(if ($WheelPark -eq 'bottomright') { $b.Height - 1 } else { 0 })); Add-Content $pg "$s wheel sent"
        }
        if ($p) { $out += "mem $s $k s $([int]($p.WorkingSet64/1024)) kB working set, $([int]($p.PrivateMemorySize64/1024)) kB private, last line: $last" }
        if ($k -eq 3 -and $s -like 'focus*') { Save-Shot $s }
        if ("$last" -match 'exit$' -or (-not $p -and $k -gt 5)) { break }
    }
    Get-Process XamlProbe -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep 2
    $out += Get-Content "$ls\xamlprobe.txt" -ErrorAction SilentlyContinue | Where-Object { $_ -match "^$s" }
    $out | Set-Content (Join-Path $Dir 'rec-part.txt')
}
$out | Set-Content (Join-Path $Dir 'rec-out.txt')
Remove-Item "$ls\*.txt" -ErrorAction SilentlyContinue
Add-Content $pg "end $(Get-Date -f HH:mm:ss)"
