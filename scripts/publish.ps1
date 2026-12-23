# Publishes on GitHub what package.ps1 left in builds\releases, one release per product. Needs: gh auth login
#   scripts\publish.ps1                       everything that is not published yet
#   scripts\publish.ps1 -Product LummyVisual  only that product
#   -Stable   required when the version has no channel (CHANNEL empty in CMakeLists.txt). Only with the owner's permission.
param([string[]]$Product, [string]$From = 'builds\releases', [switch]$Stable)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot; $repo = (Get-Content "$root\repository.txt" -Raw).Trim()
$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source; if (-not $gh) { $gh = "$env:ProgramFiles\GitHub CLI\gh.exe" }

if (git -C $root status --porcelain) { throw 'There are changes without a commit: what is published has to match the code' }
git -C $root fetch -q origin main; if ($LASTEXITCODE) { throw 'No connection with the repository' }
$head = (git -C $root rev-parse HEAD).Trim()
if ($head -ne (git -C $root rev-parse origin/main).Trim()) { throw 'Push main first: git push' }

$have = @(& $gh release list --repo $repo --limit 1000 --json tagName --jq '.[].tagName'); if ($LASTEXITCODE) { throw 'gh cannot read the releases' }
$dirs = @(Get-ChildItem (Join-Path $root $From) -Directory | Where-Object { -not $Product -or $Product -contains ($_.Name -replace '-v.*') })
& "$PSScriptRoot\check-release.ps1" $dirs.FullName
foreach ($d in $dirs) {
    if ($have -contains $d.Name) { "already published: $($d.Name)"; continue }
    $beta = $d.Name -match '-(alpha|beta)$'
    if (-not $beta -and -not $Stable) { throw "$($d.Name) is a stable version: it needs -Stable and the owner's permission" }
    $a = (Get-Content "$($d.FullName)\catalog.json" -Raw -Encoding UTF8 | ConvertFrom-Json).apps[0]
    $info = Get-Content "$root\release.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    $name = if ($a.id -eq 'VisualLibrary') { 'Visual Library' } else { ($info.apps | Where-Object id -eq $a.id).name }
    $how = if ($a.id -eq 'VisualLibrary') { "Descarga ``VisualLibrary.exe`` y abre el archivo. / Download ``VisualLibrary.exe`` and open it." }
           else { "Se instala y se actualiza con Visual Library o desde la propia aplicación. / Installed and updated by Visual Library or by the app itself." }
    $notes = "$env:TEMP\vl-notes.md"
    [IO.File]::WriteAllText($notes, "$($a.notes.es)`n`n$($a.notes.en)`n`n$how`n`nSHA-256 ``$($a.package)``: ``$($a.sha256)```n")
    # GitHub's front page only shows a release that is not a pre-release: the installer's goes there, still named and tagged beta (the apps read the tag).
    $kind = if ($a.id -eq 'VisualLibrary') { '--latest' } elseif ($beta) { '--prerelease' } else { '--latest=false' }
    & $gh release create $d.Name --repo $repo --target $head --title "$name $($a.version)$(if ($beta) { ' ' + $matches[0].TrimStart('-') })" --notes-file $notes $kind (Get-ChildItem $d.FullName -File).FullName
    if ($LASTEXITCODE) { throw "gh could not publish $($d.Name)" }
    Remove-Item $notes
}
