param(
    [string]$Java = "java"
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$logPath = Join-Path $env:TEMP "native_inject_dll.log"
$pidFile = Join-Path $env:TEMP "mc_inject_test.pid"
$payloadOut = Join-Path $env:TEMP "native_inject_payload.txt"

foreach ($f in @($logPath, $pidFile, $payloadOut)) {
    if (Test-Path $f) { Remove-Item $f -Force }
}

Write-Host "Starting test JVM (TestApp)..."
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $Java
$psi.Arguments = """$root\test\TestApp.java"""
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$proc = [System.Diagnostics.Process]::Start($psi)

$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    if (Test-Path $pidFile) { break }
    if ($proc.HasExited) { Write-Error "TestApp exited before writing pid file." }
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
& (Join-Path $root "windows\build\injector.exe") --pid $javaPid
if ($LASTEXITCODE -ne 0) { Write-Error "Inject failed"; exit 1 }

Start-Sleep -Seconds 3
Write-Host ""
Write-Host "native_inject log (%TEMP%\native_inject_dll.log):"
if (Test-Path $logPath) {
    Get-Content $logPath -Encoding UTF8
} else {
    Write-Error "Log file not found"
}

Write-Host ""
Write-Host "Payload marker (%TEMP%\native_inject_payload.txt):"
if (Test-Path $payloadOut) {
    Get-Content $payloadOut -Encoding UTF8
} else {
    Write-Host "(not written - see log above)"
}

Stop-Process -Id $javaPid -Force -ErrorAction SilentlyContinue
Write-Host ""
Write-Host "Done."
