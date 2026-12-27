<#
.SYNOPSIS
    Benchmark real Caps shortcuts on an approved PSD copy in the offline PS-QA-22 guest.
    The base disks are never mounted or changed. -SkipGoldenSeal remains a no-op for older commands.
#>
[CmdletBinding()]
param(
    [ValidateSet('2022','2023','2024','2025')][string[]]$Versions = @('2022','2023'),
    [switch]$MeasureMenu,
    [ValidateRange(0,30)][int]$SoakMinutes = 0,
    [ValidateRange(1,10)][int]$Repeats = 3,
    [switch]$SkipGoldenSeal,
    [switch]$Synthetic,
    [switch]$Basic,
    [switch]$TextFlow,
    [switch]$SkipDeploy,
    [switch]$NoWatch,
    [switch]$LeaveRunning,
    [string]$ReportPath = (Join-Path (Split-Path -Parent $PSScriptRoot) '.runtime\vm-real-psd-report.json')
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$repo = Split-Path -Parent $PSScriptRoot
$testVm = Join-Path $PSScriptRoot 'test-vm.ps1'
$guestScript = Join-Path $PSScriptRoot 'vm-guest-real-psd.ps1'
$source = Join-Path $repo '测试文件\多图层日常修图例子.psd'
$vmName = 'PS-QA-22'
$cred = [pscredential]::new('.\PSQA', (ConvertTo-SecureString 'PSQA-Test-2026!' -AsPlainText -Force))
if ($TextFlow) { $Basic = $true }
if ($Basic -and $Synthetic) { throw 'Choose one fixture.' }
$prefix = if ($Basic) { 'accept-' } elseif ($Synthetic) { 'synthetic-' } else { 'real-' }
$run = $prefix + [guid]::NewGuid().ToString('N')
$remote = "C:\PS-QA\runs\$run"

function Assert-BenchmarkResult($result, $year, $build, $sha, $repeats) {
    if ($result.ps_year -ne $year -or $result.backend -ne $build -or $result.psd_sha256 -ne $sha -or
        -not $result.uxp_session -or -not $result.uxp -or -not $result.ps_version -or
        ($result.profiles.mode -join ',') -ne 'LowCpu,Normal' -or
        $result.restored -ne $true -or $result.closed -ne $true) {
        throw "Incomplete or mismatched report for $year."
    }
    $seen = [Collections.Generic.HashSet[string]]::new()
    foreach ($profile in $result.profiles) {
        $cases = @($profile.cases.PSObject.Properties)
        $required = @('single','select_above','select_below')
        if ($sha -ne 'basic-3') { $required += @('same_group','cross_group','extend_above','extend_below') }
        if ($cases.Count -ne $required.Count -or (Compare-Object $required $cases.Name -CaseSensitive)) {
            throw "Missing benchmark cases for $year $($profile.mode)."
        }
        foreach ($case in $cases) {
            $values = $case.Value
            if ($values.samples.Count -ne $repeats -or $values.native_ms.n -ne $repeats -or $values.wall_ms.n -ne $repeats) {
                throw "Incomplete sample count for $year $($case.Name)."
            }
            foreach ($sample in $values.samples) {
                if (-not $sample.request -or -not $seen.Add($sample.request) -or $null -eq $sample.native_ms -or
                    $null -eq $sample.wall_ms -or ($values.ps_am_ms -and $null -eq $sample.ps_am_ms)) {
                    throw "Invalid sample identity or timing for $year $($case.Name)."
                }
            }
        }
    }
}

if (-not $Versions.Count -or @($Versions | Sort-Object -Unique).Count -ne $Versions.Count) {
    throw 'Specify each requested Photoshop year once.'
}
$benchGate = & (Join-Path $PSScriptRoot 'vm-lock.ps1')
try {
$vm = & $testVm -Action Preflight
$ReportPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ReportPath)
if ([IO.Path]::GetExtension($ReportPath) -ne '.json') { throw 'A JSON report path is required.' }
$artifacts = Join-Path (Split-Path -Parent $ReportPath) $run
$null = New-Item -ItemType Directory -Path $artifacts -Force
if ($TextFlow) {
    Push-Location -LiteralPath $repo
    try {
        $packet = & python -m tools.text_flow_fixture
        if ($LASTEXITCODE -ne 0 -or -not $packet) { throw 'Could not generate text fixtures.' }
        $packet | Set-Content -LiteralPath "$artifacts\flow.json" -Encoding UTF8
    } finally { Pop-Location }
}
$sha = if ($Basic) { 'basic-3' } elseif ($Synthetic) { 'synthetic-256' } else { (Get-FileHash -LiteralPath $source).Hash }
$copy = "C:\PS-QA\work\$sha.psd"
$zip = Get-ChildItem (Join-Path $repo 'dist') -File -Filter '151500px-menu-Backend-*.zip' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $zip -or $zip.BaseName -notmatch '^151500px-menu-Backend-(\d+\.\d+\.\d+)$') { throw 'Build the backend ZIP first.' }
$build = $Matches[1]
$zipHash = (Get-FileHash -LiteralPath $zip.FullName).Hash
if ($zipHash -ne ((Get-Content -LiteralPath "$($zip.FullName).sha256" -TotalCount 1) -split '\s+')[0]) {
    throw 'The current backend ZIP failed its checksum.'
}

$video = Get-VMVideo -VM $vm
if ($vm.State -notin 'Off','Running' -or $vm.ProcessorCount -ne 4 -or $vm.DynamicMemoryEnabled -or
    $vm.MemoryStartup -ne 12GB -or $video.ResolutionType -ne 'Single' -or
    $video.HorizontalResolution -ne 1920 -or $video.VerticalResolution -ne 1080 -or
    -not (Get-VMGpuPartitionAdapter -VM $vm) -or (Get-VMHost).EnableEnhancedSessionMode) {
    throw 'Expected the offline four-core, 12 GB, GPU-P, 1080p basic session configuration.'
}
$report = [ordered]@{
    measure_menu = [bool]($MeasureMenu -or $SoakMinutes); soak_minutes = $SoakMinutes
    run = $run; timestamp = Get-Date -Format o; machine = $vmName; vm_id = $vm.Id.ToString()
    psd_sha256 = $sha; package_sha256 = $zipHash; repeats = $Repeats; results = @()
}
$session = $null
$canStop = $false
try {
    & $testVm -Action Start -Watch:(-not $NoWatch)
    $session = New-PSSession -VMId $vm.Id -Credential $cred
    Invoke-Command -Session $session -ArgumentList $remote -ScriptBlock {
        param($dir)
        if ($env:COMPUTERNAME -ne 'PS-QA-22' -or (Get-Process Photoshop, Illustrator -ErrorAction SilentlyContinue)) {
            throw 'Expected an idle PS-QA-22 desktop.'
        }
        $null = New-Item -ItemType Directory -Path 'C:\PS-QA\work', $dir -Force
    }
    $canStop = $true
    if (-not $SkipDeploy) {
        & $testVm -Action Deploy -NoLaunch -PackageSha256 $zipHash
    } else {
        Invoke-Command -Session $session -FilePath (Join-Path $PSScriptRoot 'vm-guest-quit.ps1') -ErrorAction Stop | Out-Host
    }
    $canStop = $false
    Invoke-Command -Session $session -FilePath (Join-Path $PSScriptRoot 'vm-guest-components.ps1') -ArgumentList $build,$zipHash -ErrorAction Stop |
        ForEach-Object { Write-Host $_ }
    $canStop = $true
    $cached = Invoke-Command -Session $session -ArgumentList $copy, $sha, $zipHash -ScriptBlock {
        param($path, $hash, $zipDigest)
        if ((Get-FileHash 'C:\PS-QA\staging\backend.zip').Hash -ne $zipDigest) { throw 'Package changed during deployment.' }
        if ($hash -in 'synthetic-256','basic-3') { return $false }
        if (-not (Test-Path -LiteralPath $path)) { return $false }
        if ((Get-FileHash -LiteralPath $path).Hash -ne $hash) { throw 'Existing guest PSD differs. Preserving it for inspection.' }
        return $true
    }
    if ($Basic) {
        Copy-Item -ToSession $session -LiteralPath (Join-Path $PSScriptRoot 'vm-guest-accept.ps1') -Destination "$remote\fixture.ps1"
    } elseif ($Synthetic) {
        Copy-Item -ToSession $session -LiteralPath (Join-Path $PSScriptRoot 'vm-guest-bench-256.ps1') -Destination "$remote\fixture.ps1"
    } elseif (-not $cached) {
        Write-Host 'Copying the approved PSD to the guest via PowerShell Direct...'
        Copy-Item -ToSession $session -LiteralPath $source -Destination $copy
    }
    Copy-Item -ToSession $session -LiteralPath $guestScript -Destination "$remote\bench.ps1"
    Copy-Item -ToSession $session -LiteralPath (Join-Path $PSScriptRoot 'vm-guest-quit.ps1') -Destination "$remote\quit.ps1"
    if ($TextFlow) {
        Copy-Item -ToSession $session -LiteralPath "$artifacts\flow.json" -Destination "$remote\flow.json"
        foreach ($name in 'vm-guest-flow.ps1','text_flow.jsx') {
            Copy-Item -ToSession $session -LiteralPath (Join-Path $PSScriptRoot $name) -Destination "$remote\$name"
        }
    }
    if ($report.measure_menu) {
        Copy-Item -ToSession $session -LiteralPath (Join-Path $PSScriptRoot 'vm-guest-menu-probe.ps1') -Destination "$remote\menu-probe.ps1"
    }
    Write-Host "Run $run | backend $build | local evidence: $artifacts"
    foreach ($year in $Versions) {
        Write-Host "Photoshop $year, $Repeats samples per case and profile..."
        $command = "& '$remote\bench.ps1' -PsYear '$year' -Repeats $Repeats -PsdHash '$sha' -Build '$build'"
        if ($report.measure_menu) { $command += " -MeasureMenu -SoakMinutes $SoakMinutes" }
        if ($TextFlow) { $command += ' -TextFlow' }
        # From submission until verified cleanup, a disconnect or timeout must leave the VM intact.
        $canStop = $false
        $res = & $testVm -Action Exec -Interactive -Command $command -TimeoutSeconds (260 + 45 * $Repeats + 60 * $SoakMinutes) -PassThru
        $res.Output | Set-Content -LiteralPath "$artifacts\$year.log" -Encoding UTF8
        Write-Host $res.Output
        foreach ($suffix in 'json','png','live.log','Normal.menu.png','LowCpu.menu.png') {
            $file = "$remote\$year.$suffix"
            if (Invoke-Command -Session $session -ArgumentList $file -ScriptBlock { param($f) Test-Path -LiteralPath $f }) {
                Copy-Item -FromSession $session -LiteralPath $file -Destination "$artifacts\$year.$suffix"
            }
        }
        if ($res.Status -ne 'OK') { throw "Guest $year task $($res.Task) reported $($res.Status). Check $artifacts and $remote." }
        $result = Get-Content -LiteralPath "$artifacts\$year.json" -Raw -Encoding UTF8 | ConvertFrom-Json
        Assert-BenchmarkResult $result $year $build $sha $Repeats
        if ($TextFlow -and $result.text_flow.undo_verified -ne $true) { throw "No text flow proof for $year." }
        if ($report.measure_menu) {
            foreach ($profile in $result.profiles) {
                if ($profile.tab.frame_ms.n -lt $Repeats -or
                    ($profile.mode -eq 'LowCpu' -and $profile.tab.seconds -lt 60*$SoakMinutes)) {
                    throw "Unconfirmed Tab or load samples in $year $($profile.mode)"
                }
            }
        }
        if ($report.results.uxp_session -contains $result.uxp_session) { throw 'Reused UXP session across versions.' }
        $report.results += $result
        $canStop = $true
    }
    if (-not $Basic -and -not $Synthetic -and (Get-FileHash -LiteralPath $source).Hash -ne $sha) { throw 'Host PSD changed during the run.' }
    if (-not $Basic -and -not $Synthetic) { $report.source_unchanged = $true }
    $report | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath "$artifacts\report.json" -Encoding UTF8
    Copy-Item -LiteralPath "$artifacts\report.json" -Destination $ReportPath -Force
    Write-Host "Verified $($report.results.Count) version(s). Report: $ReportPath"
} finally {
    if ($session) { Remove-PSSession -Session $session -ErrorAction SilentlyContinue }
    if (-not $canStop) { Write-Warning "Shutdown withheld. Verify the guest and run $run before further operations." }
    elseif (-not $LeaveRunning) { & $testVm -Action Stop }
}
} finally {
    $benchGate.ReleaseMutex()
    $benchGate.Dispose()
}
