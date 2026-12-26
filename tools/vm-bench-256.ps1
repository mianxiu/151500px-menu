<#
.SYNOPSIS
    Run the synthetic 256-layer vector PSD hotkey benchmark inside PS-QA-22 (with live vmconnect watch window).
#>
[CmdletBinding()]
param(
    [ValidateSet('2022', '2023')]
    [string]$PsYear = '2022',
    [switch]$LeaveRunning,
    [switch]$NoWatch,
    [string]$ReportPath = (Join-Path (Split-Path -Parent $PSScriptRoot) '.runtime\vm-bench256-report.json')
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$testVm      = Join-Path $PSScriptRoot 'test-vm.ps1'
$guestScript = Join-Path $PSScriptRoot 'vm-guest-bench-256.ps1'
$vmName      = 'PS-QA-22'
$secPass     = ConvertTo-SecureString 'PSQA-Test-2026!' -AsPlainText -Force
$cred        = New-Object System.Management.Automation.PSCredential('.\PSQA', $secPass)

if ($NoWatch) { & $testVm -Action Start } else { & $testVm -Action Start -Watch }

$sess = New-PSSession -VMName $vmName -Credential $cred
try {
    Invoke-Command -Session $sess -ScriptBlock {
        New-Item -Path 'C:\PS-QA\runs' -ItemType Directory -Force | Out-Null
        Remove-Item -LiteralPath 'C:\PS-QA\bench256-report.json', 'C:\PS-QA\runs\bench256.done', 'C:\PS-QA\runs\bench256.log' -ErrorAction SilentlyContinue
    }
    Copy-Item -ToSession $sess -LiteralPath $guestScript -Destination 'C:\PS-QA\runs\vm-guest-bench-256.ps1' -Force

    $runRes = Invoke-Command -Session $sess -ArgumentList $PsYear -ScriptBlock {
        param($yr)
        $wrapper = @"
`$ErrorActionPreference = 'Stop'
try {
    & 'C:\PS-QA\runs\vm-guest-bench-256.ps1' -PsYear '$yr' *>&1 | Out-String | Set-Content -LiteralPath 'C:\PS-QA\runs\bench256.log' -Encoding UTF8
    'OK' | Set-Content -LiteralPath 'C:\PS-QA\runs\bench256.done' -Encoding ASCII
} catch {
    ("ERROR: " + `$_.Exception.Message + "`r`n" + `$_.ScriptStackTrace) | Add-Content -LiteralPath 'C:\PS-QA\runs\bench256.log' -Encoding UTF8
    'FAIL' | Set-Content -LiteralPath 'C:\PS-QA\runs\bench256.done' -Encoding ASCII
}
"@
        Set-Content -LiteralPath 'C:\PS-QA\runs\bench256-wrap.ps1' -Value $wrapper -Encoding UTF8
        $act  = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "C:\PS-QA\runs\bench256-wrap.ps1"'
        $prin = New-ScheduledTaskPrincipal -UserId 'PSQA' -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName 'PSQA-Bench256' -Action $act -Principal $prin -Force | Out-Null
        try {
            Start-ScheduledTask -TaskName 'PSQA-Bench256'
            $deadline = (Get-Date).AddSeconds(260)
            while ((Get-Date) -lt $deadline -and -not (Test-Path 'C:\PS-QA\runs\bench256.done')) { Start-Sleep -Seconds 1 }
            $st = if (Test-Path 'C:\PS-QA\runs\bench256.done') { (Get-Content 'C:\PS-QA\runs\bench256.done' -Raw).Trim() } else { 'TIMEOUT' }
            $lg1 = if (Test-Path 'C:\PS-QA\runs\bench256-live.log') { Get-Content 'C:\PS-QA\runs\bench256-live.log' -Raw } else { '' }
            $lg2 = if (Test-Path 'C:\PS-QA\runs\bench256.log') { Get-Content 'C:\PS-QA\runs\bench256.log' -Raw } else { '' }
            $rp = if (Test-Path 'C:\PS-QA\bench256-report.json') { Get-Content 'C:\PS-QA\bench256-report.json' -Raw } else { '' }
            [pscustomobject]@{ Status = $st; Log = ($lg1 + "`r`n" + $lg2).Trim(); Report = $rp }
        } finally {
            Unregister-ScheduledTask -TaskName 'PSQA-Bench256' -Confirm:$false -ErrorAction SilentlyContinue
        }
    }
} finally {
    Remove-PSSession -Session $sess -ErrorAction SilentlyContinue
}

Write-Host "Bench256 Status: $($runRes.Status)"
if ($runRes.Log) { Write-Host $runRes.Log }
if ($runRes.Report) {
    Set-Content -LiteralPath $ReportPath -Value $runRes.Report -Encoding UTF8
    Write-Host "Saved report to $ReportPath"
    Write-Host $runRes.Report
}

if (-not $LeaveRunning) { & $testVm -Action Stop }
if ($runRes.Status -ne 'OK') { exit 1 }
