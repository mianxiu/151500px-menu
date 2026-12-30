# Offline contract tests. No Hyper-V calls, Photoshop, input injection or elevation.
$ErrorActionPreference = 'Stop'
$checks = 0
function Assert-Condition($ok, $message) {
    if (-not $ok) { throw $message }
    $script:checks++
}
function Assert-Rejected([scriptblock]$action, [string]$pattern) {
    try { & $action } catch {
        if ($_.Exception.Message -notmatch $pattern) { throw }
        $script:checks++
        return
    }
    throw "Expected rejection: $pattern"
}

$functions = @{}
foreach ($name in 'test-vm', 'vm-bench-256', 'vm-guest-bench-256', 'vm-real-psd-bench', 'vm-guest-real-psd',
                  'vm-acceptance','vm-guest-accept','vm-guest-menu-probe','vm-install-pinyin',
                  'vm-lock','vm-guest-quit','vm-guest-components','vm-guest-flow') {
    $path = Join-Path $PSScriptRoot "$name.ps1"
    $errors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($path, [ref]$null, [ref]$errors)
    Assert-Condition (-not $errors) "$name syntax: $errors"
    Assert-Condition ($ast.Extent.Text -notmatch 'Stop-Process|Stop-VM .*(-TurnOff|-Force)') "No unverified termination in $name"
    foreach ($fn in $ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst]}, $true)) {
        $functions[$fn.Name] = $fn.Extent.Text
    }
    if ($name -eq 'test-vm') { continue }
    Assert-Condition ($ast.Extent.Text -notmatch 'Mount-VHD|Set-VMHost|Set-VMHardDiskDrive|New-VHD|Stop-Process|Checkpoint-VM') "Unexpected host or process changes in $name"
}
foreach ($name in 'Assert-TestVmIsolation', 'Get-Stats', 'Get-LogCursor', 'Read-LogFrom', 'Read-BenchmarkLog', 'Invoke-Shortcut',
                  'Confirm-PasteAndUndo', 'Assert-BenchmarkResult', 'Set-ResourceMode', 'Write-ProbeLog','Read-PsdState','Complete-RetiredMenu','Get-GuestBackendProcesses') {
    . ([scriptblock]::Create($functions[$name]))
}

# The nested Deploy of the same test run can reacquire the gate. A second
# PowerShell runspace (a different thread) must not acquire it concurrently.
$gateScript = (Get-Content -LiteralPath "$PSScriptRoot\vm-lock.ps1" -Raw).Replace(
    'Global\151500px-menu.PS-QA-22', "Local\PSQA-test-$([guid]::NewGuid())")
$owner = & ([scriptblock]::Create($gateScript))
try {
    $nested = & ([scriptblock]::Create($gateScript))
    $nested.ReleaseMutex()
    $nested.Dispose()
    $peer = [powershell]::Create()
    try {
        $null = $peer.AddScript('param($code) try { & ([scriptblock]::Create($code)) } catch { $_.Exception.Message }').AddArgument($gateScript)
        $response = @($peer.Invoke())
        Assert-Condition ($response.Count -eq 1 -and $response[0] -match 'in use') 'Concurrent deployment must be rejected'
    } finally { $peer.Dispose() }
} finally { $owner.ReleaseMutex(); $owner.Dispose() }
$deploy = $functions['Deploy-LatestBuild']
Assert-Condition ($deploy -match 'vm-guest-quit.ps1' -and $deploy -notmatch '/api/shutdown|Remove-Item[^\n]*staging') 'Deploy preserves verified staging and requires idle shutdown'
Assert-Condition ($deploy -match 'PackageSha256' -and $deploy -match 'Get-ScheduledTask') 'Deploy must honor pinned packages and live tasks'

$VmRoot = 'F:\PS-QA\VM'
$GuestUser = 'PSQA'
$vm = @{Name='PS-QA-22'}
$activeVhd = "$VmRoot\PS-QA-Active.vhdx"
$goldenVhd = "$VmRoot\PS-QA-Combined.vhdx"
$disk = $activeVhd
$readonlyBase = $true
$network = $false
function Get-VMHardDiskDrive { @{Path=$disk} }
function Get-VMNetworkAdapter { if ($network) { 'NIC' } }
function Get-VMDvdDrive { if ($media) { @{Path=$media} } }
function Get-Item { @{IsReadOnly=$readonlyBase;Length=0} }
function Get-VHD($Path) {
    if ($Path -eq $activeVhd) { return @{ParentPath=$goldenVhd} }
    return @{ParentPath="$VmRoot\QA-Windows-CleanBase.vhdx"}
}
Assert-TestVmIsolation $vm
$network = $true
Assert-Rejected { Assert-TestVmIsolation $vm } 'no network'
$network = $false
$media = 'test.iso'
Assert-Rejected { Assert-TestVmIsolation $vm } 'no mounted media'
$media = $null
$disk = $goldenVhd
Assert-Rejected { Assert-TestVmIsolation $vm } 'active test disk'
$disk = $activeVhd
$readonlyBase = $false
Assert-Rejected { Assert-TestVmIsolation $vm } 'baseline'
Assert-Rejected { Assert-TestVmIsolation @{Name='Unrelated'} } 'PS-QA-22'

$stats = Get-Stats @(7,1,2,4)
Assert-Condition ($stats.median -eq 3 -and $stats.p95 -eq 7 -and $stats.max -eq 7 -and $stats.n -eq 4) 'Even sample statistics'
Assert-Condition ((Get-Stats @(9)).median -eq 9) 'Single sample'
Assert-Condition ((Get-Stats (1..20)).p95 -eq 19) 'Nearest-rank P95'

# A simultaneous observer must not abort a completed Photoshop operation.
$runLog = [IO.Path]::GetTempFileName()
try {
    $reader = [IO.File]::Open($runLog,'Open','Read','ReadWrite')
    try { Write-ProbeLog 'sample 1'; Write-ProbeLog 'sample 2' } finally { $reader.Dispose() }
    Assert-Condition (([IO.File]::ReadAllLines($runLog) -join ',') -eq 'sample 1,sample 2') 'Shared log reader'
} finally { [IO.File]::Delete($runLog) }

# The first line of a rotated service.log may be the only receipt. The
# previous log must still identify the marker taken before the chord.
$serviceLog = [IO.Path]::GetTempFileName()
try {
    $old = ('x' * 600) + 'Native layer receipt {stale}'
    $pattern = 'Native layer receipt (\{[^}]+\})'
    [IO.File]::WriteAllText($serviceLog,$old)
    $cursor = Get-LogCursor $serviceLog
    Assert-Condition ((Read-LogFrom $serviceLog $cursor) -eq '') 'Ignore earlier receipts'
    [IO.File]::AppendAllText($serviceLog,'tail')
    Assert-Condition ((Read-LogFrom $serviceLog $cursor) -eq 'tail') 'Same file append'
    [IO.File]::WriteAllText("$serviceLog.1",$old + 'tail')
    [IO.File]::WriteAllText($serviceLog,'Native layer receipt {current}')
    Assert-Condition ((Read-BenchmarkLog $cursor $pattern 100) -eq '{current}') 'Receipt in new file'
    [IO.File]::AppendAllText($serviceLog,('x' * 1200))
    Assert-Condition ((Read-BenchmarkLog $cursor $pattern 100) -eq '{current}') 'New file exceeded old length'
    [IO.File]::WriteAllText("$serviceLog.1",'wrong')
    Assert-Condition ((Read-LogFrom $serviceLog $cursor) -eq '') 'Missing original cursor rejects unrelated log'
    $cursor = Get-LogCursor $serviceLog
    [IO.File]::WriteAllText("$serviceLog.1",[IO.File]::ReadAllText($serviceLog) + 'Native layer receipt {tail}')
    [IO.File]::WriteAllText($serviceLog,'after')
    Assert-Condition ((Read-BenchmarkLog $cursor $pattern 100) -eq '{tail}') 'Receipt before rollover'
    Assert-Condition ((Read-LogFrom "$serviceLog.missing" $cursor) -eq '') 'Gap between log files'
} finally {
    [IO.File]::Delete($serviceLog)
    [IO.File]::Delete("$serviceLog.1")
}

# Simulate a missing process without touching real processor affinities.
$survivor = [pscustomobject]@{HasExited=$false; ProcessorAffinity=[IntPtr]15; PriorityClass='Normal'}
$survivor | Add-Member -MemberType ScriptMethod -Name Refresh -Value {}
$resources = @(@{process=$survivor; mask=[long]7; priority='AboveNormal'})
Set-ResourceMode 'LowCpu'
Assert-Condition ($survivor.ProcessorAffinity.ToInt64() -eq 3 -and $survivor.PriorityClass -eq 'BelowNormal') 'CPU restriction'
Set-ResourceMode 'Normal'
Assert-Condition ($survivor.ProcessorAffinity.ToInt64() -eq 15 -and $survivor.PriorityClass -eq 'Normal') 'Full CPU profile'
$resources = @(@{process=@{Id=55;HasExited=$true}}) + $resources
Assert-Rejected { Set-ResourceMode 'Restore' } 'exited early'
Assert-Condition ($survivor.ProcessorAffinity.ToInt64() -eq 7 -and $survivor.PriorityClass -eq 'AboveNormal') 'Restore remaining processes exactly'

# Test the full receipt gate with a fake log and no system calls.
class RealPsdWin32 {
    static [int] $calls = 0
    static [uint64] GetTickCount64() { return 100 }
    static [void] SendCapsChord([IntPtr]$target, [byte]$key, [bool]$shift) { [RealPsdWin32]::calls++ }
    static [bool] IsCapsLocked() { return $false }
}
$psMain = [IntPtr]99
$psProc = @{Id=50}
$components = @{hotkey=1}
$uxpSession = 'current'
$docId = 42
$requests = [Collections.Generic.HashSet[string]]::new()
$case = @{command='selectAbove'; ids=@(650); expect='649'; vk=87}
$event = @{type='layer.direct';command='selectAbove';outcome='verified';session='current';pid=50;owner=99
    document_id=42;layer_ids=@(649);active_layer_id=649;elapsed_ms=31;tick=100;request='1-100'}
function Select-Layers {}
function Confirm-Foreground {}
function Start-Sleep {}
function Wait-Idle {}
function Get-LogCursor { @{offset=0;length=0;marker=''} }
function Read-LogFrom { 'Native layer receipt ' + ($event | ConvertTo-Json -Compress) }
Assert-Rejected { Read-BenchmarkLog 0 'Clipboard copyStyle result delivered in ([\d.]+)ms' 2 } 'Missing result'
function Get-SelectedIds { $selected }
$reads = 0
function Invoke-PsdScript($body) {
    $script:reads++
    if ($reads -eq 1) { throw [Runtime.InteropServices.COMException]::new('busy', -2147417846) }
    return '649'
}
Assert-Condition ((Read-PsdState 'read') -eq '649' -and $reads -eq 2) 'A rejected read can be sampled independently'
& {
    $clock = @{seconds=0}
    $service = @{Id=99;SessionId=1;Path='guest';HasExited=$false}
    $menu = @{Id=4;SessionId=1;Path=$null}
    function Start-Sleep($Seconds) { $clock.seconds += $Seconds }
    function Get-Process($Name, $Id) {
        if ($Id) { return $service }
        $service
        if ($clock.seconds -lt 5 -or $menu.Path) { $menu }
    }
    $processes = @(Get-GuestBackendProcesses 99 'guest')
    Assert-Condition ($processes.Count -eq 1 -and $processes[0].Id -eq 99 -and $clock.seconds -eq 5) 'Snapshot after MenuHost exit'
    $menu.Path = 'other'
    Assert-Rejected { Get-GuestBackendProcesses 99 'guest' } 'path or session'
    $menu.Path = 'guest'
    $menu.SessionId = 2
    Assert-Rejected { Get-GuestBackendProcesses 99 'guest' } 'path or session'
    $service.HasExited = $true
    Assert-Rejected { Get-GuestBackendProcesses 99 'guest' } 'Service exited'
    $clock.seconds = 0
    Assert-Rejected { Get-GuestBackendProcesses 0 'guest' } 'path or session'
    Assert-Condition ($clock.seconds -eq 0) 'Pre-deploy check must not wait for unrelated processes'
}
Assert-Rejected { Complete-RetiredMenu @{Id=5} 99 4 } 'Cannot confirm'
Assert-Condition ($functions['Complete-RetiredMenu'] -match 'Detaching idle windowless MenuHost after EOF' -and
    $functions['Complete-RetiredMenu'] -match 'ParentProcessId' -and $functions['Complete-RetiredMenu'] -match 'MainWindowHandle' -and
    $functions['Complete-RetiredMenu'] -match 'pending' -and $functions['Complete-RetiredMenu'] -match 'Threads.Count') 'Retired guest MenuHost must have identity checks'
$selected = '649'
$sample = Invoke-Shortcut $case
Assert-Condition ($sample.native_ms -eq 31 -and $requests.Count -eq 1) 'A fresh matching receipt should pass'
Assert-Rejected { Invoke-Shortcut $case } 'Unverified'
$requests.Clear()
foreach ($field in 'outcome','session','command','pid','owner','document_id','layer_ids','request','tick') {
    $original = $event[$field]
    $event[$field] = if ($original -is [string]) { 'unknown' } else { 7 }
    Assert-Rejected { Invoke-Shortcut $case } 'Unverified'
    $event[$field] = $original
}
$event.active_layer_id = 650
Assert-Rejected { Invoke-Shortcut $case } 'selection'
$requests.Clear()
$event.active_layer_id = 649
$selected = '650'
Assert-Rejected { Invoke-Shortcut $case } 'selection'
Assert-Condition ([RealPsdWin32]::calls -eq 13) 'A failed sample must not be retried'
$undoCount = 0
function Count-Fx { if ($undoCount -gt 0) { return 0 }; return 1 }
function Invoke-PsdScript($body) {
    if ($body -notmatch 'historyId\(n-1\)!==101' -or $body -notmatch 'd.activeHistoryState=d.historyStates\[n-2\]' -or
        $body -notmatch 'historyId\(\)!==101' -or $body -match 'executeAction\(') { throw 'Unexpected mutation' }
    $script:undoCount++
}
Confirm-PasteAndUndo @(650) 101
Assert-Condition ($undoCount -eq 1) 'Exactly one undo'
Assert-Rejected { Confirm-PasteAndUndo @(650) 101 } 'Did not paste'
Assert-Condition ($undoCount -eq 1) 'No undo on a wrong baseline'

# Round-trip reports exactly as the guest serializes them, including the single-repeat case.
foreach ($year in '2022','2023') {
    $record = [ordered]@{ ps_year=$year; ps_version='test'; backend='sample'; uxp='fixture'; uxp_session="session-$year"
        psd_sha256='abc'; restored=$true; closed=$true; profiles=@() }
    foreach ($mode in 'LowCpu','Normal') {
        $profile = [ordered]@{mode=$mode;cases=[ordered]@{}}
        $i=0
        foreach ($caseName in 'single','select_above','select_below','same_group','cross_group','extend_above','extend_below') {
            $i++
            $samples = @([ordered]@{request="$year-$mode-$i"; native_ms=31; wall_ms=100})
            $profile.cases[$caseName] = [ordered]@{samples=$samples; native_ms=Get-Stats $samples.native_ms; wall_ms=Get-Stats $samples.wall_ms}
        }
        $record.profiles += $profile
    }
    $fixture = $record | ConvertTo-Json -Depth 10 | ConvertFrom-Json
    Assert-BenchmarkResult $fixture $year sample abc 1
    Assert-Rejected { Assert-BenchmarkResult $fixture $year sample abc 2 } 'sample count'
    $fixture.closed = $false
    Assert-Rejected { Assert-BenchmarkResult $fixture $year sample abc 1 } 'Incomplete'
    $fixture.closed = $true
    $fixture.profiles[1].cases.extend_below.samples[0].request = "$year-LowCpu-1"
    Assert-Rejected { Assert-BenchmarkResult $fixture $year sample abc 1 } 'Invalid sample'
    $fixture.profiles[1].cases.PSObject.Properties.Remove('extend_below')
    Assert-Rejected { Assert-BenchmarkResult $fixture $year sample abc 1 } 'Missing benchmark'
    $fixture.profiles[1].cases | Add-Member NoteProperty wrong $fixture.profiles[1].cases.select_below
    Assert-Rejected { Assert-BenchmarkResult $fixture $year sample abc 1 } 'Missing benchmark'
}
"VM benchmark contract checks passed: $checks"
