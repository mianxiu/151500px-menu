<#
.SYNOPSIS
    Run real-desktop 1080p acceptance tests inside PS-QA-22 (PS 2022 & PS 2023, Normal & 2-Core BelowNormal).
    Deploys the current dist/ build via PowerShell Direct and verifies GPU-P, integrity levels,
    Tab menu open/close, CapsLock+W/S native layer selection, and CapsLock+C/V native style paste + undo.
#>
[CmdletBinding()]
param(
    [string[]]$Versions = @('2022', '2023'),
    [switch]$SkipDeploy,
    [switch]$LeaveRunning,
    [switch]$NoWatch,
    [string]$ReportPath = (Join-Path (Split-Path -Parent $PSScriptRoot) '.runtime\vm-acceptance-report.json')
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$testVm      = Join-Path $PSScriptRoot 'test-vm.ps1'
$guestScript = Join-Path $PSScriptRoot 'vm-guest-accept.ps1'
$vmName      = 'PS-QA-22'
$guestUser   = 'PSQA'
$guestPass   = 'PSQA-Test-2026!'
$secPass     = ConvertTo-SecureString $guestPass -AsPlainText -Force
$cred        = New-Object System.Management.Automation.PSCredential(".\$guestUser", $secPass)

New-Item -Path (Split-Path $ReportPath -Parent) -ItemType Directory -Force | Out-Null

Write-Host "=== Step 1: Ensure $vmName is running and ready ==="
if ($NoWatch) {
    & $testVm -Action Start
} else {
    & $testVm -Action Start -Watch
}

if (-not $SkipDeploy) {
    Write-Host "=== Step 2: Deploy latest dist/ build to $vmName ==="
    & $testVm -Action Deploy
}

Write-Host "=== Step 3: Stage and execute acceptance suite in Session 1 (PSQA, Medium integrity) ==="
$sess = New-PSSession -VMName $vmName -Credential $cred
try {
    Invoke-Command -Session $sess -ScriptBlock {
        New-Item -Path 'C:\PS-QA\runs' -ItemType Directory -Force | Out-Null
        Remove-Item -LiteralPath 'C:\PS-QA\acceptance-report.json', 'C:\PS-QA\runs\accept.done', 'C:\PS-QA\runs\accept.log' -ErrorAction SilentlyContinue
    }
    Copy-Item -ToSession $sess -LiteralPath $guestScript -Destination 'C:\PS-QA\runs\vm-guest-accept.ps1' -Force

    $verArg = ($Versions | ForEach-Object { "'$_'" }) -join ','
    $runRes = Invoke-Command -Session $sess -ArgumentList $verArg -ScriptBlock {
        param($vList)
        $wrapper = @"
`$ErrorActionPreference = 'Stop'
try {
    & 'C:\PS-QA\runs\vm-guest-accept.ps1' -Versions @($vList) *>&1 | Out-String | Set-Content -LiteralPath 'C:\PS-QA\runs\accept.log' -Encoding UTF8
    'OK' | Set-Content -LiteralPath 'C:\PS-QA\runs\accept.done' -Encoding ASCII
} catch {
    ("ERROR: " + `$_.Exception.Message + "`r`n" + `$_.ScriptStackTrace) | Add-Content -LiteralPath 'C:\PS-QA\runs\accept.log' -Encoding UTF8
    'FAIL' | Set-Content -LiteralPath 'C:\PS-QA\runs\accept.done' -Encoding ASCII
}
"@
        Set-Content -LiteralPath 'C:\PS-QA\runs\accept-wrap.ps1' -Value $wrapper -Encoding UTF8
        $act  = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "C:\PS-QA\runs\accept-wrap.ps1"'
        $prin = New-ScheduledTaskPrincipal -UserId 'PSQA' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName 'PSQA-Acceptance' -Action $act -Principal $prin -Force | Out-Null
        try {
            Start-ScheduledTask -TaskName 'PSQA-Acceptance'
            $deadline = (Get-Date).AddSeconds(260)
            while ((Get-Date) -lt $deadline -and -not (Test-Path 'C:\PS-QA\runs\accept.done')) {
                Start-Sleep -Seconds 1
            }
            $st = if (Test-Path 'C:\PS-QA\runs\accept.done') { (Get-Content 'C:\PS-QA\runs\accept.done' -Raw).Trim() } else { 'TIMEOUT' }
            $lg1 = if (Test-Path 'C:\PS-QA\runs\accept-live.log') { Get-Content 'C:\PS-QA\runs\accept-live.log' -Raw } else { '' }
            $lg2 = if (Test-Path 'C:\PS-QA\runs\accept.log') { Get-Content 'C:\PS-QA\runs\accept.log' -Raw } else { '' }
            $lg = ($lg1 + "`r`n--- STDERR/WRAP ---`r`n" + $lg2).Trim()
            $rp = if (Test-Path 'C:\PS-QA\acceptance-report.json') { Get-Content 'C:\PS-QA\acceptance-report.json' -Raw } else { '' }
            [pscustomobject]@{ Status = $st; Log = $lg; Report = $rp }
        } finally {
            Unregister-ScheduledTask -TaskName 'PSQA-Acceptance' -Confirm:$false -ErrorAction SilentlyContinue
        }
    }
    $pngs = @(Invoke-Command -Session $sess -ScriptBlock {
        Get-ChildItem 'C:\PS-QA\runs\*.png' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
    })
    foreach ($png in $pngs) {
        $dst = Join-Path (Split-Path $ReportPath -Parent) (Split-Path $png -Leaf)
        Copy-Item -FromSession $sess -LiteralPath $png -Destination $dst -Force
        Write-Host "Copied screenshot: $dst"
    }
} finally {
    Remove-PSSession -Session $sess -ErrorAction SilentlyContinue
}

Write-Host "Guest Status: $($runRes.Status)"
if ($runRes.Log) { Write-Host $runRes.Log }
if ($runRes.Report) {
    Set-Content -LiteralPath $ReportPath -Value $runRes.Report -Encoding UTF8
    Write-Host "Saved acceptance report to $ReportPath"
    Write-Host $runRes.Report
}

if (-not $LeaveRunning) {
    Write-Host "=== Step 4: Stop $vmName cleanly to free 12 GB host RAM ==="
    & $testVm -Action Stop
}

if ($runRes.Status -ne 'OK') { exit 1 }
