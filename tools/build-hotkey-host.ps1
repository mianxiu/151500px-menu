$ErrorActionPreference = 'Stop'
$menuRoot = Split-Path -Parent $PSScriptRoot
$menuCompiler = (Get-Command g++.exe -ErrorAction Stop).Source
$menuWindres = (Get-Command windres.exe -ErrorAction SilentlyContinue)
$versionText = Get-Content -LiteralPath "$menuRoot\backend\version.py" -Raw -Encoding utf8
$ver = if ($versionText -match "APP_VERSION\s*=\s*'(\d+\.\d+\.\d+)'") { $Matches[1] } else { '0.0.0' }
$verComma = ($ver -replace '\.', ',') + ',0'
$resArgs = @()
if ($menuWindres) {
    $resDir = Join-Path $menuRoot '.runtime\build-res'
    New-Item -ItemType Directory -Path $resDir -Force | Out-Null
    $iconPath = (Join-Path $menuRoot 'native\assets\icon.ico') -replace '\\', '/'
    $rcPath = Join-Path $resDir 'HotkeyHost.rc'
    $resPath = Join-Path $resDir 'HotkeyHost.res'
    @"
1 ICON "$iconPath"
1 VERSIONINFO
FILEVERSION $verComma
PRODUCTVERSION $verComma
FILEFLAGSMASK 0x3fL
FILEFLAGS 0x0L
FILEOS 0x40004L
FILETYPE 0x1L
FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "151500px-menu"
            VALUE "FileDescription", "151500px-menu Hotkey Host"
            VALUE "FileVersion", "$ver"
            VALUE "InternalName", "HotkeyHost"
            VALUE "OriginalFilename", "HotkeyHost.exe"
            VALUE "ProductName", "151500px-menu"
            VALUE "ProductVersion", "$ver"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
"@ | Set-Content -LiteralPath $rcPath -Encoding ascii
    & $menuWindres.Source "$rcPath" -O coff -o "$resPath"
    if ($LASTEXITCODE -ne 0) { throw 'HotkeyHost resource compilation failed.' }
    $resArgs = @($resPath)
}
& $menuCompiler -std=c++17 -O2 -s -ffunction-sections -fdata-sections '-Wl,--gc-sections' -Wall -Wextra -static -mwindows "$menuRoot\native\HotkeyHost.cpp" @resArgs -o "$menuRoot\native\HotkeyHost.exe" -luser32 -lgdi32 -lwtsapi32 -lole32 -loleaut32 -luuid
if ($LASTEXITCODE -ne 0) { throw 'Native hotkey host EXE build failed.' }
& $menuCompiler -std=c++17 -O2 -s -ffunction-sections -fdata-sections '-Wl,--gc-sections' -Wall -Wextra -shared -static -DHOTKEY_HOST_DLL "$menuRoot\native\HotkeyHost.cpp" -o "$menuRoot\native\HotkeyHost.dll" -luser32 -lgdi32 -lwtsapi32 -lole32 -loleaut32 -luuid
if ($LASTEXITCODE -ne 0) { throw 'Native hotkey host DLL build failed.' }
