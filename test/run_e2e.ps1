param(
    [Parameter(Mandatory = $true)][string]$JavaExe,
    [string]$Label = 'Java',
    [int]$ReusePid = 0
)

# 需要普通桌面环境（能 OpenProcess）。这个脚本走真正的远程线程注入。
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$classes = Join-Path $PSScriptRoot 'FakeMc\classes'
$injector = Join-Path $root 'build\MCInject.exe'
$scriptFile = Join-Path $PSScriptRoot 'e2e-script.txt'

$failures = New-Object System.Collections.Generic.List[string]
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) {
        Write-Host ("  [ok]   " + $name) -ForegroundColor Green
    } else {
        Write-Host ("  [FAIL] " + $name + " " + $detail) -ForegroundColor Red
        $failures.Add($name + ' ' + $detail)
    }
}

Write-Host "=== MCInject end-to-end ($Label) ===" -ForegroundColor Cyan

if (-not (Test-Path $injector)) { throw "missing $injector - run build.ps1 first" }

# ---- 启动假 Minecraft ----------------------------------------------------
$proc = $null
if ($ReusePid -ne 0) {
    $proc = Get-Process -Id $ReusePid
} else {
    $proc = Start-Process -FilePath $JavaExe -PassThru -ArgumentList @(
        '-cp', $classes, 'net.minecraft.client.main.Main', ('Minecraft ' + $Label)
    )
}
$pidTarget = $proc.Id
Write-Host "target pid = $pidTarget ($JavaExe)"

try {
    Start-Sleep -Seconds 3
    Check 'target process alive' (-not $proc.HasExited)

    # ---- 注入 + 在同一终端里执行脚本 -----------------------------------
    $output = & $injector --pid $pidTarget --script $scriptFile --no-elevate 2>&1 | Out-String
    $code = $LASTEXITCODE
    Write-Host "injector exit=$code output:"
    Write-Host ($output.Trim())

    # 载荷目录固定为 exe 旁边的 .mcinject，仍以注入器输出为准
    $payloadDir = $null
    if ($output -match '载荷目录[:：]\s*(\S.*?)\s*$') {
        $payloadDir = $Matches[1]
    } else {
        $payloadDir = Join-Path (Split-Path $injector) '.mcinject\payload\1.0.0'
    }
    Write-Host "payload dir = $payloadDir"

    $statusFile = Join-Path $payloadDir "status-$pidTarget.txt"
    $sessionFile = Join-Path $payloadDir "session-$pidTarget.properties"
    for ($i = 0; $i -lt 150 -and -not (Test-Path $statusFile); $i++) { Start-Sleep -Milliseconds 200 }

    Check 'injector exit code 0' ($code -eq 0) "(got $code)"
    Check 'status file written' (Test-Path $statusFile) $statusFile
    if (Test-Path $statusFile) {
        $status = (Get-Content $statusFile -Raw).Trim()
        Write-Host "status = $status"
        Check 'status starts with OK' ($status.StartsWith('OK')) $status
        Check 'status has HEADLESS marker (终端由 exe 自己维持)' ($status.Contains('HEADLESS')) $status
    }
    Check 'session file written' (Test-Path $sessionFile) $sessionFile
    if (Test-Path $sessionFile) {
        $props = @{}
        foreach ($line in Get-Content $sessionFile) {
            if ($line -match '^\s*([^#=]+?)\s*=\s*(.*)$') { $props[$Matches[1]] = $Matches[2] }
        }
        Check 'token is 32 hex' ($props['token'] -match '^[0-9a-f]{32}$') $props['token']
        Write-Host "java.version = $($props['java.version'])  loader = $($props['loader'])"
    }

    Write-Host '--- terminal output ---'
    Write-Host $output
    Check 'connected in the same terminal' ($output -match 'Java 终端已连接')
    Check 'expression 1+1 = 2' ($output -match '=> 2')
    Check 'pid command' ($output -match "pid = $pidTarget")
    Check 'game loader detected' ($output -match 'LaunchClassLoader')
    Check 'fake Minecraft reachable' ($output -match 'Minecraft\[1\.21\.4-fake\]')
    Check 'mc().getVersion()' ($output -match '1\.21\.4-fake')
}
finally {
    if ($ReusePid -eq 0) {
        try { if (-not $proc.HasExited) { Stop-Process -Id $pidTarget -Force -ErrorAction SilentlyContinue } } catch { }
    }
}

Write-Host ''
if ($failures.Count -gt 0) {
    Write-Host ("RESULT: FAILED (" + $failures.Count + ")") -ForegroundColor Red
    $failures | ForEach-Object { Write-Host ('  - ' + $_) -ForegroundColor Red }
    exit 1
}
Write-Host 'RESULT: PASSED' -ForegroundColor Green
exit 0
