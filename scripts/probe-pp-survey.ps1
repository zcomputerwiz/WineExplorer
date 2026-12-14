# SPDX-License-Identifier: GPL-2.0-or-later
#
# Survey of what an elevated caller with SeDebugPrivilege can open on every process, grouped by the process's protection
# byte (NtQueryInformationProcess class 61: bits 0-2 type, 1 light and 2 full, bits 4-7 signer; -1 where the class does not
# exist, as on Windows 8). Per process: the allowed process rights, token rights (through a QUERY_LIMITED handle) and
# thread rights (first thread), each as a mask. Black-box: only opens handles and closes them.
# Without -Inner the script runs itself again elevated (the UAC prompt has to be accepted) and prints that run's output.
param([switch]$Inner)
if (-not $Inner) {
    $out = Join-Path $env:PUBLIC 'wex-pp-survey.txt'
    Remove-Item $out -ErrorAction SilentlyContinue
    $cmd = "& '" + $MyInvocation.MyCommand.Path + "' -Inner *>&1 | Out-File $out -Encoding ASCII; 'DONE' | Out-File $out -Append -Encoding ASCII"
    Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd
    for ($i = 0; $i -lt 240; $i++) {
        Start-Sleep 1
        if ((Test-Path $out) -and ((Get-Content $out -ErrorAction SilentlyContinue) -contains 'DONE')) { break }
    }
    if (Test-Path $out) { Get-Content $out } else { 'elevated run produced no output (UAC declined or timed out)' }
    return
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WexSv {
    [StructLayout(LayoutKind.Sequential, Pack=1)] public struct TP { public int Count; public long Luid; public int Attr; }
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint a, bool i, uint pid);
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenThread(uint a, bool i, uint tid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] public static extern IntPtr GetCurrentProcess();
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool LookupPrivilegeValue(string s, string n, out long l);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref TP n, int l, IntPtr p, IntPtr r);
    [DllImport("ntdll.dll")] public static extern int NtQueryInformationProcess(IntPtr h, int cls, out uint info, int len, out int ret);
    public static int Enable(string name) {
        IntPtr t; long luid;
        if (!OpenProcessToken(GetCurrentProcess(), 0x28, out t)) return Marshal.GetLastWin32Error();
        if (!LookupPrivilegeValue(null, name, out luid)) return Marshal.GetLastWin32Error();
        TP tp = new TP(); tp.Count = 1; tp.Luid = luid; tp.Attr = 2;
        AdjustTokenPrivileges(t, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero);
        return Marshal.GetLastWin32Error();
    }
    public static long Protection(IntPtr h) {
        uint v; int ret;
        int st = NtQueryInformationProcess(h, 61, out v, 4, out ret);
        return st == 0 ? (long)(v & 0xFF) : -1;
    }
    public static uint ProcMask(uint pid, uint[] rights) {
        uint m = 0;
        foreach (uint r in rights) { IntPtr h = OpenProcess(r, false, pid); if (h != IntPtr.Zero) { m |= r; CloseHandle(h); } }
        return m;
    }
    public static uint TokMask(uint pid, uint[] rights) {
        uint m = 0;
        IntPtr p = OpenProcess(0x1000, false, pid);
        if (p == IntPtr.Zero) return 0xFFFFFFFF;
        foreach (uint r in rights) { IntPtr t; if (OpenProcessToken(p, r, out t)) { m |= r; CloseHandle(t); } }
        CloseHandle(p);
        return m;
    }
    public static uint ThrMask(uint tid, uint[] rights) {
        uint m = 0;
        foreach (uint r in rights) { IntPtr h = OpenThread(r, false, tid); if (h != IntPtr.Zero) { m |= r; CloseHandle(h); } }
        return m;
    }
}
'@

"os: " + [Environment]::OSVersion.Version + "  user: " + (whoami)
# the machine's own licensing service is start-on-demand and not running by default: start it so that its process is surveyed
try { Start-Service sppsvc -ErrorAction Stop; Start-Sleep 2; "sppsvc started" } catch { "sppsvc not started: " + $_.Exception.Message }
foreach ($s in 'sppsvc', 'AppXSvc', 'DoSvc', 'wscsvc', 'SecurityHealthService', 'WinDefend') {
    $k = Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Services\$s" -ErrorAction SilentlyContinue
    "service $s : account $($k.ObjectName) LaunchProtected $($k.LaunchProtected)"
}
"SeDebugPrivilege enable result (0 = enabled): " + [WexSv]::Enable('SeDebugPrivilege')

[uint32[]]$pr = 0x1, 0x2, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000
[uint32[]]$tk = 0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x20000
[uint32[]]$th = 0x1, 0x2, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x10000, 0x20000, 0x100000

"columns: name pid | protection byte | process-rights mask | token-rights mask (ffffffff = no QUERY_LIMITED handle) | thread-rights mask"
$rows = @()
foreach ($p in Get-Process | Sort-Object Id) {
    $h = [WexSv]::OpenProcess(0x1000, $false, [uint32]$p.Id)
    $prot = -1
    if ($h -ne [IntPtr]::Zero) { $prot = [WexSv]::Protection($h); [void][WexSv]::CloseHandle($h) }
    $pm = [WexSv]::ProcMask([uint32]$p.Id, $pr)
    $tm = [WexSv]::TokMask([uint32]$p.Id, $tk)
    $hm = 0
    try { $tid = $p.Threads | Select-Object -First 1 -ExpandProperty Id } catch { $tid = $null }
    if ($tid) { $hm = [WexSv]::ThrMask([uint32]$tid, $th) }
    $line = "ROW {0} {1} | prot 0x{2:x} | proc 0x{3:x} | tok 0x{4:x} | thr 0x{5:x}" -f $p.ProcessName, $p.Id, $prot, $pm, $tm, $hm
    $line
    $rows += [pscustomobject]@{ prot = $prot; proc = $pm; tok = $tm; thr = $hm }
}
"=== groups by protection byte and masks"
$rows | Group-Object prot, proc, tok, thr | Sort-Object Name | ForEach-Object { "GROUP count $($_.Count) | prot/proc/tok/thr = $($_.Name)" }
