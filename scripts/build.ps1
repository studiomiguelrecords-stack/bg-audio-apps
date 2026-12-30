<#
    Configures and builds BG Vocal Lab with the Visual Studio C++ tools.

    .\scripts\build.ps1                       Release build into .\build
    .\scripts\build.ps1 -BuildDir C:\b\bgvl   Use a short path if Windows complains about path length
    .\scripts\build.ps1 -Target engine_tests  Build one target only
#>
param(
    [string]   $BuildDir = (Join-Path $PSScriptRoot '..\build'),
    [string]   $Config = 'Release',
    [string[]] $Target = @(),
    [string]   $JuceDir = '',
    [string[]] $CMakeArgs = @()
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools 2022 are not installed.' }
$vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'The C++ x64 build tools component is missing.' }

# Import the compiler environment once per shell. vcvars looks for vswhere on the path.
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
if (-not $env:VSCMD_VER) {
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
}
$tools = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake"
$cmake = "$tools\CMake\bin\cmake.exe"

$configure = @('-S', $source, '-B', $BuildDir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Config",
               "-DCMAKE_MAKE_PROGRAM=$tools\Ninja\ninja.exe") + $CMakeArgs
if ($JuceDir) { $configure += "-DFETCHCONTENT_SOURCE_DIR_JUCE=$JuceDir" }

& $cmake @configure
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$build = @('--build', $BuildDir)
if ($Target.Count) { $build += @('--target') + $Target }
$build += @('--', '-k', '0') # Report every error in one go.
& $cmake @build
exit $LASTEXITCODE
