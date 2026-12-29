# Called via PowerShell Direct before deployment or locally after a benchmark.
param([int]$ExpectedPid = 0, [int]$ExpectedMenuPid = 0)
$ErrorActionPreference = 'Stop'
if ($env:COMPUTERNAME -ne 'PS-QA-22') { throw 'Unexpected guest' }
if (-not $ExpectedPid -and (Get-ScheduledTask | Where-Object {
    $_.TaskName -like 'PSQA-*' -and $_.State -in 'Queued','Running'
})) { throw 'Active guest task. Keeping the running build.' }
$exe = 'C:\PS-QA\app\151500px-menu\151500px-menu.exe'
function Get-GuestBackendProcesses([int]$serviceId, [string]$expectedPath) {
    if ($serviceId) {
        # Right after Photoshop exits its MenuHost can disappear between
        # enumeration and Path lookup. Settle before taking the snapshot.
        $service = Get-Process -Id $serviceId -ErrorAction Stop
        if ($service.SessionId -ne 1 -or $service.Path -ne $expectedPath) { throw 'Unexpected guest backend path or session' }
        Start-Sleep -Seconds 5
        if ($service.HasExited) { throw 'Service exited during cleanup' }
    }
    $snapshot = @(Get-Process '151500px-menu' -ErrorAction SilentlyContinue)
    if ($snapshot | Where-Object { $_.SessionId -ne 1 -or $_.Path -ne $expectedPath }) { throw 'Unexpected guest backend path or session' }
    return $snapshot
}
$running = @(Get-GuestBackendProcesses $ExpectedPid $exe)
if (-not $running.Count -and -not $ExpectedPid) { return }
$baseUrl = 'http://127.0.0.1:15151'
function Get-Api([string]$ep) { return Invoke-RestMethod -Uri "$baseUrl/api/$ep" -TimeoutSec 4 }
$health = Get-Api 'health'
if (($ExpectedPid -and $ExpectedPid -ne $health.pid) -or $running.Id -notcontains $health.pid) {
    throw 'Unexpected backend PID'
}
$backend = Get-Process -Id $health.pid
function Stop-IdleBackend {
    # On Photoshop exit the backend may still be checking its optional components.
    # Wait for idle and require the specific WebSocket response as well as exit.
    if (-not $ExpectedPid) { Start-Sleep -Seconds 5 }
    $healthNow = Get-Api 'health'
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        $statusNow = Get-Api 'status'
        if ($statusNow.service.pid -ne $health.pid) { throw 'Service identity changed during cleanup' }
        if ($statusNow.canvas_install.phase -ne 'authorizing' -and $statusNow.filter_install.phase -ne 'authorizing') { break }
        if ($watch.Elapsed.TotalSeconds -ge 180) { throw 'Component approval still pending. Guest left running.' }
        Start-Sleep -Seconds 2
    } while ($true)
    Write-Output "Component status: filter=$($statusNow.filter_install.phase) canvas=$($statusNow.canvas_install.phase)"
    if ($healthNow.pid -ne $health.pid -or $statusNow.service.pid -ne $health.pid -or
        $statusNow.photoshop.busy -ne $false -or $statusNow.photoshop.uxp_recovery.active -or
        $statusNow.input_language.pending -or $statusNow.input_language.legacy_pending -or
        (Test-Path (Join-Path $statusNow.data_dir 'native-style-pending.json')) -or $statusNow.menu.visible -or $backend.HasExited) { throw 'Unsafe backend shutdown' }
    $ws = [Net.WebSockets.ClientWebSocket]::new()
    $limit = [Threading.CancellationTokenSource]::new(10000)
    try {
        $ws.Options.SetRequestHeader('Origin', $baseUrl)
        $ws.ConnectAsync([uri]'ws://127.0.0.1:15151/websocket', $limit.Token).GetAwaiter().GetResult() | Out-Null
        $id = 'psqa-quit-' + [guid]::NewGuid().ToString('N')
        $msg = @{id=$id;action='service.quit';args=@{}} | ConvertTo-Json -Compress
        $bytes = [Text.Encoding]::UTF8.GetBytes($msg)
        $ws.SendAsync([ArraySegment[byte]]::new($bytes), 'Text', $true, $limit.Token).GetAwaiter().GetResult() | Out-Null
        $buf = [byte[]]::new(65536)
        do {
            $ms = [IO.MemoryStream]::new()
            try {
                do {
                    $part = $ws.ReceiveAsync([ArraySegment[byte]]::new($buf),$limit.Token).GetAwaiter().GetResult()
                    if ($part.MessageType -ne 'Text' -or $ms.Length + $part.Count -gt 4MB) { throw "Missing quit receipt $id" }
                    $ms.Write($buf,0,$part.Count)
                } until ($part.EndOfMessage)
                $reply = [Text.Encoding]::UTF8.GetString($ms.ToArray()) | ConvertFrom-Json
            } finally { $ms.Dispose() }
        } until ($reply.type -eq 'response' -and $reply.id -ceq $id)
        if ($reply.ok -ne $true) { throw "Service declined $id - $($reply.error)" }
        if (-not $backend.WaitForExit(30000)) { throw "Backend exit unconfirmed for $id" }
    } finally {
        $ws.Dispose()
        $limit.Dispose()
    }
}
function Complete-RetiredMenu($process, [int]$serviceId, [int]$menuId) {
    # A detached MenuHost no longer has a message loop. The log record is
    # emitted only after its window disappeared and its input pipe was closed.
    $data = 'C:\Users\PSQA\AppData\Local\151500px-menu'
    if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA' -or
        $serviceId -le 0 -or $menuId -le 0 -or $process.Id -ne $menuId -or
        $process.SessionId -ne 1 -or $process.Path -ne 'C:\PS-QA\app\151500px-menu\151500px-menu.exe' -or
        (Get-Process -Id $serviceId -ErrorAction SilentlyContinue) -or
        (Get-Process Photoshop,Illustrator -ErrorAction SilentlyContinue) -or
        (Get-ChildItem -LiteralPath $data -Filter '*pending*.json' -File)) {
        throw 'Cannot confirm that MenuHost is retired'
    }
    $child = Get-CimInstance Win32_Process -Filter "ProcessId=$menuId"
    $marker = "Detaching idle windowless MenuHost after EOF: $menuId"
    $stamp = $process.StartTime.ToString('yyyy-MM-dd HH:mm:ss')
    $proof = Get-Content -LiteralPath "$data\service.log" -Tail 300 -Encoding UTF8 |
        Where-Object { $_ -ge $stamp -and $_.EndsWith($marker) } | Select-Object -Last 1
    $process.Refresh()
    if ($process.WaitForExit(0)) { return }
    if (-not $proof -or $child.ParentProcessId -ne $serviceId -or
        $child.CommandLine -notmatch " --menu-host --parent $serviceId " -or
        $process.MainWindowHandle -ne [IntPtr]::Zero -or $process.Threads.Count -ne 1 -or
        @(Get-Process '151500px-menu').Count -ne 1) {
        throw 'Could not establish idle, windowless MenuHost identity'
    }
    # Keep the original System.Diagnostics.Process handle, never reopen by PID.
    Write-Output "$proof. Releasing isolated MenuHost after service $serviceId exited."
    $process.Kill()
    if (-not $process.WaitForExit(5000)) { throw "Retired MenuHost $menuId still present" }
}
Stop-IdleBackend
foreach ($process in $running) {
    # A process in ExitProcess can report HasExited while its last thread
    # is still blocked. Require the actual process handle to be signalled.
    if (-not $process.WaitForExit(3000)) {
        Complete-RetiredMenu $process $ExpectedPid $ExpectedMenuPid
    }
}
if (Get-Process '151500px-menu' -ErrorAction SilentlyContinue) { throw 'Guest backend restarted during shutdown' }
