<#
.SYNOPSIS
    Run the synthetic 8-group, 256-shape test through the same guarded runner as the real PSD.
    No host PSD is read or copied. -PsYear remains a supported alias.
#>
[CmdletBinding()]
param(
    [Alias('PsYear')][ValidateSet('2022','2023','2024','2025')][string[]]$Versions = @('2022','2023'),
    [switch]$MeasureMenu,
    [ValidateRange(0,30)][int]$SoakMinutes = 0,
    [ValidateRange(1,10)][int]$Repeats = 3,
    [switch]$LeaveRunning,
    [switch]$SkipDeploy,
    [switch]$NoWatch,
    [string]$ReportPath = (Join-Path (Split-Path -Parent $PSScriptRoot) '.runtime\vm-bench256-report.json')
)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'vm-real-psd-bench.ps1') -Synthetic -Versions $Versions -Repeats $Repeats -LeaveRunning:$LeaveRunning -NoWatch:$NoWatch -ReportPath $ReportPath -MeasureMenu:$MeasureMenu -SoakMinutes $SoakMinutes -SkipDeploy:$SkipDeploy
