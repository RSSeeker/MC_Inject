$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $PSScriptRoot

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build

# 编译 Java 载荷，并把 .class 放到 DLL 同目录
$javac = Get-Command javac -ErrorAction SilentlyContinue
if (-not $javac) {
    $jdk = Get-ChildItem 'C:\Program Files\Java' -Directory |
        Where-Object { $_.Name -like 'jdk-*' } |
        Sort-Object Name -Descending | Select-Object -First 1
    $javacPath = Join-Path $jdk.FullName 'bin\javac.exe'
} else {
    $javacPath = $javac.Source
}
$payloadTmp = Join-Path $env:TEMP 'native_inject_payload_tmp'
if (Test-Path $payloadTmp) { Remove-Item $payloadTmp -Recurse -Force }
New-Item -ItemType Directory -Path $payloadTmp | Out-Null
# --release 17: 载荷 class 文件版本兼容 JDK 17+（避免新 javac 编出的版本在老 JVM 上加载失败）
& $javacPath --release 17 -encoding UTF-8 -d $payloadTmp (Join-Path $root 'shared\InjectedPayload.java')
Copy-Item (Join-Path $payloadTmp 'com\example\InjectedPayload.class') `
    (Join-Path $PSScriptRoot 'build\InjectedPayload.class') -Force

Write-Host ""
Write-Host "Build OK:"
Write-Host "  injector  $PSScriptRoot\build\injector.exe"
Write-Host "  hook_dll  $PSScriptRoot\build\hook_dll.dll"
Write-Host "  payload   $PSScriptRoot\build\InjectedPayload.class"
