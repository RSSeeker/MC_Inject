param(
    [string]$JavaExe = "",
    [string]$Label = "jdk21",
    [string]$Script = "test\e2e-script.txt",
    [switch]$SkipConsolePhase
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# 未指定 -JavaExe 时自行查找：JAVA_HOME → PATH
if (-not $JavaExe) {
    $candidate = if ($env:JAVA_HOME) { Join-Path $env:JAVA_HOME "bin\java.exe" } else { "" }
    if ($candidate -and (Test-Path -LiteralPath $candidate)) {
        $JavaExe = $candidate
    } else {
        $found = Get-Command "java.exe" -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { $JavaExe = $found.Source }
    }
}
if (-not $JavaExe -or -not (Test-Path -LiteralPath $JavaExe)) {
    Write-Host "找不到 java.exe：请用 -JavaExe 指定，或设置 JAVA_HOME。" -ForegroundColor Red
    exit 1
}
Write-Host "使用 java: $JavaExe"

$payloadDir = Join-Path $root "build\payloadtest\$Label\1.0.0"
$hostClasses = Join-Path $root "build\payloadhost\classes"
$hostOut = Join-Path $root "build\payloadhost\$Label.host.out"
$hostErr = Join-Path $root "build\payloadhost\$Label.host.err"
$failures = 0

function Fail([string]$message) {
    Write-Host "  [FAIL] $message" -ForegroundColor Red
    $script:failures++
}

function Pass([string]$message) {
    Write-Host "  [ ok ] $message" -ForegroundColor Green
}

# 清理上一次可能残留的宿主进程（它们会锁住 payload.dll）
Get-CimInstance Win32_Process -Filter "Name='java.exe'" -ErrorAction SilentlyContinue |
    Where-Object { $_.CommandLine -like "*PayloadHost*" -and $_.CommandLine -like "*$Label*" } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Milliseconds 300

function Wait-Status([string]$dir, [int]$timeoutSeconds) {
    $deadline = (Get-Date).AddSeconds($timeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $file = Get-ChildItem $dir -Filter "status-*.txt" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($file) { return $file }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

function Decode-Output([string]$path) {
    if (-not (Test-Path $path)) { return "" }
    $bytes = [System.IO.File]::ReadAllBytes($path)
    try {
        $utf8 = New-Object System.Text.UTF8Encoding($false, $true)
        return $utf8.GetString($bytes)
    } catch {
        return [System.Text.Encoding]::GetEncoding(936).GetString($bytes)
    }
}

function Read-Properties([string]$path) {
    $map = @{}
    foreach ($line in Get-Content -LiteralPath $path -Encoding UTF8) {
        if ($line -match '^([^#=]+)=(.*)$') { $map[$Matches[1].Trim()] = $Matches[2].Trim() }
    }
    return $map
}

if (-not (Test-Path $payloadDir)) { New-Item -ItemType Directory -Force $payloadDir | Out-Null }
$dllSource = Join-Path $root "build\native\payload.dll"
$dllTarget = Join-Path $payloadDir "payload.dll"
Copy-Item $dllSource $dllTarget -Force
Copy-Item (Join-Path $root "build\agent.jar") (Join-Path $payloadDir "agent.jar") -Force
Get-ChildItem $payloadDir -Filter "status-*" | Remove-Item -Force -ErrorAction SilentlyContinue
Get-ChildItem $payloadDir -Filter "session-*" | Remove-Item -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $payloadDir "payload.log") -Force -ErrorAction SilentlyContinue
if (-not (Test-Path $hostClasses)) { throw "缺少 $hostClasses，请先编译 test\PayloadHost" }

Write-Host "== 阶段 1/2：headless 注入（$Label） =="
$hostProc = Start-Process -FilePath $JavaExe -PassThru -NoNewWindow `
    -RedirectStandardOutput $hostOut -RedirectStandardError $hostErr `
    -ArgumentList @("-Dmcinject.headless=true", "-cp", "test\FakeMc\classes;build\payloadhost\classes",
                    "PayloadHost", $dllTarget)
$targetPid = $hostProc.Id
try {
    $statusFile = Wait-Status $payloadDir 30
    if (-not $statusFile) {
        Fail "30 秒内没有生成 status 文件"
        Get-Content $hostErr -ErrorAction SilentlyContinue | Select-Object -Last 20 | ForEach-Object { Write-Host "    $_" }
        throw "headless 阶段失败"
    }
    $status = (Get-Content -LiteralPath $statusFile.FullName -Encoding UTF8 -Raw).Trim()
    Write-Host "  status: $status"
    if ($status -match '^OK (\d+)( HEADLESS)?$') {
        Pass "服务端已启动，端口 $($Matches[1])"
        $port = [int]$Matches[1]
        if ($Matches[2]) { Pass "headless 标记被正确识别" } else { Fail "缺少 HEADLESS 标记" }
    } else {
        Fail "status 不是 OK：$status"
        throw "headless 阶段失败"
    }

    $sessionFile = Get-ChildItem $payloadDir -Filter "session-*.properties" | Select-Object -First 1
    if (-not $sessionFile) { Fail "缺少 session properties" }
    $props = Read-Properties $sessionFile.FullName
    Write-Host "  session: pid=$($props['pid']) port=$($props['port']) loader=$($props['loader'])"
    if ($props["pid"] -eq "$targetPid") { Pass "pid 与目标进程一致（$targetPid）" } else { Fail "pid 不匹配：$($props['pid']) != $targetPid" }
    if ($props["port"] -eq "$port") { Pass "端口一致" } else { Fail "端口不匹配" }
    if ($props["loader"] -match "LaunchClassLoader") { Pass "检测到游戏类加载器" } else { Fail "未检测到 LaunchClassLoader：$($props['loader'])" }

    Write-Host "== 阶段 1/2：执行 Java 代码 =="
    $consoleJar = Join-Path $payloadDir "agent.jar"
    $clientOut = Join-Path $root "build\payloadhost\$Label.client.out"
    $clientErr = Join-Path $root "build\payloadhost\$Label.client.err"
    $clientProc = Start-Process -FilePath $JavaExe -PassThru -Wait -NoNewWindow `
        -RedirectStandardOutput $clientOut -RedirectStandardError $clientErr `
        -ArgumentList @("-cp", $consoleJar, "com.mcinject.console.ConsoleClient", "$port", $props["token"], "--script", (Join-Path $root $Script))
    $consoleExit = $clientProc.ExitCode
    $output = Decode-Output $clientOut
    Write-Host $output
    $checks = @(
        @{ Pattern = '=> 2'; Name = "表达式求值 (1+1 => 2)" },
        @{ Pattern = ('=> "' + [regex]::Escape($props['java.version']) + '"'); Name = "读取系统属性" },
        @{ Pattern = 'hello-from-snippet'; Name = "捕获 System.out" },
        @{ Pattern = 'LaunchClassLoader'; Name = "游戏类加载器可见" },
        @{ Pattern = 'Minecraft\[1\.21\.4-fake\]'; Name = "访问游戏对象" },
        @{ Pattern = '(?s)=> "1\.21\.4-fake".*=> "1\.21\.4-fake"'; Name = "带类型访问 Minecraft" }
    )
    foreach ($check in $checks) {
        if ($output -match $check.Pattern) { Pass $check.Name } else { Fail $check.Name }
    }
    if ($output -match "pid = $targetPid") { Pass "shell 内 pid 正确" } else { Fail "shell 内 pid 不正确" }
    if ($consoleExit -ne 0) { Fail "脚本模式退出码 $consoleExit" } else { Pass "脚本模式退出码 0" }
}
finally {
    Stop-Process -Id $targetPid -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
}

if ($SkipConsolePhase) {
    if ($failures -gt 0) { Write-Host "RESULT: FAILED ($failures)" -ForegroundColor Red; exit 1 }
    Write-Host "RESULT: PASSED" -ForegroundColor Green
    exit 0
}

Write-Host "== 阶段 2/2：MCInject.exe --attach 在同一终端里执行 Java 代码 =="
Get-ChildItem $payloadDir -Filter "status-*" | Remove-Item -Force -ErrorAction SilentlyContinue
$hostProc2 = Start-Process -FilePath $JavaExe -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput (Join-Path $root "build\payloadhost\$Label.console.out") `
    -RedirectStandardError (Join-Path $root "build\payloadhost\$Label.console.err") `
    -ArgumentList @("-Dmcinject.headless=true", "-cp", "test\FakeMc\classes;build\payloadhost\classes", "PayloadHost", $dllTarget)
$targetPid2 = $hostProc2.Id
try {
    $statusFile2 = Wait-Status $payloadDir 30
    if (-not $statusFile2) { Fail "第二阶段没有生成 status 文件" }
    else {
        $status2 = (Get-Content -LiteralPath $statusFile2.FullName -Encoding UTF8 -Raw).Trim()
        Write-Host "  status: $status2"
        if ($status2 -match '^OK \d+( HEADLESS)?$') { Pass "服务端已启动" } else { Fail "status 异常：$status2" }
        if ((Split-Path $statusFile2 -Leaf) -match 'status-(\d+)\.txt') {
            $targetPid2 = [int]$Matches[1]
            Write-Host "  目标 PID: $targetPid2"
        }
    }
    $exe = Join-Path $root "build\MCInject.exe"
    $termOut = Join-Path $root "build\payloadhost\$Label.term.out"
    $termErr = Join-Path $root "build\payloadhost\$Label.term.err"
    $termProc = Start-Process -FilePath $exe -PassThru -Wait -NoNewWindow `
        -RedirectStandardOutput $termOut -RedirectStandardError $termErr `
        -ArgumentList @("--attach", "--pid", "$targetPid2", "--dir", $payloadDir, "--script", (Join-Path $root $Script), "--no-elevate")
    $termText = Decode-Output $termOut
    Write-Host $termText
    if ($termProc.ExitCode -eq 0) { Pass "终端客户端退出码 0" } else { Fail "终端客户端退出码 $($termProc.ExitCode)" }
    if ($termText -match 'Java 终端已连接') { Pass "连接游戏内服务" } else { Fail "没有连接提示" }
    if ($termText -match '=> 2') { Pass "终端里执行表达式" } else { Fail "终端里没有求值结果" }
    if ($termText -match 'hello-from-snippet') { Pass "终端里捕获 System.out" } else { Fail "没有捕获输出" }
    if ($termText -match "pid = $targetPid2") { Pass "终端里 pid 正确" } else { Fail "终端里 pid 不正确" }
}
finally {
    Stop-Process -Id $targetPid2 -Force -ErrorAction SilentlyContinue
}

if ($failures -gt 0) { Write-Host "RESULT: FAILED ($failures)" -ForegroundColor Red; exit 1 }
Write-Host "RESULT: PASSED" -ForegroundColor Green
exit 0
