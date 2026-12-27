# Reentrant for e.g. Deploy and Stop invoked by the same benchmark.
# Other host processes must not replace a running guest's binaries or disk.
$gate = [Threading.Mutex]::new($false, 'Global\151500px-menu.PS-QA-22')
try {
    try { $owned = $gate.WaitOne(0) }
    catch [Threading.AbandonedMutexException] { $owned = $true }
    if (-not $owned) { throw 'PS-QA-22 is in use. Deferred guest changes to protect the active run.' }
    return $gate
} catch {
    $gate.Dispose()
    throw
}
