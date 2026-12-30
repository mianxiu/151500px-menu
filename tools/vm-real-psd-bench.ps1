<#
.SYNOPSIS
    Benchmark real Caps shortcuts on an approved PSD copy in the offline PS-QA-22 guest.
    The base disks are never mounted or changed. -SkipGoldenSeal remains a no-op for older commands.
#>
[CmdletBinding()]
param(
    [ValidateSet('2022','2023','2024','2025')][string[]]$Versions = @('2022','2023','2024','2025'),
    [switch]$MeasureMenu,
    [ValidateRange(0,30)][int]$SoakMinutes = 0,
    [ValidateRange(0,600)][int]$IdleSeconds = 0,
    [ValidateRange(1,10)][int]$Repeats = 3,
    [switch]$SkipGoldenSeal,
    [switch]$Synthetic,
    [switch]$Basic,
    [switch]$TextFlow,
    [switch]$SkipDeploy,
    [switch]$NoWatch,
    [switch]$LeaveRunning,
    [ValidateRange(0,2147483647)][int]$PreserveDocumentId = 0,
    [ValidateRange(0,2147483647)][int]$ExpectedPhotoshopPid = 0,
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
if ($PreserveDocumentId -or $ExpectedPhotoshopPid) {
    if (!$PreserveDocumentId -or !$ExpectedPhotoshopPid -or !$Basic -or !$MeasureMenu -or
        $TextFlow -or $Versions.Count -ne 1 -or !$LeaveRunning -or !$SkipDeploy) {
        throw 'An existing session requires both IDs, one version, -Basic -MeasureMenu -LeaveRunning -SkipDeploy.'
    }
}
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
        if ($IdleSeconds) {
            $points = $profile.idle.samples
            if ($points.Count -lt 2 -or $points[-1].tick - $points[0].tick -lt 1000*$IdleSeconds) {
                throw "Missing idle interval for $year $($profile.mode)"
            }
            foreach ($role in 'ps','backend','menu','hotkey') {
                foreach ($sample in $points) {
                    if ($sample.$role.pid -ne $result.pids.$role -or $null -eq $sample.$role.cpu_ms -or
                        $sample.$role.private_bytes -le 0 -or $sample.$role.working_set_bytes -le 0) {
                        throw "Incomplete $role counters for $year $($profile.mode)"
                    }
                }
            }
        }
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
$packageFilter = '151500px-menu-Backend-*.zip'
if ($PreserveDocumentId) {
    $runningVersion = Invoke-Command -VMId $vm.Id -Credential $cred -ScriptBlock {
        (Invoke-RestMethod 'http://127.0.0.1:15151/api/health' -TimeoutSec 4).version
    }
    if ($runningVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'Missing running version' }
    $packageFilter = "151500px-menu-Backend-$runningVersion.zip"
}
$zip = Get-ChildItem (Join-Path $repo 'dist') -File -Filter $packageFilter |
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
    measure_menu = [bool]($MeasureMenu -or $SoakMinutes); soak_minutes = $SoakMinutes; idle_seconds = $IdleSeconds
    run = $run; timestamp = Get-Date -Format o; machine = $vmName; vm_id = $vm.Id.ToString()
    psd_sha256 = $sha; package_sha256 = $zipHash; repeats = $Repeats; results = @()
}
$session = $null
$canStop = $false
try {
    & $testVm -Action Start -Watch:(-not $NoWatch)
    $session = New-PSSession -VMId $vm.Id -Credential $cred
    $live = Invoke-Command -Session $session -ArgumentList $remote,$ExpectedPhotoshopPid,$build -ScriptBlock {
        param($dir,$expected,$version)
        $hosts = @(Get-Process Photoshop, Illustrator -ErrorAction SilentlyContinue)
        if ($env:COMPUTERNAME -ne 'PS-QA-22' -or (!$expected -and $hosts.Count)) {
            throw 'Expected an idle PS-QA-22 desktop.'
        }
        if ($expected) {
            $s = Invoke-RestMethod 'http://127.0.0.1:15151/api/status' -TimeoutSec 4
            if ($hosts.Count -ne 1 -or $hosts[0].Id -ne $expected -or $hosts[0].ProcessName -ne 'Photoshop' -or
                $s.version -ne $version -or !$s.photoshop.uxp_ready -or !$s.uxp.matches_builtin -or
                $s.photoshop.busy -or $s.active_task -or $s.menu.visible -or $s.photoshop.uxp_recovery.active -or
                $s.input_language.pending -or $s.input_language.legacy_pending -or
                (Get-ChildItem -LiteralPath $s.data_dir -Filter '*pending*.json')) { throw 'Existing session is not idle' }
            [pscustomobject]@{service=$s.service.pid; session=$s.photoshop.label_session}
        }
        $null = New-Item -ItemType Directory -Path 'C:\PS-QA\work', $dir -Force
    }
    $canStop = $true
    if (-not $SkipDeploy) {
        & $testVm -Action Deploy -NoLaunch -PackageSha256 $zipHash
    } elseif (!$PreserveDocumentId) {
        Invoke-Command -Session $session -FilePath (Join-Path $PSScriptRoot 'vm-guest-quit.ps1') -ErrorAction Stop | Out-Host
    }
    $canStop = $false
    if (!$PreserveDocumentId) {
        Invoke-Command -Session $session -FilePath (Join-Path $PSScriptRoot 'vm-guest-components.ps1') -ArgumentList $build,$zipHash -ErrorAction Stop |
            ForEach-Object { Write-Host $_ }
    } else {
        if (!$live.service -or !$live.session) { throw 'Missing live session identity' }
        $live | ConvertTo-Json | Set-Content -LiteralPath "$artifacts\identity.json" -Encoding UTF8
        Copy-Item -ToSession $session -LiteralPath "$artifacts\identity.json" -Destination "$remote\identity.json"
    }
    $canStop = $true
    $installed = @{}
    if ($PreserveDocumentId) {
        # A running build may have been deployed from the dist directory.
        # Verify its installed files against the checked ZIP, without installing over it.
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $archive = [IO.Compression.ZipFile]::OpenRead($zip.FullName)
        try {
            foreach ($item in $archive.Entries) {
                if (!$item.Name -or !$item.FullName.StartsWith('151500px-menu/')) { continue }
                $stream = $item.Open()
                try { $installed[$item.FullName] = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
                finally { $stream.Dispose() }
            }
        } finally { $archive.Dispose() }
        if (!$installed['151500px-menu/151500px-menu.exe'] -or !$installed['151500px-menu/_internal/PYZ.pyz']) {
            throw 'Missing live package files'
        }
    }
    $cached = Invoke-Command -Session $session -ArgumentList $copy, $sha, $zipHash, $installed -ScriptBlock {
        param($path, $hash, $zipDigest, $files)
        if ($files.Count) {
            foreach ($name in $files.Keys) {
                $target = [IO.Path]::GetFullPath((Join-Path 'C:\PS-QA\app' $name))
                if (!$target.StartsWith('C:\PS-QA\app\151500px-menu\') -or
                    (Get-FileHash -LiteralPath $target).Hash -ne $files[$name]) { throw "Installed file mismatch: $name" }
            }
            return $false
        }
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
        if ($PreserveDocumentId) {
            $command += " -PreserveDocumentId $PreserveDocumentId -ExpectedPhotoshopPid $ExpectedPhotoshopPid"
        }
        if ($report.measure_menu) { $command += " -MeasureMenu -SoakMinutes $SoakMinutes" }
        if ($IdleSeconds) { $command += " -IdleSeconds $IdleSeconds" }
        if ($TextFlow) { $command += ' -TextFlow' }
        # From submission until verified cleanup, a disconnect or timeout must leave the VM intact.
        $canStop = $false
        $res = & $testVm -Action Exec -Interactive -Command $command -TimeoutSeconds (290 + 45 * $Repeats + 60 * $SoakMinutes + 2 * $IdleSeconds) -PassThru
        $res.Output | Set-Content -LiteralPath "$artifacts\$year.log" -Encoding UTF8
        Write-Host $res.Output
        foreach ($suffix in 'json','live.log') {
            $file = "$remote\$year.$suffix"
            if (Invoke-Command -Session $session -ArgumentList $file -ScriptBlock { param($f) Test-Path -LiteralPath $f }) {
                Copy-Item -FromSession $session -LiteralPath $file -Destination "$artifacts\$year.$suffix"
            }
        }
        if ($res.Status -ne 'OK') { throw "Guest $year task $($res.Task) reported $($res.Status). Check $artifacts and $remote." }
        $result = Get-Content -LiteralPath "$artifacts\$year.json" -Raw -Encoding UTF8 | ConvertFrom-Json
        Assert-BenchmarkResult $result $year $build $sha $Repeats
        if ($PreserveDocumentId -and ($result.preserved_document -ne $PreserveDocumentId -or
            $result.pids.ps -ne $ExpectedPhotoshopPid -or $result.uxp_session -cne $live.session)) {
            throw 'Missing preserved session proof'
        }
        if ($TextFlow -and $result.text_flow.undo_verified -ne $true) { throw "No text flow proof for $year." }
        if ($report.measure_menu) {
            foreach ($profile in $result.profiles) {
                if ($profile.tab.timing -ne 'hook_to_present' -or $profile.tab.present_ms.n -lt $Repeats -or
                    $profile.tab.data_ms.n -ne $profile.tab.present_ms.n -or $profile.tab.pairs.Count -ne $profile.tab.present_ms.n -or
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
