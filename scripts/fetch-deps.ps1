# Descarga las dependencias en third_party\ desde sus repositorios oficiales, en versiones fijadas.
# Cada fuente se comprueba (commit de Git o SHA-256) antes de usarse. No ejecuta nada de lo descargado.
$ErrorActionPreference = 'Stop'
$tp = Join-Path (Split-Path $PSScriptRoot) 'third_party'
New-Item -ItemType Directory -Force $tp | Out-Null

$git = @(
    @{ n = 'miniaudio'; u = 'https://github.com/mackron/miniaudio'; t = '0.11.26'; c = '877ea4a7c2601c7b0f2a44e83dfac42e6470fea6' }
    @{ n = 'taglib';    u = 'https://github.com/taglib/taglib';     t = 'v2.3.2';  c = 'deadc2990767dfbda0701e0ab35fdeea653db08f'; s = @('3rdparty/utfcpp') }
    @{ n = 'ogg';       u = 'https://github.com/xiph/ogg';          t = 'v1.3.6';  c = 'be05b13e98b048f0b5a0f5fa8ce514d56db5f822' }
    @{ n = 'opus';      u = 'https://github.com/xiph/opus';         t = 'v1.6.1';  c = '22244de5a79bd1d6d623c32e72bf1954b56235be' }
    @{ n = 'opusfile';  u = 'https://github.com/xiph/opusfile';     t = 'v0.12';   c = 'a55c164e9891a9326188b7d4d216ec9a88373739' }
    @{ n = 'vorbis';    u = 'https://github.com/xiph/vorbis';       t = 'v1.3.7';  c = '0657aee69dec8508a0011f47f3b69d7538e9d262' }
    @{ n = 'libjxl';    u = 'https://github.com/libjxl/libjxl';     t = 'v0.13.0'; c = '5a7da83447212fe4900fc29ce97430b881caa67e'; s = @('third_party/brotli', 'third_party/highway', 'third_party/skcms') }
)
function Invoke-Git { & git @args; if ($LASTEXITCODE) { throw "git $args" } }
foreach ($d in $git) {
    $dir = Join-Path $tp $d.n
    if (-not (Test-Path $dir)) {
        Write-Host "clonando $($d.n) $($d.t)"
        Invoke-Git -c advice.detachedHead=false clone -q --depth 1 --branch $d.t $d.u $dir
    }
    $head = (& git -C $dir rev-parse HEAD).Trim()
    if ($head -ne $d.c) { throw "$($d.n): commit $head, se esperaba $($d.c)" }
    foreach ($s in $d.s) { Invoke-Git -C $dir submodule update -q --init --depth 1 -- $s }
}

# libVLC: paquete oficial de NuGet (el que NO lleva el sufijo .GPL). Un nupkg es un zip.
$vlc = Join-Path $tp 'libvlc'
if (-not (Test-Path "$vlc\x64\libvlc.dll")) {
    $pkg = Join-Path $tp 'libvlc.nupkg.zip'
    $sha = '3da3f37ee2b2b10e5c788d830a3b513658c36521ea1b0f966ed86eb69f41ef3c'
    if (-not (Test-Path $pkg)) {
        Write-Host 'descargando VideoLAN.LibVLC.Windows 3.0.24 (145 MB)'
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing 'https://api.nuget.org/v3-flatcontainer/videolan.libvlc.windows/3.0.24/videolan.libvlc.windows.3.0.24.nupkg' -OutFile $pkg
    }
    $h = (Get-FileHash $pkg -Algorithm SHA256).Hash.ToLower()
    if ($h -ne $sha) { throw "libVLC: SHA-256 $h, se esperaba $sha" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($pkg)
    try {
        foreach ($e in $zip.Entries) {
            if ($e.FullName -notlike 'build/x64/*' -or $e.FullName.EndsWith('/')) { continue }
            $out = [IO.Path]::GetFullPath((Join-Path $vlc $e.FullName.Substring(6)))
            if (-not $out.StartsWith($vlc)) { throw "ruta no válida en el paquete: $($e.FullName)" }
            New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $out, $true)
        }
    } finally { $zip.Dispose() }
    Remove-Item $pkg
}
Write-Host 'dependencias listas en third_party\'
