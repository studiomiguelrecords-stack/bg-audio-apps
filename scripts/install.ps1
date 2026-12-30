# Copies the finished plugins to the folder where every DAW looks for VST3 plugins.
# That folder belongs to Windows, so Windows asks for permission first.
param([string]$Source = (Join-Path $PSScriptRoot '..\Plugin'),
      [string]$Folder = (Join-Path $env:CommonProgramFiles 'VST3'),
      [string]$Only = '',   # For example: -Only "BG Master Lab"
      [switch]$CopyOnly)    # Set when the script starts itself with administrator rights.
$ErrorActionPreference = 'Stop'

$Source = (Resolve-Path $Source).Path
$names = @('BG Vocal Lab', 'BG Master Lab' | Where-Object { (-not $Only -or $_ -eq $Only) -and (Test-Path "$Source\$_.vst3") })
if (-not $names) { throw "No finished plugin in $Source" }

function Get-Binary($Root, $Name) { "$Root\$Name.vst3\Contents\x86_64-win\$Name.vst3" }
function Test-Installed($Name) {
    $there = Get-FileHash (Get-Binary $Folder $Name) -ErrorAction SilentlyContinue
    $there -and $there.Hash -eq (Get-FileHash (Get-Binary $Source $Name)).Hash
}

if ($CopyOnly) {
    foreach ($name in $names | Where-Object { -not (Test-Installed $_) }) {
        $binary = Get-Binary $Folder $name
        if (Test-Path $binary) {
            # A program that has the plugin loaded blocks writing to it. Then this one is left as it is.
            try { [IO.File]::Open($binary, 'Open', 'ReadWrite', 'None').Dispose() } catch { continue }
        }
        $target = "$Folder\$name.vst3"
        if (Test-Path $target) { Remove-Item $target -Recurse -Force }
        Copy-Item "$Source\$name.vst3" $target -Recurse
    }
    exit 0
}

if ($names | Where-Object { -not (Test-Installed $_) }) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}" -Source "{1}" -Folder "{2}" -Only "{3}" -CopyOnly' -f $PSCommandPath, $Source, $Folder, $Only
    $rights = if ($Folder.StartsWith($env:ProgramFiles)) { @{ Verb = 'RunAs' } } else { @{} }
    Start-Process powershell.exe @rights -ArgumentList $arguments -WindowStyle Hidden -Wait
}

$failed = $false
foreach ($name in $names) {
    if (Test-Installed $name) { Write-Host "Installed: $Folder\$name.vst3" }
    else { $failed = $true; Write-Warning "$name was not installed. If your DAW has it open, close the DAW and run this again." }
}
if ($failed) { exit 1 }
