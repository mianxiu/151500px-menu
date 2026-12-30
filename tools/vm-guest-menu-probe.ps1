# Dot-sourced by vm-guest-real-psd.ps1 in the verified guest desktop.
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Threading;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;

public static class QaMenuProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h,uint flag);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT rect);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr arg);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr arg);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder b,int size);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(Point pt);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x,int y);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
    [DllImport("dwmapi.dll")] static extern int DwmFlush();
    static string ClassName(IntPtr h) {
        var sb = new StringBuilder(128); GetClassName(h, sb, 128); return sb.ToString();
    }
    static int Owner(IntPtr h) { int pid; GetWindowThreadProcessId(h,out pid); return pid; }
    static IntPtr ChildLayersList(IntPtr root) {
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
    public static IntPtr FindLayersList(IntPtr root) {
        int pid=Owner(root);
        if (pid==0) return IntPtr.Zero;
        var list=ChildLayersList(root);
        if (list!=IntPtr.Zero) return list;
        // A detached palette has its own top-level window. Never choose
        // between ambiguous candidates, even in the same process.
        EnumWindows((h,unused)=>{
            if (h==root || Owner(h)!=pid || !IsWindowVisible(h)) return true;
            var candidate=ChildLayersList(h);
            if (candidate==IntPtr.Zero) return true;
            if (list!=IntPtr.Zero && list!=candidate) { list=IntPtr.Zero; return false; }
            list=candidate;
            return true;
        },IntPtr.Zero);
        return list;
    }


    [StructLayout(LayoutKind.Sequential)] struct GuiThread {
        public uint size, flags;
        public IntPtr active, focus, capture, menu, move, caret;
        public RECT caretRect;
    }
    [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint thread,ref GuiThread info);
    [DllImport("user32.dll")] static extern IntPtr GetKeyboardLayout(uint thread);
    [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    public static long Layout(IntPtr main) {
        int pid;
        return GetKeyboardLayout(GetWindowThreadProcessId(main,out pid)).ToInt64();
    }
    public static IntPtr Focus(IntPtr main) {
        int pid;
        var state=new GuiThread();
        state.size=(uint)Marshal.SizeOf(state);
        return GetGUIThreadInfo(GetWindowThreadProcessId(main,out pid),ref state)?state.focus:IntPtr.Zero;
    }
    public static IntPtr VerifiedEditorRoot(IntPtr main, int pid, IntPtr control) {
        var front=GetForegroundWindow();
        if (control==IntPtr.Zero || Owner(main)!=pid || Owner(control)!=pid ||
            Owner(front)!=pid || GetAncestor(control,2)!=front ||
            (front!=main && ClassName(front)!="OWL.Dock") ||
            ClassName(control)!="Edit" || !IsWindowVisible(control) ||
            !IsWindowEnabled(control) || Focus(front)!=control) return IntPtr.Zero;
        return front;
    }
    public static IntPtr ClickLayerNumber(IntPtr main, int pid) {
        var list=FindLayersList(main);
        if (list==IntPtr.Zero || Owner(list)!=pid || GetForegroundWindow()!=main) return IntPtr.Zero;
        IntPtr field=IntPtr.Zero;
        EnumChildWindows(GetParent(list),(h,unused)=>{
            int id=GetDlgCtrlID(h);
            RECT bounds;
            if ((id==6093 || id==6097 || id==6092 || id==6037 || id==6038) &&
                // The Edit can be nested inside a child row of this palette.
                ClassName(h)=="Edit" &&
                IsWindowVisible(h) && IsWindowEnabled(h) && Owner(h)==pid && GetWindowRect(h,out bounds) &&
                WindowFromPoint(new Point((bounds.Left+bounds.Right)/2,(bounds.Top+bounds.Bottom)/2))==h)
                field=h;
            return field==IntPtr.Zero;
        },IntPtr.Zero);
        RECT r;
        if (field==IntPtr.Zero || !GetWindowRect(field,out r)) return IntPtr.Zero;
        var point=new Point((r.Left+r.Right)/2,(r.Top+r.Bottom)/2);
        if (WindowFromPoint(point)!=field || !SetCursorPos(point.X,point.Y)) return IntPtr.Zero;
        Thread.Sleep(100);
        if (GetForegroundWindow()!=main || WindowFromPoint(point)!=field || Owner(field)!=pid) return IntPtr.Zero;
        mouse_event(2,0,0,0,UIntPtr.Zero);
        try { Thread.Sleep(45); } finally { mouse_event(4,0,0,0,UIntPtr.Zero); }
        return field;
    }
    // Pair the actual hook and Present in the service log. No screen capture.
    public static void OpenTab(IntPtr main,int psPid,IntPtr menu,int menuPid) {
        RECT rect;
        var list = FindLayersList(main);
        if (list==IntPtr.Zero || !GetWindowRect(list,out rect) || Owner(list)!=psPid ||
            Owner(menu)!=menuPid || IsWindowVisible(menu) || GetForegroundWindow()!=main)
            throw new InvalidOperationException("Layers panel / hidden menu not ready");
        int x = (rect.Left+rect.Right)/2, y=(rect.Top+rect.Bottom)/2;
        if (!SetCursorPos(x,y)) throw new InvalidOperationException("Guest cursor unavailable");
        Thread.Sleep(180);
        var screen = new Rectangle(0,0,1920,1080);
        if (WindowFromPoint(new Point(x,y))!=list || Owner(list)!=psPid || GetForegroundWindow()!=main)
            throw new InvalidOperationException("Layers panel obscured");
        var watch=Stopwatch.StartNew();
        keybd_event(9,15,0,UIntPtr.Zero);
        try {Thread.Sleep(24);} finally {keybd_event(9,15,2,UIntPtr.Zero);}
        while(watch.ElapsedMilliseconds<4000) {
            if (!IsWindowVisible(menu) || !GetWindowRect(menu,out rect)) {Thread.Sleep(2); continue;}
            if (Owner(menu)!=menuPid) throw new InvalidOperationException("Menu owner changed");
            var box=Rectangle.Intersect(Rectangle.FromLTRB(rect.Left,rect.Top,rect.Right,rect.Bottom),screen);
            if (box.Width<32 || box.Height<32) { Thread.Sleep(5);continue; }
            if (DwmFlush()!=0) throw new InvalidOperationException("No composited desktop");
            return;
        }
        throw new TimeoutException("Tab did not show the menu window");
    }
    static volatile bool stop;
    static Thread load;
    public static void BeginLoad() {
        stop=false;
        load=new Thread(delegate() {
            while (!stop) { Thread.SpinWait(180000); Thread.Sleep(1); }
        });
        load.IsBackground=true;
        load.Priority=ThreadPriority.BelowNormal;
        load.Start();
    }
    public static void EndLoad() {stop=true; if(load!=null) load.Join(1000);}
}
'@

function Invoke-MenuProbe([int]$minutes, [int]$minimum) {
    $menu = [IntPtr][long]$st.menu.hwnd
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $times = [Collections.Generic.List[double]]::new()
    $pairs = [Collections.Generic.List[object]]::new()
    $eventPath = Join-Path $st.data_dir 'hook-events.jsonl'
    $focus = [Windows.Forms.Form]::new()
    $focus.Text = 'PS-QA focus check'
    $focus.TopMost = $true
    try {
        if ($minutes) { [QaMenuProbe]::BeginLoad() }
        do {
            $null = Wait-Idle
            Select-Layers @($fixture.anchor)
            # COM selection can reactivate Photoshop after the call returns.
            Start-Sleep -Milliseconds 600
            Confirm-Foreground @($fixture.anchor)
            $focus.Show()
            $focus.Activate()
            [Windows.Forms.Application]::DoEvents()
            [void][RealPsdWin32]::SetForegroundWindow($focus.Handle)
            for ($n = 0; $n -lt 10; $n++) {
                [Windows.Forms.Application]::DoEvents()
                Start-Sleep -Milliseconds 70
                if ([RealPsdWin32]::GetForegroundWindow() -eq $focus.Handle) { break }
            }
            # In a reused desktop Windows can keep PS foreground. Only minimize
            # the verified PS main window and restore it before any key press.
            if ([RealPsdWin32]::GetForegroundWindow() -eq $psMain -and
                [RealPsdWin32]::WindowPid($psMain) -eq $psProc.Id -and !$psProc.HasExited) {
                try {
                    [void][RealPsdWin32]::ShowWindowAsync($psMain, 6)
                    for ($n = 0; $n -lt 12; $n++) {
                        [Windows.Forms.Application]::DoEvents()
                        Start-Sleep -Milliseconds 80
                        if ([RealPsdWin32]::IsIconic($psMain) -and [RealPsdWin32]::GetForegroundWindow() -eq $focus.Handle) { break }
                        $focus.Activate()
                    }
                    if ($n -eq 12) { throw "No guest focus transition, expected=$($focus.Handle) observed=$([RealPsdWin32]::GetForegroundWindow())" }
                    Write-ProbeLog "Tab $mode switched via minimized Photoshop"
                } finally {
                    if (!$psProc.HasExited -and [RealPsdWin32]::WindowPid($psMain) -eq $psProc.Id) {
                        [void][RealPsdWin32]::ShowWindowAsync($psMain, 9)
                        Start-Sleep -Milliseconds 420
                    }
                }
            } elseif ([RealPsdWin32]::GetForegroundWindow() -ne $focus.Handle) {
                throw 'Guest focus switch was not confirmed'
            }
            $focus.Hide()
            [RealPsdWin32]::SetForegroundWindow($psMain) | Out-Null
            Start-Sleep -Milliseconds 420
            Confirm-Foreground @($fixture.anchor)
            $startTick = [RealPsdWin32]::GetTickCount64()
            [QaMenuProbe]::OpenTab($psMain,$psProc.Id,$menu,$components.menu)
            $ready = $false
            $sw = [Diagnostics.Stopwatch]::StartNew()
            do {
                $s = Wait-Idle
                $ctx = $s.photoshop.layer_context
                if ($s.menu.visible -and $s.menu.hwnd -eq $menu.ToInt64() -and $ctx.document_id -eq $docId -and
                    ($ctx.layer_ids -join ',') -eq [string]$fixture.anchor) { $ready = $true; break }
                Start-Sleep -Milliseconds 40
            } while ($sw.ElapsedMilliseconds -lt 4200)
            if (-not $ready) { throw 'Menu did not match the expected document and layer' }
            # A visible window or a stale layer cache does not establish delivery.
            # Accept exactly one new hook, its first successful Present and its own data.
            do {
                $rows = @(Get-Content -LiteralPath $eventPath -Encoding UTF8 -Tail 40 |
                    ForEach-Object { $_ | ConvertFrom-Json } |
                    Where-Object { $_.hook_tick_ms -ge $startTick })
                $frames = @($rows | Where-Object type -eq 'menu.e2e')
                $data = @($rows | Where-Object type -eq 'menu.data_ready')
                if ($frames.Count -and $data.Count) { break }
                Start-Sleep -Milliseconds 40
            } while ($sw.ElapsedMilliseconds -lt 4200)
            $frame = $frames[0]
            $packet = $data[0]
            if ($frames.Count -ne 1 -or $data.Count -ne 1 -or !$frame.epoch -or
                $frame.epoch -ne $packet.epoch -or $frame.hook_tick_ms -ne $packet.hook_tick_ms -or
                $frame.hook_tick_ms -gt [RealPsdWin32]::GetTickCount64() -or
                $null -eq $frame.e2e_ms -or $null -eq $packet.data_ready_ms) {
                throw 'Missing or ambiguous menu frame/data pair. Preserve the original observations.'
            }
            $ms = [double]$frame.e2e_ms
            $s = Wait-Idle
            if (!$s.menu.visible -or $s.menu.hwnd -ne $menu.ToInt64() -or
                $s.photoshop.layer_context.document_id -ne $docId -or
                ($s.photoshop.layer_context.layer_ids -join ',') -ne [string]$fixture.anchor) {
                throw 'Target changed before dismissal'
            }
            $front = [RealPsdWin32]::GetForegroundWindow()
            if ($front -ne $menu -and $front -ne $psMain) { throw 'Menu lost focus before Esc' }
            [RealPsdWin32]::TapKey($front,27)
            Start-Sleep -Milliseconds 350
            if ([RealPsdWin32]::IsWindowVisible($menu) -or (Wait-Idle).menu.visible) { throw 'Esc did not close menu' }
            $pairs.Add(@{frame=$frame; data=$packet; memory_closed=Get-BenchmarkMemory})
            $times.Add($ms)
            Write-ProbeLog "Tab $mode #$($times.Count) hook to Present $ms ms, data $($packet.data_ready_ms) ms, matched and dismissed"
            if ($minutes) {
                $direction = if ($times.Count % 2) { 'selectAbove' } else { 'selectBelow' }
                $select = $cases | Where-Object { $_.command -eq $direction }
                if (@($select).Count -ne 1) { throw 'Missing load-test selection case' }
                $actual = Invoke-Shortcut $select
                Write-ProbeLog "Load $($select.command) $($actual.request) $($actual.native_ms) ms"
                Start-Sleep -Milliseconds 850
            }
        } while ($times.Count -lt $minimum -or $timer.Elapsed.TotalMinutes -lt $minutes)
    } finally {
        [QaMenuProbe]::EndLoad()
        $focus.Dispose()
    }
    return [ordered]@{timing='hook_to_present'; samples=$times.ToArray(); pairs=$pairs.ToArray()
        present_ms=Get-Stats $times.ToArray(); data_ms=Get-Stats @($pairs | ForEach-Object { $_.data.data_ready_ms })
        seconds=[math]::Round($timer.Elapsed.TotalSeconds,1); loaded=($minutes -gt 0)}
}

# Record the product's own TSF observations without altering the selected
# language. Use only an identified Edit in Photoshop's Layers palette.
function Get-InputSample([string]$expected, [IntPtr]$editor = [IntPtr]::Zero) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $ime = (Wait-Idle).input_language
        $root = $psMain
        if ($editor -ne [IntPtr]::Zero) {
            $root = [QaMenuProbe]::VerifiedEditorRoot($psMain,$psProc.Id,$editor)
            if ($root -eq [IntPtr]::Zero) { throw 'Numeric editor focus not confirmed' }
        }
        $layout = [QaMenuProbe]::Layout($root)
        $focus = [QaMenuProbe]::Focus($root)
        if ([RealPsdWin32]::GetForegroundWindow() -ne $root -or
            ($editor -ne [IntPtr]::Zero -and $focus -ne $editor) -or
            [RealPsdWin32]::WindowPid($focus) -ne $psProc.Id) { throw 'Photoshop lost focus during input check' }
        $state = [ordered]@{layout=$layout; reported_layout=$ime.keyboard_layout; focus=$focus.ToInt64()
            class=[RealPsdWin32]::ClassName($focus); state=$ime.state; tsf=$ime.tsf_state; disabled=$ime.tsf_disabled
            binding=$ime.frame_binding; focus_policy=$ime.focus_policy; himc_null=$ime.policy_himc_null
            policy_windows=$ime.policy_windows; pending=[bool]$ime.pending; residual=[bool]$ime.policy_residual}
        if ($state.pending -or $state.residual) { throw 'IME operation pending or restoration not verified' }
        if ($state.state -eq $expected -and $layout -eq $state.reported_layout -and
            (($expected -eq 'input' -and $state.tsf -eq 'NotDisabled') -or
             ($expected -eq 'non-input' -and $state.tsf -eq 'DisabledVerified'))) { break }
        Start-Sleep -Milliseconds 90
    } while ($timer.ElapsedMilliseconds -lt 2500)
    return $state
}

function Test-PinyinFocus {
    $before = Get-InputSample 'non-input'
    $result = [ordered]@{verified=$false; before=$before}
    $pinyin = '0804:{81D4E9C9-1D3B-41BC-9E6C-4B40BF79E35E}{FA550B04-5AD7-411F-A5AC-CA038EC515D7}'
    $chinese = @((Get-WinUserLanguageList).InputMethodTips | Where-Object { $_ -like '0804:*' })
    if ($chinese.Count -ne 1 -or $chinese[0] -ne $pinyin -or ($before.layout -band 65535) -ne 2052) {
        $result.reason='Microsoft Pinyin not uniquely active on the Photoshop thread'
        return $result
    }
    $history = Get-PsdHistoryId
    $selected = Get-SelectedIds
    $control = [QaMenuProbe]::ClickLayerNumber($psMain,$psProc.Id)
    if ($control -eq [IntPtr]::Zero) { $result.reason='No unobstructed numeric Edit'; return $result }
    try {
        $edit = Get-InputSample 'input' $control
        $result.edit = $edit
    } finally {
        $editorRoot = [QaMenuProbe]::VerifiedEditorRoot($psMain,$psProc.Id,$control)
        if ($editorRoot -ne [IntPtr]::Zero) {
            [RealPsdWin32]::TapKey($editorRoot,27)
            Start-Sleep -Milliseconds 300
            if ($editorRoot -ne $psMain -and [RealPsdWin32]::GetForegroundWindow() -eq $editorRoot) {
                [void][RealPsdWin32]::SetForegroundWindow($psMain)
                Start-Sleep -Milliseconds 300
            }
        }
    }
    $after = Get-InputSample 'non-input'
    $result.after = $after
    if ((Get-PsdHistoryId) -ne $history -or (Get-SelectedIds) -ne $selected) { throw 'Numeric focus changed document or selection' }
    $result.input_restored = $edit.state -eq 'input' -and $edit.focus -eq $control.ToInt64() -and
        $edit.tsf -eq 'NotDisabled' -and $edit.disabled -eq $false -and $edit.layout -eq $before.layout
    $result.verified = $before.tsf -eq 'DisabledVerified' -and $before.disabled -eq $true -and
        $edit.state -eq 'input' -and $edit.focus -eq $control.ToInt64() -and $edit.tsf -eq 'NotDisabled' -and
        $edit.disabled -eq $false -and $after.tsf -eq 'DisabledVerified' -and $after.disabled -eq $true -and
        $before.state -eq 'non-input' -and $after.state -eq 'non-input' -and
        @(@($before,$edit,$after) | Where-Object { $_.layout -ne $before.layout -or $_.reported_layout -ne $before.layout }).Count -eq 0
    $result.context_detached = $before.himc_null -eq $true -and $edit.himc_null -eq $false -and
        $after.himc_null -eq $true -and $before.policy_windows -gt 0 -and $after.policy_windows -gt 0
    if (-not $result.verified) {
        $result.reason = if ($before.tsf -eq 'NoTsfContext' -or $after.tsf -eq 'NoTsfContext') {
            'No TSF context outside Edit. IMM detachment alone cannot prove TSF disablement.'
        } else { 'Input state, focus or layout could not be confirmed across the transition.' }
    }
    return $result
}
