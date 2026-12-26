param([string[]]$Versions = @('2022', '2023'))
$ErrorActionPreference = 'Stop'

$runLog = 'C:\PS-QA\runs\accept-live.log'
"" | Set-Content -LiteralPath $runLog -Encoding UTF8
function WLog([string]$msg) {
    $line = "$(Get-Date -Format 'HH:mm:ss') $msg"
    Add-Content -LiteralPath $runLog -Value $line -Encoding UTF8
    Write-Output $line
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;

public static class QaWin32 {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);

    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out int pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr hWnd);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point pt);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint mapType);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern short GetKeyState(int vk);

    [DllImport("advapi32.dll", SetLastError=true)] static extern bool OpenProcessToken(IntPtr proc, int access, out IntPtr tok);
    [DllImport("advapi32.dll", SetLastError=true)] static extern bool GetTokenInformation(IntPtr tok, int cls, IntPtr buf, int len, out int ret);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr sid);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr sid, uint idx);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);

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
                string cl = ClassName(h);
                string t = WindowText(h);
                if ((cl == "PSFloatC" || cl == "#32770") &&
                    (t.Contains("图形处理器") || t.Contains("GPU") || t.Contains("Graphics Processor"))) {
                    dlg = h; return false;
                }
            }
            return true;
        }, IntPtr.Zero);
        return dlg;
    }

    public static IntPtr FindLayersList(IntPtr root) {
        IntPtr list = IntPtr.Zero;
        EnumChildWindows(root, (child, lp) => {
            if (IsWindowVisible(child) && ClassName(child) == "PSViewC" && GetDlgCtrlID(child) == 0 && ClassName(GetParent(child)) == "OWL.Palette") {
                EnumChildWindows(GetParent(child), (c, lp2) => {
                    int id = GetDlgCtrlID(c);
                    if (ClassName(c) == "Edit" && (id == 6093 || id == 6097 || id == 6092 || id == 6037 || id == 6038)) {
                        list = child;
                    }
                    return list == IntPtr.Zero;
                }, IntPtr.Zero);
            }
            return list == IntPtr.Zero;
        }, IntPtr.Zero);
        return list;
    }

    public static void TapKey(byte vk) {
        byte scan = (byte)MapVirtualKey(vk, 0);
        keybd_event(vk, scan, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(45);
        keybd_event(vk, scan, 2, UIntPtr.Zero);
    }

    public static void SendCapsChord(byte vk) {
        byte capsScan = (byte)MapVirtualKey(20, 0);
        byte keyScan = (byte)MapVirtualKey(vk, 0);
        keybd_event(20, capsScan, 0, UIntPtr.Zero);
        try {
            System.Threading.Thread.Sleep(75);
            keybd_event(vk, keyScan, 0, UIntPtr.Zero);
            try { System.Threading.Thread.Sleep(40); }
            finally { keybd_event(vk, keyScan, 2, UIntPtr.Zero); }
            System.Threading.Thread.Sleep(30);
        } finally {
            keybd_event(20, capsScan, 2, UIntPtr.Zero);
        }
    }

    public static bool IsCapsLocked() { return (GetKeyState(20) & 1) != 0; }
}
"@ -ReferencedAssemblies System.Drawing

[QaWin32]::SetProcessDPIAware() | Out-Null

$baseUrl = 'http://127.0.0.1:15151'
$exe = (Get-ChildItem 'C:\PS-QA\app' -Filter '151500px-menu.exe' -Recurse -File | Select-Object -First 1).FullName
if (-not $exe) { throw '151500px-menu.exe not found in C:\PS-QA\app' }

$sc = [System.Windows.Forms.Screen]::PrimaryScreen
$gpus = @(Get-CimInstance Win32_VideoController | Select-Object Name, Status, ConfigManagerErrorCode, DriverVersion)

function Save-DesktopPng([string]$path) {
    $b = $sc.Bounds
    $bmp = New-Object System.Drawing.Bitmap($b.Width, $b.Height)
    try {
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        try { $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size) }
        finally { $g.Dispose() }
        $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $bmp.Dispose() }
}

function Find-MatchingProgIds([string]$psExePath) {
    $list = New-Object System.Collections.Generic.List[string]
    $hkcr = [Microsoft.Win32.Registry]::ClassesRoot
    foreach ($k in $hkcr.GetSubKeyNames()) {
        if ($k -notmatch '^Photoshop\.Application(\.\d+)?$') { continue }
        $clsid = [Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\$k\CLSID", "", "")
        if (-not $clsid) { continue }
        $srv = [string][Microsoft.Win32.Registry]::GetValue("HKEY_CLASSES_ROOT\CLSID\$clsid\LocalServer32", "", "")
        if ($srv -and $srv.IndexOf($psExePath, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
            $list.Add($k)
        }
    }
    if (-not $list.Contains('Photoshop.Application')) { $list.Add('Photoshop.Application') }
    return ,$list.ToArray()
}

$report = [ordered]@{
    timestamp  = (Get-Date -Format o)
    machine    = $env:COMPUTERNAME
    user       = $env:USERNAME
    session_id = [System.Diagnostics.Process]::GetCurrentProcess().SessionId
    is_remote  = [System.Windows.Forms.SystemInformation]::TerminalServerSession
    screen     = "$($sc.Bounds.Width)x$($sc.Bounds.Height)"
    work_area  = "$($sc.WorkingArea.Width)x$($sc.WorkingArea.Height)"
    gpus       = $gpus
    executable = $exe
    results    = @()
}

function Get-Api([string]$ep) {
    return Invoke-RestMethod -Uri "$baseUrl/api/$ep" -TimeoutSec 4
}

function Wait-Idle([int]$ms = 8000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) {
        $st = Get-Api 'status'
        if (-not $st.photoshop.busy) { return $st }
        Start-Sleep -Milliseconds 120
    }
    throw 'Timed out waiting for photoshop idle'
}

function Set-ResourceMode([int]$psPid, [bool]$lowCpu) {
    $procs = @([Diagnostics.Process]::GetProcessById($psPid)) + @(Get-Process '151500px-menu' -ErrorAction SilentlyContinue)
    $allMask = [IntPtr]((1 -shl [Environment]::ProcessorCount) - 1)
    foreach ($p in $procs) {
        try {
            if ($lowCpu) {
                $p.ProcessorAffinity = [IntPtr]3
                $p.PriorityClass = [Diagnostics.ProcessPriorityClass]::BelowNormal
            } else {
                $p.ProcessorAffinity = $allMask
                $p.PriorityClass = [Diagnostics.ProcessPriorityClass]::Normal
            }
        } catch {}
    }
}

function Read-LogFrom([string]$path, [long]$offset) {
    $fs = [IO.FileStream]::new($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        if ($fs.Length -le $offset) { return '' }
        $fs.Position = $offset
        $sr = [IO.StreamReader]::new($fs, [Text.Encoding]::UTF8)
        return $sr.ReadToEnd()
    } finally { $fs.Dispose() }
}

$setupJsx = @'
var doc = app.documents.add(UnitValue(1200,"px"), UnitValue(800,"px"), 72, "PSQA-Accept", NewDocumentMode.RGB, DocumentFill.WHITE);
function makeColoredLayer(name, r, g, b, x1, y1, x2, y2) {
    var lyr = doc.artLayers.add();
    lyr.name = name;
    var c = new SolidColor(); c.rgb.red = r; c.rgb.green = g; c.rgb.blue = b;
    doc.selection.select([[x1,y1],[x2,y1],[x2,y2],[x1,y2]]);
    doc.selection.fill(c);
    doc.selection.deselect();
    return lyr;
}
var l1 = makeColoredLayer("Layer_1", 80, 140, 220, 80, 80, 380, 380);
var l2 = makeColoredLayer("Layer_2", 90, 200, 130, 420, 80, 720, 380);
var l3 = makeColoredLayer("Layer_3", 230, 120, 90, 760, 80, 1060, 380);
doc.activeLayer = l3;
var d = new ActionDescriptor();
var r = new ActionReference();
r.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("Lefx"));
r.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
d.putReference(charIDToTypeID("null"), r);
var fx = new ActionDescriptor();
fx.putUnitDouble(charIDToTypeID("Scl "), charIDToTypeID("#Prc"), 100.0);
var ds = new ActionDescriptor();
ds.putBoolean(charIDToTypeID("enab"), true);
ds.putBoolean(stringIDToTypeID("present"), true);
ds.putBoolean(stringIDToTypeID("showInDialog"), true);
ds.putEnumerated(charIDToTypeID("Md  "), charIDToTypeID("BlnM"), charIDToTypeID("Mltp"));
var sc = new ActionDescriptor();
sc.putDouble(charIDToTypeID("Rd  "), 0); sc.putDouble(charIDToTypeID("Grn "), 0); sc.putDouble(charIDToTypeID("Bl  "), 0);
ds.putObject(charIDToTypeID("Clr "), charIDToTypeID("RGBC"), sc);
ds.putUnitDouble(charIDToTypeID("Opct"), charIDToTypeID("#Prc"), 65.0);
ds.putBoolean(charIDToTypeID("uglg"), true);
ds.putUnitDouble(charIDToTypeID("lagl"), charIDToTypeID("#Ang"), 120.0);
ds.putUnitDouble(charIDToTypeID("Dstn"), charIDToTypeID("#Pxl"), 12.0);
ds.putUnitDouble(charIDToTypeID("Ckmt"), charIDToTypeID("#Pxl"), 0.0);
ds.putUnitDouble(charIDToTypeID("blur"), charIDToTypeID("#Pxl"), 16.0);
fx.putObject(charIDToTypeID("DrSh"), charIDToTypeID("DrSh"), ds);
d.putObject(charIDToTypeID("T   "), charIDToTypeID("Lefx"), fx);
executeAction(charIDToTypeID("setd"), d, DialogModes.NO);

function layerId(lyr) {
    doc.activeLayer = lyr;
    var ref = new ActionReference();
    ref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("LyrI"));
    ref.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
    return executeActionGet(ref).getInteger(charIDToTypeID("LyrI"));
}
var id1 = layerId(l1), id2 = layerId(l2), id3 = layerId(l3);
doc.activeLayer = l3;
var dref = new ActionReference();
dref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("DocI"));
dref.putEnumerated(charIDToTypeID("Dcmn"), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
var docId = executeActionGet(dref).getInteger(charIDToTypeID("DocI"));
docId + "|" + id1 + "|" + id2 + "|" + id3;
'@

$checkFxJsx = @'
var ref = new ActionReference();
ref.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
var desc = executeActionGet(ref);
var hasFx = desc.hasKey(charIDToTypeID("Lefx"));
var hist = app.activeDocument.historyStates.length;
var name = app.activeDocument.activeLayer.name;
name + "|" + hasFx + "|" + hist;
'@

$allOk = $true

foreach ($yr in $Versions) {
    $psExe = "C:\Program Files\Adobe\Adobe Photoshop $yr\Photoshop.exe"
    $progIds = Find-MatchingProgIds $psExe
    WLog "=== PS $yr | ProgIDs: $($progIds -join ', ') ==="

    Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2

    if ([QaWin32]::IsCapsLocked()) { [QaWin32]::TapKey(20); Start-Sleep -Milliseconds 100 }

    Start-Process -FilePath $exe -ArgumentList '--headless' -WorkingDirectory (Split-Path $exe -Parent)
    $health = $null
    for ($i = 0; $i -lt 35; $i++) {
        Start-Sleep -Seconds 1
        try { $health = Get-Api 'health'; if ($health.ready) { break } } catch {}
    }
    if (-not $health -or -not $health.ready) { throw "Backend not ready for PS $yr" }
    WLog "Backend ready: v$($health.version) PID=$($health.pid)"

    # Non-blocking launch so we can detect & dismiss GPU date warning dialog immediately
    $psProc = Start-Process -FilePath $psExe -PassThru
    WLog "Launched Photoshop $yr PID=$($psProc.Id)"

    $com = $null
    $st = $null
    $gpuDialogSeen = $false
    for ($i = 0; $i -lt 55; $i++) {
        Start-Sleep -Seconds 1
        $dlg = [QaWin32]::FindGpuWarningDialog($psProc.Id)
        if ($dlg -ne [IntPtr]::Zero) {
            $gpuDialogSeen = $true
            WLog "GPU compatibility notice detected (driver date check); dismissing..."
            [QaWin32]::SetForegroundWindow($dlg) | Out-Null
            Start-Sleep -Milliseconds 250
            [QaWin32]::TapKey(13) # Enter
            Start-Sleep -Milliseconds 500
            if ([QaWin32]::FindGpuWarningDialog($psProc.Id) -ne [IntPtr]::Zero) {
                [QaWin32]::PostMessage($dlg, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null # WM_CLOSE
            }
            continue
        }
        if (-not $com) {
            foreach ($k in $progIds) {
                try {
                    $cand = [Runtime.InteropServices.Marshal]::GetActiveObject($k)
                    $pPath = [string]$cand.Path
                    if ($pPath -and $psExe.IndexOf($pPath.TrimEnd('\'), [StringComparison]::OrdinalIgnoreCase) -ge 0) {
                        $com = $cand
                        WLog "COM connected via GetActiveObject($k) -> PS $($com.Version)"
                        break
                    }
                } catch {}
            }
            # Fallback: once UXP is live and no GPU dialog is open, bind via New-Object on matching ProgID
            if (-not $com -and $i -ge 12 -and $st -and $st.photoshop.uxp_ready) {
                $matchedProg = $progIds | Where-Object { $_ -match '^Photoshop\.Application\.\d+$' } | Select-Object -First 1
                if ($matchedProg) {
                    try {
                        $cand = New-Object -ComObject $matchedProg
                        $com = $cand
                        WLog "COM connected via New-Object($matchedProg) -> PS $($com.Version)"
                    } catch {}
                }
            }
        }
        try { $st = Get-Api 'status' } catch {}
        if ($com -and $st -and $st.photoshop.uxp_ready -and $st.menu.ready -and $st.menu.pid -and $st.menu.hwnd -and $st.menu.hotkey_pid) { break }
    }

    $winDesc = [QaWin32]::DescribeVisibleWindows($psProc.Id)
    WLog "PS $yr windows: $winDesc"
    WLog "PS $yr com=$(if($com){$com.Version}else{'NULL'}) uxp_ready=$(if($st){$st.photoshop.uxp_ready}else{'NULL'}) gpu_dialog_seen=$gpuDialogSeen"

    if (-not $com -or -not $st -or -not $st.photoshop.uxp_ready) {
        Save-DesktopPng "C:\PS-QA\runs\fail-$yr.png"
        $report.results += [ordered]@{
            ps_year         = $yr
            error           = "Init failed: com=$(if($com){$com.Version}else{'NULL'}) uxp_ready=$(if($st){$st.photoshop.uxp_ready}else{'NULL'})"
            prog_ids        = $progIds
            windows         = $winDesc
            gpu_dialog_seen = $gpuDialogSeen
        }
        $allOk = $false
        Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        continue
    }

    $integrity = [ordered]@{
        backend = [QaWin32]::IntegrityLevel([int]$health.pid)
        menu    = [QaWin32]::IntegrityLevel([int]$st.menu.pid)
        hotkey  = [QaWin32]::IntegrityLevel([int]$st.menu.hotkey_pid)
        ps      = [QaWin32]::IntegrityLevel($psProc.Id)
    }
    WLog "Integrity levels: backend=$($integrity.backend) menu=$($integrity.menu) hotkey=$($integrity.hotkey) ps=$($integrity.ps)"

    $idsRaw = $com.DoJavaScript($setupJsx)
    $parts = $idsRaw.Trim().Split('|')
    $docId = [int]$parts[0]; $id1 = [int]$parts[1]; $id2 = [int]$parts[2]; $id3 = [int]$parts[3]
    WLog "Temp doc created: docId=$docId layers=$id1,$id2,$id3"

    $psMain = [QaWin32]::FindPsMainWindow($psProc.Id)
    [QaWin32]::ShowWindow($psMain, 3) | Out-Null
    [QaWin32]::SetForegroundWindow($psMain) | Out-Null
    Start-Sleep -Milliseconds 700
    $layersList = [QaWin32]::FindLayersList($psMain)
    if ($layersList -eq [IntPtr]::Zero) {
        Save-DesktopPng "C:\PS-QA\runs\fail-$yr.png"
        throw "Layers panel not found for PS $yr"
    }
    $rect = New-Object QaWin32+RECT
    [QaWin32]::GetWindowRect($layersList, [ref]$rect) | Out-Null
    $cx = [int](($rect.Left + $rect.Right) / 2)
    $cy = [int](($rect.Top + $rect.Bottom) / 2)

    $serviceLog = Join-Path $st.data_dir 'service.log'
    $menuHwnd = [IntPtr][long]$st.menu.hwnd

    $verRecord = [ordered]@{
        ps_year         = $yr
        ps_version      = $com.Version
        backend         = $health.version
        uxp             = $st.uxp.version
        gpu_dialog_seen = $gpuDialogSeen
        integrity       = $integrity
        profiles        = @()
    }

    try {
        foreach ($mode in @('Normal', 'LowCpu')) {
            WLog "--- PS $yr [$mode] ---"
            $isLow = ($mode -eq 'LowCpu')
            Set-ResourceMode $psProc.Id $isLow
            Start-Sleep -Milliseconds 300

            $null = $com.DoJavaScript('app.activeDocument.activeLayer = app.activeDocument.artLayers.getByName("Layer_3");')
            [QaWin32]::SetForegroundWindow($psMain) | Out-Null
            Start-Sleep -Milliseconds 350
            $null = Wait-Idle

            # A. Tab menu open & Esc close
            [QaWin32]::SetCursorPos($cx, $cy) | Out-Null
            Start-Sleep -Milliseconds 150
            $swTab = [Diagnostics.Stopwatch]::StartNew()
            [QaWin32]::TapKey(9)
            $tabVisible = $false; $tabMatch = $false
            while ($swTab.ElapsedMilliseconds -lt 4500) {
                Start-Sleep -Milliseconds 60
                $cur = Get-Api 'status'
                if ([QaWin32]::IsWindowVisible($menuHwnd) -and $cur.menu.visible) {
                    $tabVisible = $true
                    $ctx = $cur.photoshop.layer_context
                    if ($ctx -and [int]$ctx.document_id -eq $docId -and ($ctx.layer_ids -contains $id3)) {
                        $tabMatch = $true
                        break
                    }
                }
            }
            $tabMs = [math]::Round($swTab.Elapsed.TotalMilliseconds, 1)
            if ($mode -eq 'Normal' -and $tabVisible) {
                Save-DesktopPng "C:\PS-QA\runs\menu-$yr.png"
            }
            [QaWin32]::TapKey(27)
            Start-Sleep -Milliseconds 400
            $tabDismissed = -not [QaWin32]::IsWindowVisible($menuHwnd)
            WLog "  Tab: visible=$tabVisible match=$tabMatch dismissed=$tabDismissed ms=$tabMs"

            # B. CapsLock+S (selectBelow -> Layer_2) & CapsLock+W (selectAbove -> Layer_3)
            [QaWin32]::SetForegroundWindow($psMain) | Out-Null
            Start-Sleep -Milliseconds 200
            $offS = (Get-Item $serviceLog).Length
            $swS = [Diagnostics.Stopwatch]::StartNew()
            [QaWin32]::SendCapsChord(83)
            $recS = $null
            while ($swS.ElapsedMilliseconds -lt 6000) {
                Start-Sleep -Milliseconds 50
                $chunk = Read-LogFrom $serviceLog $offS
                if ($chunk -match 'Native layer receipt (\{[^\r\n]+\})') {
                    $recS = $Matches[1] | ConvertFrom-Json
                    break
                }
            }
            $wallS = [math]::Round($swS.Elapsed.TotalMilliseconds, 1)
            $capsAfterS = [QaWin32]::IsCapsLocked()
            $null = Wait-Idle

            $offW = (Get-Item $serviceLog).Length
            $swW = [Diagnostics.Stopwatch]::StartNew()
            [QaWin32]::SendCapsChord(87)
            $recW = $null
            while ($swW.ElapsedMilliseconds -lt 6000) {
                Start-Sleep -Milliseconds 50
                $chunk = Read-LogFrom $serviceLog $offW
                if ($chunk -match 'Native layer receipt (\{[^\r\n]+\})') {
                    $recW = $Matches[1] | ConvertFrom-Json
                    break
                }
            }
            $wallW = [math]::Round($swW.Elapsed.TotalMilliseconds, 1)
            $capsAfterW = [QaWin32]::IsCapsLocked()
            $null = Wait-Idle
            WLog "  Select S/W: S_ok=$($null -ne $recS -and $recS.outcome -eq 'verified')(${wallS}ms) W_ok=$($null -ne $recW -and $recW.outcome -eq 'verified')(${wallW}ms)"

            # C. CapsLock+C on Layer_3 -> Layer_2 -> CapsLock+V + Single-Step Undo
            [QaWin32]::SendCapsChord(67)
            Start-Sleep -Milliseconds 900
            $null = Wait-Idle

            $null = $com.DoJavaScript('app.activeDocument.activeLayer = app.activeDocument.artLayers.getByName("Layer_2");')
            Start-Sleep -Milliseconds 250
            $beforePaste = $com.DoJavaScript($checkFxJsx).Trim().Split('|')

            $offV = (Get-Item $serviceLog).Length
            $swV = [Diagnostics.Stopwatch]::StartNew()
            [QaWin32]::SendCapsChord(86)
            $pasteNative = $null
            while ($swV.ElapsedMilliseconds -lt 6000) {
                Start-Sleep -Milliseconds 60
                $chunk = Read-LogFrom $serviceLog $offV
                if ($chunk -match 'Native style receipt (\{[^\r\n]+\})') {
                    $pasteNative = $Matches[1] | ConvertFrom-Json
                    break
                }
                $afterTry = $com.DoJavaScript($checkFxJsx).Trim().Split('|')
                if ($afterTry[1] -eq 'true') { break }
            }
            $wallV = [math]::Round($swV.Elapsed.TotalMilliseconds, 1)
            Start-Sleep -Milliseconds 300
            $null = Wait-Idle
            $afterPaste = $com.DoJavaScript($checkFxJsx).Trim().Split('|')

            $null = $com.DoJavaScript('executeAction(charIDToTypeID("undo"), undefined, DialogModes.NO);')
            Start-Sleep -Milliseconds 300
            $afterUndo = $com.DoJavaScript($checkFxJsx).Trim().Split('|')
            WLog "  Style Paste: before=$($beforePaste[1]) after=$($afterPaste[1]) undo=$($afterUndo[1]) native=$($null -ne $pasteNative) wall=${wallV}ms"

            $verRecord.profiles += [ordered]@{
                mode           = $mode
                tab_visible    = $tabVisible
                tab_match      = $tabMatch
                tab_dismissed  = $tabDismissed
                tab_open_ms    = $tabMs
                select_below   = [ordered]@{
                    ok = ($null -ne $recS -and $recS.outcome -eq 'verified' -and [int]$recS.active_layer_id -eq $id2)
                    native_ms = if ($recS) { $recS.elapsed_ms } else { $null }
                    wall_ms = $wallS
                    caps_on = $capsAfterS
                }
                select_above   = [ordered]@{
                    ok = ($null -ne $recW -and $recW.outcome -eq 'verified' -and [int]$recW.active_layer_id -eq $id3)
                    native_ms = if ($recW) { $recW.elapsed_ms } else { $null }
                    wall_ms = $wallW
                    caps_on = $capsAfterW
                }
                style_paste    = [ordered]@{
                    before_fx     = ($beforePaste[1] -eq 'true')
                    after_fx      = ($afterPaste[1] -eq 'true')
                    undo_cleared  = ($afterUndo[1] -eq 'false')
                    history_delta = ([int]$afterPaste[2] - [int]$beforePaste[2])
                    native_path   = ($null -ne $pasteNative)
                    native_ms     = if ($pasteNative) { $pasteNative.elapsed_ms } else { $null }
                    wall_ms       = $wallV
                }
            }
        }
    } finally {
        Set-ResourceMode $psProc.Id $false
        try { $com.ActiveDocument.Close(2) } catch {}
        try { $com.Quit() } catch {}
        Start-Sleep -Seconds 2
        Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    }

    $report.results += $verRecord
}

$report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath 'C:\PS-QA\acceptance-report.json' -Encoding UTF8
if (-not $allOk) { throw 'One or more PS versions failed acceptance; see acceptance-report.json' }
WLog 'ACCEPTANCE_DONE'
