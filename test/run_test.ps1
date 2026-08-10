param(
    [string]$Java = "java"
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$logPath = Join-Path $env:TEMP "mc_inject_dll.log"
$pidFile = Join-Path $env:TEMP "mc_inject_test.pid"

foreach ($f in @($logPath, $pidFile)) {
    if (Test-Path $f) { Remove-Item $f -Force }
}

Write-Host "Starting test JVM (TestApp)..."
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $Java
# JDK 11+ single-file source launch: no javac step needed
$psi.Arguments = """$root\test\TestApp.java"""
# No redirection: the child inherits this console, so its stdout shows here.
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$proc = [System.Diagnostics.Process]::Start($psi)

# Wait until TestApp writes its PID to the temp file
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    if (Test-Path $pidFile) { break }
    if ($proc.HasExited) { Write-Error "TestApp exited before writing its pid file." }
    Start-Sleep -Milliseconds 200
}
if (-not (Test-Path $pidFile)) {
    if (-not $proc.HasExited) { $proc.Kill() }
    Write-Error "Timed out waiting for TestApp pid file."
}
$javaPid = (Get-Content $pidFile).Trim()
Write-Host "TestApp pid=$javaPid"

Write-Host ""
Write-Host "Injecting..."
& (Join-Path $root "build\injector.exe") --pid $javaPid
if ($LASTEXITCODE -ne 0) { Write-Error "Inject failed"; exit 1 }

Start-Sleep -Seconds 2
Write-Host ""
Write-Host "hook_dll log (%TEMP%\mc_inject_dll.log):"
if (Test-Path $logPath) {
    Get-Content $logPath -Encoding Unicode
} else {
    Write-Error "Log file not found"
}

Stop-Process -Id $javaPid -Force -ErrorAction SilentlyContinue
Write-Host ""
Write-Host "Done."
