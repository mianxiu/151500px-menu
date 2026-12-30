<#
.SYNOPSIS
    Run real-desktop 1080p acceptance tests inside PS-QA-22 (PS 2022 through 2025, 2-Core BelowNormal and Normal).
    Deploys the current dist/ build via PowerShell Direct and verifies GPU-P, integrity levels,
    Tab menu open/close, CapsLock+W/S native layer selection, and CapsLock+C/V native style paste + undo.
#>
[CmdletBinding()]
param(
    [ValidateSet('2022','2023','2024','2025')][string[]]$Versions = @('2022','2023','2024','2025'),
    [switch]$SkipDeploy,
    [switch]$LeaveRunning,
    [switch]$NoWatch,
    [string]$ReportPath = (Join-Path (Split-Path -Parent $PSScriptRoot) '.runtime\vm-acceptance-report.json')
)

$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'vm-real-psd-bench.ps1') -Basic -Versions $Versions -Repeats 1 -MeasureMenu -SkipDeploy:$SkipDeploy -LeaveRunning:$LeaveRunning -NoWatch:$NoWatch -ReportPath $ReportPath
