# Takes the signing key to another computer, or keeps a copy, in a file protected with a password that you choose.
#   scripts\move-signing-key.ps1 -Export D:\visual-library.vlkey
#   scripts\move-signing-key.ps1 -Import D:\visual-library.vlkey
# File: 16 bytes of salt, 16 of IV, AES-256-CBC, HMAC-SHA256 of everything before it. Key: PBKDF2-SHA256, 600000 rounds.
param([string]$Export, [string]$Import, [Security.SecureString]$Password)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core, System.Security
$file = "$(Split-Path $PSScriptRoot)\keys\release.key"
if (-not $Export -eq -not $Import) { throw 'Use -Export <file> or -Import <file>' }
if (-not $Password) {
    $Password = Read-Host 'Password' -AsSecureString
    if ($Export -and (New-Object Net.NetworkCredential('', $Password)).Password -cne (New-Object Net.NetworkCredential('', (Read-Host 'Again' -AsSecureString))).Password) { throw 'They are not the same' }
}
$plain = (New-Object Net.NetworkCredential('', $Password)).Password
if ($plain.Length -lt 12) { throw 'Use at least 12 characters' }
function Get-Keys($salt) { ,(New-Object Security.Cryptography.Rfc2898DeriveBytes($plain, [byte[]]$salt, 600000, [Security.Cryptography.HashAlgorithmName]::SHA256)).GetBytes(64) }
$aes = New-Object Security.Cryptography.AesCng
if ($Export) {
    if (Test-Path $Export) { throw "$Export already exists" }
    $priv = [Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes($file), $null, 'CurrentUser')
    $salt = New-Object byte[] 16; [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($salt); $k = Get-Keys $salt
    $body = $salt + $aes.IV + $aes.CreateEncryptor([byte[]]$k[0..31], $aes.IV).TransformFinalBlock($priv, 0, $priv.Length)
    [IO.File]::WriteAllBytes($Export, [byte[]]($body + (New-Object Security.Cryptography.HMACSHA256 (, [byte[]]$k[32..63])).ComputeHash([byte[]]$body)))
    "Saved in $Export. Without the password it is useless; keep both, apart."
} else {
    if (Test-Path $file) { throw "There is already a key in $file" }
    $all = [IO.File]::ReadAllBytes($Import); $n = $all.Length - 32; $k = Get-Keys $all[0..15]
    $mac = (New-Object Security.Cryptography.HMACSHA256 (, [byte[]]$k[32..63])).ComputeHash($all, 0, $n)
    if ([Convert]::ToBase64String($mac) -cne [Convert]::ToBase64String($all, $n, 32)) { throw 'Wrong password or damaged file' }
    $priv = $aes.CreateDecryptor([byte[]]$k[0..31], [byte[]]$all[16..31]).TransformFinalBlock($all, 32, $n - 32)
    New-Item -ItemType Directory -Force (Split-Path $file) | Out-Null
    [IO.File]::WriteAllBytes($file, [Security.Cryptography.ProtectedData]::Protect($priv, $null, 'CurrentUser'))
    'Key ready on this computer'
}
[Array]::Clear($priv, 0, $priv.Length)
