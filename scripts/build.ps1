# Builds the suite (x64) with MSVC Build Tools, CMake and Ninja.
#   scripts\build.ps1                      -> out\Release\bin\<App>\
#   scripts\build.ps1 -Target FramedVisual -> only that target
param([string[]]$Target, [switch]$Debug)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'MSVC Build Tools not found' }
    $env:PATH = "$env:PATH;$(Split-Path $vswhere)"
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] }
    }
}
$cfg = if ($Debug) { 'Debug' } else { 'Release' }
$out = Join-Path $root "out\$cfg"
cmake -S $root -B $out -G Ninja "-DCMAKE_BUILD_TYPE=$cfg" -Wno-dev | Out-Host
if ($LASTEXITCODE) { throw 'configure failed' }
$a = @('--build', $out); if ($Target) { $a += @('--target') + ($Target -split ',') }
cmake @a | Out-Host
if ($LASTEXITCODE) { throw 'build failed' }
