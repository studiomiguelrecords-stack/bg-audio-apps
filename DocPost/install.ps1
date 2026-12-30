# Installs Doc Post for the current user: the engine in its own folder, the window in REAPER's Scripts folder.
param(
  [string]$Target = "$env:USERPROFILE\DocPost",
  [string]$Scripts = "$env:APPDATA\REAPER\Scripts\Doc Post",
  [string]$Python = ""
)
$ErrorActionPreference = 'Stop'

if (-not $Python) {
  # The Microsoft Store copy of Python is skipped: it redirects folders and breaks the private environment.
  $found = @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe", "$env:ProgramFiles\Python3*\python.exe" -ErrorAction SilentlyContinue)
  $Python = ($found | Where-Object { [int]($_.Directory.Name -replace '\D') -ge 312 } | Sort-Object { [int]($_.Directory.Name -replace '\D') } -Descending | Select-Object -First 1).FullName
  if (-not $Python) { throw 'Python 3.12 or newer from python.org is needed.' }
}

Write-Host "Engine: $Target"
New-Item -ItemType Directory -Force $Target, $Scripts | Out-Null
foreach ($item in 'docpost', 'start.py', 'requirements.txt') {
  Copy-Item -Recurse -Force (Join-Path $PSScriptRoot $item) $Target
}
$own = Join-Path $Target 'python'
if (-not (Test-Path "$own\Scripts\pythonw.exe")) {
  & $Python -m venv $own
  if ($LASTEXITCODE) { throw 'The private Python environment could not be made.' }
}
Write-Host 'Fetching the libraries (about 100 MB the first time)...'
& "$own\Scripts\python.exe" -m pip install --quiet --disable-pip-version-check -r "$Target\requirements.txt"
if ($LASTEXITCODE) { throw 'The libraries could not be installed.' }

Copy-Item -Force "$PSScriptRoot\reaper\*.lua" $Scripts
$text = "python=$own\Scripts\pythonw.exe`nengine=$Target`n"
[IO.File]::WriteAllText("$Scripts\Doc Post.config", $text, (New-Object Text.UTF8Encoding $false))

& "$own\Scripts\python.exe" "$Target\start.py" --help | Out-Null
if ($LASTEXITCODE) { throw 'The engine does not start.' }
$tools = "$env:LOCALAPPDATA\YT-Grab\ffmpeg.exe", "$env:DOCPOST_FFMPEG\ffmpeg.exe" | Where-Object { Test-Path $_ }
if (-not $tools -and -not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
  Write-Warning 'ffmpeg is missing and Doc Post needs it. Install it with: winget install Gyan.FFmpeg'
}
Write-Host ''
Write-Host 'Installed. In REAPER: Actions > Show action list > New action > Load ReaScript, and choose'
Write-Host "  $Scripts\Doc Post.lua"
