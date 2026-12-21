# Checks folders made by package.ps1, or downloaded from GitHub: signature, size and SHA-256 of every package.
# If the folder is named like a tag (lummyvisual-v0.3.0-beta), it also has to match the product and version inside.
#   scripts\check-release.ps1 builds\releases\*
param([Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$Folder)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core
$pub = (Get-Content "$(Split-Path $PSScriptRoot)\VisualLibrary\Resources\public-key.txt" -Raw).Trim()
function ConvertFrom-Hex($s) { [byte[]]@(for ($i = 0; $i -lt $s.Length; $i += 2) { [Convert]::ToByte($s.Substring($i, 2), 16) }) }
# EccPublicBlob: "ECS1", length of each half, X, Y
$blob = [byte[]](0x45, 0x43, 0x53, 0x31, 32, 0, 0, 0) + (ConvertFrom-Hex $pub)
$ec = New-Object Security.Cryptography.ECDsaCng ([Security.Cryptography.CngKey]::Import($blob, [Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob))
$ec.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
$dirs = @(Get-Item $Folder | Where-Object PSIsContainer)
if (-not $dirs) { throw 'There is no folder to check' }
foreach ($d in $dirs) {
    $json = [IO.File]::ReadAllBytes("$($d.FullName)\catalog.json")
    if (-not $ec.VerifyData($json, (ConvertFrom-Hex ([IO.File]::ReadAllText("$($d.FullName)\catalog.sig").Trim())))) { throw "$($d.Name): the signature is not valid" }
    foreach ($a in ([Text.Encoding]::UTF8.GetString($json) | ConvertFrom-Json).apps) {
        $f = Get-Item "$($d.FullName)\$($a.package)"
        if ($f.Length -ne $a.size -or (Get-FileHash $f.FullName -Algorithm SHA256).Hash -ne $a.sha256) { throw "$($d.Name): $($a.package) is not the signed file" }
        if ($d.Name -match '^([a-z]+)-v([\d.]+)(-|$)' -and ($matches[1] -ne $a.id.ToLower() -or $matches[2] -ne $a.version)) { throw "$($d.Name): contains $($a.id) $($a.version)" }
        "ok  $($d.Name): $($a.id) $($a.version)"
    }
}
