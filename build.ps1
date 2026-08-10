$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build

Write-Host ""
Write-Host "Build OK:"
Write-Host "  injector  $PSScriptRoot\build\injector.exe"
Write-Host "  hook_dll  $PSScriptRoot\build\hook_dll.dll"
