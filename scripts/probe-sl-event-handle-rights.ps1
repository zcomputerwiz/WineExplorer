# Probe: which rights must a client's event handle carry for SLRegisterEvent to succeed?
# Own black-box measurement on a Windows host; uses only the documented slc.dll API.
# Usage: powershell -ExecutionPolicy Bypass -File probe-sl-event-handle-rights.ps1 [-Out FILE]
param([string]$Out = "")

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SlProbe {
    [DllImport("slc.dll")] public static extern int SLOpen(out IntPtr h);
    [DllImport("slc.dll")] public static extern int SLClose(IntPtr h);
    [DllImport("slc.dll", CharSet=CharSet.Unicode)]
    public static extern int SLRegisterEvent(IntPtr h, string evt, ref Guid app, IntPtr ev);
    [DllImport("slc.dll", CharSet=CharSet.Unicode)]
    public static extern int SLUnregisterEvent(IntPtr h, string evt, ref Guid app, IntPtr ev);
    [DllImport("slc.dll", CharSet=CharSet.Unicode, EntryPoint="SLRegisterEvent")]
    public static extern int SLRegisterEventNoApp(IntPtr h, string evt, IntPtr app, IntPtr ev);
    [DllImport("kernel32.dll")] public static extern IntPtr CreateEventW(IntPtr a, bool man, bool init, string name);
    [DllImport("kernel32.dll")] public static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool DuplicateHandle(IntPtr sp, IntPtr sh, IntPtr tp, out IntPtr th, uint acc, bool inh, uint opt);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtQueryObject(IntPtr h, int cls, byte[] buf, int len, out int ret);
    [DllImport("ntdll.dll")] public static extern int NtQuerySystemInformation(int cls, IntPtr buf, int len, out int ret);
    // Returns "pid:access,pid:access" for every handle to the same kernel object held by a process other than ours.
    public static string OtherHolders(IntPtr h) {
        // find our own entry first to learn the object address
        int len = 1 << 22, ret; IntPtr buf = IntPtr.Zero; int st;
        for (;;) {
            buf = Marshal.AllocHGlobal(len);
            st = NtQuerySystemInformation(64, buf, len, out ret);
            if (st == unchecked((int)0xC0000004)) { Marshal.FreeHGlobal(buf); len = ret + (1 << 20); continue; }
            break;
        }
        if (st != 0) { Marshal.FreeHGlobal(buf); return "query-failed 0x" + st.ToString("x8"); }
        long n = Marshal.ReadInt64(buf);
        long pid = System.Diagnostics.Process.GetCurrentProcess().Id;
        long obj = 0;
        for (long i = 0; i < n; i++) {
            IntPtr e = IntPtr.Add(buf, 16 + (int)(i * 40));
            if (Marshal.ReadInt64(e, 8) == pid && Marshal.ReadInt64(e, 16) == h.ToInt64()) { obj = Marshal.ReadInt64(e, 0); break; }
        }
        if (obj == 0) { Marshal.FreeHGlobal(buf); return "own-entry-not-found-or-object-hidden"; }
        string s = "";
        for (long i = 0; i < n; i++) {
            IntPtr e = IntPtr.Add(buf, 16 + (int)(i * 40));
            if (Marshal.ReadInt64(e, 0) == obj && Marshal.ReadInt64(e, 8) != pid)
                s += (s.Length > 0 ? "," : "") + Marshal.ReadInt64(e, 8) + ":0x" + Marshal.ReadInt32(e, 24).ToString("x");
        }
        Marshal.FreeHGlobal(buf);
        return s.Length > 0 ? s : "none";
    }
    public static int HandleCount(IntPtr h) {
        byte[] b = new byte[56]; int r;
        if (NtQueryObject(h, 0, b, 56, out r) != 0) return -1;
        return BitConverter.ToInt32(b, 8);
    }
}
'@

$lines = New-Object System.Collections.Generic.List[string]
function Emit($s) { $lines.Add($s); Write-Host $s }

$evName = "msft:rm/event/licensingstatechanged"
$app = [Guid]"55c92734-d682-4d71-983e-d6ec3f16059f"
$h = [IntPtr]::Zero
$r = [SlProbe]::SLOpen([ref]$h)
Emit ("INFO SLOpen hr=0x{0:x8}" -f $r)
Emit ("INFO host " + [Environment]::OSVersion.Version + " elevated=" + ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))

$full = [SlProbe]::CreateEventW([IntPtr]::Zero, $true, $false, $null)

# Right bits for an event: 1 QUERY_STATE, 2 MODIFY_STATE, 0x100000 SYNCHRONIZE, 0x20000 READ_CONTROL
$names = @{ 0x1="QUERY"; 0x2="MODIFY"; 0x100000="SYNC"; 0x20000="READCTL" }
$bits = @(0x1, 0x2, 0x100000, 0x20000)

function Try-Reg([uint32]$mask, [string]$label) {
    $dup = [IntPtr]::Zero
    $ok = [SlProbe]::DuplicateHandle([SlProbe]::GetCurrentProcess(), $full, [SlProbe]::GetCurrentProcess(), [ref]$dup, $mask, $false, 0)
    if (-not $ok) { Emit ("ROW {0} mask=0x{1:x} | dup-failed" -f $label, $mask); return }
    $g = $app
    $c0 = [SlProbe]::HandleCount($dup)
    $r1 = [SlProbe]::SLRegisterEvent($h, $evName, [ref]$g, $dup)
    $c1 = [SlProbe]::HandleCount($dup)
    $holders = [SlProbe]::OtherHolders($dup)
    $r2 = 0
    if ($r1 -eq 0) { $g2 = $app; $r2 = [SlProbe]::SLUnregisterEvent($h, $evName, [ref]$g2, $dup) }
    $c2 = [SlProbe]::HandleCount($dup)
    Emit ("ROW {0} mask=0x{1:x} | register hr=0x{2:x8} unregister hr=0x{3:x8} handlecount before={4} registered={5} unregistered={6} other-holders(pid:access)={7}" -f $label, $mask, $r1, $r2, $c0, $c1, $c2, $holders)
    [void][SlProbe]::CloseHandle($dup)
}


# Argument-shape exploration with a full-access handle
foreach ($evn in @($null, "msft:rm/event/licensingstatechanged", "msft:rm/event/policychanged")) {
  foreach ($useApp in @($true, $false)) {
    $g = $app
    if ($useApp) { $rr = [SlProbe]::SLRegisterEvent($h, $evn, [ref]$g, $full) } else { $rr = [SlProbe]::SLRegisterEventNoApp($h, $evn, [IntPtr]::Zero, $full) }
    $en = if ($null -eq $evn) { "null" } else { $evn }
    Emit ("SHAPE event={0} app={1} | register hr=0x{2:x8}" -f $en, $useApp, $rr)
    if ($rr -eq 0) { $g2=$app; [void][SlProbe]::SLUnregisterEvent($h, $evn, [ref]$g2, $full) }
  }
}

# Controls
$g = $app; $rInv = [SlProbe]::SLRegisterEvent($h, $evName, [ref]$g, [IntPtr]::new(0x7777))
Emit ("ROW control-invalid-handle | register hr=0x{0:x8}" -f $rInv)
$ev = New-Object System.Diagnostics.Process  # no-op; keep Emit order stable

# All 16 subsets of the four bits
for ($i = 0; $i -lt 16; $i++) {
    $m = 0; $lab = @()
    for ($b = 0; $b -lt 4; $b++) { if ($i -band (1 -shl $b)) { $m = $m -bor $bits[$b]; $lab += $names[$bits[$b]] } }
    if ($m -eq 0) { continue }
    Try-Reg ([uint32]$m) ("subset " + ($lab -join "+"))
}
Try-Reg 0x1f0003 "full-event-all-access"

[void][SlProbe]::SLClose($h)
if ($Out) { $lines | Out-File -Encoding utf8 $Out }
