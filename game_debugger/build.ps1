param(
    [string]$Generator = "Ninja"
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

# Phase 1: injector/client/debug_hook (gui is EXCLUDE_FROM_ALL, built in phase 2)
cmake -S . -B build -G $Generator -DCMAKE_BUILD_TYPE=Release
cmake --build build

# Compile the Java payload and put GameDebug.class next to the DLL
$javac = Get-Command javac -ErrorAction SilentlyContinue
if (-not $javac) {
    $jdk = Get-ChildItem 'C:\Program Files\Java' -Directory |
        Where-Object { $_.Name -like 'jdk-*' } |
        Sort-Object Name -Descending | Select-Object -First 1
    $javacPath = Join-Path $jdk.FullName 'bin\javac.exe'
} else {
    $javacPath = $javac.Source
}
$tmp = Join-Path $env:TEMP 'game_debugger_payload'
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
New-Item -ItemType Directory -Path $tmp | Out-Null
# --release 8: 载荷 class 兼容 Java 8+（JNI 附加本身任何 Java 版本都支持）
& $javacPath --release 8 -encoding UTF-8 -d $tmp .\payload\GameDebug.java
Copy-Item (Join-Path $tmp 'com\example\debug\GameDebug.class') .\build\GameDebug.class -Force

# Generate embedded_files.h (bake debug_hook.dll + GameDebug.class into gui.exe)
& "$PSScriptRoot\tools\gen_embedded.ps1" -DllPath (Join-Path $PSScriptRoot 'build\debug_hook.dll') -ClassPath (Join-Path $PSScriptRoot 'build\GameDebug.class') -OutPath (Join-Path $PSScriptRoot 'src\embedded_files.h')

# Phase 2: build the single-file GUI (needs the freshly generated header)
cmake --build build --target gui

Write-Host ""
Write-Host "Build OK:"
Write-Host "  single-file GUI: $PSScriptRoot\build\gui.exe"
Write-Host "  (dev tools also in build/: injector.exe client.exe debug_hook.dll GameDebug.class)"
