param([string]$PsYear = '2022')
$ErrorActionPreference = 'Stop'

$runLog = 'C:\PS-QA\runs\bench256-live.log'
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
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

public static class BenchWin32 {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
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

    public static string ClassName(IntPtr h) { var sb = new StringBuilder(128); GetClassName(h, sb, 128); return sb.ToString(); }
    public static string WindowText(IntPtr h) { var sb = new StringBuilder(256); GetWindowText(h, sb, 256); return sb.ToString(); }
    public static int WindowPid(IntPtr h) { int p; GetWindowThreadProcessId(h, out p); return p; }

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

    public static void TapKey(byte vk) {
        byte scan = (byte)MapVirtualKey(vk, 0);
        keybd_event(vk, scan, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(40);
        keybd_event(vk, scan, 2, UIntPtr.Zero);
    }

    public static void SendChord(byte modVk, byte vk) {
        byte mScan = (byte)MapVirtualKey(modVk, 0);
        byte kScan = (byte)MapVirtualKey(vk, 0);
        keybd_event(modVk, mScan, 0, UIntPtr.Zero);
        try {
            System.Threading.Thread.Sleep(65);
            keybd_event(vk, kScan, 0, UIntPtr.Zero);
            try { System.Threading.Thread.Sleep(35); }
            finally { keybd_event(vk, kScan, 2, UIntPtr.Zero); }
            System.Threading.Thread.Sleep(25);
        } finally {
            keybd_event(modVk, mScan, 2, UIntPtr.Zero);
        }
    }

    public static bool IsCapsLocked() { return (GetKeyState(20) & 1) != 0; }
}
"@

[BenchWin32]::SetProcessDPIAware() | Out-Null

$sc = [System.Windows.Forms.Screen]::PrimaryScreen
$dpiX = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero).DpiX
$scalePct = [math]::Round($dpiX / 96.0 * 100)
WLog "Desktop verified: $($sc.Bounds.Width)x$($sc.Bounds.Height) WorkArea=$($sc.WorkingArea.Width)x$($sc.WorkingArea.Height) DPI=$dpiX (${scalePct}%) Remote=$([System.Windows.Forms.SystemInformation]::TerminalServerSession)"

$baseUrl = 'http://127.0.0.1:15151'
$exe = (Get-ChildItem 'C:\PS-QA\app' -Filter '151500px-menu.exe' -Recurse -File | Select-Object -First 1).FullName
$psExe = "C:\Program Files\Adobe\Adobe Photoshop $PsYear\Photoshop.exe"
$progId = if ($PsYear -eq '2022') { 'Photoshop.Application.160' } else { 'Photoshop.Application.170' }

function Get-Api([string]$ep) { return Invoke-RestMethod -Uri "$baseUrl/api/$ep" -TimeoutSec 4 }
function Wait-Idle([int]$ms = 8000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) {
        $st = Get-Api 'status'
        if (-not $st.photoshop.busy) { return $st }
        Start-Sleep -Milliseconds 100
    }
    throw 'Idle timeout'
}
function Set-ResourceMode([int]$psPid, [bool]$lowCpu) {
    $procs = @([Diagnostics.Process]::GetProcessById($psPid)) + @(Get-Process '151500px-menu' -ErrorAction SilentlyContinue)
    $allMask = [IntPtr]((1 -shl [Environment]::ProcessorCount) - 1)
    foreach ($p in $procs) {
        try {
            if ($lowCpu) { $p.ProcessorAffinity = [IntPtr]3; $p.PriorityClass = [Diagnostics.ProcessPriorityClass]::BelowNormal }
            else { $p.ProcessorAffinity = $allMask; $p.PriorityClass = [Diagnostics.ProcessPriorityClass]::Normal }
        } catch {}
    }
}
function Read-LogFrom([string]$path, [long]$offset) {
    $fs = [IO.FileStream]::new($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        if ($fs.Length -le $offset) { return '' }
        $fs.Position = $offset
        return ([IO.StreamReader]::new($fs, [Text.Encoding]::UTF8)).ReadToEnd()
    } finally { $fs.Dispose() }
}

Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2
if ([BenchWin32]::IsCapsLocked()) { [BenchWin32]::TapKey(20); Start-Sleep -Milliseconds 100 }

WLog "Starting backend & Photoshop $PsYear for 256-layer benchmark..."
Start-Process -FilePath $exe -ArgumentList '--headless' -WorkingDirectory (Split-Path $exe -Parent)
$health = $null
for ($i = 0; $i -lt 35; $i++) {
    Start-Sleep -Seconds 1
    try { $health = Get-Api 'health'; if ($health.ready) { break } } catch {}
}
if (-not $health -or -not $health.ready) { throw 'Backend not ready' }

$psProc = Start-Process -FilePath $psExe -PassThru
$com = $null; $st = $null
for ($i = 0; $i -lt 55; $i++) {
    Start-Sleep -Seconds 1
    $dlg = [BenchWin32]::FindGpuWarningDialog($psProc.Id)
    if ($dlg -ne [IntPtr]::Zero) {
        [BenchWin32]::SetForegroundWindow($dlg) | Out-Null; Start-Sleep -Milliseconds 250
        [BenchWin32]::TapKey(13); Start-Sleep -Milliseconds 400
        if ([BenchWin32]::FindGpuWarningDialog($psProc.Id) -ne [IntPtr]::Zero) {
            [BenchWin32]::PostMessage($dlg, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        }
        continue
    }
    if (-not $com) {
        foreach ($k in @($progId, 'Photoshop.Application')) {
            try { $com = [Runtime.InteropServices.Marshal]::GetActiveObject($k); break } catch {}
        }
    }
    try { $st = Get-Api 'status' } catch {}
    if ($com -and $st -and $st.photoshop.uxp_ready -and $st.menu.ready) { break }
}
if (-not $com -or -not $st.photoshop.uxp_ready) { throw 'COM or UXP failed' }
WLog "Connected PS $($com.Version), Backend $($health.version), UXP $($st.uxp.version)"

$psdPath = 'C:\PS-QA\synthetic-256.psd'
$create256Jsx = @"
function makeRectShape(name, x, y, w, h, r, g, b) {
    var d = new ActionDescriptor();
    var ref = new ActionReference();
    ref.putClass(stringIDToTypeID("contentLayer"));
    d.putReference(charIDToTypeID("null"), ref);
    var desc = new ActionDescriptor();
    var col = new ActionDescriptor();
    var rgb = new ActionDescriptor();
    rgb.putDouble(charIDToTypeID("Rd  "), r);
    rgb.putDouble(charIDToTypeID("Grn "), g);
    rgb.putDouble(charIDToTypeID("Bl  "), b);
    col.putObject(charIDToTypeID("Clr "), charIDToTypeID("RGBC"), rgb);
    desc.putObject(charIDToTypeID("Type"), stringIDToTypeID("solidColorLayer"), col);
    var rect = new ActionDescriptor();
    rect.putUnitDouble(charIDToTypeID("Top "), charIDToTypeID("#Pxl"), y);
    rect.putUnitDouble(charIDToTypeID("Left"), charIDToTypeID("#Pxl"), x);
    rect.putUnitDouble(charIDToTypeID("Btom"), charIDToTypeID("#Pxl"), y + h);
    rect.putUnitDouble(charIDToTypeID("Rght"), charIDToTypeID("#Pxl"), x + w);
    desc.putObject(charIDToTypeID("Shp "), charIDToTypeID("Rctn"), rect);
    d.putObject(charIDToTypeID("Usng"), stringIDToTypeID("contentLayer"), desc);
    executeAction(charIDToTypeID("Mk  "), d, DialogModes.NO);
    app.activeDocument.activeLayer.name = name;
}
function getLayerId() {
    var ref = new ActionReference();
    ref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("LyrI"));
    ref.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
    return executeActionGet(ref).getInteger(charIDToTypeID("LyrI"));
}
function applyDropShadow() {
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
    ds.putUnitDouble(charIDToTypeID("Opct"), charIDToTypeID("#Prc"), 60.0);
    ds.putBoolean(charIDToTypeID("uglg"), true);
    ds.putUnitDouble(charIDToTypeID("lagl"), charIDToTypeID("#Ang"), 120.0);
    ds.putUnitDouble(charIDToTypeID("Dstn"), charIDToTypeID("#Pxl"), 10.0);
    ds.putUnitDouble(charIDToTypeID("Ckmt"), charIDToTypeID("#Pxl"), 0.0);
    ds.putUnitDouble(charIDToTypeID("blur"), charIDToTypeID("#Pxl"), 14.0);
    fx.putObject(charIDToTypeID("DrSh"), charIDToTypeID("DrSh"), ds);
    d.putObject(charIDToTypeID("T   "), charIDToTypeID("Lefx"), fx);
    executeAction(charIDToTypeID("setd"), d, DialogModes.NO);
}
var doc = app.documents.add(UnitValue(1600,"px"), UnitValue(1000,"px"), 72, "Synthetic-256", NewDocumentMode.RGB, DocumentFill.WHITE);
var allIds = [];
var idx = 0;
for (var g = 0; g < 8; g++) {
    var grp = doc.layerSets.add();
    grp.name = "Group_" + g;
    doc.activeLayer = grp;
    for (var k = 0; k < 32; k++) {
        var col = idx % 16;
        var row = Math.floor(idx / 16);
        makeRectShape("S_" + g + "_" + k, 40 + col * 92, 40 + row * 56, 76, 44, (g * 31) % 240, (k * 7 + 40) % 240, (idx * 3 + 80) % 240);
        allIds.push(getLayerId());
        idx++;
    }
}
// Source styled layer: last layer created (Group_7 / S_7_31)
applyDropShadow();
var srcId = allIds[allIds.length - 1];
// Same-group 3 targets in Group_7: S_7_20, S_7_21, S_7_22
var sameIds = [allIds[7*32 + 20], allIds[7*32 + 21], allIds[7*32 + 22]];
// Cross-group 3 targets across Group_1, Group_3, Group_5
var crossIds = [allIds[1*32 + 10], allIds[3*32 + 10], allIds[5*32 + 10]];
// Select anchor in Group_7: S_7_15 (has neighbor above S_7_16 and below S_7_14)
var anchorId = allIds[7*32 + 15];
var aboveId  = allIds[7*32 + 16];
var belowId  = allIds[7*32 + 14];
srcId + "|" + sameIds.join(",") + "|" + crossIds.join(",") + "|" + anchorId + "|" + aboveId + "|" + belowId + "|" + allIds.length;
"@

WLog "Generating synthetic 256-layer (8 groups x 32 vector shapes) document..."
$swGen = [Diagnostics.Stopwatch]::StartNew()
$metaRaw = $com.DoJavaScript($create256Jsx)
WLog ("Generated 256-layer doc in {0:N1}s: {1}" -f $swGen.Elapsed.TotalSeconds, $metaRaw.Trim())

$mp = $metaRaw.Trim().Split('|')
$srcId    = [int]$mp[0]
$sameIds  = $mp[1].Split(',') | ForEach-Object { [int]$_ }
$crossIds = $mp[2].Split(',') | ForEach-Object { [int]$_ }
$anchorId = [int]$mp[3]
$aboveId  = [int]$mp[4]
$belowId  = [int]$mp[5]
$totalLayers = [int]$mp[6]

$psMain = [BenchWin32]::FindPsMainWindow($psProc.Id)
[BenchWin32]::ShowWindow($psMain, 3) | Out-Null
[BenchWin32]::SetForegroundWindow($psMain) | Out-Null
Start-Sleep -Milliseconds 600

$serviceLog = Join-Path $st.data_dir 'service.log'

function Select-LayersByIds([int[]]$ids) {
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
    $null = $com.DoJavaScript($jsx)
}

function Count-FxOnIds([int[]]$ids) {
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
    return [int]($com.DoJavaScript($jsx).Trim())
}

function Get-ActiveLayerId {
    return [int]($com.DoJavaScript('var r=new ActionReference();r.putProperty(charIDToTypeID("Prpr"),charIDToTypeID("LyrI"));r.putEnumerated(charIDToTypeID("Lyr "),charIDToTypeID("Ordn"),charIDToTypeID("Trgt"));executeActionGet(r).getInteger(charIDToTypeID("LyrI"));').Trim())
}

$bench = [ordered]@{
    timestamp    = (Get-Date -Format o)
    ps_version   = $com.Version
    backend      = $health.version
    uxp          = $st.uxp.version
    screen       = '1920x1080'
    total_layers = $totalLayers
    profiles     = @()
}

try {
    foreach ($mode in @('Normal', 'LowCpu')) {
        WLog "=== 256-Layer Benchmark [$mode] ==="
        Set-ResourceMode $psProc.Id ($mode -eq 'LowCpu')
        Start-Sleep -Milliseconds 300

        # 1. Copy style from srcId via CapsLock+C (grants NativeStyleLock)
        Select-LayersByIds @($srcId)
        [BenchWin32]::SetForegroundWindow($psMain) | Out-Null
        Start-Sleep -Milliseconds 300
        $null = Wait-Idle
        [BenchWin32]::SendChord(20, 67) # CapsLock+C
        Start-Sleep -Milliseconds 1500
        $null = Wait-Idle
        Start-Sleep -Milliseconds 600 # allow NativeStyleLock.refresh() to publish config

        # 2. Same-group 3-layer paste (0.4.786 CapsLock+V native path)
        Select-LayersByIds $sameIds
        [BenchWin32]::SetForegroundWindow($psMain) | Out-Null
        Start-Sleep -Milliseconds 250
        $off = (Get-Item $serviceLog).Length
        $sw = [Diagnostics.Stopwatch]::StartNew()
        [BenchWin32]::SendChord(20, 86) # CapsLock+V
        $recSame = $null
        while ($sw.ElapsedMilliseconds -lt 8000) {
            Start-Sleep -Milliseconds 40
            $c = Read-LogFrom $serviceLog $off
            if ($c -match 'Native style receipt (\{[^\r\n]+\})') { $recSame = $Matches[1] | ConvertFrom-Json; break }
        }
        $wallSame = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        $null = Wait-Idle
        $fxSame = Count-FxOnIds $sameIds
        $fxSameUndo = $fxSame
        if ($fxSame -gt 0) {
            $null = $com.DoJavaScript('executeAction(charIDToTypeID("undo"), undefined, DialogModes.NO);')
            Start-Sleep -Milliseconds 250
            $fxSameUndo = Count-FxOnIds $sameIds
        }

        # 3. Cross-group 3-layer paste (0.4.786 CapsLock+V native path)
        Select-LayersByIds $crossIds
        [BenchWin32]::SetForegroundWindow($psMain) | Out-Null
        Start-Sleep -Milliseconds 250
        $off = (Get-Item $serviceLog).Length
        $sw = [Diagnostics.Stopwatch]::StartNew()
        [BenchWin32]::SendChord(20, 86) # CapsLock+V
        $recCross = $null
        while ($sw.ElapsedMilliseconds -lt 8000) {
            Start-Sleep -Milliseconds 40
            $c = Read-LogFrom $serviceLog $off
            if ($c -match 'Native style receipt (\{[^\r\n]+\})') { $recCross = $Matches[1] | ConvertFrom-Json; break }
        }
        $wallCross = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        $null = Wait-Idle
        $fxCross = Count-FxOnIds $crossIds
        $fxCrossUndo = $fxCross
        if ($fxCross -gt 0) {
            $null = $com.DoJavaScript('executeAction(charIDToTypeID("undo"), undefined, DialogModes.NO);')
            Start-Sleep -Milliseconds 250
            $fxCrossUndo = Count-FxOnIds $crossIds
        }

        # 4. Select Above (CapsLock+W) from anchorId -> aboveId
        Select-LayersByIds @($anchorId)
        [BenchWin32]::SetForegroundWindow($psMain) | Out-Null
        Start-Sleep -Milliseconds 200
        $off = (Get-Item $serviceLog).Length
        $sw = [Diagnostics.Stopwatch]::StartNew()
        [BenchWin32]::SendChord(20, 87) # CapsLock+W
        $recW = $null
        while ($sw.ElapsedMilliseconds -lt 6000) {
            Start-Sleep -Milliseconds 30
            $c = Read-LogFrom $serviceLog $off
            if ($c -match 'Native layer receipt (\{[^\r\n]+\})') { $recW = $Matches[1] | ConvertFrom-Json; break }
        }
        $wallW = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        $gotAbove = Get-ActiveLayerId

        # 5. Select Below (CapsLock+S) from anchorId -> belowId
        Select-LayersByIds @($anchorId)
        [BenchWin32]::SetForegroundWindow($psMain) | Out-Null
        Start-Sleep -Milliseconds 200
        $off = (Get-Item $serviceLog).Length
        $sw = [Diagnostics.Stopwatch]::StartNew()
        [BenchWin32]::SendChord(20, 83) # CapsLock+S
        $recS = $null
        while ($sw.ElapsedMilliseconds -lt 6000) {
            Start-Sleep -Milliseconds 30
            $c = Read-LogFrom $serviceLog $off
            if ($c -match 'Native layer receipt (\{[^\r\n]+\})') { $recS = $Matches[1] | ConvertFrom-Json; break }
        }
        $wallS = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        $gotBelow = Get-ActiveLayerId

        WLog ("  [$mode] Same3Paste: native={0}ms wall={1}ms fx={2}->undo={3} | Cross3Paste: native={4}ms wall={5}ms fx={6}->undo={7}" -f $recSame.elapsed_ms, $wallSame, $fxSame, $fxSameUndo, $recCross.elapsed_ms, $wallCross, $fxCross, $fxCrossUndo)
        WLog ("  [$mode] SelectAbove: native={0}ms wall={1}ms ok={2} | SelectBelow: native={3}ms wall={4}ms ok={5}" -f $recW.elapsed_ms, $wallW, ($gotAbove -eq $aboveId), $recS.elapsed_ms, $wallS, ($gotBelow -eq $belowId))

        $bench.profiles += [ordered]@{
            mode = $mode
            same_group_paste = [ordered]@{
                ok = ($null -ne $recSame -and $recSame.outcome -eq 'verified' -and $fxSame -eq 3 -and $fxSameUndo -eq 0)
                native_ms = if ($recSame) { $recSame.elapsed_ms } else { $null }
                wall_ms = $wallSame
                fx_after = $fxSame; fx_undo = $fxSameUndo
            }
            cross_group_paste = [ordered]@{
                ok = ($null -ne $recCross -and $recCross.outcome -eq 'verified' -and $fxCross -eq 3 -and $fxCrossUndo -eq 0)
                native_ms = if ($recCross) { $recCross.elapsed_ms } else { $null }
                wall_ms = $wallCross
                fx_after = $fxCross; fx_undo = $fxCrossUndo
            }
            select_above = [ordered]@{
                ok = ($null -ne $recW -and $recW.outcome -eq 'verified' -and $gotAbove -eq $aboveId)
                native_ms = if ($recW) { $recW.elapsed_ms } else { $null }
                wall_ms = $wallW
            }
            select_below = [ordered]@{
                ok = ($null -ne $recS -and $recS.outcome -eq 'verified' -and $gotBelow -eq $belowId)
                native_ms = if ($recS) { $recS.elapsed_ms } else { $null }
                wall_ms = $wallS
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

$bench | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath 'C:\PS-QA\bench256-report.json' -Encoding UTF8
WLog 'BENCH256_DONE'
