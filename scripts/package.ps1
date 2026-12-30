# Collects the finished plugins and the standalone programs in the Plugin folder.
param([string]$BuildDir = (Join-Path $PSScriptRoot '..\build'),
      [string]$Destination = (Join-Path $PSScriptRoot '..\Plugin'))
$ErrorActionPreference = 'Stop'

$products = @{ 'BG Vocal Lab' = 'BGVocalLab'; 'BG Master Lab' = 'BGMasterLab' }
$items = foreach ($name in $products.Keys) {
    $built = Join-Path $BuildDir "$($products[$name])_artefacts\Release"
    Join-Path $built "VST3\$name.vst3"
    Join-Path $built "Standalone\$name.exe"
}
foreach ($item in $items) { if (-not (Test-Path $item)) { throw "Not built yet: $item" } }

New-Item $Destination -ItemType Directory -Force | Out-Null
foreach ($item in $items) {
    $target = Join-Path $Destination (Split-Path $item -Leaf)
    if (Test-Path $target) { Remove-Item $target -Recurse -Force }
    Copy-Item $item $target -Recurse
}
Get-ChildItem $Destination -Recurse -File | ForEach-Object { '{0,8:N1} MB  {1}' -f ($_.Length / 1MB), $_.FullName }
