# Run only inside the isolated guest, while the host holds the VM gate.
# A clean application exit is not proof that the differencing disk is disposable.
$ErrorActionPreference = 'Stop'
if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA') {
    throw 'Unexpected guest identity during reset preflight.'
}
$work = 'C:\PS-QA\work'
if (Test-Path -LiteralPath $work) {
    $protected = Get-ChildItem -LiteralPath $work -Force -File -Recurse |
        Where-Object { $_.Name -match '(^|[-_.])(guard|handoff|backup|recovery)([-_.]|$)' } |
        Select-Object -First 1
    if ($protected) { throw "Reset blocked by recovery material: $($protected.FullName)" }
}
foreach ($folder in '151500px-menu','PhotoshopMenu') {
    $data = Join-Path $env:LOCALAPPDATA $folder
    if (-not (Test-Path -LiteralPath $data)) { continue }
    $pending = Get-ChildItem -LiteralPath $data -Force -File -Filter '*pending*.json' | Select-Object -First 1
    if ($pending) { throw "Reset blocked by an unresolved request: $($pending.Name)" }
    $drafts = Join-Path $data 'gradient-drafts'
    if ((Test-Path -LiteralPath $drafts) -and (Get-ChildItem -LiteralPath $drafts -Force -File)) {
        throw 'Reset blocked by saved gradient drafts. Preserve and reconcile them in the guest first.'
    }
    foreach ($archive in 'ime-readonly-archive','input-tool-unknown-history') {
        $path = Join-Path $data $archive
        if ((Test-Path -LiteralPath $path) -and (Get-ChildItem -LiteralPath $path -Force -File -Recurse)) {
            throw "Reset blocked by archived unknown requests in $path."
        }
    }
}
'reset-preflight-clear'
