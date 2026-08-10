param(
    [string]$Java = "java"
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$logPath = Join-Path $env:TEMP "game_debugger.log"
$pidFile = Join-Path $env:TEMP "mc_inject_test.pid"
$portFile = Join-Path $root "build\debug_port.txt"
$testPort = 27616

foreach ($f in @($logPath, $pidFile)) {
    if (Test-Path $f) { Remove-Item $f -Force }
}
# Use a dedicated port so the test never collides with a live Minecraft channel (27615)
Set-Content -Path $portFile -Value $testPort -Encoding ASCII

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
& (Join-Path $root "build\injector.exe") --pid $javaPid
if ($LASTEXITCODE -ne 0) { Write-Error "Inject failed"; exit 1 }

Start-Sleep -Seconds 3
Write-Host ""
Write-Host "game_bridge log (%TEMP%\game_debugger.log):"
if (Test-Path $logPath) {
    Get-Content $logPath -Encoding UTF8
} else {
    Write-Error "Log file not found"
}

$client = Join-Path $root "build\client.exe"
Write-Host ""
Write-Host "client: help"
& $client help --port $testPort
Write-Host ""
Write-Host "client: counter set 42"
& $client counter set 42 --port $testPort
Write-Host ""
Write-Host "client: counter get"
& $client counter get --port $testPort
Write-Host ""
Write-Host "client: static com.example.debug.GameDebug TEST_COUNTER"
& $client static com.example.debug.GameDebug TEST_COUNTER --port $testPort
Write-Host ""
Write-Host "client: mods / god on / mods / god off"
& $client mods --port $testPort
& $client god on --port $testPort
& $client mods --port $testPort
& $client god off --port $testPort

Stop-Process -Id $javaPid -Force -ErrorAction SilentlyContinue
Remove-Item $portFile -Force -ErrorAction SilentlyContinue
Write-Host ""
Write-Host "Done."
