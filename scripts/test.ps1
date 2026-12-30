# Runs every automated test and prints what was measured.
param([string]$BuildDir = (Join-Path $PSScriptRoot '..\build'))
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -products * -latest -property installationPath
$ctest = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
$log = Join-Path $BuildDir 'tests.log'

& $ctest --test-dir $BuildDir --parallel ([Math]::Max(1, [Environment]::ProcessorCount - 1)) --verbose --output-log $log | Out-Null
$passed = $LASTEXITCODE -eq 0
# Tests run side by side, so put the lines of each one back together.
Get-Content $log | Where-Object { $_ -match '^(\d+):\s(\[|  )' } | Group-Object { ($_ -split ':')[0] } |
    Sort-Object { [int]$_.Name } | ForEach-Object { $_.Group -replace '^\d+: ', '' }
Get-Content $log | Where-Object { $_ -match 'tests passed' }
if (-not $passed) { exit 1 }
