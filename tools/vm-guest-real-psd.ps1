param(
    [Parameter(Mandatory)][ValidatePattern('^(?:[0-9A-F]{64}|basic-3|synthetic-256)$')][string]$PsdHash,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Build,
    [ValidateSet('2022','2023','2024','2025')][string]$PsYear = '2022',
    [switch]$MeasureMenu,
    [switch]$TextFlow,
    [ValidateRange(0,2147483647)][int]$PreserveDocumentId = 0,
    [ValidateRange(0,2147483647)][int]$ExpectedPhotoshopPid = 0,
    [ValidateRange(0,30)][int]$SoakMinutes = 0,
    [ValidateRange(0,600)][int]$IdleSeconds = 0,
    [ValidateRange(1,10)][int]$Repeats = 3
)
$ErrorActionPreference = 'Stop'
if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA' -or
    [Diagnostics.Process]::GetCurrentProcess().SessionId -ne 1 -or [Environment]::ProcessorCount -ne 4) {
    throw 'This script only runs in the PSQA test desktop.'
}
$basic = $PsdHash -eq 'basic-3'
$synthetic = $basic -or $PsdHash -eq 'synthetic-256'
$PsdPath = "C:\PS-QA\work\$PsdHash.psd"
$runLog = Join-Path $PSScriptRoot "$PsYear.live.log"
function Write-ProbeLog([string]$line) {
    # A live reader can briefly hold a non-shared handle. Only retry opening
    # the diagnostic stream, never a shortcut, Photoshop action or log write.
    for ($attempt = 0; ; $attempt++) {
        try {
            $stream = [IO.FileStream]::new($runLog, 'Append', 'Write', 'ReadWrite')
            break
        } catch [IO.IOException] {
            if ($attempt -ge 20) { throw }
            Start-Sleep -Milliseconds 50
        }
    }
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($line + [Environment]::NewLine)
        $stream.Write($bytes,0,$bytes.Length)
    } finally { $stream.Dispose() }
}
function WLog([string]$msg) {
    $line = "$(Get-Date -Format 'HH:mm:ss') $msg"
    Write-ProbeLog $line
    Write-Output $line
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class RealPsdWin32 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);

    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out int pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hWnd);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint mapType);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern short GetKeyState(int vk);

    [DllImport("advapi32.dll", SetLastError=true)] static extern bool OpenProcessToken(IntPtr proc, int access, out IntPtr tok);
    [DllImport("advapi32.dll", SetLastError=true)] static extern bool GetTokenInformation(IntPtr tok, int cls, IntPtr buf, int len, out int ret);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr sid);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr sid, uint idx);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] public static extern ulong GetTickCount64();

    public static string ClassName(IntPtr h) { var sb = new StringBuilder(128); GetClassName(h, sb, 128); return sb.ToString(); }
    public static string WindowText(IntPtr h) { var sb = new StringBuilder(256); GetWindowText(h, sb, 256); return sb.ToString(); }
    public static int WindowPid(IntPtr h) { int p; GetWindowThreadProcessId(h, out p); return p; }

    public static int IntegrityLevel(int pid) {
        IntPtr tok;
        if (!OpenProcessToken(Process.GetProcessById(pid).Handle, 8, out tok)) return -1;
        IntPtr buf = Marshal.AllocHGlobal(512);
        try {
            int n;
            if (!GetTokenInformation(tok, 25, buf, 512, out n)) return -1;
            IntPtr sid = Marshal.ReadIntPtr(buf);
            byte count = Marshal.ReadByte(GetSidSubAuthorityCount(sid));
            return Marshal.ReadInt32(GetSidSubAuthority(sid, (uint)(count - 1)));
        } finally {
            Marshal.FreeHGlobal(buf);
            CloseHandle(tok);
        }
    }

    public static string DescribeVisibleWindows(int pid) {
        var list = new List<string>();
        EnumWindows((h, lp) => {
            if (WindowPid(h) == pid && IsWindowVisible(h)) {
                RECT r; GetWindowRect(h, out r);
                list.Add(string.Format("{0}='{1}'({2}x{3},en={4})", ClassName(h), WindowText(h), r.Right - r.Left, r.Bottom - r.Top, IsWindowEnabled(h)));
            }
            return true;
        }, IntPtr.Zero);
        return string.Join(" | ", list);
    }

    public static void TapKey(IntPtr target, byte vk) {
        if (target == IntPtr.Zero || GetForegroundWindow() != target) throw new InvalidOperationException("Lost target focus");
        byte scan = (byte)MapVirtualKey(vk, 0);
        keybd_event(vk, scan, 0, UIntPtr.Zero);
        try { System.Threading.Thread.Sleep(40); }
        finally { keybd_event(vk, scan, 2, UIntPtr.Zero); }
    }
    public static IntPtr FindPsMainWindow(int pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, lp) => {
            if (WindowPid(h) == pid && IsWindowVisible(h) && IsWindowEnabled(h) && ClassName(h) == "Photoshop") {
                found = h; return false;
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static IntPtr FindGpuWarningDialog(int pid) {
        IntPtr dlg = IntPtr.Zero;
        EnumWindows((h, lp) => {
            if (WindowPid(h) == pid && IsWindowVisible(h)) {
                string cl = ClassName(h); string t = WindowText(h);
                if ((cl == "PSFloatC" || cl == "#32770") &&
                    (t.Contains("图形处理器") || t.Contains("GPU") || t.Contains("Graphics Processor"))) {
                    dlg = h; return false;
                }
            }
            return true;
        }, IntPtr.Zero);
        return dlg;
    }

    public static void SendCapsChord(IntPtr target, byte vk, bool withShift) {
        if (GetForegroundWindow() != target) throw new InvalidOperationException("Photoshop lost focus");
        byte sScan = (byte)MapVirtualKey(16, 0);
        byte cScan = (byte)MapVirtualKey(20, 0);
        byte kScan = (byte)MapVirtualKey(vk, 0);
        bool capsDown = false;
        try {
            if (withShift) { keybd_event(16, sScan, 0, UIntPtr.Zero); System.Threading.Thread.Sleep(25); }
            if (GetForegroundWindow() != target) throw new InvalidOperationException("Photoshop lost focus");
            keybd_event(20, cScan, 0, UIntPtr.Zero);
            capsDown = true;
            System.Threading.Thread.Sleep(65);
            if (GetForegroundWindow() != target) throw new InvalidOperationException("Photoshop lost focus");
            keybd_event(vk, kScan, 0, UIntPtr.Zero);
            try { System.Threading.Thread.Sleep(35); }
            finally { keybd_event(vk, kScan, 2, UIntPtr.Zero); }
            System.Threading.Thread.Sleep(25);
        } finally {
            if (capsDown) keybd_event(20, cScan, 2, UIntPtr.Zero);
            if (withShift) { System.Threading.Thread.Sleep(20); keybd_event(16, sScan, 2, UIntPtr.Zero); }
        }
    }

    public static bool IsCapsLocked() { return (GetKeyState(20) & 1) != 0; }
}
"@ -ReferencedAssemblies System.Drawing

[RealPsdWin32]::SetProcessDPIAware() | Out-Null

$sc = [System.Windows.Forms.Screen]::PrimaryScreen
$graphics = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero)
try { $dpiX = $graphics.DpiX } finally { $graphics.Dispose() }
$scalePct = [math]::Round($dpiX / 96.0 * 100)
WLog "Desktop: $($sc.Bounds.Width)x$($sc.Bounds.Height) Work=$($sc.WorkingArea.Width)x$($sc.WorkingArea.Height) DPI=$dpiX (${scalePct}%) Remote=$([System.Windows.Forms.SystemInformation]::TerminalServerSession)"

if ($sc.Bounds.Width -ne 1920 -or $sc.Bounds.Height -ne 1080 -or $dpiX -ne 96 -or
    [System.Windows.Forms.SystemInformation]::TerminalServerSession -or
    [RealPsdWin32]::IntegrityLevel($PID) -ne 8192) { throw 'Expected 1080p, 100%, Medium, basic desktop.' }
if (-not $synthetic -and (Get-FileHash -LiteralPath $PsdPath).Hash -ne $PsdHash) { throw 'Guest PSD mismatch.' }
if ($PreserveDocumentId) {
    if (!$basic -or !$MeasureMenu -or $TextFlow -or !$ExpectedPhotoshopPid) { throw 'Invalid attached run' }
    $live = Get-Content -Raw -LiteralPath "$PSScriptRoot\identity.json" -Encoding UTF8 | ConvertFrom-Json
} elseif (Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue) { throw 'Guest is already in use.' }
if ([RealPsdWin32]::IsCapsLocked()) { throw 'CapsLock was already on.' }
$baseUrl = 'http://127.0.0.1:15151'
$exe = 'C:\PS-QA\app\151500px-menu\151500px-menu.exe'
$manifest = Join-Path (Split-Path $exe) '_internal\uxp\offline-probe\manifest.json'
$expectedUxp = (Get-Content -Raw -LiteralPath $manifest -Encoding UTF8 | ConvertFrom-Json).version
$psExe = "C:\Program Files\Adobe\Adobe Photoshop $PsYear\Photoshop.exe"
$progId = [Microsoft.Win32.Registry]::ClassesRoot.GetSubKeyNames() | Where-Object {
    if ($_ -match '^Photoshop\.Application\.\d+$') {
        $cls = [Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\$_\CLSID", "", "")
        $cmd = [Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\CLSID\$cls\LocalServer32", "", "")
        $cmd -and $cmd.IndexOf($psExe,[StringComparison]::OrdinalIgnoreCase) -ge 0
    }
} | Select-Object -First 1
if (-not (Test-Path -LiteralPath $psExe)) { throw "Photoshop $PsYear missing" }
if ($MeasureMenu) { . (Join-Path $PSScriptRoot 'menu-probe.ps1') }

function Get-Api([string]$ep) { return Invoke-RestMethod -Uri "$baseUrl/api/$ep" -TimeoutSec 4 }
function Wait-Idle([int]$ms = 10000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) {
        $st = Get-Api 'status'
        if ($st.service.pid -ne $health.pid -or $st.menu.pid -ne $components.menu -or
            $st.menu.hotkey_pid -ne $components.hotkey -or -not $st.photoshop.uxp_ready -or
            $st.photoshop.label_session -cne $uxpSession -or $psProc.HasExited) { throw 'Session changed' }
        if ($st.photoshop.busy -eq $false -and !$st.active_task -and !$st.photoshop.queue_count -and
            !$st.photoshop.uxp_recovery.active -and !$st.input_language.pending -and !$st.input_language.legacy_pending) { return $st }
        Start-Sleep -Milliseconds 100
    }
    throw 'Idle timeout'
}
function Get-LogCursor([string]$path) {
    # A receipt can be the first line after RotatingFileHandler rolls over.
    # Pin a small byte range, not just a length or a recycled NTFS creation time.
    $fs = [IO.File]::Open($path,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    try {
        $offset = $fs.Length
        $length = [int][Math]::Min(128L, $offset)
        $fs.Position = $offset - $length
        $bytes = [IO.BinaryReader]::new($fs).ReadBytes($length)
        if ($bytes.Length -ne $length) { throw 'Incomplete log marker' }
        return @{offset=$offset; length=$length; marker=[Convert]::ToBase64String($bytes)}
    } finally { $fs.Dispose() }
}
function Read-LogFrom([string]$path, $cursor) {
    # Re-read only the logs. Never reissue input when a result is missing.
    # Open the current file first, so even a concurrent rename keeps a stable view.
    $share = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
    $suffix = ''
    foreach ($name in $path, "$path.1") {
        try { $fs = [IO.File]::Open($name,'Open','Read',$share) }
        catch [IO.FileNotFoundException] { return '' }
        try {
            if ($fs.Length -ge $cursor.offset) {
                $fs.Position = $cursor.offset - $cursor.length
                $marker = [IO.BinaryReader]::new($fs).ReadBytes($cursor.length)
                if ([Convert]::ToBase64String($marker) -ceq $cursor.marker) {
                    return ([IO.StreamReader]::new($fs,[Text.Encoding]::UTF8)).ReadToEnd() + $suffix
                }
            }
            if ($name -eq $path) {
                $fs.Position = 0
                $suffix = ([IO.StreamReader]::new($fs,[Text.Encoding]::UTF8)).ReadToEnd()
            }
        } finally { $fs.Dispose() }
    }
    return ''
}
function Set-ResourceMode([string]$mode) {
    $failures = @()
    foreach ($entry in $resources) {
        try {
            $p = $entry.process
            if ($p.HasExited) { throw "Process $($p.Id) exited early" }
            $mask = if ($mode -eq 'Restore') { $entry.mask } elseif ($mode -eq 'LowCpu') { 3 } else { 15 }
            $priority = if ($mode -eq 'Restore') { $entry.priority } elseif ($mode -eq 'LowCpu') { 'BelowNormal' } else { 'Normal' }
            $p.ProcessorAffinity = [IntPtr]$mask
            $p.PriorityClass = $priority
            $p.Refresh()
            if ($p.ProcessorAffinity.ToInt64() -ne $mask -or $p.PriorityClass -ne $priority) {
                throw "Resource check failed for PID $($p.Id) in $mode"
            }
        } catch { $failures += $_.Exception.Message }
    }
    if ($failures.Count) { throw ($failures -join ', ') }
}


if ($PreserveDocumentId) {
    $backend = Get-Process -Id $live.service
    $psProc = Get-Process -Id $ExpectedPhotoshopPid
    if ($psProc.Path -ne $psExe -or $psProc.SessionId -ne 1 -or $backend.Path -ne $exe -or
        @(Get-Process Photoshop).Count -ne 1) { throw 'Existing desktop changed' }
} else {
    $backend = Start-Process -PassThru -WindowStyle Hidden -FilePath $exe -ArgumentList '--headless' -WorkingDirectory (Split-Path $exe -Parent)
}
$health = $null
for ($i = 0; $i -lt 35; $i++) {
    Start-Sleep -Seconds 1
    try { $health = Get-Api 'health'; if ($health.ready) { break } } catch {}
}
if (-not $health -or -not $health.ready) { throw 'Backend not ready' }

if ($health.version -ne $Build -or $health.pid -ne $backend.Id -or $health.executable -ne $exe) {
    throw 'Backend identity mismatch'
}
if (!$PreserveDocumentId) { $psProc = Start-Process -FilePath $psExe -PassThru }
WLog "Photoshop $PsYear PID=$($psProc.Id) COM=$progId"
$com = $null; $st = $null; $gpuDialogSeen = $false
for ($i = 0; $i -lt 55; $i++) {
    Start-Sleep -Seconds 1
    $dlg = if ($PreserveDocumentId) { [IntPtr]::Zero } else { [RealPsdWin32]::FindGpuWarningDialog($psProc.Id) }
    if ($dlg -ne [IntPtr]::Zero) {
        $gpuDialogSeen = $true
        WLog "GPU notice appeared (dismissing)..."
        [RealPsdWin32]::SetForegroundWindow($dlg) | Out-Null
        Start-Sleep -Milliseconds 250
        if ([RealPsdWin32]::GetForegroundWindow() -eq $dlg) { [RealPsdWin32]::TapKey($dlg,13) }
        Start-Sleep -Milliseconds 500
        if ([RealPsdWin32]::FindGpuWarningDialog($psProc.Id) -eq $dlg) {
            [RealPsdWin32]::PostMessage($dlg, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        }
        continue
    }
    if (-not $com) {
        foreach ($k in @($progId, 'Photoshop.Application')) {
            try {
                $candidate = [Runtime.InteropServices.Marshal]::GetActiveObject($k)
                if (([string]$candidate.Path).TrimEnd('\') -eq (Split-Path $psExe)) { $com = $candidate; break }
                $lastComError = "$k returned $($candidate.Path)"
            } catch { $lastComError = $_.Exception.Message }
        }
    }
    try { $st = Get-Api 'status' } catch { $lastApiError = $_.Exception.Message }
    if ($i -in 15,35,50) {
        WLog "Waiting for PS $($com.Version), UXP=$($st.photoshop.uxp_ready), session=$($st.photoshop.label_session), windows=$([RealPsdWin32]::DescribeVisibleWindows($psProc.Id)), COM=$lastComError"
    }
    if (!$PreserveDocumentId -and -not $com -and $progId -and $i -eq 25 -and $st.photoshop.uxp_ready -and -not $psProc.HasExited) {
        $clsid = [Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\$progId\CLSID", "", "")
        $srv = [Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\CLSID\$clsid\LocalServer32", "", "")
        if ($srv -and $srv.IndexOf($psExe,[StringComparison]::OrdinalIgnoreCase) -ge 0) {
            try { $com = New-Object -ComObject $progId } catch { $lastComError = $_.Exception.Message }
        }
    }
    if ($com -and $st -and $st.photoshop.uxp_ready -and $st.menu.ready -and $st.menu.hotkey_pid -and
        $st.photoshop.label_session -and $st.photoshop.photoshop_version -eq $com.Version) { break }
}
if (-not $com -or -not $st.photoshop.uxp_ready) {
    WLog "PS windows: $([RealPsdWin32]::DescribeVisibleWindows($psProc.Id))"
    throw "Startup failed: COM=$($com.Version) UXP=$($st.photoshop.uxp_ready) $lastComError $lastApiError"
}
WLog "PS $($com.Version) ready | Backend $($health.version) | UXP $($st.uxp.version) | gpu_dialog_seen=$gpuDialogSeen"

$psMain = [RealPsdWin32]::FindPsMainWindow($psProc.Id)
$uxpSession = $st.photoshop.label_session
$originalCount = [int][bool]$PreserveDocumentId
if (-not $psMain.ToInt64() -or $psProc.Path -ne $psExe -or
    ([string]$com.Path).TrimEnd('\') -ne (Split-Path $psExe) -or $com.Documents.Count -ne $originalCount -or
    -not $uxpSession -or $st.photoshop.photoshop_version -ne $com.Version -or
    $st.photoshop.uxp_version -ne $expectedUxp -or $st.uxp.version -ne $expectedUxp -or -not $st.menu.ready) {
    throw "Photoshop/COM/UXP mismatch. COM=$($com.Path), loaded=$($st.photoshop.uxp_version), host=$($st.photoshop.photoshop_version)"
}
$components = [ordered]@{backend=$health.pid; menu=$st.menu.pid; hotkey=$st.menu.hotkey_pid; ps=$psProc.Id}
$integrity = [ordered]@{}
$resources = foreach ($role in $components.Keys) {
    $p = [Diagnostics.Process]::GetProcessById($components[$role])
    $expectedPath = if ($role -eq 'ps') { $psExe } else { $exe }
    $integrity[$role] = [RealPsdWin32]::IntegrityLevel($p.Id)
    if ($integrity[$role] -ne 8192 -or $p.SessionId -ne 1 -or $p.Path -ne $expectedPath) {
        throw "Unexpected $role PID, session, executable or integrity: $($p.Id) $($p.Path) $($integrity[$role])"
    }
    @{role=$role; process=$p; mask=$p.ProcessorAffinity.ToInt64(); priority=$p.PriorityClass}
}
function Get-BenchmarkMemory {
    # Measure the same process objects throughout. Never trim their working sets.
    $sample = [ordered]@{tick=[RealPsdWin32]::GetTickCount64()}
    foreach ($entry in $resources) {
        $p = $entry.process
        $p.Refresh()
        if ($p.HasExited) { throw "Benchmark process exited: $($entry.role)" }
        $sample[$entry.role] = [ordered]@{
            pid=$p.Id; private_bytes=$p.PrivateMemorySize64; working_set_bytes=$p.WorkingSet64
            handles=$p.HandleCount; threads=$p.Threads.Count; cpu_ms=$p.TotalProcessorTime.TotalMilliseconds
        }
    }
    return $sample
}
function Get-ObserverCounters {
    # Only read the current session's numeric counters. Do not retain wake credentials or document data.
    $root = Join-Path $env:APPDATA 'Adobe\UXP\PluginsStorage\PHSP'
    foreach ($path in (Get-ChildItem "$root\*\External\com.15100px.menu.offline-probe\PluginData\probe-last.json" -File)) {
        try {
            $stream = [IO.File]::Open($path.FullName,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
            try { $hb = ([IO.StreamReader]::new($stream)).ReadToEnd() | ConvertFrom-Json }
            finally { $stream.Dispose() }
        } catch { continue }
        if ($hb.session -ceq $uxpSession) {
            $context = $null
            try {
                $file = Join-Path $path.DirectoryName 'layer-context.json'
                $stream = [IO.File]::Open($file,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
                try { $context = ([IO.StreamReader]::new($stream)).ReadToEnd() | ConvertFrom-Json }
                finally { $stream.Dispose() }
            } catch { $context = $null }
            if ($context.session -cne $uxpSession -or $context.document_id -ne $docId -or
                ($context.layer_ids -join ',') -ne "$sourceId") { $context = $null }
            return [ordered]@{
                time=$hb.plugin_time_ms; activity=$hb.layer_observation.activity
                selection_ms=$hb.layer_observation.background.selection_ms
                context=($context | Select-Object document_id,layer_ids,kind,mask,quick_mask,collapse_group_ids,plugin_time_ms)
                sdk=[bool]$hb.sdk_wake; socket=[bool]$hb.wake_channel; path_read=$hb.command_path_read
            }
        }
    }
}
function Measure-PsdIdle {
    Select-Layers @($sourceId)
    Confirm-Foreground @($sourceId)
    $history = Get-PsdHistoryId
    Write-ProbeLog "$mode idle $IdleSeconds seconds, 10 seconds warmup"
    Start-Sleep -Seconds 10
    $null = Wait-Idle
    $before = Get-ObserverCounters
    $samples = @(Get-BenchmarkMemory)
    $until = $samples[0].tick + 1000*$IdleSeconds
    # No COM, API traffic or input during the measured interval.
    do {
        if ([RealPsdWin32]::GetForegroundWindow() -ne $psMain) { throw 'Lost focus during idle' }
        $remaining = $until - [double][RealPsdWin32]::GetTickCount64()
        if ($remaining -gt 0) { Start-Sleep -Milliseconds ([math]::Min(5000.0,$remaining)) }
        $samples += Get-BenchmarkMemory
    } while ($samples[-1].tick -lt $until)
    $after = Get-ObserverCounters
    if ([RealPsdWin32]::GetForegroundWindow() -ne $psMain -or (Get-PsdHistoryId) -ne $history) {
        throw 'Focus or history changed during idle'
    }
    Confirm-Foreground @($sourceId)
    Write-ProbeLog "$mode idle delta PS CPU ms=$($samples[-1].ps.cpu_ms - $samples[0].ps.cpu_ms), private bytes=$($samples[-1].ps.private_bytes - $samples[0].ps.private_bytes), counters=$($after.activity | ConvertTo-Json -Compress)"
    return [ordered]@{samples=$samples; observer_before=$before; observer_after=$after}
}
$serviceLog = Join-Path $st.data_dir 'service.log'
$st = Wait-Idle
if ($PreserveDocumentId) {
    if ($live.session -cne $uxpSession -or $st.menu.visible -or !$st.uxp.matches_builtin -or
        (Get-ChildItem -LiteralPath $st.data_dir -Filter '*pending*.json')) { throw 'Live session unavailable' }
    $inspectBase = "(function(){if(app.documents.length!==1 || app.activeDocument.id!==$PreserveDocumentId) throw 'Base changed';" +
        "var b=app.activeDocument,s=stringIDToTypeID,r=new ActionReference();" +
        "r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));" +
        "return [b.id,b.activeLayer.id,b.historyStates.length,executeActionGet(r).getInteger(s('ID')),b.saved].join('|');})()"
    $baseState = $com.DoJavaScript($inspectBase)
}
if ($synthetic) {
    WLog "Creating $PsdHash..."
    if ($PreserveDocumentId) {
        $fixture = & (Join-Path $PSScriptRoot 'fixture.ps1') -Photoshop $com -PreserveDocumentId $PreserveDocumentId
    } else {
        $fixture = & (Join-Path $PSScriptRoot 'fixture.ps1') -Photoshop $com
    }
} else {
$escapedPath = $PsdPath.Replace('\', '\\')
$openInfo = $com.DoJavaScript(@"
(function() {
    var previous = app.displayDialogs;
    try {
        app.displayDialogs = DialogModes.NO;
        var file = new File('$escapedPath'), doc = app.open(file);
        if (doc.fullName.fsName !== file.fsName || app.documents.length !== 1) throw 'Wrong copy';
        var s = stringIDToTypeID, r = new ActionReference();
        r.putProperty(s('property'),s('numberOfLayers'));
        r.putEnumerated(s('document'),s('ordinal'),s('targetEnum'));
        return [doc.id, doc.width.as('px'), doc.height.as('px'), executeActionGet(r).getInteger(s('numberOfLayers'))].join('|');
    } finally { app.displayDialogs = previous; }
})();
"@).Trim()
WLog "Opened copy (document|width|height|layers): $openInfo"
if ($openInfo -notmatch '^([1-9]\d*)\|6240\|4160\|311$') { throw 'Unexpected PSD fixture' }
    $fixture = [pscustomobject]@{doc=[int]$Matches[1]; source=649; same=@(650,651,652); cross=@(518,584,648)
        single=519; anchor=650; above=649; below=651; layers=311}
}
$docId = $fixture.doc
if (!$docId -or $docId -eq $PreserveDocumentId) { throw 'Invalid test document' }
$sourceId = $fixture.source
[RealPsdWin32]::ShowWindow($psMain, 3) | Out-Null
[RealPsdWin32]::SetForegroundWindow($psMain) | Out-Null
Start-Sleep -Seconds 1

function Invoke-PsdScript([string]$body) {
    $guard = "if(app.documents.length!==$($originalCount+1) || app.activeDocument.id!==$docId) throw 'Document changed';"
    return $com.DoJavaScript($guard + $body)
}

function Read-PsdState([string]$query) {
    # Only the read sites below use this function. A rejected COM call is not
    # evidence about the outcome of any preceding command.
    $wait = [Diagnostics.Stopwatch]::StartNew()
    do {
        try { return Invoke-PsdScript $query }
        catch {
            $cause = $_.Exception.GetBaseException()
            if ($cause.HResult -ne -2147417846 -or $wait.ElapsedMilliseconds -ge 8000) { throw }
            Start-Sleep -Milliseconds 200
            $null = Wait-Idle
        }
    } while ($true)
}

function Select-Layers([int[]]$ids) {
    $jsArr = ($ids -join ',')
    $jsx = @"
var ids = [$jsArr];
for (var i = 0; i < ids.length; i++) {
    var d = new ActionDescriptor();
    var r = new ActionReference();
    r.putIdentifier(charIDToTypeID("Lyr "), ids[i]);
    d.putReference(charIDToTypeID("null"), r);
    if (i > 0) d.putEnumerated(stringIDToTypeID("selectionModifier"), stringIDToTypeID("selectionModifierType"), stringIDToTypeID("addToSelection"));
    d.putBoolean(charIDToTypeID("MkVs"), false);
    executeAction(charIDToTypeID("slct"), d, DialogModes.NO);
}
"@
    $null = Invoke-PsdScript $jsx
    if ((Get-SelectedIds) -ne ($ids -join ',')) { throw 'Unexpected starting selection' }
}

function Get-SelectedIds {
    $jsx = @'
var r = new ActionReference();
r.putProperty(charIDToTypeID("Prpr"), stringIDToTypeID("targetLayersIDs"));
r.putEnumerated(charIDToTypeID("Dcmn"), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
var d = executeActionGet(r);
var out = [];
if (d.hasKey(stringIDToTypeID("targetLayersIDs"))) {
    var list = d.getList(stringIDToTypeID("targetLayersIDs"));
    for (var i = 0; i < list.count; i++) out.push(list.getReference(i).getIdentifier());
}
out.sort(function(a,b){return a-b;}).join(",");
'@
    return (Read-PsdState $jsx).Trim()
}

function Count-Fx([int[]]$ids) {
    $jsArr = ($ids -join ',')
    $jsx = @"
var ids = [$jsArr];
var c = 0;
for (var i = 0; i < ids.length; i++) {
    var r = new ActionReference();
    r.putIdentifier(charIDToTypeID("Lyr "), ids[i]);
    if (executeActionGet(r).hasKey(charIDToTypeID("Lefx"))) c++;
}
c;
"@
    return [int]((Read-PsdState $jsx).Trim())
}

function Get-PsdHistoryId {
    return [int](Invoke-PsdScript 'var s=stringIDToTypeID,r=new ActionReference();r.putEnumerated(s("historyState"),s("ordinal"),s("targetEnum"));executeActionGet(r).getInteger(s("ID"));')
}

function Confirm-PasteAndUndo([int[]]$ids, [int]$before) {
    if ((Get-SelectedIds) -ne ($ids -join ',') -or (Count-Fx $ids) -ne $ids.Count) {
        throw 'Did not paste effects on every intended target'
    }
    # The generic "undo" action can be disabled (8800). Move exactly one history
    # step only when its ID matches the state captured immediately before paste.
    $null = Invoke-PsdScript @"
(function() {
    var s=stringIDToTypeID,d=app.activeDocument,n=d.historyStates.length;
    function historyId(index) {
        var r=new ActionReference();
        if(index) r.putIndex(s('historyState'),index);
        else r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));
        return executeActionGet(r).getInteger(s('ID'));
    }
    if(n<2 || historyId()!==historyId(n) || historyId(n-1)!==$before) throw 'Unexpected history before undo';
    d.activeHistoryState=d.historyStates[n-2];
    if(historyId()!==$before) throw 'History did not return to the captured state';
})();
"@
    if ((Count-Fx $ids) -ne 0) { throw 'One undo did not restore the original layers' }
}

function Confirm-Foreground([int[]]$ids) {
    $null = Wait-Idle
    if ([RealPsdWin32]::GetForegroundWindow() -ne $psMain) {
        # A desktop notification or a monitor can take focus between samples.
        # This happens before new input. Never resend an earlier shortcut.
        $front = [RealPsdWin32]::GetForegroundWindow()
        Write-ProbeLog "Focus left PS for $([RealPsdWin32]::ClassName($front)). Checking before the next sample."
        Start-Sleep -Milliseconds 700
        if ([RealPsdWin32]::GetForegroundWindow() -eq $front -and
            [RealPsdWin32]::WindowPid($front) -ne $psProc.Id) {
            [void][RealPsdWin32]::SetForegroundWindow($psMain)
        }
        Start-Sleep -Milliseconds 450
        $null = Wait-Idle
    }
    if ([RealPsdWin32]::GetForegroundWindow() -ne $psMain) { throw 'Photoshop lost focus before input' }
    if ([RealPsdWin32]::IsCapsLocked()) { throw 'CapsLock state changed before input' }
    if ((Get-SelectedIds) -ne ($ids -join ',')) { throw 'Layer selection changed before input' }
}

function Read-BenchmarkLog($cursor, [string]$pattern, [int]$timeout = 8000) {
    $wait = [Diagnostics.Stopwatch]::StartNew()
    do {
        $chunk = Read-LogFrom $serviceLog $cursor
        if ($chunk -match $pattern) { return $Matches[1] }
        if ($chunk -match '(?s)Desktop action failed.*?RuntimeError: ([^\r\n]+)') {
            throw "Desktop action failed. Preserve the trace without retry: $($Matches[1])"
        }
        Start-Sleep -Milliseconds 15
    } while ($wait.ElapsedMilliseconds -lt $timeout)
    throw "Missing result after $timeout ms. Preserve the original request and do not retry."
}

function Invoke-Shortcut($case) {
    $paste = $case.command -eq 'pasteStyle'
    $kind = if ($paste) { 'style' } else { 'layer' }
    Select-Layers $case.ids
    # Let Photoshop finish recomposing the preceding Action Manager comparison
    # and refresh the native grant before measuring a separate user action.
    Start-Sleep -Milliseconds 600
    Confirm-Foreground $case.ids
    if ($paste -and (Count-Fx $case.ids) -ne 0) { throw 'Paste target has pre-existing effects' }
    if ($paste) { $before = Get-PsdHistoryId }
    $cursor = Get-LogCursor $serviceLog
    $beforeKey = [RealPsdWin32]::GetTickCount64()
    $sw = [Diagnostics.Stopwatch]::StartNew()
    [RealPsdWin32]::SendCapsChord($psMain, [byte]$case.vk, [bool]$case.shift)
    $rec = Read-BenchmarkLog $cursor "Native $kind receipt (\{[^\r\n]+\})" | ConvertFrom-Json
    $wall = [math]::Round($sw.Elapsed.TotalMilliseconds,1)
    if (-not $rec -or $rec.outcome -ne 'verified' -or $rec.command -ne $case.command -or
        $rec.type -ne "$kind.direct" -or $rec.session -cne $uxpSession -or $rec.pid -ne $psProc.Id -or
        $rec.owner -ne $psMain.ToInt64() -or $rec.document_id -ne $docId -or
        ($rec.layer_ids -join ',') -ne $case.expect -or $null -eq $rec.elapsed_ms -or
        $rec.tick -lt $beforeKey -or $rec.tick -gt [RealPsdWin32]::GetTickCount64() -or
        $rec.request -ne "$($components.hotkey)-$($rec.tick)" -or -not $requests.Add($rec.request)) {
        throw "Unverified $($case.command). Do not repeat. Receipt: $rec"
    }
    $null = Wait-Idle
    if ((Get-SelectedIds) -ne $case.expect -or [RealPsdWin32]::IsCapsLocked() -or
        [int](Read-PsdState 'app.activeDocument.activeLayer.id;') -ne $rec.active_layer_id) {
        throw "Unexpected selection or CapsLock state after $($case.command)"
    }
    $sample = [ordered]@{request=$rec.request; native_ms=$rec.elapsed_ms; wall_ms=$wall; dispatch_ms=$rec.dispatch_ms
        start_ms=$rec.start_ms; pre_ms=$rec.pre_ms; post_ms=$rec.post_ms; reply_ms=$rec.reply_ms}
    if ($paste) {
        $sample.action_ms = $rec.paste_ms
        Confirm-PasteAndUndo $case.ids $before
        # Independent Action Manager comparison with the same source, targets and one undo.
        Select-Layers @($sourceId)
        $null = Invoke-PsdScript 'executeAction(stringIDToTypeID("copyEffects"), new ActionDescriptor(), DialogModes.NO);'
        Select-Layers $case.ids
        if ((Count-Fx $case.ids) -ne 0) { throw 'Action Manager baseline changed' }
        $before = Get-PsdHistoryId
        $sw.Restart()
        $null = Invoke-PsdScript 'executeAction(stringIDToTypeID("pasteEffects"), new ActionDescriptor(), DialogModes.NO);'
        $sample.ps_am_ms = [math]::Round($sw.Elapsed.TotalMilliseconds,1)
        Confirm-PasteAndUndo $case.ids $before
    } else { $sample.action_ms = $rec.select_ms }
    return $sample
}

function Get-Stats([double[]]$values) {
    $s = @($values | Sort-Object)
    $n = $s.Count
    $left = [math]::Floor(($n - 1) / 2)
    $right = [math]::Floor($n / 2)
    return [ordered]@{n=$n; median=[math]::Round(($s[$left] + $s[$right]) / 2, 2)
        p95=$s[[math]::Ceiling($n * .95) - 1]; max=$s[-1]}
}

$cases = @(
    @{name='same_group'; command='pasteStyle'; vk=86; ids=$fixture.same}
    @{name='cross_group'; command='pasteStyle'; vk=86; ids=$fixture.cross}
    @{name='single'; command='pasteStyle'; vk=86; ids=@($fixture.single)}
    @{name='select_above'; command='selectAbove'; vk=87; ids=@($fixture.anchor); expect=[string]$fixture.above}
    @{name='select_below'; command='selectBelow'; vk=83; ids=@($fixture.anchor); expect=[string]$fixture.below}
    @{name='extend_above'; command='extendAbove'; vk=87; shift=$true; ids=@($fixture.anchor)
        expect=(@($fixture.above,$fixture.anchor) | Sort-Object) -join ','}
    @{name='extend_below'; command='extendBelow'; vk=83; shift=$true; ids=@($fixture.anchor)
        expect=(@($fixture.anchor,$fixture.below) | Sort-Object) -join ','}
)
if ($basic) { $cases = $cases[2..4] }
foreach ($case in $cases) {
    if ($case.command -eq 'pasteStyle') { $case.expect = $case.ids -join ',' }
}
$requests = [Collections.Generic.HashSet[string]]::new()
$report = [ordered]@{
    timestamp=Get-Date -Format o; ps_year=$PsYear; ps_version=$com.Version; backend=$health.version
    uxp=$st.photoshop.uxp_version; uxp_session=$uxpSession; gpu_dialog_seen=$gpuDialogSeen
    screen="$($sc.Bounds.Width)x$($sc.Bounds.Height)"; work_area="$($sc.WorkingArea.Width)x$($sc.WorkingArea.Height)"
    dpi=$dpiX; scale_pct=$scalePct; pids=$components; integrity=$integrity
    psd_sha256=$PsdHash; document_id=$docId; layer_count=$fixture.layers; profiles=@(); restored=$false; closed=$false
}
try {
    foreach ($mode in 'LowCpu','Normal') {
        Set-ResourceMode $mode
        $profile = [ordered]@{mode=$mode; cases=[ordered]@{}; memory_before=Get-BenchmarkMemory}
        $report.profiles += $profile
        if ($IdleSeconds) { $profile.idle = Measure-PsdIdle }
        if ($MeasureMenu) {
            $duration = if ($mode -eq 'LowCpu') { $SoakMinutes } else { 0 }
            $profile.tab = Invoke-MenuProbe $duration $Repeats
        }
        Select-Layers @($sourceId)
        # Wait for stable idle observations after a cold launch. Never retry a chord.
        foreach ($sampleDelay in 300,500,700) {
            Start-Sleep -Milliseconds $sampleDelay
            $null = Wait-Idle
        }
        Confirm-Foreground @($sourceId)
        if ((Count-Fx @($sourceId)) -ne 1) { throw 'Missing source style' }
        $copyCursor = Get-LogCursor $serviceLog
        [RealPsdWin32]::SendCapsChord($psMain, 67, $false)
        $profile.copy_ms = [double](Read-BenchmarkLog $copyCursor 'Clipboard copyStyle result delivered in ([\d.]+)ms')
        Confirm-Foreground @($sourceId)
        Start-Sleep -Milliseconds 700
        if ($IdleSeconds) { $profile.before_cases = Get-BenchmarkMemory }
        foreach ($case in $cases) {
            $samples = @()
            for ($i = 1; $i -le $Repeats; $i++) {
                $sample = Invoke-Shortcut $case
                $samples += $sample
                $profile.cases[$case.name] = [ordered]@{samples=$samples}
                WLog "$mode $($case.name) #$i native=$($sample.native_ms)ms wall=$($sample.wall_ms)ms request=$($sample.request)"
            }
            $summary = [ordered]@{samples=$samples; native_ms=Get-Stats $samples.native_ms; wall_ms=Get-Stats $samples.wall_ms}
            if ($case.command -eq 'pasteStyle') { $summary.ps_am_ms = Get-Stats $samples.ps_am_ms }
            # Sample between groups, outside the timed shortcut and undo.
            if ($IdleSeconds) { $summary.memory_after = Get-BenchmarkMemory }
            $profile.cases[$case.name] = $summary
        }
        if ($basic -and $MeasureMenu) {
            $profile.pinyin = Test-PinyinFocus
            WLog "$mode Pinyin: $($profile.pinyin | ConvertTo-Json -Compress -Depth 4)"
        }
        $profile.memory_after = Get-BenchmarkMemory
    }
} catch {
    $report.failure = @{message=$_.Exception.Message; stack=$_.ScriptStackTrace}
    throw
} finally {
    try {
        Set-ResourceMode 'Restore'
        $report.restored = $true
    } catch {
        $report.restore_error = $_.Exception.Message
        if (-not $report.failure) { throw }
    } finally {
        $report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$PSScriptRoot\$PsYear.json" -Encoding UTF8
    }
}
$null = Wait-Idle
$null = Invoke-PsdScript 'app.activeDocument.close(SaveOptions.DONOTSAVECHANGES);'
if ($com.Documents.Count -ne $originalCount) { throw 'Document close was not confirmed' }
if ($PreserveDocumentId) {
    $null = Wait-Idle
    if ($com.DoJavaScript($inspectBase) -cne $baseState) { throw 'Original document changed' }
    $report.preserved_document = $PreserveDocumentId
    $report.closed = $true
    $report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$PSScriptRoot\$PsYear.json" -Encoding UTF8
    WLog "Closed only the isolated test document. Original document, session and resources verified."
    return
}
if ($TextFlow) {
    . (Join-Path $PSScriptRoot 'vm-guest-flow.ps1')
    $report.text_flow = Test-FlowEdit
    WLog "Text flow: $($report.text_flow | ConvertTo-Json -Compress)"
}
$com.Quit()
[void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($com)
if (-not $psProc.WaitForExit(20000)) { throw 'Photoshop did not exit normally' }
& "$PSScriptRoot\quit.ps1" -ExpectedPid $health.pid -ExpectedMenuPid $components.menu
if (-not $synthetic -and (Get-FileHash -LiteralPath $PsdPath).Hash -ne $PsdHash) { throw 'Guest PSD changed' }
$report.closed = $true
$report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$PSScriptRoot\$PsYear.json" -Encoding UTF8
WLog "Verified $($requests.Count) operations, restored resources and closed Photoshop $PsYear and the backend."
