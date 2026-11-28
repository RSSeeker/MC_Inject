param(
    [string]$JavaHome = $null,
    [switch]$SkipAgent,
    [switch]$SkipNative,
    [switch]$Clean
)

# MCInject 一键构建
#   1) 用 JDK 21 把 src\agent 编译成 Java 8 字节码，并和 ECJ 一起打进 build\agent.jar
#   2) 用 MSVC 编译 native\payload.dll（JNI 头来自 JDK）
#   3) 把 payload.dll + agent.jar 作为资源嵌入 native\injector.c，链接出单文件 build\MCInject.exe

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$build = Join-Path $root "build"
$nativeOut = Join-Path $build "native"
$agentClasses = Join-Path $build "agent-classes"
$ecjClasses = Join-Path $build "ecj-classes"
$ecjJar = Join-Path $root "third_party\ecj-3.21.0.jar"
$agentJar = Join-Path $build "agent.jar"
$payloadDll = Join-Path $nativeOut "payload.dll"
$exePath = Join-Path $build "MCInject.exe"

function Write-Step([string]$text) {
    Write-Host ""
    Write-Host "==> $text" -ForegroundColor Cyan
}

function Find-JavaHome {
    param([string]$explicit)
    $candidates = @()
    if ($explicit) { $candidates += $explicit }
    if ($env:JAVA_HOME) { $candidates += $env:JAVA_HOME }
    $candidates += @(
        "C:\Users\Jiang\AppData\Local\Programs\jdk\jdk-21.0.13",
        "C:\Program Files\Eclipse Adoptium\jdk-21*",
        "C:\Program Files\Java\jdk-21*",
        "C:\Program Files\Java\jdk1.8*"
    )
    foreach ($candidate in $candidates) {
        if (Test-Path (Join-Path $candidate "bin\javac.exe")) {
            return (Resolve-Path $candidate).Path
        }
        # 允许写成父目录或通配符（例如 C:\Program Files\Java\jdk-21*）
        foreach ($child in Get-ChildItem -Path $candidate -Directory -ErrorAction SilentlyContinue) {
            if (Test-Path (Join-Path $child.FullName "bin\javac.exe")) {
                return $child.FullName
            }
        }
    }
    throw "找不到 JDK。请用 -JavaHome <路径> 指定，或设置 JAVA_HOME。"
}

function Find-VcVars {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $install = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) {
            $vcvars = Join-Path $install.Trim() "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vcvars) { return $vcvars }
        }
    }
    $fallback = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    if (Test-Path $fallback) { return $fallback }
    throw "找不到 MSVC 的 vcvars64.bat，请安装 Visual Studio 生成工具（含 C++ 桌面开发）。"
}

$jdk = Find-JavaHome $JavaHome
Write-Host "JDK:  $jdk"
$javac = Join-Path $jdk "bin\javac.exe"
$javaExe = Join-Path $jdk "bin\java.exe"
$jarTool = Join-Path $jdk "bin\jar.exe"

New-Item -ItemType Directory -Force $build, $nativeOut | Out-Null
if ($Clean) {
    foreach ($dir in @($agentClasses, $ecjClasses)) {
        if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
    }
    foreach ($file in @($agentJar, $payloadDll, $exePath)) {
        if (Test-Path $file) { Remove-Item $file -Force }
    }
}

if (-not $SkipAgent) {
    Write-Step "编译 Java agent（--release 8）"
    if (-not (Test-Path $ecjJar)) {
        throw "缺少 $ecjJar。请先下载 org.eclipse.jdt:ecj:3.21.0 放到 third_party\。"
    }
    if (-not (Test-Path $ecjClasses)) {
        New-Item -ItemType Directory -Force $ecjClasses | Out-Null
        Push-Location $ecjClasses
        try { & $jarTool xf $ecjJar } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { throw "解压 ECJ 失败" }
    }
    if (Test-Path $agentClasses) { Remove-Item $agentClasses -Recurse -Force }
    New-Item -ItemType Directory -Force $agentClasses | Out-Null
    $sources = @(Get-ChildItem (Join-Path $root "src\agent") -Recurse -Filter *.java | ForEach-Object { $_.FullName })
    & $javac --release 8 -encoding UTF-8 -Xlint:-options -d $agentClasses -cp $ecjJar $sources
    if ($LASTEXITCODE -ne 0) { throw "javac 编译 agent 失败" }

    Write-Step "打包 build\agent.jar（agent + ECJ）"
    $manifest = Join-Path $root "build\agent-manifest.txt"
    $manifestText = @(
        "Manifest-Version: 1.0",
        "Implementation-Title: MCInject Agent",
        "Implementation-Version: 1.0.0",
        "Created-By: MCInject"
    ) -join "`r`n"
    [System.IO.File]::WriteAllText($manifest, $manifestText + "`r`n" + "`r`n", (New-Object System.Text.UTF8Encoding($false)))
    & $jarTool cfm $agentJar $manifest -C $agentClasses . -C $ecjClasses org
    if ($LASTEXITCODE -ne 0) { throw "jar 打包失败" }
    Write-Host ("agent.jar: {0} 字节" -f (Get-Item $agentJar).Length)
}

Write-Step "编译测试用的假 Minecraft 与宿主"
$fakeClasses = Join-Path $root "test\FakeMc\classes"
$hostClasses = Join-Path $build "payloadhost\classes"
New-Item -ItemType Directory -Force $fakeClasses, $hostClasses | Out-Null
$fakeSources = @(Get-ChildItem (Join-Path $root "test\FakeMc\src") -Recurse -Filter *.java | ForEach-Object { $_.FullName })
& $javac --release 8 -encoding UTF-8 -Xlint:-options -d $fakeClasses $fakeSources
if ($LASTEXITCODE -ne 0) { throw "假 Minecraft 编译失败" }
$hostSources = @(Get-ChildItem (Join-Path $root "test\PayloadHost\src") -Recurse -Filter *.java | ForEach-Object { $_.FullName })
& $javac --release 8 -encoding UTF-8 -Xlint:-options -cp $fakeClasses -d $hostClasses $hostSources
if ($LASTEXITCODE -ne 0) { throw "测试宿主编译失败" }

if (-not $SkipNative) {
    $vcvars = Find-VcVars
    Write-Step "编译 native\payload.dll"
    $include1 = Join-Path $jdk "include"
    $include2 = Join-Path $jdk "include\win32"
    $cmdPayload = '"' + $vcvars + '" >nul && cl /nologo /W4 /O2 /MT /LD /utf-8 /D_CRT_SECURE_NO_WARNINGS ' +
        '/I"' + $include1 + '" /I"' + $include2 + '" ' +
        '"' + (Join-Path $root "native\payload.c") + '" ' +
        '/Fe:"' + $payloadDll + '" /Fo:"' + (Join-Path $nativeOut "payload.obj") + '" /link /SUBSYSTEM:WINDOWS'
    cmd /c $cmdPayload
    if ($LASTEXITCODE -ne 0) { throw "payload.dll 编译失败" }

    Write-Step "编译资源并链接 build\MCInject.exe"
    $cmdInjector = '"' + $vcvars + '" >nul && rc /nologo /fo "' + (Join-Path $nativeOut "injector.res") + '" "' +
        (Join-Path $root "native\injector.rc") + '" && cl /nologo /W4 /O2 /MT /utf-8 /D_CRT_SECURE_NO_WARNINGS ' +
        '/DUNICODE /D_UNICODE /Fo:"' + (Join-Path $nativeOut "injector.obj") + '" "' +
        (Join-Path $root "native\injector.c") + '" "' + (Join-Path $nativeOut "injector.res") + '" ' +
        '/Fe:"' + $exePath + '" /link /SUBSYSTEM:CONSOLE kernel32.lib user32.lib shell32.lib advapi32.lib psapi.lib ws2_32.lib'
    cmd /c $cmdInjector
    if ($LASTEXITCODE -ne 0) { throw "MCInject.exe 链接失败" }
}

Write-Step "构建结果"
foreach ($file in @($agentJar, $payloadDll, $exePath)) {
    if (Test-Path $file) {
        $hash = (Get-FileHash -Algorithm SHA256 $file).Hash.Substring(0, 16)
        "{0,-22} {1,10} 字节  sha256:{2}..." -f (Split-Path -Leaf $file), (Get-Item $file).Length, $hash | Write-Host
    }
}
Write-Host ""
Write-Host "运行: build\MCInject.exe" -ForegroundColor Green
Write-Host "测试: powershell -ExecutionPolicy Bypass -File test\run_payload_test.ps1 -Label jdk21" -ForegroundColor Green
