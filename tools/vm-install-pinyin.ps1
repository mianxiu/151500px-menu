<#
.SYNOPSIS
    Provision Microsoft Pinyin only in the offline PS-QA-22 work disk.
    Supply the amd64 Basic zh-CN CAB from the matching Windows 11 Languages and Optional Features ISO.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$CabPath)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$testVm = Join-Path $PSScriptRoot 'test-vm.ps1'
$package = 'Microsoft-Windows-LanguageFeatures-Basic-zh-cn-Package'
$fileName = "$package~31bf3856ad364e35~amd64~~.cab"
$capability = 'Language.Basic~~~zh-CN~0.0.1.0'
$vm = & $testVm -Action Preflight
if ($vm.State -ne 'Running') { throw 'Start the test VM with -Action Start -Watch first.' }
$cab = Get-Item -LiteralPath $CabPath
if ($cab.Extension -ne '.cab' -or $cab.Length -gt 128MB -or $cab.Length -lt 1MB) { throw 'Expected the Basic zh-CN CAB.' }
$digest = (Get-FileHash -LiteralPath $cab.FullName).Hash
$check = Join-Path (Split-Path $PSScriptRoot) ('.runtime\language-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $check
foreach ($item in 'update.mum','update.cat') {
    & "$env:SystemRoot\System32\expand.exe" $cab.FullName "-F:$item" $check | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Missing $item" }
}
$signature = Get-AuthenticodeSignature -LiteralPath "$check\update.cat"
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notlike 'CN=Microsoft Windows, O=Microsoft Corporation,*') {
    throw 'The package catalog must have a valid Microsoft Windows signature.'
}
$manifest = [xml](Get-Content -LiteralPath "$check\update.mum" -Raw -Encoding UTF8)
$identity = $manifest.assembly.assemblyIdentity
if ($identity.name -ne $package -or $identity.processorArchitecture -ne 'amd64' -or
    $identity.version -ne '10.0.22621.1' -or $identity.publicKeyToken -ne '31bf3856ad364e35') {
    throw 'Wrong package, architecture or release for the test VM.'
}
$cred = [pscredential]::new('.\PSQA',(ConvertTo-SecureString 'PSQA-Test-2026!' -AsPlainText -Force))
$session = New-PSSession -VMId $vm.Id -Credential $cred
$remote = "C:\PS-QA\staging\lang-$digest"
$install = $null
try {
    $state = Invoke-Command -Session $session -ArgumentList $capability,$remote -ScriptBlock {
        param($name,$dir)
        $ErrorActionPreference = 'Stop'
        if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64' -or
            [Environment]::OSVersion.Version.Build -notin 22621,22631 -or
            (Get-Process Photoshop,Illustrator,'151500px-menu' -ErrorAction SilentlyContinue) -or
            (Get-ScheduledTask | Where-Object { $_.TaskName -like 'PSQA-*' -and $_.State -in 'Queued','Running' })) {
            throw 'An idle, matching Windows 11 guest is required.'
        }
        $null = New-Item -Path $dir -ItemType Directory -Force
        (Get-WindowsCapability -Online -Name $name).State.ToString()
    }
    Write-Host "Guest before installation: $state. CAB SHA-256 $digest."
    if ($state -eq 'NotPresent') {
        Copy-Item -ToSession $session -LiteralPath $cab.FullName -Destination "$remote\$fileName"
        $current = & $testVm -Action Preflight
        if ($current.Id -ne $vm.Id) { throw 'VM identity changed.' }
        $install = Invoke-Command -Session $session -ArgumentList "$remote\$fileName",$digest -ScriptBlock {
            param($path,$sha)
            $ErrorActionPreference = 'Stop'
            if ((Get-FileHash -LiteralPath $path).Hash -ne $sha -or $env:COMPUTERNAME -ne 'PS-QA-22' -or
                (Get-Process Photoshop,Illustrator,'151500px-menu' -ErrorAction SilentlyContinue)) { throw 'Guest or CAB changed.' }
            # DISM validates the signed package contents against the catalog. No network source.
            Add-WindowsPackage -Online -PackagePath $path -NoRestart -ErrorAction Stop
        }
        if ($null -eq $install.RestartNeeded) { throw 'Unknown servicing result. Inspect guest DISM log before continuing.' }
    } elseif ($state -ne 'Installed') { throw "Pending guest capability state: $state" }
} finally { Remove-PSSession -Session $session }
if ($install.RestartNeeded) { & $testVm -Action Restart }
$verified = & $testVm -Action Exec -Command "(Get-WindowsCapability -Online -Name '$capability').State.ToString()"
if ($verified -ne 'Installed') { throw "Guest capability state: $verified" }

$scriptText = @'
if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA' -or [Diagnostics.Process]::GetCurrentProcess().SessionId -ne 1) {
    throw 'Expected the PSQA desktop.'
}
$list = Get-WinUserLanguageList
$primary = $list[0].LanguageTag
$names = @('zh-CN','zh-Hans-CN','zh-Hans')
$pinyin = '0804:{81D4E9C9-1D3B-41BC-9E6C-4B40BF79E35E}{FA550B04-5AD7-411F-A5AC-CA038EC515D7}'
$zh = @(foreach ($language in $list) { if ($language.LanguageTag -in $names) { $language } })
if ($zh.Count -eq 0) {
    $list.Add('zh-CN')
    $zh = @(foreach ($language in $list) { if ($language.LanguageTag -in $names) { $language } })
    if ($zh.Count -ne 1) { throw 'No unique Simplified Chinese language entry' }
    if ($zh[0].InputMethodTips -notcontains $pinyin) { $zh[0].InputMethodTips.Add($pinyin) }
    Set-WinUserLanguageList -LanguageList $list -Force
} elseif ($zh.Count -eq 1 -and $zh[0].InputMethodTips -notcontains $pinyin) {
    $zh[0].InputMethodTips.Add($pinyin)
    Set-WinUserLanguageList -LanguageList $list -Force
}
$verified = Get-WinUserLanguageList
$tip = @(foreach ($language in $verified) {
    if ($language.LanguageTag -in $names) { $language.InputMethodTips }
})
if ($primary -ne $verified[0].LanguageTag -or $tip -notcontains $pinyin) {
    throw "Pinyin was not confirmed: $tip"
}
"PSQA primary=$primary Pinyin=$pinyin"
'@
$result = & $testVm -Action Exec -Interactive -PassThru -Command $scriptText
Write-Host $result.Output
if ($result.Status -ne 'OK' -or $result.Output -notmatch 'Pinyin=0804:') {
    throw "Check guest language setup task $($result.Task)."
}
