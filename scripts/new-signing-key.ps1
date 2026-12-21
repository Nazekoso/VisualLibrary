# Creates the key that signs the catalogue (ECDSA P-256), once.
#   keys\release.key                        private, encrypted for this Windows user (DPAPI), ignored by Git
#   VisualLibrary\Resources\public-key.txt  public, built into Visual Library
# If the private key is lost, Visual Library has to be published again with a new one.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core, System.Security
$root = Split-Path $PSScriptRoot; $file = "$root\keys\release.key"
if (Test-Path $file) { throw "There is already a key in $file" }
$p = New-Object Security.Cryptography.CngKeyCreationParameters
$p.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
$k = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, $null, $p)
$priv = $k.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
$pub = $k.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
New-Item -ItemType Directory -Force (Split-Path $file) | Out-Null
[IO.File]::WriteAllBytes($file, [Security.Cryptography.ProtectedData]::Protect($priv, $null, 'CurrentUser'))
[Array]::Clear($priv, 0, $priv.Length)
[IO.File]::WriteAllText("$root\VisualLibrary\Resources\public-key.txt", (($pub[8..71] | ForEach-Object { $_.ToString('x2') }) -join ''))
'Key created'
