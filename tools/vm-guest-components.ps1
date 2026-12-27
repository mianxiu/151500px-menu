# Run via PowerShell Direct before starting any interactive components.
# The packaged installer validates supported Photoshop roots, source payloads,
# pre-install hashes and every write. No change to UAC or the desktop token.
param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Build,
    [Parameter(Mandatory)][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ZipDigest
)
$ErrorActionPreference = 'Stop'
$root = 'C:\PS-QA\app\151500px-menu'
$zip = 'C:\PS-QA\staging\backend.zip'
$exe = Join-Path $root '151500px-menu.exe'
if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA' -or
    [Diagnostics.Process]::GetCurrentProcess().SessionId -ne 0 -or
    (Get-Process Photoshop,'151500px-menu' -ErrorAction SilentlyContinue) -or
    (Get-FileHash -LiteralPath $zip).Hash -ne $ZipDigest) {
    throw 'Expected an idle offline deployment in PS-QA-22.'
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    foreach ($entry in $archive.Entries) {
        if (-not $entry.FullName.StartsWith('151500px-menu/') -or -not $entry.Name) { continue }
        $path = [IO.Path]::GetFullPath((Join-Path 'C:\PS-QA\app' $entry.FullName))
        if (-not $path.StartsWith("$root\",[StringComparison]::OrdinalIgnoreCase)) { throw 'Package entry outside application folder.' }
        $stream = $entry.Open()
        try { $expected = (Get-FileHash -InputStream $stream).Hash } finally { $stream.Dispose() }
        if ((Get-FileHash -LiteralPath $path).Hash -ne $expected) { throw "Installed file mismatch: $($entry.Name)" }
    }
} finally { $archive.Dispose() }

$runtime = Join-Path $env:LOCALAPPDATA 'PhotoshopMenu'
if (-not (Test-Path -LiteralPath $runtime)) { $runtime = Join-Path $env:LOCALAPPDATA '151500px-menu' }
$pairDir = Join-Path $runtime 'text-canvas'
$null = New-Item -ItemType Directory -Path $pairDir -Force
$pairPath = Join-Path $pairDir 'pairing'
$utf8 = [Text.UTF8Encoding]::new($false)
if (-not (Test-Path -LiteralPath $pairPath)) {
    $random = [Security.Cryptography.RandomNumberGenerator]::Create()
    $bytes = [byte[]]::new(16)
    try { $random.GetBytes($bytes) } finally { $random.Dispose() }
    $stream = [IO.File]::Open($pairPath,'CreateNew','Write','None')
    try {
        $raw = $utf8.GetBytes([BitConverter]::ToString($bytes).Replace('-','').ToLowerInvariant())
        $stream.Write($raw,0,$raw.Length)
    } finally { $stream.Dispose() }
}
$token = [IO.File]::ReadAllText($pairPath).Trim()
if ($token -cnotmatch '^[0-9a-f]{32}$') { throw 'Invalid guest pairing file.' }
$dir = Join-Path 'C:\PS-QA\runs' ('install-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $dir
$connection = Join-Path $dir 'connection.json'
$escaped = $pairDir.Replace('\','\\')
$payload = '{' + [char]10 + '  "folder": "' + $escaped + '",' + [char]10 + '  "token": "' + $token + '"' + [char]10 + '}'
[IO.File]::WriteAllText($connection,$payload,$utf8)
$plan = @()
$checked = 0
$digests = @{}
foreach ($year in '2022','2023','2024','2025') {
    $ps = "C:\Program Files\Adobe\Adobe Photoshop $year"
    if (-not (Test-Path -LiteralPath "$ps\Photoshop.exe")) { continue }
    $plugins = "$ps\Plug-ins"
    $generator = "$plugins\Generator\151500px-menu-text-canvas"
    $files = @('151500px-TextFilterProbe.8bf','151500px-TextFilterReply.8li')
    if ((Test-Path -LiteralPath "$ps\Required\Generator-builtin\lib\generator.js") -and
        (Test-Path -LiteralPath "$plugins\Generator")) {
        $files += 'package.json','main.js','text-geometry.jsx','connection.json'
        if ((Test-Path -LiteralPath $generator) -and
            (Get-ChildItem -LiteralPath $generator -Force | Where-Object { $_.Name -notin $files -or $_.PSIsContainer })) {
            throw "Unexpected files in $generator"
        }
    }
    foreach ($file in $files) {
        if ($file -like '*.8*') {
            $kind = 'filter'
            $target = Join-Path $plugins $file
            $source = "$root\_internal\tools\photoshop-filter-probe\bin\$file"
        } else {
            $kind = 'canvas'
            $target = Join-Path $generator $file
            $source = if ($file -eq 'connection.json') { $connection } else { "$root\_internal\generator\text-canvas\$file" }
        }
        $hash = (Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant()
        $checked++
        $digests[$target] = $hash
        $before = $null
        if (Test-Path -LiteralPath $target) {
            $before = (Get-FileHash -LiteralPath $target).Hash.ToLowerInvariant()
            if ($before -ceq $hash) { continue }
            # Only update an earlier, positively identified QA installation.
            $prior = Join-Path $runtime 'qa-component-hashes.json'
            if (-not (Test-Path -LiteralPath $prior) -or
                (Get-Content $prior -Raw -Encoding UTF8 | ConvertFrom-Json).$target -ne $before) {
                throw "Preserving unrecognized existing component $target"
            }
        }
        $plan += @{kind=$kind;name=$file;target=$target;before_sha256=$before;payload_sha256=$hash;staged=$source}
    }
}
if (-not $checked) { throw 'No matching guest Photoshop installation' }
if ($plan.Count) {
    $receipt = "$dir\result.json"
    $job = @{version=$Build;items=$plan;result_path=$receipt}
    [IO.File]::WriteAllText("$dir\job.json",($job | ConvertTo-Json -Depth 5),$utf8)
    $process = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru -ArgumentList '--elevated-install',"$dir\job.json" -WorkingDirectory $root
    if (-not $process.WaitForExit(90000) -or -not (Test-Path -LiteralPath $receipt)) {
        throw "Installer exit or receipt unknown. Inspect $dir without resubmitting."
    }
    $result = Get-Content $receipt -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($process.ExitCode -ne 0 -or $result.ok -ne $true -or $result.written -ne $plan.Count) {
        throw "Installer failure in $dir - $($result.error)"
    }
    foreach ($item in $plan) {
        if ((Get-FileHash $item.target).Hash -ne $item.payload_sha256) { throw "Component readback failed: $($item.name)" }
    }
}
[IO.File]::WriteAllText((Join-Path $runtime 'qa-component-hashes.json'),($digests | ConvertTo-Json),$utf8)
"Verified $checked guest filter and Generator files, installed $($plan.Count)."
