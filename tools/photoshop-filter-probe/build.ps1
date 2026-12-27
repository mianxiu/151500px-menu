param([Parameter(Mandatory)][string]$SdkPluginDirectory)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$env:TEXT_FILTER_SDK = (Resolve-Path -LiteralPath $SdkPluginDirectory).Path
$env:TEXT_FILTER_BUILD = (New-Item -ItemType Directory -Force -Path (Join-Path $root '.runtime/photoshop-filter-probe')).FullName
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$visualStudio) { throw 'Visual Studio C++ x64 tools were not found' }
$env:TEXT_FILTER_VCVARS = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
& (Join-Path $root 'Scripts/python.exe') (Join-Path $PSScriptRoot 'make-pipl.py') $env:TEXT_FILTER_BUILD
if ($LASTEXITCODE) { throw 'Could not generate Windows PiPL' }
Push-Location -LiteralPath $PSScriptRoot
try {
    $base = 'cl /nologo /LD /EHsc /W4 /std:c++17 /DWIN32=1 /I "%TEXT_FILTER_SDK%\photoshopapi\photoshop" /I "%TEXT_FILTER_SDK%\photoshopapi\pica_sp"'
    foreach ($module in @(
        @{resource='FilterProbe'; file='151500px-TextFilterProbe.8bf'; define=''},
        @{resource='FilterReply'; file='151500px-TextFilterReply.8li'; define='/O2 /DFILTER_PROBE_REPLY=1 user32.lib'}
    )) {
        $name = $module.resource
        $rc = 'rc /nologo /i "%TEXT_FILTER_BUILD%" /fo "%TEXT_FILTER_BUILD%\{0}.res" {0}.rc' -f $name
        $cl = '{0} {1} /Fo"%TEXT_FILTER_BUILD%\{2}.obj" FilterProbe.cpp "%TEXT_FILTER_BUILD%\{2}.res" /link /OUT:"%TEXT_FILTER_BUILD%\{3}" /IMPLIB:"%TEXT_FILTER_BUILD%\{2}.lib"' -f $base,$module.define,$name,$module.file
        & cmd.exe /d /c ('call "%TEXT_FILTER_VCVARS%" && {0} && {1}' -f $rc,$cl)
        if ($LASTEXITCODE) { throw "Photoshop module build failed for $name" }
        Get-FileHash -LiteralPath (Join-Path $env:TEXT_FILTER_BUILD $module.file)
    }
} finally {
    Pop-Location
}
