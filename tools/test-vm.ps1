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
    [ValidateSet('Status', 'Preflight', 'Start', 'Stop', 'Restart', 'Connect', 'Reset', 'SetCores', 'Deploy', 'Exec', 'SmokeTest', 'SyncGpuDriver')]
    [string]$Action = 'Status',

    [ValidateSet(2, 4)]
    [int]$Cores = 4,

    [ValidateSet('2022', '2023', '2024', '2025')]
    [string]$PsVersion = '2023',

    [string]$Command,

    [switch]$Interactive,

    [ValidateRange(1, 3000)]
    [int]$TimeoutSeconds = 120,

    [switch]$PassThru,

    [switch]$SkipDeploy,

    [switch]$NoLaunch,

    [string]$PackageSha256,

    [switch]$OnlyIfRunning,

    [switch]$Watch,

    [string]$VmName = 'PS-QA-22',

    [string]$VmRoot = 'F:\PS-QA\VM',

    [string]$GuestUser = 'PSQA',

    [string]$GuestPassword = 'PSQA-Test-2026!'
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# Hyper-V cmdlets work natively without UAC under Windows PowerShell 5.1 for Hyper-V Administrators
if ($PSVersionTable.PSEdition -eq 'Core' -and -not $MyInvocation.ScriptName -and
    -not $PassThru -and $Action -ne 'Preflight') {
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath)
    foreach ($kv in $PSBoundParameters.GetEnumerator()) {
        if ($kv.Value -is [switch]) {
            if ($kv.Value.IsPresent) { $argList += "-$($kv.Key)" }
        } else {
            $argList += "-$($kv.Key)"
            $argList += [string]$kv.Value
        }
    }
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" @argList
    exit $LASTEXITCODE
}

# The Hyper-V module uses COMPUTERNAME even for a local Get-VM. Some
# non-interactive launchers omit it from their process environment.
if (-not $env:COMPUTERNAME) { $env:COMPUTERNAME = [Environment]::MachineName }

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
        $identity = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        if (-not ($identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -or
                   $identity.IsInRole([Security.Principal.SecurityIdentifier]::new('S-1-5-32-578')))) {
            throw "No Hyper-V permission in current shell token. Sign out/in Windows (Hyper-V Administrators group) or run PowerShell as Administrator."
        }
        throw
    }
}

function Assert-TestVmIsolation($vm) {
    if ($vm.Name -ne 'PS-QA-22' -or $VmRoot -ne 'F:\PS-QA\VM' -or $GuestUser -ne 'PSQA') {
        throw 'Only the isolated PS-QA-22 test VM is supported.'
    }
    $disks = @(Get-VMHardDiskDrive -VM $vm)
    if ($disks.Count -ne 1 -or $disks[0].Path -ne $activeVhd -or
        @(Get-VMNetworkAdapter -VM $vm).Count -or
        @(Get-VMDvdDrive -VM $vm | Where-Object Path).Count) {
        throw 'Expected just the active test disk, no network adapters and no mounted media.'
    }
    if (-not (Get-Item -LiteralPath $goldenVhd).IsReadOnly -or
        (Get-VHD -Path $activeVhd).ParentPath -ne $goldenVhd -or
        (Get-VHD -Path $goldenVhd).ParentPath -ne (Join-Path $VmRoot 'QA-Windows-CleanBase.vhdx')) {
        throw 'Unexpected PS-QA disk chain or writable baseline.'
    }
}

function Stop-TestVm($vm, [int]$GraceSeconds = 30) {
    $v = Get-VM -Id $vm.Id
    if ($v.State -eq 'Off') { return }
    if ($v.State -ne 'Running') { throw "VM is not ready for shutdown: $($v.State)" }
    Assert-TestVmIsolation $v
    Invoke-Command -VMId $v.Id -Credential (Get-GuestCredential) -ScriptBlock {
        $ErrorActionPreference = 'Stop'
        if ($env:COMPUTERNAME -ne 'PS-QA-22' -or (Get-Process Photoshop,Illustrator -ErrorAction SilentlyContinue) -or
            (Get-ScheduledTask | Where-Object { $_.TaskName -like 'PSQA-*' -and $_.State -in 'Queued','Running' })) {
            throw 'Guest has active work. Verify it and exit normally before shutdown.'
        }
        # A retired, windowless MenuHost can remain blocked in a driver after
        # its pipe closed. A standalone self-test has no parent service pipe.
        foreach ($proc in @(Get-Process '151500px-menu' -ErrorAction SilentlyContinue)) {
            $child = Get-CimInstance Win32_Process -Filter "ProcessId=$($proc.Id)"
            $data = 'C:\Users\PSQA\AppData\Local\151500px-menu'
            $eof = "Detaching idle windowless MenuHost after EOF: $($proc.Id)"
            $stamp = $proc.StartTime.ToString('yyyy-MM-dd HH:mm:ss')
            # More than one menu can retire during a long desktop session.
            # Find this process's marker even after it leaves the recent tail.
            $proof = Select-String -LiteralPath "$data\service.log" -Encoding UTF8 -SimpleMatch -Pattern $eof |
                Where-Object { $_.Line -ge $stamp -and $_.Line.EndsWith($eof) } | Select-Object -First 1
            $retiredMenu = $proof -and $child.CommandLine -match " --menu-host --parent $($child.ParentProcessId) "
            # Check the exact test-only invocation and OS exit status. A
            # timeout or just one thread is not evidence of an exited test.
            $retiredTest = $false
            if ($child.CommandLine -cmatch '^"C:\\PS-QA\\app\\151500px-menu\\151500px-menu\.exe" --menu-host --self-test( --self-test-origin -?\d+ -?\d+)?\s*$' -and $proc.HasExited) {
                # Windows PowerShell can expose a null ExitCode when it didn't
                # launch the child. Query the kernel's status without waiting.
                if (-not ('MenuTestExit' -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class MenuTestExit {
    [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint flags,bool inherit,uint id);
    [DllImport("kernel32.dll",SetLastError=true)] static extern bool GetExitCodeProcess(IntPtr process,out uint code);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    public static uint Read(uint id){
        IntPtr p=OpenProcess(0x1000,false,id);
        if(p==IntPtr.Zero)throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        try{uint code; if(!GetExitCodeProcess(p,out code))throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());return code;}
        finally{CloseHandle(p);}
    }
}
"@
                }
                $retiredTest = [MenuTestExit]::Read($proc.Id) -in 0,1
            }
            if ($proc.Path -ne 'C:\PS-QA\app\151500px-menu\151500px-menu.exe' -or
                $proc.SessionId -ne 1 -or $proc.MainWindowHandle -ne [IntPtr]::Zero -or $child.ThreadCount -ne 1 -or
                (Get-Process -Id $child.ParentProcessId -ErrorAction SilentlyContinue) -or
                (Get-ChildItem -LiteralPath $data -Filter '*pending*.json' -File) -or
                -not ($retiredMenu -or $retiredTest)) {
                throw "Guest backend or component $($proc.Id) is still active."
            }
        }
    }
    # Request guest shutdown through integration services. Never fall back to power loss.
    $job = Stop-VM -VM $v -AsJob -Confirm:$false
    try {
        if (Wait-Job -Job $job -Timeout $GraceSeconds) { Receive-Job -Job $job -ErrorAction Stop | Out-Null }
    } finally {
        if ($job.State -ne 'Running') { Remove-Job -Job $job }
    }
    for ($i = 0; $i -lt $GraceSeconds; $i++) {
        Start-Sleep -Seconds 1
        if ((Get-VM -Id $vm.Id).State -eq 'Off') { return }
    }
    throw "Normal shutdown of $VmName was not confirmed. No forced power-off."
}

function Wait-GuestReady([int]$TimeoutSeconds = 90) {
    $cred = Get-GuestCredential
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        try {
            $ok = Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock {
                $env:COMPUTERNAME -eq 'PS-QA-22' -and
                    @(Get-Process explorer -ErrorAction SilentlyContinue | Where-Object SessionId -eq 1).Count -eq 1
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
    } *>&1 | Out-String -Stream | Add-Content -LiteralPath '$out' -Encoding UTF8
    'OK' | Set-Content -LiteralPath '$done' -Encoding ASCII
} catch {
    ("ERROR: " + `$_.Exception.Message + "`r`n" + `$_.ScriptStackTrace) | Add-Content -LiteralPath '$out' -Encoding UTF8
    'FAIL' | Set-Content -LiteralPath '$done' -Encoding ASCII
}
"@
        # Parse with the guest's Windows PowerShell version before creating
        # the task. Syntax errors occur before the script can write a receipt.
        $parseErrors = $null
        [void][Management.Automation.Language.Parser]::ParseInput($wrapped, [ref]$null, [ref]$parseErrors)
        if ($parseErrors) { throw "Guest command was not submitted: $($parseErrors[0].Message)" }
        Set-Content -LiteralPath $ps1 -Value $wrapped -Encoding UTF8
        $act  = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$ps1`""
        $prin = New-ScheduledTaskPrincipal -UserId 'PSQA' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName $tid -Action $act -Principal $prin -Force | Out-Null
        try {
            Start-ScheduledTask -TaskName $tid
            $elapsed = [Diagnostics.Stopwatch]::StartNew()
            while ($elapsed.Elapsed.TotalSeconds -lt $timeout -and -not (Test-Path -LiteralPath $done)) {
                Start-Sleep -Milliseconds 500
            }
            $status = 'TIMEOUT'
            $output = ''
            if (Test-Path -LiteralPath $done) {
                $status = (Get-Content -LiteralPath $done -Raw).Trim()
                if (Test-Path -LiteralPath $out) { $output = Get-Content -LiteralPath $out -Raw }
            } else {
                # The worker may still have an exclusive Add-Content handle.
                # Keep the original task and output intact for later inspection.
                $output = "No confirmed exit for $tid. Inspect $out and $done without repeating the task."
            }
            [pscustomobject]@{ Status = $status; Output = $output; Task = $tid }
        } finally {
            if ($status -in 'OK','FAIL') {
                Unregister-ScheduledTask -TaskName $tid -Confirm:$false -ErrorAction SilentlyContinue
                if ($status -eq 'OK') { Remove-Item -LiteralPath $ps1, $out, $done -ErrorAction SilentlyContinue }
            }
        }
    }
    return $res
}

function Deploy-LatestBuild([switch]$LaunchApp) {
    $distDir = Join-Path $repoRoot 'dist\151500px-menu'
    $distExe = Join-Path $distDir '151500px-menu.exe'
    $backendZip = Get-ChildItem (Join-Path $repoRoot 'dist') -Filter '151500px-menu-Backend-*.zip' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1

    if (-not $backendZip -and -not (Test-Path -LiteralPath $distExe)) {
        throw "No build found in $repoRoot\dist. Build the project first."
    }

    if ($PackageSha256 -and (-not $backendZip -or (Get-FileHash -LiteralPath $backendZip.FullName).Hash -ne $PackageSha256)) {
        throw 'The benchmark package changed before deployment.'
    }
    $useDistFolder = -not $PackageSha256 -and (Test-Path -LiteralPath $distExe) -and (
        -not $backendZip -or ((Get-Item -LiteralPath $distExe).LastWriteTime -gt $backendZip.LastWriteTime)
    )
    $tempZip = $null
    if ($useDistFolder) {
        $tempZip = Join-Path $env:TEMP ("151500px-menu-deploy-" + [guid]::NewGuid().ToString('N').Substring(0,8) + '.zip')
        Compress-Archive -Path $distDir -DestinationPath $tempZip -CompressionLevel Fastest -Force
        $zipToSend = $tempZip
        $sourceLabel = 'dist\151500px-menu'
    } else {
        $zipToSend = $backendZip.FullName
        $sourceLabel = $backendZip.Name
    }

    $cred = Get-GuestCredential
    $sess = New-PSSession -VMName $VmName -Credential $cred
    try {
        Invoke-Command -Session $sess -FilePath (Join-Path $PSScriptRoot 'vm-guest-quit.ps1') -ErrorAction Stop | Out-Host
        Invoke-Command -Session $sess -ScriptBlock {
            New-Item -Path 'C:\PS-QA\staging', 'C:\PS-QA\app' -ItemType Directory -Force | Out-Null
        }

        Write-Host "Copying $sourceLabel to guest via PowerShell Direct..."
        Copy-Item -ToSession $sess -LiteralPath $zipToSend -Destination 'C:\PS-QA\staging\backend.zip' -Force
        $digest = (Get-FileHash -LiteralPath $zipToSend).Hash
        Invoke-Command -Session $sess -ArgumentList $digest -ScriptBlock {
            param($expected)
            if ((Get-FileHash -LiteralPath 'C:\PS-QA\staging\backend.zip').Hash -ne $expected) {
                throw 'Deployment package SHA-256 mismatch.'
            }
            if ((Get-Process '151500px-menu' -ErrorAction SilentlyContinue) -or
                (Get-ScheduledTask | Where-Object { $_.TaskName -like 'PSQA-*' -and $_.State -in 'Queued','Running' })) {
                throw 'Guest became active, keeping existing installation.'
            }
            $target = 'C:\PS-QA\app\151500px-menu'
            if (Test-Path -LiteralPath $target) {
                if ((Get-Item -LiteralPath $target).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected app junction' }
                Remove-Item -LiteralPath $target -Recurse -Force
            }
            Expand-Archive -LiteralPath 'C:\PS-QA\staging\backend.zip' -DestinationPath 'C:\PS-QA\app' -Force
        }

        $exePath = Invoke-Command -Session $sess -ScriptBlock {
            $exe = Get-ChildItem 'C:\PS-QA\app' -Filter '151500px-menu.exe' -Recurse -File | Select-Object -First 1
            if (-not $exe) { throw '151500px-menu.exe not found after deploy' }
            try {
                $ws = New-Object -ComObject WScript.Shell
                $sc = $ws.CreateShortcut('C:\Users\PSQA\Desktop\151500px-menu.lnk')
                $sc.TargetPath = $exe.FullName
                $sc.WorkingDirectory = $exe.DirectoryName
                $sc.Save()
            } catch {}
            $exe.FullName
        }
        Write-Host "Deployed to guest: $exePath"

        if ($LaunchApp) {
            $launchScript = @"
`$ErrorActionPreference = 'Stop'
`$exe = '$exePath'
Start-Process -FilePath `$exe -WorkingDirectory (Split-Path `$exe -Parent)
`$h = `$null
for (`$i = 0; `$i -lt 35; `$i++) {
    Start-Sleep -Seconds 1
    try { `$h = Invoke-RestMethod 'http://127.0.0.1:15151/api/health' -TimeoutSec 2; if (`$h.ready) { break } } catch {}
}
if (-not `$h -or -not `$h.ready) { throw '151500px-menu failed to become ready in Session 1' }
Write-Output ("GUEST_MENU_RUNNING version={0} pid={1} exe={2}" -f `$h.version, `$h.pid, `$h.executable)
"@
            $lr = Invoke-GuestInteractive $launchScript 60
            if ($lr.Status -ne 'OK') { throw "Failed to launch 151500px-menu in Session 1: $($lr.Output)" }
            Write-Host ($lr.Output.Trim())
        }

        return $exePath
    } finally {
        Remove-PSSession -Session $sess -ErrorAction SilentlyContinue
        if ($tempZip -and (Test-Path -LiteralPath $tempZip)) { Remove-Item -LiteralPath $tempZip -Force -ErrorAction SilentlyContinue }
    }
}

function Open-LiveWatchWindow {
    # Keep Hyper-V Basic Session (1920x1080 @ 100%) instead of Enhanced Session 4K RDP popup
    if ($Action -ne 'Connect' -and (Get-VMHost).EnableEnhancedSessionMode) { throw 'This test requires Hyper-V basic session mode.' }
    $existing = @(Get-CimInstance Win32_Process -Filter "Name='vmconnect.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -like "*$VmName*" })
    if ($existing.Count -eq 0) {
        Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\vmconnect.exe') -ArgumentList 'localhost', $VmName
    }
}

# Viewing an existing basic session does not require disk management privileges.
if ($Action -eq 'Connect') {
    if ($VmName -ne 'PS-QA-22') { throw 'Only PS-QA-22 is supported.' }
    Open-LiveWatchWindow
    return
}
$vmGate = $null
if ($Action -in 'Stop','Restart','Deploy','Reset','SetCores','SyncGpuDriver' -or
    ($Action -eq 'Exec' -and $Interactive)) {
    $vmGate = & (Join-Path $PSScriptRoot 'vm-lock.ps1')
}
try {
$vm = Require-HyperVAccess
if ($Action -ne 'Status') { Assert-TestVmIsolation $vm }

switch ($Action) {
    'Preflight' { return $vm }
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
        # Even a powered-down disk can contain the only copy of a document.
        if ($vm.State -eq 'Off') {
            Start-VM -VM $vm
            Wait-GuestReady 90 | Out-Null
        }
        $clear = Invoke-Command -VMId $vm.Id -Credential (Get-GuestCredential) -ErrorAction Stop `
            -FilePath (Join-Path $PSScriptRoot 'vm-guest-reset-guard.ps1')
        if (@($clear).Count -ne 1 -or $clear -cne 'reset-preflight-clear') {
            throw 'Guest recovery preflight did not confirm that reset is safe.'
        }
        Stop-TestVm $vm 30
        if (Test-Path -LiteralPath $activeVhd) {
            Remove-Item -LiteralPath $activeVhd -Force
        }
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
        if ($vm.State -ne 'Running') {
            if ($OnlyIfRunning) {
                Write-Host "$VmName is $($vm.State); skipped auto-deploy (-OnlyIfRunning)."
                return
            }
            Start-VM -VM $vm
            if ($Watch) { Open-LiveWatchWindow }
            Wait-GuestReady 90 | Out-Null
        } elseif ($Watch) {
            Open-LiveWatchWindow
        }
        Deploy-LatestBuild -LaunchApp:(-not $NoLaunch) | Out-Null
    }

    'Exec' {
        if (-not $Command) { throw 'Provide -Command "..." to run inside the guest.' }
        if ($vm.State -ne 'Running') { Start-VM -VM $vm; Wait-GuestReady 90 | Out-Null }
        if ($Interactive) {
            $r = Invoke-GuestInteractive $Command $TimeoutSeconds
            if ($PassThru) { return $r }
            Write-Host "Interactive Status: $($r.Status)"
            Write-Host $r.Output
            if ($r.Status -ne 'OK') { throw "Guest task $($r.Task) reported $($r.Status). Preserve its evidence." }
        } else {
            $cred = Get-GuestCredential
            Invoke-Command -VMName $VmName -Credential $cred -ScriptBlock ([scriptblock]::Create($Command))
        }
    }

    'SmokeTest' {
        # Reuse the guarded three-layer desktop test. It handles the GPU prompt,
        # verifies COM and the live UXP session and closes only its own fixture.
        & (Join-Path $PSScriptRoot 'vm-acceptance.ps1') -Versions $PsVersion -NoWatch:(-not $Watch) -SkipDeploy:$SkipDeploy -LeaveRunning -ReportPath (Join-Path $repoRoot '.runtime\vm-smoke-report.json')
    }
}
} finally {
    if ($vmGate) { $vmGate.ReleaseMutex(); $vmGate.Dispose() }
}
