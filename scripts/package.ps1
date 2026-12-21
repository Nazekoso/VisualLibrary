# Turns the Release build into what is distributed:
#   builds\Visual Library\VisualLibrary.exe + packages\ (one .cab per app and the signed catalogue: installs without Internet)
#   builds\<App>\                                        the same app, ready to run without installing
#   builds\releases\<tag>\                               what publish.ps1 uploads for each product: its package and its own signed catalogue
# The previous builds folder is kept in backups\.
#   -Unsigned   for machines without the signing key (GitHub Actions). Nothing accepts those packages as an update.
param([string]$Out = 'builds', [string]$Source = 'out\Release\bin', [switch]$Unsigned)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core, System.Security
$root = Split-Path $PSScriptRoot; $bin = Join-Path $root $Source; $dst = Join-Path $root $Out
$info = Get-Content "$root\release.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$channel = [regex]::Match((Get-Content "$root\CMakeLists.txt" -Raw), '(?m)^set\(CHANNEL\s*(\w*)\)').Groups[1].Value
if (-not $Unsigned -and -not (Test-Path "$root\keys\release.key")) { throw 'The signing key is not on this computer (docs\RELEASES.md). Use -Unsigned for a trial build.' }

function Write-Catalogue($dir, $entries) {
    $json = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json ([ordered]@{ format = 1; apps = @($entries) }) -Depth 5))
    [IO.File]::WriteAllBytes("$dir\catalog.json", $json)
    if ($Unsigned) { return }
    $priv = [Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes("$root\keys\release.key"), $null, 'CurrentUser')
    $ec = New-Object Security.Cryptography.ECDsaCng ([Security.Cryptography.CngKey]::Import($priv, [Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob))
    [Array]::Clear($priv, 0, $priv.Length)
    $ec.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
    [IO.File]::WriteAllText("$dir\catalog.sig", (($ec.SignData($json) | ForEach-Object { $_.ToString('x2') }) -join ''))
}
function New-Entry($id, $version, $file, $exe, $installed, $notes) {
    [ordered]@{ id = $id; version = $version; package = Split-Path $file -Leaf; exe = $exe; size = (Get-Item $file).Length; installedSize = $installed
        sha256 = (Get-FileHash $file -Algorithm SHA256).Hash.ToLower(); notes = $notes }
}
function New-Release($entry, $file) {
    $dir = "$dst\releases\$($entry.id.ToLower())-v$($entry.version)$(if ($channel) { "-$channel" })"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Copy-Item $file $dir
    Write-Catalogue $dir $entry
}

if (Test-Path $dst) {
    New-Item -ItemType Directory -Force "$root\backups" | Out-Null
    Move-Item $dst "$root\backups\$(Split-Path $dst -Leaf)-$(Get-Date -Format yyyyMMdd-HHmmss)"
}
$pk = "$dst\Visual Library\packages"; New-Item -ItemType Directory -Force $pk | Out-Null
$vl = "$dst\Visual Library\VisualLibrary.exe"; Copy-Item "$bin\VisualLibrary\VisualLibrary.exe" $vl

$jobs = foreach ($a in $info.apps) {
    $dir = "$dst\$($a.name)"
    Copy-Item "$bin\$($a.id)" $dir -Recurse
    Copy-Item "$bin\Uninstall\Uninstall.exe", "$bin\Update\Update.exe" $dir
    New-Item -ItemType Directory -Force "$dir\licences" | Out-Null
    Copy-Item "$root\LICENSE" "$dir\licences\$($a.name) - MIT.txt"
    Copy-Item "$root\THIRD_PARTY.md" "$dir\licences\Third party.txt"
    foreach ($l in $a.licences.PSObject.Properties) { Copy-Item "$root\$($l.Value)" "$dir\licences\$($l.Name).txt" }
    $ver = (Get-Item "$dir\$($a.id).exe").VersionInfo.FileVersion
    $files = Get-ChildItem $dir -Recurse -File | Where-Object Extension -notin '.pdb', '.lib', '.exp', '.ilk'
    $cab = "$($a.id)-$ver-x64.cab"
    $ddf = @('.Set Cabinet=on', '.Set Compress=on', '.Set CompressionType=LZX', '.Set CompressionMemory=21', '.Set MaxDiskSize=0', '.Set FolderSizeThreshold=0', '.Set DiskDirectoryTemplate=',
        '.Set RptFileName=nul', '.Set InfFileName=nul', ".Set CabinetNameTemplate=$cab") + ($files | ForEach-Object { '"{0}" "{1}"' -f $_.FullName, $_.FullName.Substring($dir.Length + 1) })
    $tmp = "$root\out\pack-$($a.id)"; New-Item -ItemType Directory -Force $tmp | Out-Null
    [IO.File]::WriteAllLines("$tmp\p.ddf", $ddf, [Text.Encoding]::Default)
    # One makecab per app, at the same time.
    $p = Start-Process makecab.exe -ArgumentList '/F', 'p.ddf' -WorkingDirectory $tmp -NoNewWindow -PassThru -RedirectStandardOutput "$tmp\log.txt"
    $null = $p.Handle
    [pscustomobject]@{ App = $a; Proc = $p; Tmp = $tmp; Cab = $cab; Ver = $ver; Size = ($files | Measure-Object Length -Sum).Sum }
}
$list = foreach ($j in $jobs) {
    $j.Proc.WaitForExit(); if ($j.Proc.ExitCode) { throw "makecab failed for $($j.App.id): see $($j.Tmp)\log.txt" }
    Move-Item "$($j.Tmp)\$($j.Cab)" $pk
    New-Entry $j.App.id $j.Ver "$pk\$($j.Cab)" "$($j.App.id).exe" $j.Size $j.App.notes
}
Write-Catalogue $pk $list
foreach ($e in $list) { New-Release $e "$pk\$($e.package)" }
$self = New-Entry 'VisualLibrary' (Get-Item $vl).VersionInfo.FileVersion $vl 'VisualLibrary.exe' (Get-Item $vl).Length $info.library.notes
New-Release $self $vl
@($list) + $self | ForEach-Object { '{0} {1}: {2:n1} MB, installed {3:n1} MB' -f $_.id, $_.version, ($_.size / 1MB), ($_.installedSize / 1MB) }
