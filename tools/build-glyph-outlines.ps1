param([string]$OutputPath)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$OutputPath) { $OutputPath = Join-Path $project 'native/GlyphOutlineHost.exe' }
$compiler = (Get-Command g++.exe -ErrorAction Stop).Source
$arguments = @(
    '-std=c++17', '-O2', '-s', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-static', '-mconsole', '-DUNICODE', '-D_UNICODE', '-finput-charset=UTF-8',
    "$project/native/GlyphOutlineHost.cpp", '-o', $OutputPath, '-ld2d1', '-ldwrite', '-lole32', '-lwindowscodecs', '-luuid'
)
& $compiler @arguments
if ($LASTEXITCODE -ne 0) { throw 'DirectWrite glyph host build failed.' }
