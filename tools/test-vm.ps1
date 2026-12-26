<#
.SYNOPSIS
    Manage and run isolated Photoshop tests in the offline Hyper-V VM (PS-QA-22).

.DESCRIPTION
    Uses Hyper-V GPU-P (RTX 4080), PowerShell Direct (100% offline, no NIC),
    and a read-only golden base disk (PS-QA-Combined.vhdx) with a fast-reset
    differencing disk (PS-QA-Active.vhdx). Works with any build in dist/ without
    hardcoded versions or hashes.

.EXAMPLE
    .\tools\test-vm.ps1 -Action Status
    .\tools\test-vm.ps1 -Action Connect
    .\tools\test-vm.ps1 -Action Reset
    .\tools\test-vm.ps1 -Action SetCores -Cores 2
    .\tools\test-vm.ps1 -Action Deploy
    .\tools\test-vm.ps1 -Action SmokeTest -PsVersion 2023
    .\tools\test-vm.ps1 -Action Exec -Command "Get-CimInstance Win32_VideoController | Select Name,Status"
    .\tools\test-vm.ps1 -Action SyncGpuDriver
#>
[CmdletBinding()]
param(
    [ValidateSet('Status', 'Start', 'Stop', 'Restart', 'Connect', 'Reset', 'SetCores', 'Deploy', 'Exec', 'SmokeTest', 'SyncGpuDriver')]
    [string]$Action = 'Status',

    [ValidateSet(2, 4)]
    [int]$Cores = 4,

    [ValidateSet('2022', '2023')]
    [string]$PsVersion = '2023',

    [string]$Command,

    [switch]$Interactive,

    [switch]$SkipDeploy,

    [switch]$Watch,

    [string]$VmName = 'PS-QA-22',

    [string]$VmRoot = 'F:\PS-QA\VM',

    [string]$GuestUser = 'PSQA',

    [string]$GuestPassword = 'PSQA-Test-2026!'
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$repoRoot  = Split-Path -Parent $PSScriptRoot
$goldenVhd = Join-Path $VmRoot 'PS-QA-Combined.vhdx'
$activeVhd = Join-Path $VmRoot 'PS-QA-Active.vhdx'

function Get-GuestCredential {
    $sec = ConvertTo-SecureString $GuestPassword -AsPlainText -Force
    return New-Object System.Management.Automation.PSCredential(".\$GuestUser", $sec)
}

function Require-HyperVAccess {
    if (-not (Get-Command Get-VM -ErrorAction SilentlyContinue)) {
        throw 'Hyper-V PowerShell module is unavailable.'
    }
    try {
        $vm = Get-VM -Name $VmName -ErrorAction Stop
        return $vm
    } catch {
        if ($_.Exception.Message -match '权限|permission|authorized|access') {
            throw "No Hyper-V permission in current shell token. Sign out/in Windows (Hyper-V Administrators group) or run PowerShell as Administrator."
        }
        throw
    }
}

function Stop-TestVm($vm, [int]$GraceSeconds = 30) {
    $v = Get-VM -Id $vm.Id
    if ($v.State -eq 'Off') { return }
    try {
        $cred = Get-GuestCredential
        Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock { Stop-Computer -Force } -ErrorAction SilentlyContinue
    } catch {}
    for ($i = 0; $i -lt $GraceSeconds; $i++) {
        Start-Sleep -Seconds 1
        if ((Get-VM -Id $vm.Id).State -eq 'Off') { return }
    }
    $v = Get-VM -Id $vm.Id
    if ($v.State -ne 'Off') {
        Stop-VM -VM $v -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 5
    }
    if ((Get-VM -Id $vm.Id).State -ne 'Off') {
        Stop-VM -VM (Get-VM -Id $vm.Id) -TurnOff -Force
    }
}

function Wait-GuestReady([int]$TimeoutSeconds = 90) {
    $cred = Get-GuestCredential
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        try {
            $ok = Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
                (Get-Process explorer -ErrorAction SilentlyContinue).Count -ge 1
            } -ErrorAction Stop
            if ($ok) { return $true }
        } catch {}
        Start-Sleep -Seconds 2
    }
    throw "Timed out waiting for PowerShell Direct and interactive PSQA desktop on $VmName."
}

function Invoke-GuestInteractive([string]$ScriptText, [int]$TimeoutSeconds = 120) {
    $cred = Get-GuestCredential
    $taskId = 'PSQA-Run-' + ([guid]::NewGuid().ToString('N').Substring(0, 8))
    $res = Invoke-Command -VMName $VmName -Credential $cred -ArgumentList $taskId, $ScriptText, $TimeoutSeconds -ScriptBlock {
        param($tid, $body, $timeout)
        $work = 'C:\PS-QA\runs'
        New-Item -Path $work -ItemType Directory -Force | Out-Null
        $ps1 = Join-Path $work "$tid.ps1"
        $out = Join-Path $work "$tid.out.txt"
        $done = Join-Path $work "$tid.done"
        $wrapped = @"
`$ErrorActionPreference = 'Stop'
try {
    & {
$body
    } *>&1 | Out-String | Set-Content -LiteralPath '$out' -Encoding UTF8
    'OK' | Set-Content -LiteralPath '$done' -Encoding ASCII
} catch {
    ("ERROR: " + `$_.Exception.Message + "`r`n" + `$_.ScriptStackTrace) | Add-Content -LiteralPath '$out' -Encoding UTF8
    'FAIL' | Set-Content -LiteralPath '$done' -Encoding ASCII
}
"@
        Set-Content -LiteralPath $ps1 -Value $wrapped -Encoding UTF8
        $act  = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$ps1`""
        $prin = New-ScheduledTaskPrincipal -UserId 'PSQA' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName $tid -Action $act -Principal $prin -Force | Out-Null
        try {
            Start-ScheduledTask -TaskName $tid
            $end = (Get-Date).AddSeconds($timeout)
            while ((Get-Date) -lt $end -and -not (Test-Path -LiteralPath $done)) {
                Start-Sleep -Milliseconds 500
            }
            $status = if (Test-Path -LiteralPath $done) { (Get-Content -LiteralPath $done -Raw).Trim() } else { 'TIMEOUT' }
            $output = if (Test-Path -LiteralPath $out)  { Get-Content -LiteralPath $out -Raw } else { '' }
            [pscustomobject]@{ Status = $status; Output = $output }
        } finally {
            Unregister-ScheduledTask -TaskName $tid -Confirm:$false -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath $ps1, $out, $done -ErrorAction SilentlyContinue
        }
    }
    return $res
}

function Deploy-LatestBuild {
    $distDir = Join-Path $repoRoot 'dist\151500px-menu'
    $backendZip = Get-ChildItem (Join-Path $repoRoot 'dist') -Filter '151500px-menu-Backend-*.zip' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1

    if (-not $backendZip -and -not (Test-Path -LiteralPath $distDir)) {
        throw "No build found in $repoRoot\dist. Build the project first."
    }

    $cred = Get-GuestCredential
    $sess = New-PSSession -VMName $VmName -Credential $cred
    try {
        # Stop any running menu backend inside guest before overwriting
        Invoke-Command -Session $sess -ScriptBlock {
            Get-Process '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
            Start-Sleep -Milliseconds 500
            New-Item -Path 'C:\PS-QA\staging', 'C:\PS-QA\app' -ItemType Directory -Force | Out-Null
            Get-ChildItem 'C:\PS-QA\staging' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
        }

        if ($backendZip) {
            Write-Host "Copying $($backendZip.Name) to guest via PowerShell Direct..."
            Copy-Item -ToSession $sess -LiteralPath $backendZip.FullName -Destination 'C:\PS-QA\staging\backend.zip' -Force
            Invoke-Command -Session $sess -ScriptBlock {
                Get-ChildItem 'C:\PS-QA\app' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
                Expand-Archive -LiteralPath 'C:\PS-QA\staging\backend.zip' -DestinationPath 'C:\PS-QA\app' -Force
            }
        } else {
            Write-Host "Copying dist\151500px-menu folder to guest via PowerShell Direct..."
            Copy-Item -ToSession $sess -LiteralPath $distDir -Destination 'C:\PS-QA\app' -Recurse -Force
        }

        $exePath = Invoke-Command -Session $sess -ScriptBlock {
            $exe = Get-ChildItem 'C:\PS-QA\app' -Filter '151500px-menu.exe' -Recurse -File | Select-Object -First 1
            if (-not $exe) { throw '151500px-menu.exe not found after deploy' }
            $exe.FullName
        }
        Write-Host "Deployed to guest: $exePath"
        return $exePath
    } finally {
        Remove-PSSession -Session $sess -ErrorAction SilentlyContinue
    }
}

function Open-LiveWatchWindow {
    # Keep Hyper-V Basic Session (1920x1080 @ 100%) instead of Enhanced Session 4K RDP popup
    try {
        if ((Get-VMHost -ErrorAction SilentlyContinue).EnableEnhancedSessionMode) {
            Set-VMHost -EnableEnhancedSessionMode $false -ErrorAction SilentlyContinue
        }
    } catch {}
    $existing = @(Get-CimInstance Win32_Process -Filter "Name='vmconnect.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -like "*$VmName*" })
    if ($existing.Count -eq 0) {
        Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\vmconnect.exe') -ArgumentList 'localhost', $VmName
    }
}

if ($Action -eq 'Connect') {
    Open-LiveWatchWindow
    return
}

$vm = Require-HyperVAccess

switch ($Action) {
    'Status' {
        $hd = @($vm | Get-VMHardDiskDrive | Select-Object -ExpandProperty Path) -join ', '
        $gpup = @(Get-VMGpuPartitionAdapter -VM $vm -ErrorAction SilentlyContinue).Count -gt 0
        $nicCount = @($vm | Get-VMNetworkAdapter).Count
        $video = Get-VMVideo -VM $vm
        $info = [ordered]@{
            Name        = $vm.Name
            State       = $vm.State.ToString()
            CPUs        = $vm.ProcessorCount
            MemoryGB    = [math]::Round($vm.MemoryStartup / 1GB, 1)
            Offline     = ($nicCount -eq 0)
            GpuP        = $gpup
            Video       = "$($video.ResolutionType) $($video.HorizontalResolution)x$($video.VerticalResolution)"
            Disk        = $hd
            PsDirect    = $false
            GuestGpus   = ''
            Session1    = ''
        }
        if ($vm.State -eq 'Running') {
            try {
                $cred = Get-GuestCredential
                $g = Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
                    $gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.Name)(err=$($_.ConfigManagerErrorCode))" })
                    $exp = @(Get-Process explorer -ErrorAction SilentlyContinue | Select-Object -ExpandProperty SessionId)
                    [pscustomobject]@{ Gpus = ($gpus -join '; '); ExplorerSessions = ($exp -join ',') }
                } -ErrorAction Stop
                $info.PsDirect = $true
                $info.GuestGpus = $g.Gpus
                $info.Session1 = if ($g.ExplorerSessions) { "Active (Session $($g.ExplorerSessions))" } else { 'Not logged in' }
            } catch {
                $info.Session1 = "PS Direct error: $($_.Exception.Message)"
            }
        }
        [pscustomobject]$info | Format-List
    }

    'Start' {
        if ($vm.State -ne 'Running') {
            Start-VM -VM $vm
        }
        if ($Watch) { Open-LiveWatchWindow }
        Wait-GuestReady 90 | Out-Null
        Write-Host "$VmName is Running and PowerShell Direct + PSQA desktop are ready."
    }

    'Stop' {
        Stop-TestVm $vm 30
        Write-Host "$VmName is Off."
    }

    'Restart' {
        Stop-TestVm $vm 30
        Start-VM -VM $vm
        Wait-GuestReady 90 | Out-Null
        Write-Host "$VmName restarted and ready."
    }

    'Reset' {
        if (-not (Test-Path -LiteralPath $goldenVhd)) {
            throw "Golden base VHDX not found: $goldenVhd"
        }
        Stop-TestVm $vm 30
        $hd = Get-VMHardDiskDrive -VM $vm
        if ($hd.Path -ne $activeVhd) {
            Set-VMHardDiskDrive -VMHardDiskDrive $hd -Path $activeVhd
        }
        if (Test-Path -LiteralPath $activeVhd) {
            Remove-Item -LiteralPath $activeVhd -Force
        }
        (Get-Item -LiteralPath $goldenVhd).IsReadOnly = $true
        $null = New-VHD -Path $activeVhd -ParentPath $goldenVhd -Differencing
        Write-Host "Recreated fresh differencing disk $activeVhd from $goldenVhd."
        Start-VM -VM $vm
        Wait-GuestReady 90 | Out-Null
        Write-Host "$VmName reset to clean baseline and ready."
    }

    'SetCores' {
        Stop-TestVm $vm 30
        Set-VM -VM $vm -ProcessorCount $Cores
        Start-VM -VM $vm
        Wait-GuestReady 90 | Out-Null
        Write-Host "$VmName updated to $Cores vCPUs and ready."
    }

    'SyncGpuDriver' {
        $wasRunning = ($vm.State -eq 'Running')
        Stop-TestVm $vm 30
        $targetVhd = (Get-VMHardDiskDrive -VM $vm).Path
        $mounted = Mount-VHD -Path $targetVhd -NoDriveLetter -PassThru
        try {
            $winPart = @(Get-Partition -DiskNumber $mounted.DiskNumber | Where-Object { $_.Size -gt 80GB }) | Select-Object -First 1
            if (-not $winPart.DriveLetter) {
                $winPart | Add-PartitionAccessPath -AssignDriveLetter
                $winPart = Get-Partition -DiskNumber $mounted.DiskNumber -PartitionNumber $winPart.PartitionNumber
            }
            $os = "$($winPart.DriveLetter):"
            $nvDir = Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Directory |
                Where-Object { $_.Name -like 'nv_disp*.inf_*' } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
            if (-not $nvDir) { throw 'Host NVIDIA DriverStore folder not found.' }
            $dstRepo = Join-Path $os 'Windows\System32\HostDriverStore\FileRepository'
            if (Test-Path -LiteralPath $dstRepo) {
                Get-ChildItem -LiteralPath $dstRepo -Directory -Filter 'nv_disp*' | Remove-Item -Recurse -Force
            }
            $dstDir = Join-Path $dstRepo $nvDir.Name
            New-Item -Path $dstDir -ItemType Directory -Force | Out-Null
            & robocopy.exe $nvDir.FullName $dstDir /E /NFL /NDL /NJH /NJS /NP | Out-Null
            foreach ($f in @(Get-ChildItem 'C:\Windows\System32\nv*' -File | Where-Object { $_.Extension -in '.dll','.exe','.pb' })) {
                Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $os "Windows\System32\$($f.Name)") -Force
            }
            foreach ($f in @(Get-ChildItem 'C:\Windows\SysWOW64\nv*' -File | Where-Object { $_.Extension -in '.dll','.exe' })) {
                Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $os "Windows\SysWOW64\$($f.Name)") -Force
            }
            Write-Host "Synced NVIDIA driver $($nvDir.Name) into $targetVhd."
        } finally {
            Dismount-VHD -Path $targetVhd
        }
        if ($wasRunning) {
            Start-VM -VM $vm
            Wait-GuestReady 90 | Out-Null
        }
    }

    'Deploy' {
        if ($vm.State -ne 'Running') { Start-VM -VM $vm; Wait-GuestReady 90 | Out-Null }
        Deploy-LatestBuild | Out-Null
    }

    'Exec' {
        if (-not $Command) { throw 'Provide -Command "..." to run inside the guest.' }
        if ($vm.State -ne 'Running') { Start-VM -VM $vm; Wait-GuestReady 90 | Out-Null }
        if ($Interactive) {
            $r = Invoke-GuestInteractive $Command 120
            Write-Host "Interactive Status: $($r.Status)"
            Write-Host $r.Output
        } else {
            $cred = Get-GuestCredential
            Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock ([scriptblock]::Create($Command))
        }
    }

    'SmokeTest' {
        if ($vm.State -ne 'Running') { Start-VM -VM $vm; if ($Watch) { Open-LiveWatchWindow }; Wait-GuestReady 90 | Out-Null }
        elseif ($Watch) { Open-LiveWatchWindow }
        $exePath = if ($SkipDeploy) {
            $cred = Get-GuestCredential
            Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
                (Get-ChildItem 'C:\PS-QA\app' -Filter '151500px-menu.exe' -Recurse -File | Select-Object -First 1).FullName
            }
        } else {
            Deploy-LatestBuild
        }
        $psExe = if ($PsVersion -eq '2022') {
            'C:\Program Files\Adobe\Adobe Photoshop 2022\Photoshop.exe'
        } else {
            'C:\Program Files\Adobe\Adobe Photoshop 2023\Photoshop.exe'
        }
        $progId = if ($PsVersion -eq '2022') { 'Photoshop.Application.160' } else { 'Photoshop.Application.170' }

        $smokeScript = @"
Add-Type -AssemblyName System.Windows.Forms
`$ErrorActionPreference = 'Stop'
`$exe = '$exePath'
`$psExe = '$psExe'
`$progId = '$progId'

# Stop any prior test processes cleanly
Get-Process Photoshop, '151500px-menu' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1

# 1. Start backend
Start-Process -FilePath `$exe -ArgumentList '--headless' -WorkingDirectory (Split-Path `$exe -Parent)
`$health = `$null
for (`$i = 0; `$i -lt 30; `$i++) {
    Start-Sleep -Seconds 1
    try { `$health = Invoke-RestMethod 'http://127.0.0.1:15151/api/health' -TimeoutSec 2; if (`$health.ready) { break } } catch {}
}
if (-not `$health -or -not `$health.ready) { throw 'Backend failed to become ready' }
Write-Output "BACKEND_OK version=`$(`$health.version) pid=`$(`$health.pid)"

# 2. Start Photoshop and wait for COM + UXP handshake
`$psProc = Start-Process -FilePath `$psExe -PassThru
`$com = `$null
for (`$i = 0; `$i -lt 45; `$i++) {
    Start-Sleep -Seconds 1
    try { `$com = [Runtime.InteropServices.Marshal]::GetActiveObject(`$progId); break } catch {}
    try { `$com = [Runtime.InteropServices.Marshal]::GetActiveObject('Photoshop.Application'); break } catch {}
}
if (-not `$com) { throw "COM connection failed for `$progId (PID `$(`$psProc.Id))" }
Write-Output "COM_OK version=`$(`$com.Version) pid=`$(`$psProc.Id)"

# Create a tiny temporary document to verify real interaction & clean close
`$doc = `$com.Documents.Add(800, 600, 72, 'PSQA-Smoke')
Start-Sleep -Seconds 3
`$status = Invoke-RestMethod 'http://127.0.0.1:15151/api/status' -TimeoutSec 3
Write-Output "UXP_STATUS uxp_ready=`$(`$status.photoshop.uxp_ready) uxp_ver=`$(`$status.uxp.version) doc_id=`$(`$status.photoshop.document_id)"
`$doc.Close(2) # psDoNotSaveChanges
Write-Output 'SMOKE_PASS'
"@
        Write-Host "Running interactive Session 1 smoke test for Photoshop $PsVersion..."
        $res = Invoke-GuestInteractive $smokeScript 150
        Write-Host "Result: $($res.Status)"
        Write-Host $res.Output
        if ($res.Status -ne 'OK') { exit 1 }
    }
}
