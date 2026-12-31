param(
    [string]$OutputDirectory = 'dist',
    [switch]$SkipVmDeploy,
    [switch]$StartVm
)
$ErrorActionPreference = 'Stop'
$menuPython = Join-Path $PSScriptRoot '.venv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $menuPython)) {
    $menuPython = Join-Path $PSScriptRoot 'Scripts\python.exe'
}
if (-not (Test-Path -LiteralPath $menuPython)) {
    throw 'Create .venv and install requirements-build.txt before building.'
}
Push-Location $PSScriptRoot
try {
    & (Join-Path $PSScriptRoot 'tools\build-hotkey-host.ps1')
    & (Join-Path $PSScriptRoot 'tools\build-menu-host.ps1')
    & (Join-Path $PSScriptRoot 'tools\build-input-context.ps1')
    & (Join-Path $PSScriptRoot 'tools\build-control-host.ps1') -Python $menuPython
    & $menuPython -m PyInstaller --noconfirm --distpath $OutputDirectory 151500px-menu.spec
    if ($LASTEXITCODE -ne 0) { throw 'EXE build failed.' }
    & $menuPython (Join-Path $PSScriptRoot 'tools\build-unified-exe.py') --dist-dir (Join-Path $OutputDirectory '151500px-menu')
    if ($LASTEXITCODE -ne 0) { throw 'Unified launcher build failed.' }
    $menuExe = Join-Path $OutputDirectory '151500px-menu\151500px-menu.exe'
    $menuDigest = (Get-FileHash -LiteralPath $menuExe -Algorithm SHA256).Hash.ToLowerInvariant()
    "$menuDigest  151500px-menu.exe" | Set-Content -LiteralPath (Join-Path $OutputDirectory '151500px-menu.exe.sha256') -Encoding ascii
    Write-Host "Built: $menuExe"

    if ((Resolve-Path -LiteralPath $OutputDirectory).Path -eq (Join-Path $PSScriptRoot 'dist')) {
        & $menuPython (Join-Path $PSScriptRoot 'tools\dist_retention.py')
        if ($LASTEXITCODE -ne 0) { Write-Warning 'Could not clean old dist packages.' }
    }

    # Automatically sync and launch the newly built dist into PS-QA-22 (when running, or when -StartVm is passed)
    $vmScript = Join-Path $PSScriptRoot 'tools\test-vm.ps1'
    if (-not $SkipVmDeploy -and $OutputDirectory -eq 'dist' -and (Test-Path -LiteralPath $vmScript)) {
        try {
            if ($StartVm) {
                & $vmScript -Action Deploy
            } else {
                & $vmScript -Action Deploy -OnlyIfRunning
            }
        } catch {
            Write-Warning "Auto-deploy to PS-QA-22 skipped/failed: $($_.Exception.Message)"
        }
    }
} finally { Pop-Location }
